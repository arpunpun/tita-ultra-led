#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
HUD 離車調試介面 — 唔使落車，喺桌面直接模擬 76-byte raw76 幀注入 TITA HUD。

原理：韌體 TeslaSerial::processStreamByte() 嘅 USB 調試通道狀態機食信封前綴
`0xA5 0xA5 0x5A`，跟住 76 byte 先係 payload。第三粒 0x5A 係對齊同位 byte：
狀態機讀唔中 0x5A ⇒ 丟幀並重新對齊，唔會將錯就錯渲染移位一格嘅欄位。
⚠ 工具送嘅 ENVELOPE 一定要同板入面映像嘅狀態機一致（有冇 check 0x5A、信封幾粒
  byte）；`inject_scenarios.py --selfcheck` 會點名呢條契約有冇漂移。

本工具按 Raw76Codec.cpp 嘅 RAW76_FIELDS 位表（LSB-first）即時砌幀，
10Hz 推送 ⇒ 檔位/車速/舵角/燈/煞車/充電/車門/亮度/胎壓/AP 全部可調，目視驗證 UI 渲染。

可調欄位（對上位表）：
  * 車機光暗：displayBrightness（位表 7 bit ⇒ 上限 127，非 255）＋ displayOn／
    isDarkMode／ambientLightColor（16bit RGB565 raw）。
  * 胎壓 TPMS：協議係 mux（每幀只報一輪）⇒ 本工具每幀循環
    FL→FR→RL→RR（Raw76Codec.cpp 官方編碼 0=FL/1=FR/2=RL/3=RR），
    pressure raw ×0.025 bar（韌體只收 0<raw<200，見同處守門）。
    「模擬TPMS發送」唔打勾 ⇒ tpmsPressure=0（raw=0 俾韌體丟棄 ⇒
    car.tpmsReceived 永遠唔會 set ＝ 無數據態）。
  * 燈效/AP 測試場景控件：autopilotState、handsOnState、accState、
    fusedSpeedLimit、forwardCollisionWarning(0-3)、laneDepartureWarning、
    brakeLightStatus、lightingState(0-7 選單)、highBeamStatus、frontFog、
    hazard、BSM、horn、sentry、simpleLock、chargeStatus、加熱電池、odometer。

調試面板（§141 三樣，成個 tab 由 `src/` 即時派生，唔抄第二份真相）：
  * 「串口取證 log」：板嘅**全部**輸出行都收（舊版只留 [LED]/[CFG]，其他丟晒），
    ms 時間戳、tag 過濾下拉（tag 由 `load_log_tags()` 扫 `src/` 度出嘅字面量）、
    逐 tag 計數、崩潰/異常行紅底、可導出過濾後原文。
  * 「幀解碼對帳」：逐欄「意圖值 → 線上值 → 固件讀到（工程單位）」三欄對帳，
    自動偵測截位（意圖超出欄寬）、pack→unpack round-trip 唔齊（位表重疊／
    工具同映像唔配對）同「結構上玩唔到」（面板冇控件／codec 根本冇 vdfGet）。
    來源可揀「面板即時砌幀」或「板實送嘅最後一幀」（後者先係真正落線嗰 76 B）。
  * 溫度 mux：協議同 TPMS 一樣係每幀只報一欄（idx0=車內 raw/10−40、
    idx1=車外 raw/2−40）。新掣「車內/車外 輪替發送」**默認關** ⇒ 熄嘅時候注入
    語義同舊版逐 byte 相同（舊單滑桿照行）；打勾先每幀交替 idx，並即時顯示
    int8_t 表示閘（§140b⑥ 收口）⇒ raw 442／idx 1（+181.0°C）會寫明「>127 ⇒ 固件唔寫入
    ⇒ 膠囊維持舊值」；舊版預測「板畫 −75°C」嘅口徑已隨固件閘失效，呢度跟住改。
  * 「雷達 / BLE 觀測面」（`-radar` 映像）：雷達**唔食 raw76 欄**（設備表喺板入面
    NimBLE 掃描回調產生）⇒ 幀解碼對帳結構上永遠見唔到佢，呢頁就係佢嘅事實面。
    命令 `~RD=1|0`／`~RD`／`~RDB[=<ms>]` 全部即時從 `src/TeslaSerial.cpp` 掃分支確認；
    格仔＋自動判詞只食板自己印嘅 `[RADAR]`／`[RADARUI]` 行（`adv_rej=` 係
    `radarAdvCompanyGuard()` 硬閘有冇響嘅證據 ⇒ 呢度冇、亦唔會有任何注入他人身份嘅入口）。
    ⚠ 圓盤版面（104 px）本工具唔渲染、亦未鏡像去 `tools/hud_web` ⇒ 版面判詞只能用板。

用法（⚠ 必須用 brew python：系統 /usr/bin/python3 嘅 Tk 8.5 喺新版 macOS
     係出了名嘅「空白窗」bug；brew python 先要 `brew install python-tk@3.14`）：
    /opt/homebrew/bin/python3 tools/hud_simulator.py    # 圖形介面
    揀 port（/dev/cu.usbmodem*）→ Connect → 拉 bar /掟 button。
    （pyserial：/opt/homebrew/bin/python3 -m pip install --user pyserial）

注意：
  * 幀嘅 timeStamp 必須單調遞增（韌體時序守門會丟倒退幀）⇒ 預設「自動時間戳」。
  * 注入期間如果 HUD 同時連緊車嘅 BLE，兩邊會互相蓋寫 — 離車調試請先熄車/斷發射器。
  * 位表以 src/Raw76Codec.cpp 為準：改咗位表，呢度自動跟（load_fields 解析 X 宏）。
"""
import re
import sys
import time
import json
import math
import threading
from functools import lru_cache
from pathlib import Path

try:
    import tkinter as tk
    from tkinter import ttk, filedialog
except ImportError:
    sys.exit("需要 tkinter（macOS 內置 python3 通常已有；brew install python-tk）")

try:
    import serial, serial.tools.list_ports
except ImportError:
    sys.exit("需要 pyserial：pip3 install --user pyserial")

FRAME_BYTES = 76
# 信封 = A5 A5 5A，跟住先係 76-byte raw76 payload（第三粒 0x5A 係同位 byte，
#   對應韌體 processStreamByte() state 2 嘅 check）。
ENVELOPE = bytes([0xA5, 0xA5, 0x5A])
VDF_SRC = Path(__file__).resolve().parent.parent / "src" / "Raw76Codec.cpp"

# ---------------------------------------------------------------- 位表解析
def load_fields(path: Path):
    txt = path.read_text(encoding="utf-8", errors="replace")
    fields = {}   # name -> (bit, width, signed)
    for m in re.finditer(r'X\((\w+),\s*(\d+),\s*(\d+),\s*(true|false)\)', txt):
        fields[m.group(1)] = (int(m.group(2)), int(m.group(3)), m.group(4) == "true")
    if not fields:
        sys.exit(f"由 {path} 攞唔到 RAW76_FIELDS 位表 — 請確認 repo 結構")
    return fields

FIELDS = load_fields(VDF_SRC)

# ============================================================================
# ★ 欄位「顯示單位 → raw76 tic」嘅增益表
# ----------------------------------------------------------------------------
# raw76 嘅 `steeringAngle` 係 14-bit、0.1°/tic、中心 8192（見 Raw76Codec.cpp：
# 位表 X(steeringAngle, 137, 14) ＋ 解碼 `raw−8192` ＋ 落狀態模型時 `/10`）。
# GUI slider 以「度」為準（範圍 ±360＝方向盤 lock-to-lock 物理限位），
# collect() pack 時先乘返增益再加 offset ⇒ 1° = 10 tic。
# ============================================================================
FIELD_GAIN = {"steeringAngle": 10}

def pack_frame(values: dict) -> bytes:
    """values: name -> int（有號欄自動二補數截位）。"""
    buf = bytearray(FRAME_BYTES)
    for name, v in values.items():
        bit, width, _signed = FIELDS[name]
        u = v & ((1 << width) - 1)
        for k in range(width):
            if (u >> k) & 1:
                b = bit + k
                buf[b >> 3] |= 1 << (b & 7)
    return bytes(buf)

def unpack_frame(frame: bytes, name: str) -> int:
    """調試/斷言用：同 C 端 vdfGet 一樣 LSB-first 讀返一个欄。"""
    bit, width, _signed = FIELDS[name]
    v = 0
    for k in range(width):
        b = bit + k
        v |= (frame[b >> 3] >> (b & 7) & 1) << k
    return v

def sign_extend(v: int, width: int) -> int:
    """鏡像 C 端 vdfGetS()：最高位係符號位。位表標 signed 嘅欄先至要行呢步。"""
    if width <= 0 or width >= 63:
        return v
    top = 1 << (width - 1)
    return v - (1 << width) if v & top else v

def decode_frame(frame: bytes) -> dict:
    """整幀逐欄讀返（name -> 有符號欄已擴展嘅值）。『幀解碼對帳』分頁嘅底座。"""
    out = {}
    for name, (_bit, width, signed) in FIELDS.items():
        raw = unpack_frame(frame, name)
        out[name] = sign_extend(raw, width) if signed else raw
    return out

# 位表靜態健檢（同一份位表砌幀之前先問：有冇兩欄食同一粒 bit、有冇出界）。
#   §91④ 嗰類「欄位竄入／錯位渲染」嘅根源就係位表／信封漂移；呢度喺桌面即刻見到，
#   唔使等上板睇畫面猜。
def bit_map_audit(fields: dict):
    owner, conflicts = {}, []
    for name, (bit, width, _signed) in fields.items():
        for k in range(width):
            b = bit + k
            if b in owner:
                conflicts.append((owner[b], name, b))
            else:
                owner[b] = name
            if b >= FRAME_BYTES * 8:
                conflicts.append((name, "超出 76B 幀尾", b))
    return conflicts, len(owner), FRAME_BYTES * 8

BIT_CONFLICTS, BITS_USED, BITS_TOTAL = bit_map_audit(FIELDS)

# ============================================================================
# 取證 log tag 清單：由 src/ 即時掃，唔準喺呢度抄一份
# ----------------------------------------------------------------------------
# 點解要掃：固件每加一個取證 tag（[S134G]／[FLUSH_SEG]／[INVCHK]…）就要呢度跟一次
#   係必然漂移。扫出嘅清單只做**過濾建議**（下拉選單），唔做白名單——過濾閘一旦變
#   「冇入清單嘅行就丟」，就变返舊版 `_read_loop()` 嗰種「唔識嘅行即掉」嘅盲點。
# ============================================================================
SRC_DIR = Path(__file__).resolve().parent.parent / "src"
TAG_RE = re.compile(r'"[^"\n]*\[\s*([A-Z][A-Z0-9_]{2,15})\][^"\n]*"')

def load_log_tags(src_dir: Path):
    tags = {}
    for p in sorted(src_dir.glob("*.[ch]")) + sorted(src_dir.glob("*.cpp")):
        try:
            txt = p.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        for m in TAG_RE.finditer(txt):
            tags.setdefault(m.group(1), p.name)
    return tags

LOG_TAGS = load_log_tags(SRC_DIR)
# 一行裏面嘅 [TAG]（計數用；ESP log 行頭通常係 `I (12345) TAG:`，所以唔靠行首）
TAG_IN_LINE_RE = re.compile(r'\[([A-Z][A-Z0-9_]{2,15})\]')
# 崩潰標記：呢啲行一出现就唔係「睇唔見到」而係「要即刻知」⇒ console 標紅＋計數
LOG_CRASH_RE = re.compile(
    r'Guru Meditation|abort\(\)|panic|Stack canary|__assert_func|Invalid image block|'
    r"can't boot|boot:0x0 \(DOWNLOAD|Rx timeout|download mode")


def ms_stamp(now=None):
    """`HH:MM:SS.mmm`：取證 buffer 全部用呢一份時間戳（幀距／節流判詞秒級量唔到）。"""
    if now is None:
        now = time.time()
    return (f"{time.strftime('%H:%M:%S', time.localtime(now))}"
            f".{int((now % 1) * 1000):03d}")

# ============================================================================
# §S7/S8 CJK 字庫覆蓋：由 `src/lv_font_cjk_16.c` 即時讀 unicode_list，唔準抄一份字集
# ----------------------------------------------------------------------------
# 點解要讀烘焙後嘅 `.c` 而唔讀 `tools/cjk_chars.txt`：後者係**生成前**嘅輸入清單，
#   前者先係板入面嘅真相。生成腳本嘅 `--check-notdef` 會踢走 Noto Sans TC 冇字形嘅字
#   （§S7 實測踢走「对帧开当扫数旧时来档进远」等簡體殘留），所以讀輸入清單會得出
#   「呢個字有字庫、板上畫到」嘅**假判詞** ⇒ 判詞必讀落板嗰份。
# 查表算式同 LVGL 一致（`lv_font_fmt_txt.c:209` SPARSE_TINY）：
#   `rcp = ord(ch) − range_start`，`rcp > range_length` ⇒ miss；否則喺 uint16 **升序**
#   `unicode_list` 二分 ⇒ 命中先有字形。呢度直接用 set 等價（升序性由
#   `tools/check_lv_font_cjk.py` 另行覆核，兩支腳本職責唔同：嗰支證結構，呢支證覆蓋）。
# ⚠ 檔唔喺度 ⇒ 回傳 None，判詞要老實講「字庫未生成」，唔准当「全部字都冇」
#   （前者係工具鏈狀態，後者會誤導用家以為渲染壞咗）。
# ⚠ 用 16 px 嗰份做判詞對 12 px 一樣成立：兩粒字庫由**同一份字集**生成 ⇒ 實測
#   `set(16) == set(12)`（各 1305 粒）。若日後的字庫唔再同源，就要逐檔查。
# ============================================================================
FONT_CJK_16 = SRC_DIR / "lv_font_cjk_16.c"
_FONT_RANGE_RE = re.compile(r"\.range_start = (\d+)")
_FONT_UNI_RE = re.compile(r"0x([0-9A-Fa-f]{4})")


@lru_cache(maxsize=1)
def load_cjk_glyphs(path: Path = FONT_CJK_16):
    """回傳 (codepoint set, range_start)；檔唔存在／未生成 ⇒ (None, None)。"""
    try:
        txt = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None, None
    m = _FONT_RANGE_RE.search(txt)
    head = txt.find("unicode_list_0[] = {")
    if not m or head < 0:
        return None, None            # 結構唔對 ⇒ 唔猜，交呼叫端講「未生成」
    tail = txt[head:]
    tail = tail[:tail.find("};")]
    range_start = int(m.group(1))
    return {range_start + int(h, 16) for h in _FONT_UNI_RE.findall(tail)}, range_start


def cjk_missing(text, glyphs):
    """逐字查：回傳未命中字符（去重、按 U+ 排序）。空格永遠算命中。"""
    if glyphs is None or not text:
        return []
    return sorted({ch for ch in text if ch != " " and ord(ch) >= 0x20
                   and ord(ch) not in glyphs}, key=ord)


def cjk_missing_note(text, glyphs):
    """一行判詞：命中情況＋缺字清單（帶 U+XXXX，因為肉眼分唔出「囗」同「口」）。"""
    if glyphs is None:
        return "⚠ 未搵到 src/lv_font_cjk_16.c ⇒ 先跑 tools/gen_font_universal.py（未生成唔代表板上缺字）"
    miss = cjk_missing(text, glyphs)
    checked = len([ch for ch in text if ch != " " and ord(ch) >= 0x20])
    if not text:
        return f"字庫 {len(glyphs)} 粒；未輸入文字"
    if not miss:
        return f"字庫 {len(glyphs)} 粒；{checked} 字全部有字形 ✓"
    return (f"字庫 {len(glyphs)} 粒；{checked} 字 ⇒ 缺 {len(set(miss))} 粒（板上會食空心方框）："
            + " ".join(f"{ch}(U+{ord(ch):04X})" for ch in miss))

# ============================================================================
# 雷達 / BLE 觀測面取證（`[RADAR]`／`[RADARUI]`／`cmd: ~RD*`）
# ----------------------------------------------------------------------------
# 點解要喺度解析行：雷達**冇 raw76 欄**（設備表全部喺板入面嘅 NimBLE 掃描回調產生，
#   冇經車況鏈）。所以「幀解碼對帳」嗰條路結構上永遠見唔到佢 ⇒ 唯一事實面係串口行。
#   判詞（幾時算未收口／幾時算硬閘響咗）一律由**板自己講出嚟嘅數**推；cap／blips／
#   ceil／cool 呢啲常數直接讀 `觀測面就緒` 嗰行，改咗固件常數呢度自動跟，唔抄第二份。
# ⚠ 呢度**冇**亦唔會有任何「注入他人身份」嘅入口：板上 `radarAdvCompanyGuard()` 係
#   構造性硬閘（非自家 company id 一律唔准上 air），`adv_rej=` 就係佢有冇擋過嘅證據
#   （正常行車應恆零）。面板只係報告呢個計數，唔係提供繞過佢嘅按鈕。
# ============================================================================
RADAR_LINE_RE = re.compile(r"\[(RADAR|RADARUI)\]|\[TeslaSerial\] cmd: ~RD")
# 值限 ASCII 欄：`done=3）` 呢類尾隨全形括號唔可以入值（否則計數變字串）
_RADAR_KV_RE = re.compile(r"\b([a-z][a-z0-9_]*)=([A-Za-z0-9_.:+/\-]+)")
_RADAR_SEQ_RE = re.compile(r"burst #(\d+)")
_RADAR_MS_RE = re.compile(r"(\d+)\s*ms")
_RADAR_HEX_RE = re.compile(r"(?:hex=|last_adv=)([0-9A-Fa-f][0-9A-Fa-f ]*)$")


def radar_line_kind(text):
    """行 → 類別（只俾 GUI 揀色／計數，唔改變判詞內容）。"""
    if "cmd: ~RD" in text:
        return "cmd"
    if "[RADARUI]" in text:
        if "armed=" in text:
            return "dump"
        if "last_adv=" in text:
            return "adv"
        return "note"
    if "觀測面就緒" in text:
        return "ready"
    if "拒絕" in text or "失敗" in text or "負載" in text:
        return "reject"
    if "結束" in text:
        return "burst_end"          # 要先過「結束」先至輪到 `burst #`
    if "burst #" in text:
        return "burst_start"
    if "st=" in text:
        return "hb"
    return "note"


def radar_parse(text):
    """拆欄位。`hex=`／`last_adv=` 中間有空格 ⇒ 另行用 `_RADAR_HEX_RE` 食成串。"""
    out = dict(_RADAR_KV_RE.findall(text))
    m = _RADAR_HEX_RE.search(text)
    if m:
        out["adv_hex"] = m.group(1).strip()
        # 通用 KV 掃會將 `hex=FF 00 …` 只食到第一粒 ⇒ 留低一個殘缺值會誤導對帳，刪走
        out.pop("hex", None)
        out.pop("last_adv", None)
    m = _RADAR_SEQ_RE.search(text)
    if m:
        out["burst_seq"] = m.group(1)
    m = _RADAR_MS_RE.search(text)
    if m:
        out["burst_ms"] = m.group(1)
    return out


def load_radar_cmds(path):
    """掃 `src/TeslaSerial.cpp` 睇板上而家得唔得有 `~RD*` 分支 ⇒ 回傳實際指令名集合。
    點解要掃：按鈕清單如果係抄嘅，固件改名／移除分支之後，枱架會照樣發一條板睇唔到
      嘅命令，然後用家花時間研究「點解冇反應」。掃出嚟先至可以即時講「呢條分支冇」。"""
    cmds = set()
    try:
        txt = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return cmds
    for m in re.finditer(r'(?:strcmp|strncmp)\(\s*name\s*,\s*"(RDB?=?[01]?)"', txt):
        key = m.group(1)
        cmds.add(key.rstrip("=") if key.endswith("=") else key)
        cmds.add(key)
    return cmds


RADAR_CMDS = load_radar_cmds(SRC_DIR / "TeslaSerial.cpp")

# ============================================================================
# §124 用家配置（NVS）鏡像：欄位定義由 src/HudConfig.cpp 嘅 kCfgFields 即時解析
# ----------------------------------------------------------------------------
# 點解要解析而唔抄一份：HudConfig.cpp 係板入面**唯一真相**（NVS key／範圍／預設／
#   類型／選項清單全喺一張表）。呢度抄一份就係第二個真相 ⇒ 加一個設定項就要兩處改，
#   正正係本專案一貫反對嘅漂移形態（同上面 `load_fields()` 解析位表同一.reason）。
# 儲存：`tools/hud_config.json`（人手改嘅「想套落到板」值）。板入面嘅生效值由板自己
#   印 `[CFG] src=...` 行 ⇒ 呢度有 read-back 面板逐格對帳，唔係靠記憶。
# 鉗位規則鏡像 `hudConfigClamp()`：逐項 min/max ＋「soc_red < soc_green」交叉校驗
#   （唔係就 red 調到 green−1），保 simulate／實際行爲一致。
# ============================================================================
CFG_SRC = Path(__file__).resolve().parent.parent / "src" / "HudConfig.cpp"
CFG_JSON = Path(__file__).resolve().parent / "hud_config.json"

def load_cfg_fields(path: Path):
    txt = path.read_text(encoding="utf-8", errors="replace")
    # 選項陣列：static const char* const kXxxOpts[] = { "a", "b", nullptr };
    opts_map = {}
    for m in re.finditer(r'static const char\* const\s+(\w+)\[\]\s*=\s*\{(.*?)\};', txt, re.S):
        opts_map[m.group(1)] = re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(2))
    rows = []
    pat = re.compile(
        r'\{\s*"(\w+)"\s*,\s*"([^"]*)"\s*,\s*"([^"]*)"\s*,'   # key, label, unit
        r'\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,'                # min, max, default
        r'\s*CFG_KIND_(\w+)\s*,\s*offsetof\(HudConfig\s*,\s*(\w+)\)\s*,'
        r'\s*(\w+)\s*\}',                                      # opts symbol / nullptr
        re.S)
    for m in pat.finditer(txt):
        key, label, unit, lo, hi, dflt, kind, _member, opts = m.groups()
        rows.append({
            "key": key, "label": label, "unit": unit,
            "min": int(lo), "max": int(hi), "default": int(dflt),
            "kind": kind.lower(),                       # int / bool / enum
            "opts": opts_map.get(opts, []),
        })
    if not rows:
        sys.exit(f"由 {path} 攞唔到 kCfgFields 表 — 請確認格式有冇改")
    return {r["key"]: r for r in rows}, rows

CFG_FIELDS, CFG_ROWS = load_cfg_fields(CFG_SRC)

def cfg_defaults() -> dict:
    return {r["key"]: r["default"] for r in CFG_ROWS}

def cfg_clamp(vals: dict) -> int:
    """鏡像固件 hudConfigClamp()：逐項鉗 min/max ＋分級閾交叉校驗。回被改寫項數。"""
    fixed = 0
    for r in CFG_ROWS:
        v = int(vals.get(r["key"], r["default"]))
        v = max(r["min"], min(r["max"], v))
        if v != vals.get(r["key"]):
            fixed += 1
        vals[r["key"]] = v
    green = vals.get("soc_green", CFG_FIELDS["soc_green"]["default"])
    red = vals.get("soc_red", CFG_FIELDS["soc_red"]["default"])
    if red >= green:
        # 鏡像固件：留返「橙」呢一段 ⇒ green>21 時紅閾退回 20，否則 green−1
        vals["soc_red"] = 20 if green > 21 else max(0, green - 1)
        fixed += 1
    return fixed

def cfg_line(vals: dict) -> str:
    """砌出固件 `hudConfigLog()` 同一格式嘅一行（用嚟同板印嘅 [CFG] 逐字對帳）。
    欄序一改就要同步改呢度 ⇒ 呢度係**取證工具**，唔係第二份配置真相。"""
    g = lambda k: int(vals.get(k, CFG_FIELDS[k]["default"]))
    return ("[CFG] src=local br=%d/%d/%d night=%d..%d off=%d/%d/%d/%d "
            "telem=%d fsd=%d..%d dead=%d ring=%d r=%d tail=%d sweep=%d "
            "soc=%d/%d led=%d trig=%d/%d/%ds") % (
        g("br_day"), g("br_night"), g("br_boost"),
        g("night_from"), g("night_to"),
        g("off_idle"), g("off_nopkt"), g("off_frozen"), g("off_egress"),
        g("telem_ms"), g("fsd_base"), g("fsd_max"), g("fsd_dead"),
        g("ring_w"), g("ring_r"), g("ring_tail"), g("ring_sweep"),
        g("soc_green"), g("soc_red"), g("led_on"),
        g("trig_src"), g("trig_code"), g("trig_hold"))

def cfg_save_json(vals: dict):
    CFG_JSON.write_text(json.dumps({"_note": "TITA HUD 配置鏡像（生效值喺板 NVS，"
                                             "呢檔係「想套落去嘅一組值」）",
                                    "values": vals},
                                   ensure_ascii=False, indent=2),
                        encoding="utf-8")

def cfg_load_json() -> dict:
    """讀返 JSON；冇檔／欄位對唔上（表升版）⇒ 回預設，唔准靜默用舊鍵。"""
    if not CFG_JSON.exists():
        return None
    try:
        data = json.loads(CFG_JSON.read_text(encoding="utf-8"))
        vals = data.get("values", {})
    except (ValueError, OSError):
        return None
    if any(k not in vals for k in CFG_FIELDS):
        return None
    return {k: int(vals[k]) for k in CFG_FIELDS}

# config mode 觸發來源（順序必須同 HudConfig.cpp kTrigSourceOpts 一致；
#   第 3 項（危險燈）喺固件有「code=255 即停用」安全閘，見 hudPortalTriggerTick）。
TRIG_SOURCES = [
    ("swcRightScroll", "右滾輪"),
    ("swcRightButton", "右控制鍵"),
    ("swcLeftButton",  "左控制鍵"),
    ("hazardLightRequest", "危險燈原因碼"),
]

# ============================================================================
# Zengge IOTBT 燈帶協定（純編碼器，鏡像 src/LedLink.cpp namespace led）
# ----------------------------------------------------------------------------
# 幀格式：0x00 + seq + 0x80 + 0x00 + 0x00 + (bodyLen-1) + bodyLen + 0x0A +
#         payload + checksum(u8, payload 逐 byte 累加低 8 位)
# body = 0x0A + payload + checksum
# 用途：① GUI 顯示「韌體會送咩 frame」供目視核對
#        ② --selfcheck 交叉驗證 Python ↔ C++ 編碼一致
# ============================================================================
ZENGGE_MARKER = 0x0A
ZENGGE_MAX_PAYLOAD = 64

class ZenggeEffect:
    OFF = 0
    TURN_LEFT = 1; TURN_RIGHT = 2
    BSM_WARN = 3; BSM_STRONG = 4
    WELCOME = 5; CHARGE_FLOW = 6; AEB = 7; DOOR_OPEN = 8
    HARD_BRAKE = 9; HAZARD = 10
    AP_WEAK = 11; AP_STRONG = 12; AP_EXIT = 13; AP_CRUISE = 14
    OTA_PROGRESS = 15; CRUISE_STEADY = 16
    NAMES = {
        0: "OFF", 1: "TURN_LEFT", 2: "TURN_RIGHT",
        3: "BSM_WARN", 4: "BSM_STRONG", 5: "WELCOME",
        6: "CHARGE_FLOW", 7: "AEB", 8: "DOOR_OPEN",
        9: "HARD_BRAKE", 10: "HAZARD",
        11: "AP_WEAK", 12: "AP_STRONG", 13: "AP_EXIT", 14: "AP_CRUISE",
        15: "OTA_PROGRESS", 16: "CRUISE_STEADY",
    }

class ZenggeZone:
    FULL = 0; LEFT = 1; RIGHT = 2; CENTER = 3; FRONT = 4; REAR = 5
    NAMES = {0: "FULL", 1: "LEFT", 2: "RIGHT", 3: "CENTER", 4: "FRONT", 5: "REAR"}

# 效果預設表（鏡像 LedLink.cpp kPresets）
ZENGGE_PRESETS = {
    1:  (ZenggeZone.LEFT,  (0,255,0)),
    2:  (ZenggeZone.RIGHT, (0,255,0)),
    3:  (ZenggeZone.FULL,  (255,128,0)),
    4:  (ZenggeZone.FULL,  (255,0,0)),
    5:  (ZenggeZone.FULL,  (0,96,255)),
    6:  (ZenggeZone.FULL,  (0,255,0)),
    7:  (ZenggeZone.FULL,  (255,64,0)),
    8:  (ZenggeZone.FULL,  (255,255,0)),
    9:  (ZenggeZone.FULL,  (255,0,0)),
    10: (ZenggeZone.FULL,  (255,255,0)),
    11: (ZenggeZone.FULL,  (0,96,255)),
    12: (ZenggeZone.FULL,  (255,128,0)),
    13: (ZenggeZone.FULL,  (255,0,0)),
    14: (ZenggeZone.FULL,  (0,96,255)),
    15: (ZenggeZone.FULL,  (255,255,255)),
    16: (ZenggeZone.FULL,  (0,96,255)),
}

def rgb_to_hsv(r, g, b):
    """RGB888 → Zengge HSV (hue 0-0xFF, sat/val 0-0x64)

    Zengge uses a non-standard hue mapping:
    - Red (0°) → 0x00
    - Green (120°) → 0x3C (60)
    - Blue (240°) → 0xAA (170)
    Piecewise linear interpolation between these points.
    """
    rf, gf, bf = r / 255.0, g / 255.0, b / 255.0
    maxc = max(rf, gf, bf)
    minc = min(rf, gf, bf)
    delta = maxc - minc

    # Standard HSV hue calculation (0-360°)
    h = 0.0
    if delta > 0.001:
        if maxc == rf:
            h = 60.0 * (((gf - bf) / delta) % 6.0)
        elif maxc == gf:
            h = 60.0 * ((bf - rf) / delta + 2.0)
        else:
            h = 60.0 * ((rf - gf) / delta + 4.0)
        if h < 0:
            h += 360.0

    s = (delta / maxc) if maxc > 0.001 else 0.0
    v = maxc

    # Zengge non-standard hue mapping (piecewise linear)
    # 0°-120°: 0x00-0x3C (0-60)
    # 120°-240°: 0x3C-0xAA (60-170)
    # 240°-360°: 0xAA-0xFF (170-255)
    if h < 120:
        hue = int(h / 2)
    elif h < 240:
        hue = int(60 + (h - 120) * 110 / 120)
    else:
        hue = int(170 + (h - 240) * 85 / 120)
    hue &= 0xFF

    sat = int(s * 100.0)
    val = int(v * 100.0)
    return hue, sat, val

def zengge_checksum(payload):
    return sum(payload) & 0xFF

def zengge_encode_frame(seq, payload):
    """Zengge envelope: 0x00 + seq + 0x80 + 0x00 + 0x00 + (bodyLen-1) + bodyLen + 0x0A + payload + ck"""
    if len(payload) > ZENGGE_MAX_PAYLOAD:
        return b''
    # body = marker(1) + payload + checksum(1)
    body_len = 1 + len(payload) + 1
    frame = bytes([0x00, seq, 0x80, 0x00, 0x00, body_len - 1, body_len, ZENGGE_MARKER])
    frame += payload
    frame += bytes([zengge_checksum(payload)])
    return frame

def zengge_encode_static_hsv(seq, hue, sat, val, brightness):
    """3B A1 靜態 HSV 色（繞過 effect mode）"""
    payload = bytes([0x3B, 0xA1, hue, sat, val, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, brightness])
    return zengge_encode_frame(seq, payload)

def zengge_encode_color(seq, r, g, b, brightness=0x32):
    """RGB → 3B A1 靜態色"""
    hue, sat, val = rgb_to_hsv(r, g, b)
    return zengge_encode_static_hsv(seq, hue, sat, val, brightness)

def zengge_encode_power_on(seq, brightness=0x32):
    """3B 23 開燈"""
    payload = bytes([0x3B, 0x23, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, brightness, 0x00, 0x00])
    return zengge_encode_frame(seq, payload)

def zengge_encode_power_off(seq):
    """3B 24 熄燈"""
    payload = bytes([0x3B, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00])
    return zengge_encode_frame(seq, payload)

def charge_led_color(soc):
    """鏡像 LedLink.h chargeColor()：FX_CHARGE_FLOW 實際送嘅色跟 SOC 分級。"""
    if soc <= 8:
        return (255, 0, 0)
    if soc <= 20:
        return (255, 255, 0)
    return (0, 255, 0)

def zengge_encode_effect_preset(seq, effect_id, soc=None):
    """效果預設 → 3B A1 靜態色。

    韌體（ledLinkMapSignals）行全部效果→靜態色，kPresets 嘅 zone/mode/timing
    唔會落幀 ⇒ 呢度唔收 zone/timing override。CHARGE_FLOW 嘅色由 chargeColor(SOC)
    覆寫預設綠，要重現板實際所送請傳 soc（= uSOE 顯示值）。"""
    if effect_id == 0:
        return zengge_encode_color(seq, 0, 0, 0, 0x32)
    p = ZENGGE_PRESETS.get(effect_id)
    if not p:
        return b''
    _zone, (r, g, b) = p
    if effect_id == ZenggeEffect.CHARGE_FLOW and soc is not None:
        r, g, b = charge_led_color(soc)
    return zengge_encode_color(seq, r, g, b, 0x32)

# LED 效果 → 觸發佢需要嘅 car 信號（GUI preset 用）
# 格式：{effect_id: (label, state_dict)}
LED_EFFECT_PRESETS = {
    "turn_left":    ("← 左轉向", {"gear": 4, "uiSpeed": 30, "indicatorLeft": 2}),
    "turn_right":   ("→ 右轉向", {"gear": 4, "uiSpeed": 30, "indicatorRight": 2}),
    "hazard":       ("⚠ 雙閃",   {"gear": 4, "uiSpeed": 30, "hazardLightRequest": 1,
                                   "indicatorLeft": 2, "indicatorRight": 2}),
    "bsm_left":     ("BSM 左 L2",   {"gear": 4, "uiSpeed": 50, "blindSpotRearLeft": 2}),
    "bsm_right":    ("BSM 右 L2",   {"gear": 4, "uiSpeed": 50, "blindSpotRearRight": 2}),
    # 新制：L1（遠／弱）屏幕側改 **鮮黃 255,230,0**（弧 12px＋黃漸變帶），
    #   LED 側仍係 FX_BSM_WARN 橙——呢兩粒掣係畀目視分層用。
    "bsm_left_l1":  ("BSM 左 L1黃", {"gear": 4, "uiSpeed": 50, "blindSpotRearLeft": 1}),
    "bsm_right_l1": ("BSM 右 L1黃", {"gear": 4, "uiSpeed": 50, "blindSpotRearRight": 1}),
    "bsm_strong_l": ("BSM 左＋打燈", {"gear": 4, "uiSpeed": 50, "blindSpotRearLeft": 2,
                                      "indicatorLeft": 2}),
    # ⚠ FX_WELCOME 喺 LedLink.cpp 只有 kPresets 定義，全 repo冇 mapSignals/事件觸發者
    #   ⇒ 呢粒掣淨係設車況（迎賓灯效目前韌體唔會播），唔好當佢係效果測試。
    "welcome":      ("迎賓(未接)", {"gear": 1, "uiSpeed": 0, "displayOn": 1}),
    "charge_flow":  ("充電流水", {"gear": 1, "uiSpeed": 0, "chargeStatus": 2, "uSOE": 60}),
    # 韌體 LED 閘：fcwWarning==1||2 先播 FX_AEB（=3 唔喺條件內，疑韌體 bug；
    #   UI 變紅要 3 ⇒ 用 row1「AEB 預警」preset）。燈帶測試掣用 2 先見到效果。
    "aeb":          ("AEB(FCW2)", {"gear": 4, "uiSpeed": 45, "forwardCollisionWarning": 2}),
    "door_open":    ("開門",     {"gear": 1, "uiSpeed": 0, "doorStatusFL": 1}),
    # FX_HARD_BRAKE 食 decelSince（300ms 窗 >=8 km/h 減速）⇒ 靜態車速永遠唔觸發；
    #   led_preset 對呢粒掣額外跑 uiSpeed 80→20 斜坡（見 Sender.set_ramp）。
    "hard_brake":   ("急煞",     {"gear": 4, "uiSpeed": 80, "driverBrakeApply": 1,
                                  "brakeLightStatus": 2}),
    # apEngaged 閘 = autopilotState 3..5（Raw76Codec.cpp）；舊值 2 係 ACC 灰環，
    #   LED 永远唔會播 FX_AP_CRUISE ⇒ 改用 4。
    "ap_cruise":    ("AP 巡航",  {"gear": 4, "uiSpeed": 70, "autopilotState": 4,
                                  "accState": 1}),
    "ap_weak":      ("AP 扶手提醒", {"gear": 4, "uiSpeed": 60, "autopilotState": 3,
                                    "autopilotHandsOnState": 3}),
    "ap_exit":      ("AP 退出",  {"gear": 4, "uiSpeed": 60, "autopilotState": 8}),
    "off":          ("全部熄",   {"gear": 1, "uiSpeed": 0}),
}

# ---------------------------------------------------------------- 默認车况
DEFAULTS = {
    "protocolVer": 0, "messageType": 0, "isFastFrame": 0,
    "mapRegion": 1, "distanceUnits": 0, "drivetrainType": 0,
    "rightHandDrive": 0,
    "timeStamp": int(time.time()),
    "displayOn": 1, "displayBrightness": 80,
    # §93：`isDarkMode`（bit66）由「裝飾性主題旗」升格做**夜間亮度判據**
    # （`night_mode = 車燈著 || isDarkMode`）⇒ 中性 baseline 必須係**淺色主題（0）**，
    # 否則所有scenario 喺 §93 映像之下都變夜間模式、旧預測（200/254）全部對唔住。
    # 夜行場景要夜間亮度請用 `night_lights` preset／`lights_night` scenario（佢哋顯式送 1）。
    "isSunUp": 0, "isDarkMode": 0,
    "ambientLightColor": 0,
    "gear": 1, "pedalMap": 0, "trackModeState": 0, "hornSwitchPressed": 0,
    "sentryModeState": 0, "simpleLockStatus": 0,
    "vehicleHeading": 0,
    "uiSpeed": 0, "steeringAngle": 8192,
    "accelPedalPos": 0, "driverBrakeApply": 0, "brakePark": 0,
    "vehicleHoldTelltaleOn": 0, "tpmsTellTale": 0,
    "tractionControlMode": 0,
    "indicatorLeft": 0, "indicatorRight": 0, "hazardLightRequest": 0,
    "blindSpotRearLeft": 0, "blindSpotRearRight": 0, "brakeLightStatus": 0,
    "lightingState": 0, "lightSwitch": 0, "highBeamRequest": 0,
    "autoHighBeamEnabled": 0, "highBeamStatus": 0, "frontFogStatus": 0,
    "rearFogStatus": 0, "courtesyLightRequest": 0,
    "autopilotState": 0, "autopilotHandsOnState": 0,
    "fusedSpeedLimit": 0, "accState": 0, "autoparkReady": 0,
    "forwardCollisionWarning": 0, "laneDepartureWarning": 0,
    "tcControlLightState": 0, "tcControlDistance": 255,
    "doorStatusFL": 0, "doorStatusFR": 0, "doorStatusRL": 0, "doorStatusRR": 0,
    "doorStatusFrunk": 0, "doorStatusTrunk": 0,
    "driverUnbuckled": 0, "passengerUnbuckled": 0,
    "battVoltage": 0, "smoothBattCurrent": 0,
    "uiRange": 380, "uSOE": 95, "speedTestResult": 0,
    "isHeatingBattery": 0, "chargeStatus": 0, "chargeHoursRemaining": 0,
    "TPMSLocation": 0, "tpmsPressure": 0, "tpmsSoftWarning": 0, "tpmsHardWarning": 0,
    "brakeTemp": 0, "tempIdx": 0, "temperature": 0,
    "accelLongitudinal": 0, "accelLateral": 0,
    "frontPower": 0, "frontTorque": 0, "frontStatorTemp": 0,
    "rearPower": 0, "rearTorque": 0, "rearStatorTemp": 0,
    "kwhChargeTotal": 0, "kwhDischargeTotal": 0, "odometer": 12345,
}

GEAR_RAW = {"P": 1, "R": 2, "N": 3, "D": 4}
GEAR_NAME = {v: k for k, v in GEAR_RAW.items()}

# ---------------------------------------------------------------- TPMS mux
# 對應韌體 src/Raw76Codec.cpp：
#   * 官方 location 0FL/1FR/2RL/3RR；UNKNOWN=4 表達唔到（2bit 欄）。
#   * 守門 `tpmsPressureRaw > 0 && < 200 && tpmsLocation <= 3` 先收，
#     raw ×0.025 bar ⇒ 有效區間 raw 1..199 ＝ 0.025..4.975 bar（0.36..72.2 PSI）；
#     raw=0/≥200 俾丟 ⇒ tpmsReceived 唔 set。
#   * X(tpmsPressure, 386, 8, false)、X(TPMSLocation, 384, 2, false)。
TPMS_WHEELS = ["FL", "FR", "RL", "RR"]   # index == 協議 location 值
TPMS_BAR_PER_RAW = 0.025                  # raw × 0.025 = bar
TPMS_RAW_MAX = 199                        # 韌體只收 <200
PSI_PER_BAR = 14.503774

def default_tpms_cfg():
    return {"enabled": True,
            "pressure": [100, 100, 100, 100],   # raw ×0.025 bar（100=2.5 bar）
            "soft": [False, False, False, False],
            "hard": [False, False, False, False]}

def mux_tpms(state: dict, cfg: dict, frame_index: int) -> dict:
    """每幀只報一輪：location 按 FL→FR→RL→RR 循環，帶埋嗰輪嘅 pressure／警告位。
    enabled=False ⇒ pressure=0（韌體 raw>0 守門丟幀 ⇒ car 端維持「無數據」）。"""
    d = dict(state)
    if not cfg["enabled"]:
        d.update(TPMSLocation=0, tpmsPressure=0,
                 tpmsSoftWarning=0, tpmsHardWarning=0)
        return d
    i = frame_index % 4
    d["TPMSLocation"] = i
    d["tpmsPressure"] = int(cfg["pressure"][i])
    d["tpmsSoftWarning"] = 1 if cfg["soft"][i] else 0
    d["tpmsHardWarning"] = 1 if cfg["hard"][i] else 0
    return d

# ---------------------------------------------------------------- 溫度 mux
# 固件語義（Raw76Codec.cpp:519-531）：`temperature`（11bit）係**單一感知器讀數**，
#   `tempIdx`（3bit）先講緊呢個讀數屬於邊個感測器——0=車內 raw/10−40 °C、
#   1=車外 raw/2−40 °C，2/3=高壓電池包、6=壓縮機；idx 0/1 之外嘅值**唔入 car 模型**。
#   raw==0 或 2047（11bit SNA）⇒ 唔寫入、保留舊值。
# ⇒ 舊版 GUI 只有「一個 temperature slider ＋一個 tempIdx 選單」，即每幀只送一粒
#   idx ⇒ 枱架結構上永遠攞唔到「車內」（README §140b⑥ 已登記呢條缺口）。
# 修法照搬 TPMS 嗰條路：逐幀輪替 idx 0→1，兩邊各俾自己嘅 raw ⇒ 兩個 valid flag 都起得到。
#   ⚠ 預設**關**：關咗就照舊由單 slider＋單 idx 決定，舊 scenario／preset 嘅注入語義
#     一字冇改（開啟先係新行為）。
TEMP_MUX_CYCLE = [0, 1]        # 車內 → 車外；idx 2/3/6 固件唔落 car 模型 ⇒ 輪替唔使計
TEMP_RAW_SNA = 2047            # 11-bit 全 1＝無效值
TEMP_INSIDE_TIC = 10.0         # °C = raw/10 − 40
TEMP_OUTSIDE_TIC = 2.0         # °C = raw/2 − 40

def default_temp_cfg():
    # 車內 24°C ⇒ raw = (24+40)×10 = 640；車外 24°C ⇒ raw = (24+40)×2 = 128
    return {"mux": False, "inside": 640, "outside": 128}

def mux_temp(state: dict, cfg: dict, frame_index: int) -> dict:
    """cfg["mux"]=True ⇒ 逐幀輪替 tempIdx 0/1，temperature 跟嗰輪嘅 raw。
    False ⇒ 原樣返回（單 slider＋單 tempIdx 舊行為，零注入語義改變）。"""
    if not cfg.get("mux"):
        return state
    d = dict(state)
    idx = TEMP_MUX_CYCLE[frame_index % len(TEMP_MUX_CYCLE)]
    d["tempIdx"] = idx
    d["temperature"] = int(cfg["inside"] if idx == 0 else cfg["outside"])
    return d

def temp_valid(raw: int) -> bool:
    return raw != 0 and raw != TEMP_RAW_SNA

def temp_c(idx: int, raw: int):
    """固件工程值：回 °C（float）或 None（raw 無效／idx 唔落 car 溫度模型）。"""
    if not temp_valid(raw):
        return None
    if idx == 0:
        return raw / TEMP_INSIDE_TIC - 40.0
    if idx == 1:
        return raw / TEMP_OUTSIDE_TIC - 40.0
    return None

def lroundf(v: float) -> int:
    """C 嘅 lroundf：半數远离零進位（Python round() 係銀行家舍入，兩者對 .5 唔同）。"""
    return math.floor(v + 0.5) if v >= 0 else math.ceil(v - 0.5)

def temp_line(idx: int, raw: int) -> str:
    """一行講清「板會點畫」：有效性 ＋ °C ＋ 固件嗰條「表示得落與否」嘅閘。

    §140b⑥ 收口（2026-10-15）：固件喺寫入端加咗 `°C ≤ 127` 閘（`Raw76Codec.cpp:523+`），
    超界 ⇒ **唔寫、保留舊值**，所以「+181 °C 睇落 −75 °C」呢種 int8 回繞已唔係板嘅行為。
    呢度跟住改口徑：唔准再預測回繞後嘅假數（預測錯嘅判詞比冇判詞更糟）。
    """
    if not temp_valid(raw):
        return f"raw={raw} ⇒ 固件唔寫入（0／2047＝SNA）⇒ 膠囊維持舊值"
    c = temp_c(idx, raw)
    if c is None:
        return f"idx={idx} raw={raw} ⇒ 固件唔落 car 溫度模型 ⇒ 注入照送、唔上屏"
    if c > 127.0:
        return (f"idx={idx} raw={raw} ⇒ {c:+.1f}°C > 127 ⇒ 固件唔寫入"
                f"（int8 表示唔到，§140b⑥ 閘）⇒ 膠囊維持舊值")
    return f"idx={idx} raw={raw} ⇒ {c:+.1f}°C ⇒ 板畫 {lroundf(c)}°C"

# ============================================================================
# 固件工程視圖：raw76 欄值 → 「板讀到／會畫嘅數」
# ----------------------------------------------------------------------------
# 調試真正要問嘅從來唔係「slider 係幾多」，而係「固件由呢一幀算到幾多」。
#   呢度逐條 mirror `src/Raw76Codec.cpp::raw76ApplyTo()` 嘅公式＋守門（源頭行號標喺
#   每條），配「幀解碼對帳」分頁用。⚠ 佢係**取證面**唔係第二份真相：固件改公式而
#   呢度唔跟 ⇒ 對帳會講唔攏，唔會靜默默認（同 `cfg_line()` 同一立場）。
# 冇公式嘅欄唔好亂填「未定案」以外嘅嘢（§140b⑥ 立嘅規矩：冇可信策略之前唔靠猜）。
# ============================================================================
MPH_TO_KM = 1609344  # 固件整數算式：round(raw × 1.609344) = (raw×1609344+500000)/1e6

def _mph_to_km(raw: int) -> int:
    return (int(raw) * MPH_TO_KM + 500_000) // 1_000_000

def load_field_mentions(exclude_codecs=True):
    """name -> 其他檔（Raw76Codec 以外）有冇出現過呢個**欄名**（'yes'／''）。
    ⚠ 只能當消極證據＋線索：全無出現 ⇒ 大概率冇渲染消費者；有出現可能淨係註解；
      而 codec 好多時會改名落 car.*（例：indicatorLeft → car.turnLevelLeft），
      所以「冇提及」唔等於「冇人食」。定案仍然只信板上 `[RAW76]`／目視。"""
    texts = {}
    for p in sorted(SRC_DIR.iterdir()):
        if p.suffix not in (".cpp", ".h", ".hpp", ".c") or not p.is_file():
            continue
        if exclude_codecs and p.name.startswith("Raw76Codec"):
            continue
        try:
            texts[p.name] = p.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
    blob = "\n".join(f"//{n}\n{t}" for n, t in texts.items())
    return {name: ("yes" if name in blob else "") for name in FIELDS}

FIELD_MENTIONS = load_field_mentions()

def load_field_extraction():
    """codec 有冇 `vdfGet(frame, F_x)`／`vdfGetS(...)` 真正提取呢欄。
    呢條係**可證**嘅：冇提取 ⇒ 板由頭到尾收唔到呢格，面板控件屬「殭屍欄」。"""
    txt = (SRC_DIR / "Raw76Codec.cpp").read_text(encoding="utf-8", errors="replace")
    return set(re.findall(r'vdfGetS?\(\s*frame\s*,\s*F_(\w+)\s*\)', txt))

FIELD_EXTRACTED = load_field_extraction()

def fw_view(raw: dict, temp_mux: bool = False) -> dict:
    """raw: 由幀解碼出嘅欄值（signed 欄已符號擴展）。回 name -> (顯示值, 備註)。"""
    v = {}
    spd = raw.get("uiSpeed", 0)
    mph = bool(raw.get("distanceUnits", 0))
    # 車速（:313-322）：≤510 先收；distanceUnits 置位 ⇒ raw 係英里
    speed_km = _mph_to_km(spd) if mph else spd
    if spd > 510:
        v["uiSpeed"] = (str(spd), "511+＝SNA ⇒ 固件唔更新 car.speed（維持舊值）")
    else:
        v["uiSpeed"] = (f"{speed_km} km/h", "mph 旗置位 ⇒ 固件 ×1.609344 轉 km/h"
                        if mph else "km/h 直通")
    # 檔位（:335-347）＋物理仲裁
    g = GEAR_NAME.get(raw.get("gear", 1), "P?")
    v["gear"] = (g, "1P/2R/3N/4D；0/5/6/7 ⇒ 落 P")
    if g == "P" and speed_km > 0:
        v["gear"] = ("D", "⚠ 固件仲裁：P＋車速>0 ⇒ 修正做 D（:346）")
    # 時鐘（:302-311，tz 預設 UTC+8）
    ts = raw.get("timeStamp", 0)
    if ts:
        v["timeStamp"] = (time.strftime("%H:%M:%S", time.gmtime(ts + 480 * 60)),
                          "解碼用 UTC+8（Raw76Codec s_tz_offset_minutes=480）")
    else:
        v["timeStamp"] = ("0", "0 ⇒ 固件唔更新 car.hour/minute/second")
    # 轉向（:398-400 0.1°/tic → 度；光毯另有一層 clamp）
    st01 = raw.get("steeringAngle", 8192) - 8192
    deg = lroundf(st01 / 10.0)
    note = "光毯用呢個度數：斜率分母 260°／訊號閘 ±360°（NaviUI.cpp:739/742）"
    if abs(deg) > 360:
        note = f"⚠ |{deg}°| > 360 ⇒ 光毯俾 FSD_STEER_CEIL_DEG 閘住，只有數字跟住變"
    v["steeringAngle"] = (f"{deg}°", note)
    # SoC／續航（:349-355）
    soc = raw.get("uSOE", 0)
    v["uSOE"] = (str(soc), "OK" if 1 <= soc <= 100 else "⚠ 固件只收 1..100 ⇒ 呢格唔落 batterySoc")
    rng = raw.get("uiRange", 0)
    v["uiRange"] = (f"{_mph_to_km(rng)} km" if 0 < rng != 1023 else str(rng),
                    "raw 係英里 ⇒ 固件 ×1.609344" if 0 < rng != 1023
                    else "0／1023(SNA) ⇒ 保留舊值")
    # 燈（:357-361／:548-559）
    for k, lbl in (("indicatorLeft", "左"), ("indicatorRight", "右")):
        r = raw.get(k, 0)
        v[k] = (str(r), f"{lbl}燈：固件只当 ==2 係亮（1＝暗階段，唔入 isTurn*）")
    v["lightingState"] = (str(raw.get("lightingState", 0)),
                          "==4 ⇒ isLowBeam" if raw.get("lightingState") == 4 else "近光要 ==4")
    v["highBeamStatus"] = (str(raw.get("highBeamStatus", 0)), "==1 ⇒ isHighBeam")
    v["frontFogStatus"] = (str(raw.get("frontFogStatus", 0)), "==1 ⇒ isFogLight ⇒ 夜間亮度判據")
    ls = raw.get("lightSwitch", 0)
    v["lightSwitch"] = (str(ls), {0: "AUTO", 1: "ON", 2: "PARKING", 3: "OFF", 4: "SNA"}.get(ls, "?"))
    # 顯示（:561-570）
    v["displayBrightness"] = (str(raw.get("displayBrightness", 0)),
                               "7bit ⇒ 0..127（127=最光）")
    v["isDarkMode"] = (str(raw.get("isDarkMode", 0)), "§93 夜間亮度判據（車燈 OR isDarkMode）")
    v["isSunUp"] = (str(raw.get("isSunUp", 0)), "⚠ 語義未經實車證實 ⇒ 只准取證，唔准入決策")
    # HOLD（:331-333）
    hold = raw.get("vehicleHoldTelltaleOn", 0)
    v["vehicleHoldTelltaleOn"] = (str(hold),
                                  "⚠ 車速>0 ⇒ 固件強制 isHold=false（:333）" if hold and speed_km > 0
                                  else "speed==0 先至食到 HOLD 大字「H」（§137）")
    # 限速／超速（:501-505）
    fl = raw.get("fusedSpeedLimit", 0)
    v["fusedSpeedLimit"] = (f"{min(fl * 5, 255)} km/h" if fl else "0",
                            "牌面 = raw×5，clamp 0xFF；超速 = speed≥floor(1.1×牌) 且 ≥60")
    # 交通燈（:507-517）
    td = raw.get("tcControlDistance", 255)
    v["tcControlDistance"] = (str(td), "≥254＝SNA ⇒ 有舊值就保留（避免閃爍）"
                              if td >= 254 else "m")
    # 充電（:444-459）
    cs = raw.get("chargeStatus", 0)
    v["chargeStatus"] = (str(cs), f"isChargingNow={cs >= 2}"
                         + ("；chargeComplete=1（SOC≥100 且 ≥2）"
                            if cs >= 2 and soc >= 100 else ""))
    v["chargeHoursRemaining"] = (str(raw.get("chargeHoursRemaining", 0)),
                                 "欄名係歷史誤名 ⇒ 固件當**分鐘**用（chargeRemainMin）")
    kw = (raw.get("battVoltage", 0) * raw.get("smoothBattCurrent", 0)) / 1e6
    v["battVoltage"] = (str(raw.get("battVoltage", 0)),
                        f"powerKw = V_raw×A_raw/1e6 = {kw:+.1f} kW（:488）"
                        f"｜驅動量程 {'135' if raw.get('drivetrainType') else '108'} kW")
    # 溫度（:519-531 ＋ §140b⑥ 「°C ≤ 127 先寫入」閘）
    idx, traw = raw.get("tempIdx", 0), raw.get("temperature", 0)
    c = temp_c(idx, traw)
    v["temperature"] = (f"{c:+.1f}°C" if c is not None else "無效", temp_line(idx, traw))
    v["tempIdx"] = (str(idx), "0=車內 raw/10−40、1=車外 raw/2−40；2/3/6 唔落 car 模型"
                    + ("｜車內/車外 輪替 mux 已開 ⇒ 呢兩格由 Sender 逐幀覆寫，人手 slider 唔生效"
                       if temp_mux else ""))
    v["brakeTemp"] = (f"{raw.get('brakeTemp', 0) - 40}°C",
                      "°C=raw−40（靜止 raw=70 ⇒ 30°C，codec:281 實證）")
    # 胎壓（:533-546）
    p = raw.get("tpmsPressure", 0)
    loc = raw.get("TPMSLocation", 0)
    bar = p * TPMS_BAR_PER_RAW
    v["tpmsPressure"] = (f"{bar:.2f} bar" if 0 < p < 200 else str(p),
                         f"輪={TPMS_WHEELS[loc]}｜0<raw<200 先收，×0.025 bar"
                         if loc <= 3 else "⚠ location>3 ⇒ 固件唔收")
    # G-Force／電機（:266-281 註解；HUD_AUX_BADGES=0 ⇒ 唔上屏）
    for k in ("accelLongitudinal", "accelLateral"):
        v[k] = (f"{raw.get(k, 0) / 30.0:+.2f} G", "raw/30 ≈ G（食變化率嘅取樣窗先會觸發）")
    for k, off, unit in (("frontPower", 1024, "kW"), ("rearPower", 1024, "kW"),
                        ("frontTorque", 4096, "Nm"), ("rearTorque", 4096, "Nm")):
        v[k] = (f"{raw.get(k, 0) - off} {unit}", "⚠ HUD_AUX_BADGES=0：注入照送、唔上屏")
    # 能量／里程
    v["kwhChargeTotal"] = (f"{raw.get('kwhChargeTotal', 0)} Wh",
                           "§111 充電功率由呢個累計計 ≥8 s 窗口差分 ⇒ 要揞 sim kW 先有 kW 讀數")
    v["odometer"] = (f"{raw.get('odometer', 0)} km", "raw 直通")
    v["vehicleHeading"] = (f"{raw.get('vehicleHeading', 0)}°", "0=北、90=東（羅盤三角）")
    v["sentryModeState"] = (str(raw.get("sentryModeState", 0)),
                            "⚠ 只證 0=關／1=武裝；其餘語義未定案 ⇒ 渲染閘未接")
    return v

# ---------------------------------------------------------------- 发送线程
class Sender(threading.Thread):
    def __init__(self, port, baud=115200, tpms_cfg=None, temp_cfg=None):
        super().__init__(daemon=True)
        self.ser = serial.Serial(port, baud, timeout=1)
        self._wlock = threading.Lock()   # raw76 幀與 '~' 命令共用同一串口，逐次寫入要排隊
        self.stop_evt = threading.Event()
        self.state = dict(DEFAULTS)
        self.tpms = tpms_cfg or default_tpms_cfg()
        self.temp = temp_cfg or default_temp_cfg()
        self.rate = 10.0
        self.auto_ts = True
        # §111 模擬充電功率（kW）：>0 且 chargeStatus∈[2,3] ⇒ run() 逐幀把
        #   kwhChargeTotal 依 P×dt 自增（Wh），令固件 Δ 差分讀到非零 chargingPowerKw。
        self.sim_charge_kw = 0.0
        self.charge_wh = None      # 自增累加器（float；停 ramp 時拆返去食人手欄）
        self.tx_frames = 0
        self.error = None            # 寫串口失敗等致命錯；GUI poll 見到就報
        # 時間斜坡：(欄名, 起點, 終點, monotonic 起点, 時長秒)。
        #   用家揳「急煞」呢類食「變化率」嘅效果：靜態值永遠唔會觸發韌體取樣環，
        #   需要喺Sender 循環內逐幀插值。任何 GUI push() 會整塊替換 state（斜坡照跑，
        #   起點以當前值為準由 set_ramp 快照），下次再掣就重新起斜坡。
        self.ramp = None
        self.led_lines = []          # [LED] log lines (capped)
        self.led_max_lines = 200
        self.led_total = 0           # 累計行數（單調）⇒ GUI 增量刷新靠佢對數
        # §124：板上 `[CFG]` 行（開機 src=nvs／預設、save 後嘅 clamped 行）全部收埋，
        #   俾「配置」tab 逐格對帳——配置嘅生效值只信板自己講嘅數。
        self.cfg_lines = []
        self.cfg_max_lines = 60
        self.cfg_total = 0
        # —— 取證 console：板吐嘅**每一行**都要留底。
        #   舊版 _read_loop() 只摘 [LED]／[CFG]，其餘（[RAW76]／[FSD86]／[S134G]／
        #   [FLUSH_SEG]／[INVCHK]… src 裏頭 40+ 個 tag）即掉 ⇒ 想睇取證行一定要殺咗
        #   GUI 先開得到 port，注入面同取證面永遠唔能夠時喺同一個窗口。
        #   時間戳帶毫秒：幀距／節流類判詞（[S134G] cad/gap）用秒級時間戳量唔到。
        self.log_lines = []
        self.log_max_lines = 3000
        self.log_total = 0
        self.log_base = 0           # log_lines[0] 嘅絕對序號（截頭會移位，GUI 水位靠佢）
        self.log_crash = 0          # 命中 LOG_CRASH_RE 嘅行數（由來全計，唔受過濾影響）
        self.log_tags = {}          # tag -> 累計行數（只統計 [TAG] 開頭嗰種）
        # 實際落線嘅最後一幀（76B payload）＋嗰幀嘅 mux 後狀態，俾 inspector 對帳
        self.last_wire_frame = b""
        self.last_wire_state = {}
        self.last_wire_at = 0.0
        # —— 雷達觀測面（`[RADAR]`／`[RADARUI]`／`cmd: ~RD*`）：板上唯一事實面係串口行，
        #   呢度只係把行拆成欄位留底，唔喺工具度重劃一份規則（常數讀 `觀測面就緒` 嗰行）。
        #   ⚠ 雷達唔食 raw76 欄 ⇒ 呢度嘅數字同「幀解碼對帳」tab 完全無關，兩邊唔准互推。
        self.radar_lines = []          # [(stamp, kind, text)]
        self.radar_max_lines = 400
        self.radar_total = 0
        self.radar_live = {}           # 欄名 → 最新值（板自己講嘅數）
        self.radar_live_at = {}        # 欄名 → 寫入嗰下 time.time()（判陳舊）
        self.radar_burst = {"start": 0, "end": 0, "reject": 0}
        self.radar_last_reject = ""
        self.radar_caps = ""
        self.radar_adv_hex = ""
        self.radar_cmd_echo_at = 0.0   # monotonic：板最後一次 echo `cmd: ~RD*` 嘅時刻
        self._reader = threading.Thread(target=self._read_loop, daemon=True)
        self._reader.start()

    def send_cmd(self, text):
        """'~' 文字命令（TeslaSerial.cpp teslaHandleCommandChar）：~SENT 哨兵閃動、
        ~BYE 告別圖預覽、~D BLE 診斷。⚠ 只喺 HUD_DEBUG_UI=1 映像生效。"""
        with self._wlock:
            self.ser.write((text.strip() + "\n").encode("ascii"))

    def _read_loop(self):
        buf = b""
        while not self.stop_evt.is_set():
            try:
                chunk = self.ser.read(512)
            except Exception:
                break
            if not chunk:
                continue
            buf += chunk
            if len(buf) > 65536:          # 韌體若無換行狂吐 byte，護住記憶體
                buf = buf[-1024:]
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode("utf-8", "replace").rstrip("\r").strip()
                if not text:
                    continue
                # 每一行都先入取證 buffer：旧版由呢度開始就只認 [LED]/[CFG]，其餘掉晒
                self._push_log(text)
                if "[LED]" in text:
                    ts = time.strftime("%H:%M:%S")
                    entry = f"[{ts}] {text}"
                    self.led_lines.append(entry)
                    self.led_total += 1
                    if len(self.led_lines) > self.led_max_lines:
                        self.led_lines = self.led_lines[-self.led_max_lines:]
                elif "[CFG]" in text:
                    # §124 配置取證行：只收 `[CFG]`（src=／save／clamped／config mode 事件）
                    ts = time.strftime("%H:%M:%S")
                    self.cfg_lines.append(f"[{ts}] {text}")
                    self.cfg_total += 1
                    if len(self.cfg_lines) > self.cfg_max_lines:
                        self.cfg_lines = self.cfg_lines[-self.cfg_max_lines:]
                elif RADAR_LINE_RE.search(text):
                    # 雷達觀測面：`[RADAR]` 心跳／burst 起訖，`[RADARUI]` 快照，
                    #   同埋 `cmd: ~RD*` 回讀（`~RDB=300` 呢類**只**出 TeslaSerial 行，
                    #   冇 [RADAR] 行 ⇒ 唔收埋就變咗「掗咗冇反應」嘅盲點）。
                    self._push_radar(text)

    def _push_log(self, text: str):
        """取證 console 嘅寫入點：帶毫秒時間戳＋tag 計數。
        ⚠ 截頭會令索引移位 ⇒ buffer 用 `log_base`（第 0 格嘅絕對序號）做基準，
          GUI 嗰邊個水位先至可以一直用絕對序號比对，唔會因為溢出而错畫／漏畫。"""
        now = time.time()
        stamp = ms_stamp(now)
        self.log_lines.append((stamp, text))
        self.log_total += 1
        if LOG_CRASH_RE.search(text):
            self.log_crash += 1
        for m in TAG_IN_LINE_RE.finditer(text):
            t = m.group(1)
            if t in self.log_tags or len(self.log_tags) < 96:
                self.log_tags[t] = self.log_tags.get(t, 0) + 1
        overflow = len(self.log_lines) - self.log_max_lines
        if overflow > 0:
            del self.log_lines[:overflow]
            self.log_base += overflow

    def _push_radar(self, text: str):
        """雷達行嘅寫入點：留行＋逐欄合併成「板最新講過嘅數」。
        ⚠ 合併係**逐欄覆寫**唔係整塊重置：心跳行無 `armed=`，快照行先有 ⇒ 用「邊格最
          後喺邊行改過」交俾 GUI 判陳舊（`radar_live_at`），唔好攞半舊數當現況。"""
        kind = radar_line_kind(text)
        fields = radar_parse(text)
        if kind == "dump" and "st" in fields:
            # 快照行嘅 `st=%u` 係枚舉序號，心跳行 `st=SCAN|REST|OFF` 先係名。
            #   兩份唔可以入同一格（邊行先到就睇到邊種），亦唔準喺呢度抄一份枚舉對照表
            #   ⇒ 快照嗰粒另存 `st_u`，名嗰份永遠由心跳行提供。
            fields["st_u"] = fields.pop("st")
        if kind != "burst_start":
            # 「剩 1840 ms」「ceil=250ms」「100 ms 自家身份」呢類都俾 `_RADAR_MS_RE` 搵到
            #   ⇒ burst 時長／序號只准嚟自 `burst #N 自家身份 <ms>ms` 一行，否則格仔會顯示
            #   一個板從未打算發咗嘅時長。
            fields.pop("burst_ms", None)
            fields.pop("burst_seq", None)
        now = time.time()
        if kind != "ready":
            # `觀測面就緒` 行帶 `blips=12`（＝配置上限），同快照行嘅 `blips=7`（＝而家落屏
            #   幾多粒）同名異義 ⇒ 嗰行整塊唔入 live，只留喺 `radar_caps` 原文俾用家睇。
            for k, v in fields.items():
                self.radar_live[k] = v
                self.radar_live_at[k] = now
        if kind == "burst_start":
            self.radar_burst["start"] += 1
        elif kind == "burst_end":
            self.radar_burst["end"] += 1
        elif kind == "reject":
            # `cmd:` 層嘅拒絕（例：`~RDB=300` 上限、格式唔啱）**只會**出 TeslaSerial 行，
            #   板上根本唔會行到 `hudRadarBurstRequest()` ⇒ 唔計就係「拒咗但枱架唔知」。
            self.radar_burst["reject"] += 1
            self.radar_last_reject = text
        elif kind == "cmd" and "拒絕" in text:
            self.radar_burst["reject"] += 1
            self.radar_last_reject = text
        if kind == "cmd":
            # 板有冇將呢條命令當「認識嘅命令」接落去，係「命令有冇入到板」嘅唯一證據。
            #   用 monotonic 記「最後一次 echo」而唔係「buffer 有冇 cmd 行」：後者會被
            #   之前成功嘅 echo 滿足 ⇒ 一條送錯咗嘅命令照樣顯示正常。
            self.radar_cmd_echo_at = time.monotonic()
        elif kind == "ready":
            self.radar_caps = text.split("[RADAR]", 1)[-1].strip()
        if fields.get("adv_hex") and kind in ("adv", "burst_start"):
            self.radar_adv_hex = fields["adv_hex"]
        self.radar_lines.append((ms_stamp(now), kind, text))
        self.radar_total += 1
        over = len(self.radar_lines) - self.radar_max_lines
        if over > 0:
            del self.radar_lines[:over]

    def set_ramp(self, field, to_val, dur=0.5):
        """本幀起對 field 做 dur 秒線性斜坡到 to_val（未連接就唔好 call）。"""
        self.ramp = (field, int(self.state.get(field, 0)), int(to_val),
                     time.monotonic(), max(0.05, dur))

    def _advance_ramp(self):
        if not self.ramp:
            return
        field, a, b, t0, dur = self.ramp
        p = (time.monotonic() - t0) / dur
        if p >= 1.0:
            self.state[field] = b
            self.ramp = None
        else:
            self.state[field] = int(a + (b - a) * max(p, 0.0))

    def run(self):
        period = lambda: 1.0 / max(1.0, self.rate)
        next_t = time.monotonic()
        # ⚠ 寫入失敗（拔線/驅動炸）唔可以穿線程：舊版 exception 直接杀死 run()，
        #   ser.close() 行唔到 ⇒ 串口被活 fd 佔住，燒錄工具食 Resource busy。
        #   finally 保證無論點死都放串口；error 交俾 poll_stat 顯示。
        try:
            while not self.stop_evt.is_set():
                if self.auto_ts:
                    self.state["timeStamp"] = int(time.time())
                self._advance_ramp()   # 逐幀插值（急煞等食變化率嘅效果）
                # §111 模擬充電功率：chargeStatus 2(ABOUT_TO)/3(CHARGING) 先升 counter。
                #   1 kW × 1 s = 1000/3600 Wh = 1/3.6 Wh；每幀 ΔWh = kW × period / 3.6。
                #   累加器 float 保留小數（低 kW/高 Hz 時 int 增量會歸 0 餓死差分）。
                #   ⚠ ramp 進行中本欄由自增攞權：人手改 kwhChargeTotal 下一幀即被覆寫；
                #     停 ramp（kW=0 或 chargeStatus 出 2..3）先交還人手值重新起錨。
                cs = self.state.get("chargeStatus", 0)
                if self.sim_charge_kw > 0 and 2 <= cs <= 3:
                    if self.charge_wh is None:
                        self.charge_wh = float(self.state.get("kwhChargeTotal", 0))
                    self.charge_wh += self.sim_charge_kw * (1.0 / max(1.0, self.rate)) / 3.6
                    self.state["kwhChargeTotal"] = int(self.charge_wh)
                else:
                    self.charge_wh = None
                # pack 都要入 try：位表改咗而 DEFAULTS 未跟 ⇒ pack_frame KeyError，
                #   舊版唔設 error ⇒ poll_stat 永遠顯示「注入中」但 frames 凍住，誤導。
                try:
                    wire = mux_temp(mux_tpms(self.state, self.tpms, self.tx_frames),
                                    self.temp, self.tx_frames)
                    frame = pack_frame(wire)
                    with self._wlock:
                        self.ser.write(ENVELOPE + frame)
                    # 取證面要睇嘅係**實際落線嘅幀**（含 TPMS/溫度 mux 覆寫），
                    #   唔係面板 dict——两者唔同先係 mux 類 bug 嘅現場。
                    self.last_wire_frame = frame
                    self.last_wire_state = wire
                    self.last_wire_at = time.time()
                except Exception as e:
                    self.error = f"注入幀失敗: {e}"
                    break
                self.tx_frames += 1
                next_t += period()
                dt = next_t - time.monotonic()
                if dt > 0:
                    time.sleep(dt)
                else:
                    next_t = time.monotonic()
        finally:
            self.stop_evt.set()   # 叫讀線程一齊收工
            try: self.ser.close()
            except Exception: pass

# ---------------------------------------------------------------- GUI
class App:
    def __init__(self, root: tk.Tk):
        self.root = root
        root.title("TITA HUD 離車調試介面（raw76 注入）")
        root.geometry("1120x820")
        self.sender = None
        self.lock = threading.Lock()
        self.vars = {}          # field -> (tkvar, kind, offset, on_value)
        self.tpms = default_tpms_cfg()
        self.tpms_vars = []     # [(IntVar/BooleanVar, wheel_idx, kind)]
        self.temp = default_temp_cfg()   # 溫度 mux cfg（GUI-only，唔係 raw76 欄）
        # —— 取證 console 狀態 ——
        self._log_seen = 0        # 已入 Text 嘅絕對序號水位（log_total 口徑）
        self.log_show_max = 1200  # Text widget 最多畫幾多行（溢出先截頭，唔拖死 Tk）
        self._log_shown_rows = 0
        self._log_at = (time.time(), 0)   # (上次 poll 時間, 上次 log_total) ⇒ 行速
        self._refreshers = []   # preset 之後重畫 label
        self._led_seen = 0      # 已入 Text widget 嘅 led_total 水位
        # §124 配置頁：[CFG] 增量水位＋「上次套用落板嘅一組值」（diff 用）
        self._cfg_seen = 0
        self._cfg_applied = None

        top = ttk.Frame(root); top.pack(fill="x", padx=8, pady=6)
        ttk.Label(top, text="串口:").pack(side="left")
        self.port_cb = ttk.Combobox(top, width=28, values=self.ports())
        self.port_cb.pack(side="left", padx=4)
        ttk.Button(top, text="刷新", width=6,
                   command=lambda: self.port_cb.configure(values=self.ports())).pack(side="left")
        self.conn_btn = ttk.Button(top, text="Connect", width=10, command=self.toggle_conn)
        self.conn_btn.pack(side="left", padx=6)
        ttk.Label(top, text="Hz:").pack(side="left")
        self.rate_var = tk.DoubleVar(value=10.0)
        ttk.Spinbox(top, from_=1, to=20, textvariable=self.rate_var, width=4).pack(side="left")
        self.ts_var = tk.BooleanVar(value=True)
        ttk.Checkbutton(top, text="自動時間戳", variable=self.ts_var).pack(side="left", padx=8)
        self.stat_lbl = ttk.Label(top, text="未連接")
        self.stat_lbl.pack(side="left", padx=8)

        # —— preset（常駐，唔入 tab）——
        pf = ttk.Frame(root); pf.pack(fill="x", padx=8)
        row1 = ttk.Frame(pf); row1.pack(anchor="w")
        for txt, name in [("P檔充電", "charge"), ("充電+開門", "charge_door"),
                          ("D檔行車", "drive"),
                          ("R檔倒車", "reverse"), ("夜燈煞車", "night_brake"),
                          ("全部熄", "zero")]:
            ttk.Button(row1, text=txt, width=10,
                       command=lambda n=name: self.preset(n)).pack(side="left", padx=3, pady=1)
        row2 = ttk.Frame(pf); row2.pack(anchor="w")
        for txt, name in [("AP 需要扶手", "ap_handson"), ("AP 將退出", "ap_exit"),
                          ("AEB 預警", "aeb"), ("胎壓警報（FL 低）", "tpms_fl_low"),
                          ("夜行全燈", "night_lights"), ("交通燈紅燈", "traffic_red"),
                          ("交通燈綠燈", "traffic_green")]:
            ttk.Button(row2, text=txt, width=14,
                       command=lambda n=name: self.preset(n)).pack(side="left", padx=3, pady=1)
        # —— '~' 文字命令（§95/§96 視覺測試；哨兵觸發閘未接，~SENT 係唯一途徑。
        #    只喺 HUD_DEBUG_UI=1 映像生效，出廠版會食咗。清單同 TeslaSerial.cpp
        #    teslaHandleCommandChar 對帳；~F=GO 會抹日誌分區（不可逆），刻意唔做按鈕）——
        row3 = ttk.Frame(pf); row3.pack(anchor="w")
        ttk.Label(row3, text="文字命令:").pack(side="left")
        for txt, cmd in [("哨兵閃動", "~SENT"), ("告別圖預覽", "~BYE"),
                         ("BLE 診斷", "~D"), ("BLE 重連", "~R"),
                         ("匯出 log", "~L"), ("清 log", "~C")]:
            ttk.Button(row3, text=f"{txt} {cmd}", width=16,
                       command=lambda c=cmd: self.send_text_cmd(c)).pack(side="left", padx=3, pady=1)
        # ~SEAM：韌體無參會回退預設 20 s（main.cpp HUD_SEAM_DEF_S）、>60 鉗到 60；
        #   呢度永遠顯式帶秒數（1..60），唔靠默認值，停止先送 ~SEAM=OFF。
        row4 = ttk.Frame(pf); row4.pack(anchor="w")
        ttk.Label(row4, text="撕裂縫探針 ~SEAM 秒數(1-60):").pack(side="left")
        self.seam_var = tk.IntVar(value=10)
        ttk.Spinbox(row4, from_=1, to=60, textvariable=self.seam_var, width=4).pack(side="left", padx=4)
        ttk.Button(row4, text="啟動探針", width=12,
                   command=lambda: self.send_seam(True)).pack(side="left", padx=3)
        ttk.Button(row4, text="停止 ~SEAM=OFF", width=16,
                   command=lambda: self.send_seam(False)).pack(side="left", padx=3)

        nb = ttk.Notebook(root); nb.pack(fill="both", expand=True, padx=8, pady=4)
        self.nb = nb
        drive = ttk.Frame(nb); nb.add(drive, text="行車 / 顯示光暗")
        lights = ttk.Frame(nb); nb.add(lights, text="燈光 / 車門")
        tpmsf = ttk.Frame(nb); nb.add(tpmsf, text="胎壓 TPMS")
        apf = ttk.Frame(nb); nb.add(apf, text="AP / 警示燈效")
        misc = ttk.Frame(nb); nb.add(misc, text="充電 / 其他")
        ledtab = ttk.Frame(nb); nb.add(ledtab, text="LED 燈帶")
        logtab = ttk.Frame(nb); nb.add(logtab, text="串口取證 log")
        self.log_tab_frame = logtab
        frmtab = ttk.Frame(nb); nb.add(frmtab, text="幀解碼對帳")
        navitab = ttk.Frame(nb); nb.add(navitab, text="ANCS 注入（媒體/簡報）")
        cfgtab = ttk.Frame(nb); nb.add(cfgtab, text="§124 配置 / WiFi config")
        radartab = ttk.Frame(nb); nb.add(radartab, text="雷達 / BLE 觀測面")
        self.build_navi_tab(navitab)
        self.build_config_tab(cfgtab)
        self.build_radar_tab(radartab)

        # ================================================== 行車 / 顯示
        gf = ttk.Frame(drive); gf.pack(anchor="w", pady=2)
        ttk.Label(gf, text="檔位").pack(side="left")
        self.gear_var = tk.StringVar(value="P")
        for g in "PRND":
            ttk.Radiobutton(gf, text=g, value=g, variable=self.gear_var,
                            command=self.push).pack(side="left")

        self.slider(drive, "車速 km/h", "uiSpeed", 0, 255)
        # 4. ±360 唔係 bug：lock-to-lock 實測 ±356，slider 上限即協議物理限位
        steer_f = self.slider(drive, "舵角 °（協議上限=方向盤物理限位 -360/＋360）",
                              "steeringAngle", -360, 360, offset=8192)
        bf = ttk.Frame(steer_f); bf.pack(side="left", padx=4)
        ttk.Button(bf, text="−10°", width=5,
                   command=lambda: self.step("steeringAngle", -10)).pack(side="left")
        ttk.Button(bf, text="＋10°", width=5,
                   command=lambda: self.step("steeringAngle", 10)).pack(side="left")
        self.slider(drive, "續航 km", "uiRange", 0, 1023)
        self.slider(drive, "SOC %", "uSOE", 0, 127)
        self.slider(drive, "加速踏板", "accelPedalPos", 0, 255)
        self.check(drive, "HOLD", "vehicleHoldTelltaleOn")
        self.check(drive, "踩腳煞 driverBrake", "driverBrakeApply")
        self.check(drive, "手煞 brakePark", "brakePark")
        self.check(drive, "里製單位 mph", "distanceUnits")
        # ★ 盲點破解（2026-10-10）：vehicleHeading 係羅盤方位角，0=正北、90=正東
        self.slider(drive, "羅盤方位 vehicleHeading °（0=北、90=東、180=南、270=西）",
                    "vehicleHeading", 0, 359)

        ttk.Label(drive, text="—— 車機螢幕光暗（§81 亮度＋§93 日夜判據）——").pack(anchor="w", pady=(8, 0))
        # 位表 X(displayBrightness,67,7) ⇒ raw 上限 127（唔係 255；韌體 /127 映射）
        self.slider(drive, "顯示亮度（7bit 欄：0-127 raw，127=最光）",
                    "displayBrightness", 0, 127)
        self.check(drive, "顯示開 displayOn", "displayOn")
        # §93：呢粒唔再多數裝飾 — 韌體 `night_mode = 車燈著 || isDarkMode`，
        # 即「深色主題 ⇒ 夜間亮度（托底 75）」；唔打勾＝淺色主題＋冇燈＝日間（托底 200）。
        self.check(drive, "深色模式 isDarkMode（§93＝夜間亮度判據）", "isDarkMode")
        self.slider(drive, "氛圍燈色 ambientLightColor（16bit RGB565 raw）",
                    "ambientLightColor", 0, 65535)

        # ================================================== 燈光 / 車門
        self.option(lights, "大燈狀態 lightingState", "lightingState",
                    [(0, "0 熄"), (1, "1"), (2, "2"), (3, "3"),
                     (4, "4 近光（韌體 isLowBeam）"), (5, "5"), (6, "6"), (7, "7")])
        self.spin(lights, "高燈 highBeamStatus（==1 遠光）", "highBeamStatus", 0, 3)
        self.check(lights, "霧燈 frontFogStatus", "frontFogStatus")
        self.check(lights, "後霧燈 rearFogStatus", "rearFogStatus")
        self.spin(lights, "左轉向 indicatorLeft（2=著）", "indicatorLeft", 0, 3)
        self.spin(lights, "右轉向 indicatorRight（2=著）", "indicatorRight", 0, 3)
        self.slider(lights, "雙閃 hazardLightRequest", "hazardLightRequest", 0, 15)
        # ★ 盲點破解（2026-10-10）：brakeLightStatus 包含 Regen 減速亮燈，
        # UI 應綁定此訊號渲染車模煞車燈（唔係 driverBrakeApply）
        self.spin(lights, "煞車燈 brakeLightStatus（含 Regen 減速亮燈）", "brakeLightStatus", 0, 3)
        self.spin(lights, "BSM 左 blindSpotRearLeft", "blindSpotRearLeft", 0, 3)
        self.spin(lights, "BSM 右 blindSpotRearRight", "blindSpotRearRight", 0, 3)

        df = ttk.Frame(lights); df.pack(anchor="w", pady=4)
        ttk.Label(df, text="車門").pack(side="left")
        for nm, key in [("FL", "doorStatusFL"), ("FR", "doorStatusFR"),
                        ("RL", "doorStatusRL"), ("RR", "doorStatusRR"),
                        ("前箱", "doorStatusFrunk"), ("尾箱", "doorStatusTrunk")]:
            self.check(df, nm, key, inline=True)

        # ================================================== 胎壓 TPMS
        ttk.Label(tpmsf, foreground="#555", justify="left", text=(
            "協議每幀只報一輪（mux）：模拟器自動 FL→FR→RL→RR 循環發送，\n"
            "10Hz 下 0.4 秒一轉（location 編碼 0=FL/1=FR/2=RL/3=RR，Raw76Codec.cpp:437）。\n"
            "pressure raw ×0.025 bar；韌體只收 0<raw<200（=4.975 bar），raw=0 ⇒「無數據」。"
        )).pack(anchor="w", pady=2)
        cbv = tk.BooleanVar(value=True)
        ttk.Checkbutton(tpmsf, text="模擬TPMS發送（唔打勾⇒pressure=0＝無數據態）",
                        variable=cbv, command=self.push_tpms).pack(anchor="w")
        self.tpms_enable_var = cbv
        for i, wheel in enumerate(TPMS_WHEELS):
            row = ttk.Frame(tpmsf); row.pack(fill="x", pady=2)
            v = tk.IntVar(value=self.tpms["pressure"][i])
            lbl = ttk.Label(row, text="", width=30)
            lbl.pack(side="left")
            s = ttk.Scale(row, from_=1, to=TPMS_RAW_MAX, variable=v,
                          orient="horizontal", length=280,
                          command=lambda _e, vi=v, l=lbl, wi=i: self._tpms_lbl(vi, l, wi))
            s.pack(side="left", fill="x", expand=True)
            soft = tk.BooleanVar(value=False)
            hard = tk.BooleanVar(value=False)
            ttk.Checkbutton(row, text="軟警報", variable=soft,
                            command=self.push_tpms).pack(side="left", padx=4)
            ttk.Checkbutton(row, text="硬警報", variable=hard,
                            command=self.push_tpms).pack(side="left")
            self.tpms_vars.append((i, v, soft, hard))
            self._tpms_lbl(v, lbl, i)
            self._refreshers.append(lambda v=v, l=lbl, wi=i: self._tpms_lbl(v, l, wi))
        ttk.Label(tpmsf, foreground="#555", text=(
            "提示：tpmsSoft/Hard bit↔級別次序未定案（韌體只用 soft OR hard 入渲染）；"
            "另可拉「tpmsTellTale 警告燈」。"
        )).pack(anchor="w", pady=4)
        self.spin(tpmsf, "胎壓警告燈 tpmsTellTale", "tpmsTellTale", 0, 3)

        # ================================================== AP / 警示
        self.spin(apf, "autopilotState（3/4/5=ACTIVE，2=ACC灰環）", "autopilotState", 0, 15)
        self.spin(apf, "handsOnState（3/4/5=扶手警示＝藍閃圈）", "autopilotHandsOnState", 0, 15)
        self.check(apf, "accState（1=巡航著）", "accState")
        self.slider(apf, "限速牌 fusedSpeedLimit（0=冇）", "fusedSpeedLimit", 0, 31)
        # AEB 背景變紅場景：forwardCollisionWarning 2bit ⇒ 0-3 全級可揀
        self.option(apf, "前撞預警 forwardCollisionWarning（=3 AEB 背景變紅）",
                    "forwardCollisionWarning",
                    [(0, "0 熄"), (1, "1 低"), (2, "2 中"), (3, "3 高/AEB")])
        self.spin(apf, "車道偏離 laneDepartureWarning", "laneDepartureWarning", 0, 7)
        self.check(apf, "倒車預備 autoparkReady", "autoparkReady")
        ttk.Label(apf, text="—— 交通燈號誌（D 檔專屬背景圓）——").pack(anchor="w", pady=(8, 0))
        self.option(apf, "交通燈狀態 tcControlLightState", "tcControlLightState",
                    [(0, "0 無號誌"), (1, "1 紅燈"), (2, "2 綠燈")])
        self.slider(apf, "距離停止線 tcControlDistance (m, 254/255=SNA)",
                    "tcControlDistance", 0, 255)
        ttk.Label(apf, text="提示：紅→綠轉換時綠燈會閃爍兩次（1.2s）").pack(anchor="w", pady=(2, 0))
        ttk.Label(apf, text="—— 其他狀態 ——").pack(anchor="w", pady=(8, 0))
        self.check(apf, "喇叭 hornSwitchPressed", "hornSwitchPressed")
        # ★ 盲點破解（2026-10-10）：值域 0=關閉/行車中、1=哨兵武裝待命
        self.spin(apf, "哨兵 sentryModeState（0=關/1=待命）", "sentryModeState", 0, 7)
        # ★ 盲點破解（2026-10-10）：值域 1=駐車上鎖、2=行車自動落鎖
        self.spin(apf, "車鎖 simpleLockStatus（1=駐車鎖/2=行車鎖）", "simpleLockStatus", 0, 3)

        # ================================================== 充電 / 其他
        self.slider(misc, "chargeStatus（1-5=充電畫面）", "chargeStatus", 0, 7)
        # ★ 盲點（2026-10-10）：SOC>90% 涓流充電時輸出 0，UI 需防呆
        self.slider(misc, "剩餘充電時間（分鐘，SOC>90%=0）", "chargeHoursRemaining", 0, 4095)
        self.check(misc, "電池加熱 isHeatingBattery", "isHeatingBattery")
        self.slider(misc, "電壓 raw（×0.1V? 未定案，純渲染唔食）", "battVoltage", 0, 65535)
        self.slider(misc, "電流 raw（signed）", "smoothBattCurrent", -32768, 32767)
        ef = ttk.Frame(misc); ef.pack(anchor="w", pady=4)
        ttk.Label(ef, text="里程 odometer（32bit raw km）:").pack(side="left")
        odo = tk.IntVar(value=DEFAULTS["odometer"])
        ttk.Entry(ef, textvariable=odo, width=12).pack(side="left")
        self.var("odometer", odo)
        ttk.Label(misc, text="—— 溫度（tempIdx 係 mux：一幀只報一個感測器）——").pack(anchor="w", pady=(8, 0))
        ttk.Label(misc, foreground="#555", justify="left", text=(
            "固件 Raw76Codec.cpp:519-531：temperature 係**單一感知器讀數**，tempIdx 先話佢係邊個——\n"
            "  0=車內 raw/10−40 °C、1=車外 raw/2−40 °C、2/3=電池包、6=壓縮機（後兩者唔落 car 溫度模型）。\n"
            "  raw 0／2047＝SNA ⇒ 唔寫入、膠囊維持舊值。\n"
            "⚠ 舊版只有「單 slider＋單 idx」⇒ 每幀淨係餵到一邊，「車內」膠囊喺枱架結構上永遠攞唔到數\n"
            "   （README §140b⑥ 登記緊呢條缺口）。要兩邊都有數就打落面嘅「輪替發送」。"
        )).pack(anchor="w", pady=2)
        tmv = tk.BooleanVar(value=self.temp["mux"])
        self.temp_mux_var = tmv
        ttk.Checkbutton(misc, text="車內/車外 輪替發送（開⇒下面兩格各自生效；關⇒照舊用 temperature＋tempIdx 單欄）",
                        variable=tmv, command=self.push_temp).pack(anchor="w")
        tiv = tk.IntVar(value=self.temp["inside"])
        tov = tk.IntVar(value=self.temp["outside"])
        self.temp_in_var, self.temp_out_var = tiv, tov
        rin = ttk.Frame(misc); rin.pack(fill="x", pady=1)
        lin = ttk.Label(rin, text="", width=58, anchor="w")
        lin.pack(side="left")
        ttk.Scale(rin, from_=0, to=2047, variable=tiv, orient="horizontal", length=200,
                  command=lambda _e: self.push_temp()).pack(side="left", fill="x", expand=True)
        rout = ttk.Frame(misc); rout.pack(fill="x", pady=1)
        lout = ttk.Label(rout, text="", width=58, anchor="w")
        lout.pack(side="left")
        ttk.Scale(rout, from_=0, to=2047, variable=tov, orient="horizontal", length=200,
                  command=lambda _e: self.push_temp()).pack(side="left", fill="x", expand=True)
        self.temp_lbl_in, self.temp_lbl_out = lin, lout
        self._refreshers.append(self._temp_lbls)
        self._temp_lbls()
        self.slider(misc, "單欄 temperature raw（輪替熄咗先有意義）", "temperature", 0, 2047)
        # ★ 盲點破解（2026-10-10）：tempIdx 多工溫度感知器
        self.option(misc, "單欄 tempIdx（輪替熄咗先有意義）", "tempIdx",
                    [(0, "0 車內"), (1, "1 車外"), (2, "2 電池"), (3, "3 電池"),
                     (6, "6 壓縮機")])

        # ★ 盲點破解（2026-10-10）：brakeTemp °C = raw - 40（靜止 raw=70 ⇒ 30°C）
        self.slider(misc, "剎車溫度 brakeTemp raw（°C=raw-40）", "brakeTemp", 0, 1023)

        ttk.Label(misc, text="—— G-Force 動態傳感器（÷30≈0.X G）——").pack(anchor="w", pady=(8, 0))
        # ★ 盲點破解（2026-10-10）：accelLongitudinal/Lateral 可用繪製 G-Force 球標
        self.slider(misc, "縱向 G-Force accelLongitudinal（signed，÷30≈G）",
                    "accelLongitudinal", -128, 127)
        self.slider(misc, "橫向 G-Force accelLateral（signed，÷30≈G）",
                    "accelLateral", -128, 127)

        ttk.Label(misc, text="—— 電機功率/扭矩（盲點公式）——").pack(anchor="w", pady=(8, 0))
        # ⚠ HudFeatures.h HUD_AUX_BADGES 現=0（能耗條/驅動徽章已刪）：呢段欄位
        #   注入照送，但而家嘅映像唔會上屏 — 只係保留信令層測試途徑。
        ttk.Label(misc, foreground="#888", text="(HUD_AUX_BADGES=0：呢段唔會上屏，淨係注入信令)").pack(anchor="w")
        # ★ 盲點破解（2026-10-10）：frontPower/rearPower kW = raw - 1024（靜止=1024）
        self.slider(misc, "前馬達功率 frontPower raw（kW=raw-1024）",
                    "frontPower", 0, 2047)
        self.slider(misc, "後馬達功率 rearPower raw（kW=raw-1024）",
                    "rearPower", 0, 2047)
        # ★ 盲點破解（2026-10-10）：frontTorque/rearTorque Nm = raw - 4096（靜止=4096）
        self.slider(misc, "前馬達扭矩 frontTorque raw（Nm=raw-4096）",
                    "frontTorque", 0, 8191)
        self.slider(misc, "後馬達扭矩 rearTorque raw（Nm=raw-4096）",
                    "rearTorque", 0, 8191)
        self.slider(misc, "前定子溫度 frontStatorTemp raw", "frontStatorTemp", 0, 255)
        self.slider(misc, "後定子溫度 rearStatorTemp raw", "rearStatorTemp", 0, 255)

        ttk.Label(misc, text="—— 能量統計（單位 Wh）——").pack(anchor="w", pady=(8, 0))
        # ★ 盲點破解（2026-10-10）：kwhChargeTotal/kwhDischargeTotal 單位 Wh（唔係 kWh）
        ef2 = ttk.Frame(misc); ef2.pack(anchor="w", pady=2)
        ttk.Label(ef2, text="充電能量 kwhChargeTotal (Wh):").pack(side="left")
        kwh_c = tk.IntVar(value=DEFAULTS["kwhChargeTotal"])
        ttk.Entry(ef2, textvariable=kwh_c, width=12).pack(side="left")
        self.var("kwhChargeTotal", kwh_c)
        # §111 模擬充電功率：>0 且 chargeStatus∈[2,3] ⇒ 上面 counter 逐幀自增
        #   （固件要食足 ~8 s 差分窗先出第一個 kW 讀數；掃速倍率 f=1+kW/10、4× 封頂）。
        sim_kw = tk.DoubleVar(value=0.0)
        self.sim_kw_var = sim_kw
        ef2b = ttk.Frame(misc); ef2b.pack(anchor="w", pady=2)
        ttk.Label(ef2b, text="模擬充電功率 kW (0=停):").pack(side="left")
        ttk.Spinbox(ef2b, from_=0, to=250, increment=0.5, textvariable=sim_kw,
                    width=8, justify="left").pack(side="left")
        ef3 = ttk.Frame(misc); ef3.pack(anchor="w", pady=2)
        ttk.Label(ef3, text="放電能量 kwhDischargeTotal (Wh):").pack(side="left")
        kwh_d = tk.IntVar(value=DEFAULTS["kwhDischargeTotal"])
        ttk.Entry(ef3, textvariable=kwh_d, width=12).pack(side="left")
        self.var("kwhDischargeTotal", kwh_d)

        # ================================================== LED 燈帶
        ttk.Label(ledtab, foreground="#555", justify="left", text=(
            "LED 燈帶透過 BLE 連接（Zengge IOTBT 協定）。呢度嘅按鈕會設定對應嘅車況信號，\n"
            "韌體 ledLinkMapSignals() 會自動映射成燈效推送。下方顯示韌體嘅 [LED] 串口 log。"
        )).pack(anchor="w", pady=2)

        # -- 燈效按鈕（分三行）--
        ttk.Label(ledtab, text="—— 燈效測試（設車況 → 韌體自動映射）——").pack(anchor="w", pady=(6, 0))
        led_groups = [
            ["turn_left", "turn_right", "hazard"],
            ["bsm_left_l1", "bsm_left", "bsm_right_l1", "bsm_right", "bsm_strong_l"],
            ["aeb", "hard_brake", "door_open"],
            ["ap_cruise", "ap_weak", "ap_exit", "welcome", "charge_flow", "off"],
        ]
        for group in led_groups:
            r = ttk.Frame(ledtab); r.pack(fill="x", padx=4)
            for key in group:
                label = LED_EFFECT_PRESETS[key][0]
                ttk.Button(r, text=label, width=14,
                           command=lambda k=key: self.led_preset(k)).pack(side="left", padx=2, pady=1)

        # -- Zengge frame 預覽 --
        ttk.Label(ledtab, text="—— Zengge 幀預覽（Python 編碼 ＝ 韌體應送嘅 hex）——").pack(anchor="w", pady=(8, 0))
        pf = ttk.Frame(ledtab); pf.pack(fill="x", padx=4)
        ttk.Label(pf, text="效果:").pack(side="left")
        self.tl_fx_var = tk.IntVar(value=0)
        tl_fx_choices = [(eid, ZenggeEffect.NAMES.get(eid, f"FX_{eid}"))
                         for eid in sorted(ZenggeEffect.NAMES.keys())]
        self.tl_fx_cb = ttk.Combobox(pf, width=18, state="readonly",
                                     values=[f"{eid} {nm}" for eid, nm in tl_fx_choices])
        self.tl_fx_cb.set("0 OFF")
        self.tl_fx_cb.bind("<<ComboboxSelected>>", lambda _e: self._tl_update())
        self.tl_fx_cb.pack(side="left", padx=4)

        ttk.Label(pf, text="Zone:").pack(side="left", padx=(8, 0))
        self.tl_zone_var = tk.IntVar(value=0)
        tl_zone_choices = [(z, ZenggeZone.NAMES.get(z, str(z))) for z in range(6)]
        self.tl_zone_cb = ttk.Combobox(pf, width=10, state="readonly",
                                       values=[f"{z} {nm}" for z, nm in tl_zone_choices])
        self.tl_zone_cb.set("0 FULL")
        self.tl_zone_cb.bind("<<ComboboxSelected>>", lambda _e: self._tl_update())
        self.tl_zone_cb.pack(side="left", padx=4)

        self.tl_hex_lbl = ttk.Label(ledtab, text="Frame: (未產生)",
                                    font=("Menlo", 11), foreground="#333")
        self.tl_hex_lbl.pack(anchor="w", padx=4, pady=2)
        self.tl_seq = 0
        self._tl_update()

        # -- [LED] 串口 log --
        ttk.Label(ledtab, text="—— [LED] 連線狀態 log（韌體串口回讀）——").pack(anchor="w", pady=(8, 0))
        lf = ttk.Frame(ledtab); lf.pack(fill="both", expand=True, padx=4)
        self.led_log = tk.Text(lf, height=10, font=("Menlo", 10), state="disabled",
                               bg="#1a1a2e", fg="#e0e0e0", insertbackground="white")
        self.led_log.pack(fill="both", expand=True)
        btn_f = ttk.Frame(lf); btn_f.pack(fill="x", pady=2)
        ttk.Button(btn_f, text="清除 log", width=10,
                   command=self._led_clear_log).pack(side="left")
        self.led_status_lbl = ttk.Label(btn_f, text="未連接", foreground="#888")
        self.led_status_lbl.pack(side="left", padx=8)
        self._led_log_poll()

        self.build_log_tab(logtab)
        self.build_frame_tab(frmtab)
        self._log_poll()
        self._radar_poll()
        self.push()

    # ---------------- 控件 helpers ----------------
    @staticmethod
    def _zombie(key):
        """欄名喺位表但 codec 從未 `vdfGet` ⇒ 拉break死都冇反應，喺控件標籤上直接講明，
        等用家唔使再靠「點解拖咗冇事」去猜工具定板（呢格係可證嘅，唔係猜）。"""
        if key in FIELD_EXTRACTED or key.startswith("_"):
            return ""
        return "｜⚠codec冇提取＝板收唔到"

    def ports(self):
        return [p.device for p in serial.tools.list_ports.comports()
                if "usbmodem" in p.device or "usbserial" in p.device]

    def var(self, key, tkvar, offset=0):
        self.vars[key] = (tkvar, "int", offset, 1)

    @staticmethod
    def to_units(key, raw, offset=0):
        """raw76 欄值 → GUI 顯示單位（steeringAngle 呢類 0.1°/tic 欄）。"""
        return int(round((raw - offset) / FIELD_GAIN.get(key, 1)))

    def slider(self, parent, label, key, lo, hi, offset=0):
        label += self._zombie(key)
        f = ttk.Frame(parent); f.pack(fill="x", pady=1)
        # 初始值要經「顯示單位」換算，唔可以擺 raw 入 IntVar（否則 8192
        #   俾 scale 鉗到 360，再俾 collect() 當 360° 加返 8192 ⇒ 一開機就偏舵）。
        v = tk.IntVar(value=self.to_units(key, DEFAULTS.get(key, 0), offset))
        lbl = ttk.Label(f, text=f"{label}: {v.get()}")
        lbl.pack(side="left")
        s = ttk.Scale(f, from_=lo, to=hi, variable=v, orient="horizontal", length=200,
                      command=lambda _e: (self.set_lbl(lbl, label, v), self.push()))
        s.pack(side="left", fill="x", expand=True)
        self.var(key, v, offset=offset)
        self._refreshers.append(lambda l=lbl, la=label, vi=v: self.set_lbl(l, la, vi))
        return f

    def step(self, key, delta):
        """±10° 之類的微調步階（試光毯平滑度用）。"""
        v, _kind, _off, _ov = self.vars[key]
        v.set(int(v.get()) + delta)
        self.push()

    def set_lbl(self, lbl, label, v):
        lbl.configure(text=f"{label}: {int(v.get())}")

    def spin(self, parent, label, key, lo, hi):
        label += self._zombie(key)
        f = ttk.Frame(parent); f.pack(fill="x", pady=1)
        v = tk.IntVar(value=DEFAULTS.get(key, 0))
        lbl = ttk.Label(f, text=label, width=(58 if self._zombie(key) else 42), anchor="w")
        lbl.pack(side="left")
        ttk.Spinbox(f, from_=lo, to=hi, textvariable=v, width=6,
                    command=self.push).pack(side="left")
        ttk.Label(f, textvariable=v, width=4).pack(side="left")
        self.var(key, v)
        return f

    @staticmethod
    def _sync_option(v, cb, pairs):
        """把 combobox 顯示對齊 v 嘅當前值（值唔喺選單 ⇒ 照留原本顯示）。"""
        try:
            cur = int(v.get())
        except (tk.TclError, ValueError):
            return
        for idx, (num, _txt) in enumerate(pairs):
            if num == cur:
                cb.current(idx)
                return

    def option(self, parent, label, key, pairs):
        label += self._zombie(key)
        f = ttk.Frame(parent); f.pack(fill="x", pady=1)
        ttk.Label(f, text=label, width=(58 if self._zombie(key) else 42),
                  anchor="w").pack(side="left")
        v = tk.IntVar(value=DEFAULTS.get(key, 0))
        choices = [txt for _num, txt in pairs]
        cb = ttk.Combobox(f, values=choices, textvariable=None, width=24, state="readonly")
        cb.set(choices[0])
        cb.bind("<<ComboboxSelected>>",
                lambda _e: (v.set(pairs[cb.current()][0]), self.push()))
        cb.pack(side="left")
        self.var(key, v)
        # cb 冇綁 textvariable ⇒ preset 改咗 v 之後顯示會滯後（面板睇住「0 熄」、
        #   實際注入 4，同 c831f8a 修嘅 slider bug 同類）。掛 refresher 跟畫。
        self._refreshers.append(lambda: self._sync_option(v, cb, pairs))
        self._sync_option(v, cb, pairs)   # 初始顯示對齊 DEFAULTS
        return f

    def check(self, parent, label, key, inline=False, on_value=1):
        label += self._zombie(key)
        v = tk.BooleanVar(value=bool(DEFAULTS.get(key, 0)))
        kw = dict(side="left") if inline else dict(anchor="w")
        cb = ttk.Checkbutton(parent, text=label, variable=v, command=self.push)
        cb.pack(**kw)
        self.vars[key] = (v, "bool", 0, on_value)

    def _tpms_lbl(self, v, lbl, i):
        raw = int(v.get())
        bar = raw * TPMS_BAR_PER_RAW
        lbl.configure(text=f"{TPMS_WHEELS[i]}: {bar:.2f} bar / "
                           f"{bar * PSI_PER_BAR:.1f} psi (raw {raw})")
        self.push_tpms()

    # ---------------- 收集 & 發送 ----------------
    def send_text_cmd(self, cmd):
        """主線程送 '~' 文字命令到板上（未連接就提示，唔會抛）。"""
        if self.sender:
            try:
                self.sender.send_cmd(cmd)
                self.stat_lbl.configure(text=f"已送 {cmd}（睇串口 log）")
            except Exception as e:
                self.stat_lbl.configure(text=f"送 {cmd} 失敗: {e}")
        else:
            self.stat_lbl.configure(text="先 Connect 串口")

    def send_seam(self, on: bool):
        """~SEAM=<秒>（P 檔靜止限定，1..60）／~SEAM=OFF。
        啟動一定帶秒數：唔靠韌體無參默設（20 s），先見到明確時長。"""
        if not on:
            self.send_text_cmd("~SEAM=OFF")
            return
        try:
            secs = int(self.seam_var.get())
        except (tk.TclError, ValueError):
            secs = 10
        self.send_text_cmd(f"~SEAM={max(1, min(60, secs))}")

    def collect(self) -> dict:
        vals = dict(DEFAULTS)
        for key, (v, kind, offset, on_value) in self.vars.items():
            try:
                raw = v.get()
            except (tk.TclError, ValueError):
                raw = 0
            if kind == "bool":
                vals[key] = on_value if raw else 0
            else:
                # 顯示單位 × 增益先落欄（steeringAngle：度 → 0.1°/tic）。
                vals[key] = int(raw) * FIELD_GAIN.get(key, 1) + offset
        vals["gear"] = GEAR_RAW.get(self.gear_var.get(), 1)
        # TPMS mux 欄由 Sender 每幀覆寫；呢度擺 base 值保持 dict 完整
        vals.update(TPMSLocation=0, tpmsPressure=0,
                    tpmsSoftWarning=0, tpmsHardWarning=0)
        return vals

    def push(self):
        if self.sender:
            with self.lock:
                self.sender.state = self.collect()
                self.sender.tpms = self.snapshot_tpms()
                self.sender.temp = self.snapshot_temp()

    def snapshot_temp(self):
        """溫度 mux 快照（GUI-only 配置，唔入 raw76 欄位表）。"""
        try:
            inside = max(0, min(TEMP_RAW_SNA, int(self.temp_in_var.get())))
            outside = max(0, min(TEMP_RAW_SNA, int(self.temp_out_var.get())))
        except (tk.TclError, ValueError):
            inside, outside = self.temp["inside"], self.temp["outside"]
        return {"mux": bool(self.temp_mux_var.get()),
                "inside": inside, "outside": outside}

    def push_temp(self):
        self.temp = self.snapshot_temp()
        self._temp_lbls()
        self.push()

    def _temp_lbls(self):
        """兩格 live 標籤：直接講「固件算到幾多」＋「板會畫幾多」（含 §140b⑥ 表示閘）。"""
        cfg = self.snapshot_temp()
        self.temp_lbl_in.configure(text="車內 " + temp_line(0, cfg["inside"]))
        self.temp_lbl_out.configure(text="車外 " + temp_line(1, cfg["outside"]))

    def push_tpms(self):
        for i, v, soft, hard in self.tpms_vars:
            try:
                self.tpms["pressure"][i] = max(0, min(TPMS_RAW_MAX, int(v.get())))
                self.tpms["soft"][i] = bool(soft.get())
                self.tpms["hard"][i] = bool(hard.get())
            except (tk.TclError, ValueError):
                pass
        self.tpms["enabled"] = bool(self.tpms_enable_var.get())
        self.push()

    def snapshot_tpms(self):
        return {"enabled": self.tpms["enabled"],
                "pressure": list(self.tpms["pressure"]),
                "soft": list(self.tpms["soft"]),
                "hard": list(self.tpms["hard"])}

    # ---------------- LED 燈帶 ----------------
    def _apply_state(self, base: dict):
        """把 state dict 套到全部 GUI 控件（顯示單位換算）再 push。
        preset() 與 led_preset() 共用，唔准再各自抄一份。"""
        self.gear_var.set(GEAR_NAME.get(base["gear"], "P"))
        for key, (v, kind, offset, _on_value) in self.vars.items():
            if key not in base:
                continue
            val = base[key]
            if kind == "bool":
                v.set(bool(val))
            else:
                v.set(self.to_units(key, int(val), offset))   # preset 都要換算返顯示單位
        for fn in self._refreshers:
            fn()
        self.push()

    def led_preset(self, name):
        """設車況信號 → 韌體 ledLinkMapSignals() 自動映射成 LED 燈效。"""
        _label, st = LED_EFFECT_PRESETS.get(name, ("", {}))
        base = dict(DEFAULTS)
        base.update(st)
        self._apply_state(base)
        # 急煞：韌體食 300/1200 ms 減速取樣窗，純靜態值永不觸發
        #   ⇒ 80→20 km/h 用 0.5 s 斜坡（10Hz 下 300 ms 窗內減速 >8 ⇒ FX_HARD_BRAKE）。
        if name == "hard_brake" and self.sender:
            self.sender.set_ramp("uiSpeed", 20, 0.5)

    def _tl_update(self):
        """更新 Zengge frame hex 預覽。"""
        try:
            fx_text = self.tl_fx_cb.get()
            fx_id = int(fx_text.split()[0])
            zone_text = self.tl_zone_cb.get()
            zone_id = int(zone_text.split()[0])
        except (ValueError, AttributeError):
            fx_id, zone_id = 0, 0
        # CHARGE_FLOW 睇 SOC 分級色（鏡像韌體 chargeColor）；uSOE 欄 7bit，
        #   但韌體只收 1..100 落 batterySoc ⇒ 超出就唔傳 soc（用預設綠）。
        soc = None
        if fx_id == ZenggeEffect.CHARGE_FLOW:
            try:
                v = int(self.vars["uSOE"][0].get())
                soc = v if 1 <= v <= 100 else None
            except (tk.TclError, ValueError):
                pass
        frame = zengge_encode_effect_preset(self.tl_seq, fx_id, soc=soc)
        self.tl_seq = (self.tl_seq + 1) & 0xFF
        if frame:
            hex_str = frame.hex().upper()
            spaced = " ".join(hex_str[i:i+2] for i in range(0, len(hex_str), 2))
            fx_name = ZenggeEffect.NAMES.get(fx_id, f"FX_{fx_id}")
            zone_name = ZenggeZone.NAMES.get(zone_id, str(zone_id))
            note = f"{fx_name} zone={zone_name}（zone/mode 唔落幀：全效果→靜態色）"
            if soc is not None:
                note += f" soc={soc}→{charge_led_color(soc)}"
            self.tl_hex_lbl.configure(
                text=f"Frame ({len(frame)}B): {spaced}    ; {note}")
        else:
            self.tl_hex_lbl.configure(text="Frame: (編碼失敗)")

    def _led_clear_log(self):
        self.led_log.configure(state="normal")
        self.led_log.delete("1.0", "end")
        self.led_log.configure(state="disabled")
        if self.sender:
            self.sender.led_lines.clear()
            self._led_seen = self.sender.led_total

    def _led_log_poll(self):
        """定期刷新 [LED] log 同狀態標籤。增量式：只喺有新增行時碰 Text widget
        （舊版每 500 ms 無條件 delete+重插 50 行，空轉都食 Tk 開銷）。"""
        if self.sender:
            lines = self.sender.led_lines
            total = self.sender.led_total
            if total != self._led_seen:
                new = total - self._led_seen
                self.led_log.configure(state="normal")
                if 0 < new <= len(lines):
                    self.led_log.insert("end", "\n".join(lines[-new:]) + "\n")
                else:
                    # 亂數／截尾對唔上（GUI 卡咗期間溢出）⇒ 全量重畫兜底
                    self.led_log.delete("1.0", "end")
                    self.led_log.insert("end", "\n".join(lines) + "\n")
                shown = int(self.led_log.index("end-1c").split(".")[0]) - 1
                if shown > 120:            # 過百行先一次性截頭，攤薄 delete 開銷
                    self.led_log.delete("1.0", f"{shown - 80 + 1}.0")
                self.led_log.see("end")
                self.led_log.configure(state="disabled")
                self._led_seen = total
            if lines:
                last = lines[-1]
                if "Ready" in last:
                    self.led_status_lbl.configure(text="已連線", foreground="#0f0")
                elif "失敗" in last or "找不到" in last:
                    self.led_status_lbl.configure(text="連線失敗", foreground="#f00")
                elif "候選" in last:
                    self.led_status_lbl.configure(text="掃描中…", foreground="#ff0")
                elif "行車門" in last:
                    self.led_status_lbl.configure(text="行車門鎖", foreground="#f80")
                else:
                    self.led_status_lbl.configure(text="連線中…", foreground="#0af")
            else:
                self.led_status_lbl.configure(text="暫無 [LED] log", foreground="#888")
        else:
            self.led_status_lbl.configure(text="未連接串口", foreground="#888")
        self.root.after(500, self._led_log_poll)

    def toggle_conn(self):
        if self.sender:
            s = self.sender
            s.stop_evt.set()
            self.sender = None       # 先斷引用：poll_stat/_led_log_poll 即刻停手
            # ⚠ ser.close() 行喺寫線程循環收尾；唔 join 就返回會留低一個
            #   「GUI 已 Disconnect、串口卻未釋放」嘅窗口（最長 1/rate 秒＋讀線程
            #   timeout 1 s），即刻接燒錄工具會食 Resource busy。
            s.join(timeout=2.0)
            s._reader.join(timeout=1.5)
            stuck = s.is_alive() or s._reader.is_alive()
            self.conn_btn.configure(text="Connect")
            self.stat_lbl.configure(
                text="已停止（串口已釋放）" if not stuck
                else "停止中：線程未退，串口可能未釋放")
            return
        port = self.port_cb.get().strip()
        if not port:
            self.stat_lbl.configure(text="揀咗串口先")
            return
        try:
            self.sender = Sender(port, tpms_cfg=self.snapshot_tpms())
            # ⚠ 面板狀態要喺 start() 前落車：Sender.state 初始係 DEFAULTS，
            #   唔 push 嘅話 Connect 前掣嘅 preset 要等第一次拖控件先生效
            #   （頭幾幀會渲染 DEFAULTS，同面板顯示對唔住）。
            self.push()
            self.sender.start()
        except Exception as e:
            # ⚠ Sender.__init__ 已經開咗串口、其後 push/start 先抛錯 ⇒ 舊版只清引用：
            #   未退嘅 _reader ＋ 未關嘅 fd 繼續佔住串口，即刻接燒錄工具食 Resource busy。
            s = self.sender
            if s is not None:
                s.stop_evt.set()
                try: s.ser.close()
                except Exception: pass
            self.sender = None
            self.stat_lbl.configure(text=f"連接失敗: {e}")
            return
        self.conn_btn.configure(text="Disconnect")
        self.stat_lbl.configure(text=f"注入中 @ {port}")
        self.poll_stat(self.sender)   # root.after 自排程；唔好另開線程碰 Tk（非線程安全）

    # ==================================================================
    # §124 配置（config）頁
    # ------------------------------------------------------------------
    # 點解要呢一頁：配置嘅**真相喺板入面嘅 NVS**，燒錄／OTA 唔會清；要改就經
    #   手機熱點網頁。枱架冇手機 ⇒ 固件留咗 `~CFGSET=<key>=<值>`（逐項）＋`~RST`
    #   （配置只喺開機套用），呢頁就係圍繞嗰兩條指令做「編輯 → 落板 → 重啟 →
    #   讀返 [CFG] 逐字對帳」呢個閉環。
    # 欄位定義唔抄第二份：全部由 `src/HudConfig.cpp` 嘅 kCfgFields 即時解析
    #   （CFG_ROWS）⇒ 固件加一個設定項，呢頁自動多一行，唔會漏改模擬器。
    # ==================================================================
    # ==================================================================
    # §S8 ANCS 注入（~MEDIA=／~HUDB=／~NAVA=）
    # ------------------------------------------------------------------
    # 點解要專門一頁：呢三條命令嘅 payload 係 UTF-8 文字，人手打一行要同時睺住三件事，
    #   而三件全部喺**送出去之前**就計算得到 ⇒ 枱架唔使靠「睇板猜」：
    #   ① 整條線嘅 byte 數：板上 `s_cmdBuf[96]`（TeslaSerial.cpp:287）超閾值係**成條丟掉**
    #      ＋印 "too long, discarded"（:516-521），唔係截尾 ⇒ 睺落「無反應」其實係冇送；
    #   ② 欄位分隔符：`~MEDIA` 五欄**一律** `|`（NaviANCS.cpp 分段迴圈只認 `|`），
    #      寫 `,` 會令「時長／狀態」整欄讀錯；
    #   ③ 板上畫唔畫到呢粒字：`src/lv_font_cjk_16.c` 係 Noto Sans TC **子集**，缺字食
    #      LVGL 空心方框（§140 角標同款機制）⇒ 缺字要喺呢度先講完，唔使上板先知。
    # ⚠ 只喺 `-navi` 映像有意義：三條入口包喺 `#if HUD_NAV_ANCS`（TeslaSerial.cpp:411-424），
    #   日常映像連命令名都唔識（食 unknown）；`[AMS]`／`[BRIEF]` 回讀行另外要 `HUD_DEBUG_UI=1`。
    # ⚠ 冇「熄歌」注入：`~MEDIA=` 冇歌名 ⇒ 固件整條丟掉、唔造空白快照（NaviANCS.cpp:746），
    #   所以媒體收起只能靠 §S5 嘅 5 s 膠囊窗／換檔位，呢度刻意唔做「清空」按鈕（做了就係
    #   一個板上永遠不會發生嘅狀態）。
    # ==================================================================
    def build_navi_tab(self, tab):
        self._cjk_glyphs, _ = load_cjk_glyphs()

        ttk.Label(tab, foreground="#555", justify="left", text=(
            "只喺 **`-navi` 映像**有意義（`#if HUD_NAV_ANCS`）；回讀行 `[AMS]`/`[BRIEF]` 另外要 `HUD_DEBUG_UI=1`。\n"
            "線超 95 byte ⇒ 板上**成條丟掉**（唔係截尾）；歌名/簡報缺字 ⇒ 板上食空心方框。兩樣喺呢度即時計好。\n"
            "⚠ 行上限 95 B ＝歌名欄上限 95 B ⇒ 枱架**注入唔到**「歌名過長被 UTF-8 邊界截斷」呢條路（"
            "線會先比板丟）；嗰條只有真 BLE EPM 至測到。"
        )).pack(anchor="w", padx=6, pady=(4, 2))

        self.navi_font_lbl = ttk.Label(tab, foreground="#333", font=("Menlo", 9))
        self.navi_font_lbl.pack(anchor="w", padx=6)
        glyphs = self._cjk_glyphs
        self.navi_font_lbl.configure(text=(
            f"CJK 字庫：{len(glyphs)} 粒（讀自 src/lv_font_cjk_16.c，唔係 cjk_chars.txt 嗰份輸入清單）"
            if glyphs is not None else
            "⚠ 未搵到 src/lv_font_cjk_16.c ⇒ 先跑 tools/build_cjk_set.py ＋ gen_font_universal.py"))

        # ---------------- ~MEDIA= ----------------
        mf = ttk.LabelFrame(tab, text="§S5 播歌狀態（~MEDIA=歌名|歌手|時長秒|狀態|已播秒）")
        mf.pack(fill="x", padx=6, pady=6)
        r1 = ttk.Frame(mf); r1.pack(anchor="w", pady=2)
        ttk.Label(r1, text="歌名:").pack(side="left")
        self.media_title_var = tk.StringVar(value="初雪")
        self._navi_entry(r1, self.media_title_var, 30).pack(side="left", padx=(2, 10))
        ttk.Label(r1, text="歌手:").pack(side="left")
        self.media_artist_var = tk.StringVar(value="Yirumi")
        self._navi_entry(r1, self.media_artist_var, 24).pack(side="left", padx=2)

        r2 = ttk.Frame(mf); r2.pack(anchor="w", pady=2)
        ttk.Label(r2, text="時長秒:").pack(side="left")
        self.media_dur_var = tk.IntVar(value=240)
        ttk.Spinbox(r2, from_=0, to=3600, textvariable=self.media_dur_var, width=6,
                    command=self._navi_refresh).pack(side="left", padx=2)
        ttk.Label(r2, text="狀態:").pack(side="left", padx=(10, 0))
        self.media_status_cb = ttk.Combobox(r2, width=10, state="readonly",
                                            values=["1 播放", "2 暫停", "3 停止", "0 未知"])
        self.media_status_cb.set("1 播放")
        self.media_status_cb.bind("<<ComboboxSelected>>", lambda _e: self._navi_refresh())
        self.media_status_cb.pack(side="left", padx=2)
        ttk.Label(r2, text="已播秒(_blank=唔送):").pack(side="left", padx=(10, 0))
        self.media_elapsed_var = tk.IntVar(value=60)
        self.media_elapsed_on = tk.BooleanVar(value=True)
        ttk.Checkbutton(r2, text="帶", variable=self.media_elapsed_on,
                        command=self._navi_refresh).pack(side="left")
        ttk.Spinbox(r2, from_=0, to=3600, textvariable=self.media_elapsed_var, width=6,
                    command=self._navi_refresh).pack(side="left", padx=2)

        self.media_line_lbl = ttk.Label(mf, foreground="#333", font=("Menlo", 9),
                                        wraplength=1060, justify="left")
        self.media_line_lbl.pack(anchor="w", padx=4, pady=(4, 0))
        self.media_miss_lbl = ttk.Label(mf, foreground="#b00020", font=("Menlo", 9),
                                        wraplength=1060, justify="left")
        self.media_miss_lbl.pack(anchor="w", padx=4)
        br = ttk.Frame(mf); br.pack(anchor="w", pady=4)
        ttk.Button(br, text="發送 ~MEDIA=", width=16,
                   command=lambda: self.send_text_cmd(self._navi_media_line())).pack(side="left")
        for txt, (t, a) in [("全中文（字庫內）", ("知足", "五月天")),
                            ("冇歌手（空段照留）", ("Bohemian Rhapsody", "")),
                            ("缺字示範（板上食方框）", ("孤勇者", "陳奕迅")),
                            ("超 95 B（板上成條丟）", ("月亮代表我的心" * 5, "五月天"))]:
            ttk.Button(br, text=txt, width=22,
                       command=lambda t=t, a=a: self._navi_media_fill(t, a)).pack(side="left", padx=4)

        # ---------------- ~HUDB= ----------------
        bf = ttk.LabelFrame(tab, text="§S6 車主簡報（~HUDB=[HUD] 天氣 | 行程）")
        bf.pack(fill="x", padx=6, pady=6)
        r3 = ttk.Frame(bf); r3.pack(anchor="w", pady=2)
        ttk.Label(r3, text="天氣:").pack(side="left")
        self.brief_weather_var = tk.StringVar(value="26°C 多雲")
        self._navi_entry(r3, self.brief_weather_var, 26).pack(side="left", padx=(2, 10))
        ttk.Label(r3, text="行程:").pack(side="left")
        self.brief_schedule_var = tk.StringVar(value="15:30 專案會議")
        self._navi_entry(r3, self.brief_schedule_var, 26).pack(side="left", padx=2)
        r4 = ttk.Frame(bf); r4.pack(anchor="w", pady=2)
        self.brief_prefixed_var = tk.BooleanVar(value=False)
        ttk.Checkbutton(r4, text="我打嘅係整行（含 [HUD] 前綴／全形【HUD】）⇒ 唔再自動砌",
                        variable=self.brief_prefixed_var,
                        command=self._navi_refresh).pack(side="left")
        self.brief_line_lbl = ttk.Label(bf, foreground="#333", font=("Menlo", 9),
                                        wraplength=1060, justify="left")
        self.brief_line_lbl.pack(anchor="w", padx=4, pady=(4, 0))
        self.brief_miss_lbl = ttk.Label(bf, foreground="#b00020", font=("Menlo", 9),
                                        wraplength=1060, justify="left")
        self.brief_miss_lbl.pack(anchor="w", padx=4)
        br4 = ttk.Frame(bf); br4.pack(anchor="w", pady=4)
        ttk.Button(br4, text="發送 ~HUDB=", width=16,
                   command=lambda: self.send_text_cmd(self._navi_brief_line())).pack(side="left")
        ttk.Button(br4, text="得天氣（驗單行置中）", width=20,
                   command=lambda: (self.brief_schedule_var.set(""),
                                    self._navi_refresh())).pack(side="left", padx=4)
        ttk.Button(br4, text="得行程", width=12,
                   command=lambda: (self.brief_weather_var.set(""),
                                    self._navi_refresh())).pack(side="left", padx=4)

        # ---------------- ~NAVA= ----------------
        nf = ttk.LabelFrame(tab, text="§48 高德導航文字（~NAVA=<原文，行前綴由固件判）")
        nf.pack(fill="x", padx=6, pady=6)
        r5 = ttk.Frame(nf); r5.pack(anchor="w", pady=2)
        ttk.Label(r5, text="文字:").pack(side="left")
        self.navi_text_var = tk.StringVar(value="前方500公尺右轉,進入自由路")
        self._navi_entry(r5, self.navi_text_var, 60).pack(side="left", padx=2)
        self.navi_line_lbl = ttk.Label(nf, foreground="#333", font=("Menlo", 9),
                                       wraplength=1060, justify="left")
        self.navi_line_lbl.pack(anchor="w", padx=4, pady=(4, 0))
        self.navi_miss_lbl = ttk.Label(nf, foreground="#b00020", font=("Menlo", 9),
                                       wraplength=1060, justify="left")
        self.navi_miss_lbl.pack(anchor="w", padx=4)
        ttk.Button(nf, text="發送 ~NAVA=", width=16,
                   command=lambda: self.send_text_cmd("~NAVA=" + self.navi_text_var.get())
                   ).pack(anchor="w", padx=4, pady=4)

        # ---------------- 示範（一句搞掂版面＋兩條注入）----------------
        pf2 = ttk.LabelFrame(tab, text="一鍵示範（改檔位＋送media/brief）")
        pf2.pack(fill="x", padx=6, pady=6)
        ttk.Button(pf2, text="P 檔：黑膠＋簡報卡（§S5/§S6 主判詞）", width=36,
                   command=self._navi_demo_p).pack(side="left", padx=4, pady=4)
        ttk.Button(pf2, text="D 檔：音樂膠囊＋簡報單行（借同一格）", width=36,
                   command=self._navi_demo_d).pack(side="left", padx=4, pady=4)
        ttk.Label(pf2, foreground="#555", text=(
            "優先序「簡報 > 黑膠/膠囊 > 車圖」— P 檔示範會先送 media 再送 brief，"
            "12 s 內睇到簡報蓋住黑膠；收起之後黑膠自動返嚟。")).pack(side="left", padx=6)

        self._navi_refresh()

    def _navi_entry(self, parent, var, width):
        e = ttk.Entry(parent, textvariable=var, width=width)
        e.bind("<KeyRelease>", lambda _ev: self._navi_refresh())
        return e

    def _navi_media_line(self):
        """`~MEDIA=歌名|歌手|時長|狀態[|已播]` — 五欄一律 `|`（分隔符同固件分段迴圈對帳）。"""
        status = (self.media_status_cb.get() or "1 播放").split()[0]
        parts = [self.media_title_var.get(), self.media_artist_var.get(),
                 str(self.media_dur_var.get()), status]
        if self.media_elapsed_on.get():
            parts.append(str(self.media_elapsed_var.get()))
        return "~MEDIA=" + "|".join(parts)

    def _navi_brief_line(self):
        if self.brief_prefixed_var.get():
            return "~HUDB=" + self.brief_weather_var.get()
        return ("~HUDB=[HUD] %s | %s" % (self.brief_weather_var.get(),
                                         self.brief_schedule_var.get()))

    def _navi_media_fill(self, title, artist):
        self.media_title_var.set(title)
        self.media_artist_var.set(artist)
        self._navi_refresh()

    def _navi_refresh(self, *_ev):
        """預覽三條線：位元組數（板 95 B 上限）＋缺字判詞，全部喺送之前算。"""
        for var_lbl, miss_lbl, line, body in (
                (self.media_line_lbl, self.media_miss_lbl,
                 self._navi_media_line(), self.media_title_var.get() + self.media_artist_var.get()),
                (self.brief_line_lbl, self.brief_miss_lbl,
                 self._navi_brief_line(),
                 self.brief_weather_var.get() + self.brief_schedule_var.get()),
                (self.navi_line_lbl, self.navi_miss_lbl,
                 "~NAVA=" + self.navi_text_var.get(), self.navi_text_var.get())):
            n = len(line.encode("utf-8"))
            warn = ""
            if n > 95:
                warn = "  !! 超 95 B ⇒ 板上成條丟掉（too long, discarded）"
            var_lbl.configure(text=f"{line}   [{n} B]{warn}"
                              if n <= 95 else f"{line}   [{n} B]{warn}")
            var_lbl.configure(foreground="#b00020" if n > 95 else "#333")
            miss_lbl.configure(text=cjk_missing_note(body, self._cjk_glyphs))

    def _navi_demo_p(self):
        self.gear_var.set("P")
        self.push()
        self.send_text_cmd(self._navi_media_line())
        self.send_text_cmd(self._navi_brief_line())

    def _navi_demo_d(self):
        """D 檔示範：膠囊／簡報單行都要 speed>0 先至有對話空間（泊定時 §S5 唔出膠囊）。"""
        self.gear_var.set("D")
        hit = self.vars.get("uiSpeed")
        if hit:
            hit[0].set(40)
        self.push()
        self.send_text_cmd(self._navi_media_line())
        self.send_text_cmd(self._navi_brief_line())

    def build_config_tab(self, tab):
        ttk.Label(tab, justify="left", text=(
            "§124 用家配置｜生效值喺板 NVS(namespace hudcfg)，OTA／重新燒錄唔會清\n"
            "  生效時機＝開機（充電環 LUT／遮蔽表喺 NaviUI::init 一次砌好，行中改會切口）⇒ 改完送 ~RST 或拔插\n"
            "  「儲存 JSON」＝存 tools/hud_config.json（想套落板嘅一組值）；「套用落板」＝逐項送 ~CFGSET=<key>=<值>"
        )).pack(anchor="w", pady=(2, 6))

        # ---- 操作列（兩行，全部唔需要手機）----
        r1 = ttk.Frame(tab); r1.pack(fill="x", padx=4)
        ttk.Button(r1, text="回預設", width=12,
                   command=self._cfg_reset_defaults).pack(side="left", padx=2)
        ttk.Button(r1, text="載入 JSON", width=12,
                   command=self._cfg_load).pack(side="left", padx=2)
        ttk.Button(r1, text="儲存 JSON", width=12,
                   command=self._cfg_save).pack(side="left", padx=2)
        ttk.Button(r1, text="複製 [CFG] 文本", width=16,
                   command=self._cfg_copy_line).pack(side="left", padx=2)
        ttk.Button(r1, text="鉗位（同固件 clamp）", width=18,
                   command=self._cfg_clamp_here).pack(side="left", padx=2)
        r2 = ttk.Frame(tab); r2.pack(fill="x", padx=4, pady=2)
        ttk.Button(r2, text="套用變更落板 ~CFGSET", width=22,
                   command=self._cfg_apply_to_board).pack(side="left", padx=2)
        ttk.Button(r2, text="全部重送落板", width=14,
                   command=lambda: self._cfg_apply_to_board(all_fields=True)).pack(side="left", padx=2)
        ttk.Button(r2, text="重啟 ~RST", width=12,
                   command=lambda: self.send_text_cmd("~RST")).pack(side="left", padx=2)
        ttk.Button(r2, text="開熱點 ~CFG", width=14,
                   command=lambda: self.send_text_cmd("~CFG")).pack(side="left", padx=2)
        self.cfg_pred_lbl = ttk.Label(tab, text="(未產生)", font=("Menlo", 10),
                                      foreground="#333")
        self.cfg_pred_lbl.pack(anchor="w", padx=4)

        # ---- 欄位編輯器：雨欄排版，逐行由 CFG_ROWS 生成 ----
        grid = ttk.Frame(tab); grid.pack(fill="x", padx=4, pady=(4, 2))
        self.cfg_vars = {}          # key -> IntVar/BooleanVar（同 self.vars 分開：唔入 raw76 幀）
        self.cfg_combo = {}         # enum key -> Combobox（寫值時要同步顯示）
        rows = list(CFG_ROWS)
        half = (len(rows) + 1) // 2
        for chunk in (rows[:half], rows[half:]):
            col = ttk.Frame(grid); col.pack(side="left", fill="x", expand=True, padx=6)
            for r in chunk:
                self._cfg_field(col, r)

        # ---- config mode 觸發模擬（真 raw76 欄，唔靠 ~SWC 偽造）----
        ttk.Label(tab, text="—— 觸發來源注入（方向盤鍵＝raw76 bit272/275/280/283；危險燈用「燈光」tab 嘅雙閃欄）——"
                ).pack(anchor="w", pady=(8, 0))
        trig = ttk.Frame(tab); trig.pack(fill="x", padx=4)
        self.spin(trig, "左控制鍵 swcLeftButton", "swcLeftButton", 0, 7)
        self.spin(trig, "左滾輪 swcleftScroll（位表名細寫 l）", "swcleftScroll", 0, 3)
        self.spin(trig, "右控制鍵 swcRightButton", "swcRightButton", 0, 7)
        self.spin(trig, "右滾輪 swcRightScroll", "swcRightScroll", 0, 3)
        holdrow = ttk.Frame(tab); holdrow.pack(fill="x", padx=4, pady=2)
        ttk.Label(holdrow, text="長按模擬（按住＝送到板；板嘅偵測閘＝P 檔＋速 0）:").pack(side="left")
        hold_btn = ttk.Button(holdrow, text="按住觸發源", width=14)
        hold_btn.pack(side="left", padx=3)
        hold_btn.bind("<ButtonPress>", self._cfg_hold_press)
        hold_btn.bind("<ButtonRelease>", self._cfg_hold_release)
        ttk.Button(holdrow, text="自動長按（hold+2 秒後放）", width=26,
                   command=self._cfg_hold_auto).pack(side="left", padx=3)
        self.cfg_hold_lbl = ttk.Label(holdrow, text="", foreground="#06c")
        self.cfg_hold_lbl.pack(side="left", padx=6)
        self._cfg_hold_job = None

        # ---- 板回讀 [CFG] 對帳 ----
        ttk.Label(tab, text="—— 板回讀 [CFG]（逐字對帳：差項即「未落板／固件另有家钳位」）——"
                ).pack(anchor="w", pady=(8, 0))
        cf = ttk.Frame(tab); cf.pack(fill="both", expand=True, padx=4)
        self.cfg_log = tk.Text(cf, height=8, font=("Menlo", 10), state="disabled",
                               bg="#101820", fg="#d8e0e8", insertbackground="white")
        self.cfg_log.pack(fill="both", expand=True)
        crow = ttk.Frame(cf); crow.pack(fill="x", pady=2)
        ttk.Button(crow, text="清除", width=8,
                   command=self._cfg_clear_log).pack(side="left")
        self.cfg_status_lbl = ttk.Label(crow, text="未連接串口", foreground="#888")
        self.cfg_status_lbl.pack(side="left", padx=8)
        self._cfg_on_change()      # 開頁即擺預測行（唔使等第一次拖控件）
        self._cfg_log_poll()

    # ---------------- 配置欄控件 ----------------
    def _cfg_field(self, parent, r):
        f = ttk.Frame(parent); f.pack(fill="x", pady=0)
        text = r["label"] + (f"（{r['unit']}）" if r["unit"] else "")
        ttk.Label(f, text=text, width=18, anchor="w").pack(side="left")
        if r["kind"] == "bool":
            v = tk.BooleanVar(value=bool(r["default"]))
            self.cfg_vars[r["key"]] = v
            ttk.Checkbutton(f, text="開", variable=v,
                            command=self._cfg_on_change).pack(side="left")
        elif r["kind"] == "enum" and r["opts"]:
            v = tk.IntVar(value=r["default"])
            self.cfg_vars[r["key"]] = v
            cb = ttk.Combobox(f, values=r["opts"], width=15, state="readonly")
            self.cfg_combo[r["key"]] = cb
            cb.current(max(0, min(r["default"], len(r["opts"]) - 1)))
            cb.bind("<<ComboboxSelected>>",
                    lambda _e, k=r["key"], box=cb: self._cfg_enum_pick(k, box))
            cb.pack(side="left")
        else:
            v = tk.IntVar(value=r["default"])
            self.cfg_vars[r["key"]] = v
            ttk.Spinbox(f, from_=r["min"], to=r["max"], textvariable=v, width=7,
                        command=self._cfg_on_change).pack(side="left")
            ttk.Label(f, text=f"{r['min']}..{r['max']}", width=9,
                      foreground="#777").pack(side="left")
        # Spinbox 打字／滾輪都唔會觸發 command ⇒ 綁 KeyRelease 先至會即時重畫預測行
        #   （同 §111 嗰類「面板睇住一個數、實際送另一個」嘅滯後坑）。
        for w in f.winfo_children():
            if isinstance(w, ttk.Spinbox):
                w.bind("<KeyRelease>", lambda _e: self._cfg_on_change())

    def _cfg_enum_pick(self, key, box):
        self.cfg_vars[key].set(box.current())
        self._cfg_on_change()

    def _cfg_read(self) -> dict:
        """控件 → {key: int}；读唔到（TclError／空字）⇒ 用預設，唔准抛殺 GUI。"""
        vals = {}
        for r in CFG_ROWS:
            v = self.cfg_vars.get(r["key"])
            try:
                raw = v.get()
            except (tk.TclError, ValueError, AttributeError):
                raw = r["default"]
            vals[r["key"]] = 1 if raw is True else (0 if raw is False else int(raw))
        cfg_clamp(vals)          # 顯示即生效值：同板一樣鉗住，唔准兩套數
        return vals

    def _cfg_write(self, vals: dict):
        for r in CFG_ROWS:
            v = self.cfg_vars.get(r["key"])
            if v is None:
                continue
            val = int(vals.get(r["key"], r["default"]))
            if r["kind"] == "bool":
                v.set(bool(val))
            else:
                v.set(val)
            cb = self.cfg_combo.get(r["key"])
            if cb is not None:
                cb.current(max(0, min(val, len(r["opts"]) - 1)))
        self._cfg_on_change()

    def _cfg_on_change(self):
        try:
            self.cfg_pred_lbl.configure(text=cfg_line(self._cfg_read()))
        except (tk.TclError, AttributeError):
            pass   # 建頁期間（widget 未就緒）允許靜默

    # ---------------- 配置頁動作 ----------------
    def _cfg_reset_defaults(self):
        self._cfg_write(cfg_defaults())
        self.stat_lbl.configure(text="編輯器已回預設（未落板；未改 JSON）")

    def _cfg_load(self):
        vals = cfg_load_json()
        if vals is None:
            self._cfg_write(cfg_defaults())
            self.stat_lbl.configure(
                text=f"{CFG_JSON.name} 冇／欄位唔齊（配置表升過版）⇒ 編輯器已擺預設")
            return
        self._cfg_write(vals)
        self.stat_lbl.configure(text=f"已載入 {CFG_JSON.name}（{len(vals)} 項）")

    def _cfg_save(self):
        vals = self._cfg_read()
        try:
            cfg_save_json(vals)
            self.stat_lbl.configure(text=f"已儲存 {CFG_JSON.name}")
        except OSError as e:
            self.stat_lbl.configure(text=f"儲存失敗: {e}")

    def _cfg_clamp_here(self):
        vals = self._cfg_read()
        self._cfg_write(vals)
        self.stat_lbl.configure(text="已按固件規則鉗位（soc_red < soc_green 之类）")

    def _cfg_copy_line(self):
        line = cfg_line(self._cfg_read())
        try:
            self.root.clipboard_clear()
            self.root.clipboard_append(line)
            self.stat_lbl.configure(text="已複製 [CFG] 文本（同板印嘅逐字對帳）")
        except tk.TclError as e:
            self.stat_lbl.configure(text=f"複製失敗: {e}")

    def _cfg_apply_to_board(self, all_fields=False):
        """逐項送 `~CFGSET=<key>=<值>`，之後要送 ~RST 先生效（板印 [CFG] src=serial 對帳）。

        ⚠ 一条命令一項：固件 `s_cmdBuf` 唔係為成組而設，拼一排 key 會撞截尾。
        """
        if not self.sender:
            self.stat_lbl.configure(text="先 Connect 串口（~CFGSET 要落到板）")
            return
        vals = self._cfg_read()
        if all_fields:
            dirty = [(r["key"], vals[r["key"]]) for r in CFG_ROWS]
        else:
            base = self._cfg_applied if isinstance(self._cfg_applied, dict) else cfg_defaults()
            dirty = [(k, vals[k]) for k in vals if base.get(k) != vals[k]]
        if not dirty:
            self.stat_lbl.configure(text="冇變更可送（編輯器值 == 上次套用值）")
            return
        sent = []
        for k, v in dirty:
            cmd = f"~CFGSET={k}={v}"
            if len(cmd) > 31:          # 固件 s_cmdBuf[32]：超長會被截尾 ⇒ 寧願喺呢邊報
                self.stat_lbl.configure(text=f"{cmd} 超過固件命令欄 31 字 ⇒ 冇送出")
                return
            self.send_text_cmd(cmd)
            sent.append(f"{k}={v}")
        self._cfg_applied = dict(vals)
        self.stat_lbl.configure(
            text=f"已送 {len(sent)} 項 ~CFGSET（{', '.join(sent[:4])}{'…' if len(sent) > 4 else ''}）"
                 f"⇒ 再送 ~RST 先生效")

    # ---------------- 長按觸發模擬 ----------------
    def _cfg_trig_spec(self):
        """(raw76 欄名, 要送到嘅值)；來源 index 越界 ⇒ 退回右滾輪。"""
        try:
            idx = int(self.cfg_vars["trig_src"].get())
        except (tk.TclError, ValueError, KeyError):
            idx = 0
        idx = max(0, min(len(TRIG_SOURCES) - 1, idx))
        key = TRIG_SOURCES[idx][0]
        try:
            code = int(self.cfg_vars["trig_code"].get())
        except (tk.TclError, ValueError, KeyError):
            code = 255
        if code == 255:
            # 255＝「該欄任一非零值」（固件口徑）⇒ 模擬就送 1，除非 1 超出欄寬
            code = 1
        bit, width, _s = FIELDS[key]
        del bit
        hi = (1 << width) - 1
        return key, min(code, hi), hi

    def _cfg_hold_press(self, _event=None):
        key, value, hi = self._cfg_trig_spec()
        spec = self.vars.get(key)
        if spec is None:
            self.cfg_hold_lbl.configure(text=f"來源 {key} 控件未登記 ⇒ 唔送到")
            return
        try:
            code = int(self.cfg_vars["trig_code"].get())
        except (tk.TclError, ValueError, KeyError):
            code = 255
        if key == "hazardLightRequest" and code == 255:
            # 鏡像固件閘（hudPortalTriggerTick）：危險燈＋「任一非零碼」＝泊車開雙閃會誤觸
            #   ⇒ 固件直接停用呢組配。模擬器照樣唔送，先講明白，唔好扮「按住咗但冇反應」。
            self.cfg_hold_lbl.configure(text="停用組合：危險燈＋匹配碼 255 ⇒ 固件唔會觸發，請填明確碼",
                                        foreground="#c00")
            return
        spec[0].set(value)
        self.push()
        self.cfg_hold_lbl.configure(text=f"按住中：{key}={value}（上限 {hi}）",
                                    foreground="#06c")

    def _cfg_hold_release(self, _event=None):
        if self._cfg_hold_job is not None:
            try:
                self.root.after_cancel(self._cfg_hold_job)
            except (tk.TclError, ValueError):
                pass
            self._cfg_hold_job = None
        key, _value, _hi = self._cfg_trig_spec()
        spec = self.vars.get(key)
        if spec is not None:
            spec[0].set(0)
            self.push()
        self.cfg_hold_lbl.configure(text=f"已放開：{key}=0")

    def _cfg_hold_auto(self):
        """自動長按 trig_hold+2 秒 ⇒ 板應該印 `[CFG] config mode ===`（唔使人手凑秒）。"""
        self._cfg_hold_press()
        try:
            hold = int(self.cfg_vars["trig_hold"].get())
        except (tk.TclError, ValueError, KeyError):
            hold = 5
        self._cfg_hold_job = self.root.after((hold + 2) * 1000, self._cfg_hold_release)

    # ---------------- 板回讀輪詢 ----------------
    def _cfg_clear_log(self):
        self.cfg_log.configure(state="normal")
        self.cfg_log.delete("1.0", "end")
        self.cfg_log.configure(state="disabled")
        if self.sender:
            self.sender.cfg_lines.clear()
            self._cfg_seen = self.sender.cfg_total

    @staticmethod
    def _cfg_tokens(line: str):
        """[CFG] 行拆成 'k=v' 序（略過 src=：佢本來就唔同）。"""
        return [t for t in line.split() if "=" in t and not t.startswith("src=")]

    def _cfg_diff(self, board_line: str, local_line: str):
        b, l = self._cfg_tokens(board_line), self._cfg_tokens(local_line)
        if len(b) != len(l):
            return [f"欄數唔同（板 {len(b)}／本地 {len(l)}）⇒ 固件 [CFG] 格式或 kCfgFields 有改"]
        return [f"{x} ≠ {y}" for x, y in zip(b, l) if x != y]

    def _cfg_log_poll(self):
        """增量刷新 [CFG] log＋同本地預測行對帳（抄 _led_log_poll 嘅「唔無條件重畫」模式）。"""
        s = self.sender
        if s is None:
            try:
                self.cfg_status_lbl.configure(text="未連接串口", foreground="#888")
            except tk.TclError:
                return
            self.root.after(500, self._cfg_log_poll)
            return
        lines = s.cfg_lines
        total = s.cfg_total
        if total != self._cfg_seen:
            new = total - self._cfg_seen
            self.cfg_log.configure(state="normal")
            if 0 < new <= len(lines):
                self.cfg_log.insert("end", "\n".join(lines[-new:]) + "\n")
            else:
                self.cfg_log.delete("1.0", "end")
                self.cfg_log.insert("end", "\n".join(lines) + "\n")
            shown = int(self.cfg_log.index("end-1c").split(".")[0]) - 1
            if shown > 100:
                self.cfg_log.delete("1.0", f"{shown - 70 + 1}.0")
            self.cfg_log.see("end")
            self.cfg_log.configure(state="disabled")
            self._cfg_seen = total
        board = ""
        for entry in reversed(lines):
            i = entry.find("[CFG] src=")
            if i >= 0:
                board = entry[i:]
                break
        if not board:
            self.cfg_status_lbl.configure(text="板未印 [CFG] src=…（開機先有一行）",
                                          foreground="#888")
        else:
            local = cfg_line(self._cfg_read())
            diffs = self._cfg_diff(board, local)
            if diffs:
                self.cfg_status_lbl.configure(
                    text=f"差 {len(diffs)} 項: " + " / ".join(diffs[:5]), foreground="#c00")
            else:
                self.cfg_status_lbl.configure(text="板 == 本地（配置已對帳）", foreground="#0a0")
        self.root.after(500, self._cfg_log_poll)

    # ==================================================================
    # 雷達 / BLE 觀測面（`HUD_GHOST_RADAR` 映像嘅控制＋取證）
    # ------------------------------------------------------------------
    # 呢頁存在嘅理由：雷達**完全唔經 raw76**（設備表喺板入面嘅 NimBLE 掃描回調產生），
    #   所以「幀解碼對帳」結構上睇唔到佢，而「串口取證 log」得返逐行原文 ⇒ 用家要自己
    #   喺 3000 行入面搵 `adv_rej=`。呢度把 `[RADAR]`／`[RADARUI]` 行攞返做即時格仔＋
    #   自動判詞，判詞根據全部寫明係邊一行。
    # 兩條刻意嘅邊界：
    #   ① 呢度**冇**任何注入他人身份（Apple 0x004C 之類）嘅入口，只提供 `adv_rej=` 呢個
    #      「硬閘有冇響」嘅證據面；繞過 `radarAdvCompanyGuard()` 唔係工具嘅功能。
    #   ② 畫面（104 px 圓盤幾何）呢度唔渲染，亦**未**鏡像去 `tools/hud_web` ⇒ 目視判詞
    #      只能用板；呢度只講得出數嘅嗰一半。
    # ==================================================================
    def build_radar_tab(self, tab):
        branch_ok = "RD" in RADAR_CMDS and "RDB" in RADAR_CMDS
        ttk.Label(tab, foreground="#555", justify="left", text=(
            "只喺 **`-radar` 映像**有意義（`HUD_GHOST_RADAR=1` 配 `HUD_DEBUG_UI=1`；命令面全部喺 `#if HUD_DEBUG_UI` 內）。\n"
            + ("⚠ 而家呢份 `src/TeslaSerial.cpp` 掃唔到 `~RD`／`~RDB` 分支 ⇒ 按鈕發落去板只會回 unknown command"
               if not branch_ok else
               "命令分支：`src/TeslaSerial.cpp` 即時掃到 "
               + "／".join(sorted(k for k in RADAR_CMDS if k in ("RD", "RDB", "RD=", "RDB=")))
               + "（唔抄清單，掃唔到就即刻講）")
            + "\n"
            "雷達唔食 raw76 欄 ⇒ 呢度所有數淨係嚟自板自己印嘅 `[RADAR]`／`[RADARUI]` 行；"
            "「幀解碼對帳」永遠冇雷達欄，兩邊唔准互推。\n"
            "⚠ 圓盤畫面（104 px）本工具唔渲染，而家亦未鏡像去 `tools/hud_web` ⇒ 版面判詞要用板；"
            "呢度得返「講得出數」嗰一半。\n"
            "⚠ burst 只切換**自家身份**（company id 0xFFFF）。冇注入他人身份嘅掣："
            "`radarAdvCompanyGuard()` 係構造性硬閘，`adv_rej=` 就係佢擋過嘅證據。"
        )).pack(anchor="w", padx=6, pady=(4, 4))

        # ---------------- 命令列 ----------------
        cf = ttk.LabelFrame(tab, text="命令（`~` 文字通道，同 raw76 幀共用串口）")
        cf.pack(fill="x", padx=6, pady=4)
        r1 = ttk.Frame(cf); r1.pack(anchor="w", pady=2)
        for label, cmd in [("武裝 ~RD=1", "~RD=1"), ("解除 ~RD=0", "~RD=0"),
                           ("取證快照 ~RD", "~RD")]:
            ttk.Button(r1, text=label, width=16,
                       command=lambda c=cmd: self._radar_send(c)).pack(side="left", padx=2)
        r1b = ttk.Frame(cf); r1b.pack(anchor="w", pady=2)
        ttk.Label(r1b, text="burst 時長 ms:").pack(side="left")
        self.radar_ms_var = tk.IntVar(value=100)
        self.radar_ms_on = tk.BooleanVar(value=False)
        ttk.Checkbutton(r1b, text="帶參（~RDB=<ms>）", variable=self.radar_ms_on,
                        command=self._radar_refresh_cmd).pack(side="left", padx=4)
        # 上限 250 係固件 `RADAR_BURST_CEIL_MS`；spin 畀到 251 就係為咗驗證「超界即拒、
        #   唔准鉗住照發」呢條口徑真係喺板上生效（工具唔代板鉗位）。
        ttk.Spinbox(r1b, from_=1, to=251, increment=50, textvariable=self.radar_ms_var,
                    width=6, command=self._radar_refresh_cmd).pack(side="left")
        self.radar_cmd_lbl = ttk.Label(r1b, foreground="#333", font=("Menlo", 10))
        self.radar_cmd_lbl.pack(side="left", padx=8)
        ttk.Button(r1b, text="發起 ~RDB", width=14,
                   command=self._radar_burst).pack(side="left", padx=2)
        ttk.Button(r1b, text="試 251（板應拒）", width=16,
                   command=lambda: self._radar_send("~RDB=251")).pack(side="left", padx=2)
        r2 = ttk.Frame(cf); r2.pack(anchor="w", pady=2)
        ttk.Button(r2, text="開閘：P＋速 0", width=16,
                   command=lambda: self._radar_park(True)).pack(side="left", padx=2)
        ttk.Button(r2, text="收閘：D＋速 30", width=16,
                   command=lambda: self._radar_park(False)).pack(side="left", padx=2)
        self.radar_gate_lbl = ttk.Label(r2, foreground="#555", text="閘：未設（默認 P＋速 0 先至開）")
        self.radar_gate_lbl.pack(side="left", padx=8)

        # ---------------- 即時格仔 ----------------
        self.radar_grid = [
            ("st", "掃描態"), ("ios", "iOS 數"), ("other", "其他數"),
            ("blips", "落屏點"), ("burst", "burst 相位"), ("prox", "PROX"),
            ("armed", "武裝"), ("on", "可見"), ("seen", "累計見過"),
            ("drop", "表滿 drop"), ("malform", "malform"),
            ("adv_rej", "硬閘 adv_rej"), ("ang10", "掃描角 0.1°"),
            ("st_u", "快照 st（數值）"),
        ]
        gf = ttk.LabelFrame(tab, text="板上講過嘅數（「—」＝該欄從未出現；唔准當 0）")
        gf.pack(fill="x", padx=6, pady=4)
        self.radar_cell_lbl = {}
        for row in range(0, len(self.radar_grid), 5):
            fr = ttk.Frame(gf); fr.pack(fill="x", padx=4, pady=1)
            for key, label in self.radar_grid[row:row + 5]:
                cell = ttk.LabelFrame(fr, text=label)
                cell.pack(side="left", padx=3, pady=1)
                lbl = ttk.Label(cell, text="—", width=9, font=("Menlo", 11), anchor="center")
                lbl.pack(fill="x", padx=3)
                self.radar_cell_lbl[key] = lbl

        lf = ttk.Frame(gf); lf.pack(fill="x", padx=4, pady=2)
        self.radar_caps_lbl = ttk.Label(lf, foreground="#333", font=("Menlo", 9),
                                        wraplength=1080, justify="left")
        self.radar_caps_lbl.pack(anchor="w")
        self.radar_adv_lbl = ttk.Label(lf, foreground="#333", font=("Menlo", 9),
                                       wraplength=1080, justify="left")
        self.radar_adv_lbl.pack(anchor="w")

        # ---------------- 判詞 ----------------
        vf = ttk.LabelFrame(tab, text="自動判詞（每條根據邊一行都寫喺度）")
        vf.pack(fill="x", padx=6, pady=4)
        self.radar_verdict = tk.Text(vf, height=7, font=("Menlo", 10), state="disabled",
                                     bg="#141418", fg="#e0e0e0", wrap="word",
                                     insertbackground="white")
        self.radar_verdict.pack(fill="x", padx=4, pady=2)

        # ---------------- 雷達行原文 ----------------
        rf = ttk.LabelFrame(tab, text="[RADAR]／[RADARUI]／cmd:~RD 原文（全行過濾，唔再靠人肉喺 3000 行度搵）")
        rf.pack(fill="both", expand=True, padx=6, pady=4)
        bfr = ttk.Frame(rf); bfr.pack(fill="x", pady=2)
        ttk.Button(bfr, text="清除", width=10, command=self._radar_clear_log).pack(side="left", padx=2)
        ttk.Button(bfr, text="去「串口取證 log」睇晒全部行", width=30,
                   command=lambda: self.nb.select(self.log_tab_frame)).pack(side="left", padx=2)
        self.radar_stat_lbl = ttk.Label(bfr, text="未連接串口", foreground="#888")
        self.radar_stat_lbl.pack(side="left", padx=8)
        inner = ttk.Frame(rf); inner.pack(fill="both", expand=True)
        self.radar_log = tk.Text(inner, height=10, font=("Menlo", 10), state="disabled",
                                 bg="#14141f", fg="#e0e0e0", wrap="none",
                                 insertbackground="white")
        sb = ttk.Scrollbar(inner, command=self.radar_log.yview)
        self.radar_log.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y")
        self.radar_log.pack(side="left", fill="both", expand=True)
        for kind, color in (("hb", "#9fd89f"), ("dump", "#8fd0ff"), ("burst_start", "#ffd479"),
                            ("burst_end", "#b8f0b8"), ("reject", "#ff6b6b"),
                            ("ready", "#c9c9ff"), ("cmd", "#d0d0d0"),
                            ("adv", "#ffe08a"), ("note", "#a0a0a0")):
            self.radar_log.tag_configure(kind, foreground=color)

        self._radar_seen = self.sender.radar_total if self.sender else 0
        self._radar_sent_at = 0.0
        self._radar_last_cmd = ""
        self._radar_ver_cache = None
        self._radar_refresh_cmd()

    def _radar_burst_cmd(self):
        """將要落線嗰條命令（同 ~MEDIA= 一樣：送之前睇清送咗乜）。"""
        if self.radar_ms_on.get():
            try:
                ms = int(self.radar_ms_var.get())
            except (tk.TclError, ValueError):
                ms = 100
            return f"~RDB={ms}"
        return "~RDB"

    def _radar_refresh_cmd(self, *_ev):
        cmd = self._radar_burst_cmd()
        if cmd == "~RDB":
            note = "默認 100 ms（板端 `RADAR_BURST_DEF_MS`）"
        elif int(cmd.split("=")[1]) > 250:
            note = "⚠ >250 ⇒ 板應該拒（唔准鉗住照發）"
        else:
            note = "顯式時長"
        try:
            self.radar_cmd_lbl.configure(text=f"{cmd}    （{note}）")
        except (AttributeError, ValueError):
            pass

    def _radar_burst(self):
        self._radar_send(self._radar_burst_cmd())

    def _radar_send(self, cmd):
        """送 `~RD*` 命令＋記低「嗰下送過」（武裝類命令板唔會回心跳行，冇呢個記低就
        分唔清『指令冇入到板』定『板收到但閘未開』）。"""
        self._radar_sent_at = time.monotonic()
        self._radar_last_cmd = cmd
        self.send_text_cmd(cmd)

    def _radar_park(self, want_park):
        """開／收泊車閘：`radarUiUpdate()` 要求 gear==P **且** speed==0 ⇒ 淨揵檔位唔夠。"""
        self.gear_var.set("P" if want_park else "D")
        spec = self.vars.get("uiSpeed")
        if spec is not None:
            spec[0].set(0 if want_park else 30)
        self.push()
        self.radar_gate_lbl.configure(
            text=("已設 P＋速 0 ⇒ 泊車閘應該開（等下一行 [RADAR] 心跳）" if want_park
                  else "已設 D＋速 30 ⇒ 泊車閘應收（之後唔准再有 [RADAR] 心跳）"),
            foreground="#333")

    def _radar_clear_log(self):
        self.radar_log.configure(state="normal")
        self.radar_log.delete("1.0", "end")
        self.radar_log.configure(state="disabled")
        if self.sender:
            self.sender.radar_lines.clear()
            self._radar_seen = self.sender.radar_total

    @staticmethod
    def _radar_set(lbl, text):
        """Label 只喺文字真係改咗先 configure（每 500 ms 無條件重設係白花 Tk 開銷）。"""
        if lbl.cget("text") != text:
            lbl.configure(text=text)

    def _radar_num(self, key):
        """板上講過嘅欄位 → int；冇值／唔係數 ⇒ None（唔准當 0，兩者判詞唔同）。"""
        raw = (self.sender.radar_live.get(key) if self.sender else None)
        try:
            return int(re.sub(r"[A-Za-z]+$", "", raw))
        except (TypeError, ValueError):
            return None

    def _radar_age(self, key):
        at = (self.sender.radar_live_at.get(key) if self.sender else None)
        return None if at is None else time.time() - at

    def _radar_verdicts(self):
        """判詞：每條都要講明根據邊一行；板冇講嘅嘅就報「未收返」，唔準猜。"""
        s = self.sender
        out = []
        if s is None:
            return [("未連接串口 ⇒ 以下全部『未收返』（呢度嘅數只信板自己講嘅行）", "#888")]
        rej = self._radar_num("adv_rej")
        if rej is None:
            out.append(("adv_rej：未收返（板從未印 [RADAR] 心跳 ⇒ 雷達未起／映像冇旗標）", "#888"))
        elif rej:
            out.append((f"⚠ adv_rej={rej}：硬閘曾擋下非自家 company id（0x004C 之類）嘅嘗試 "
                        f"⇒ 呢啲包結構上唔會上 air", "#c00"))
        else:
            out.append(("adv_rej=0：硬閘未響過（正常口徑：呢格應該恆零）", "#0a0"))
        st, end = s.radar_burst["start"], s.radar_burst["end"]
        if st > end:
            out.append((f"⚠ burst 有 {st} 次『自家身份』起、得 {end} 次「結束」行 ⇒ deadline "
                        f"未過／板未再 tick（正常：每次 ~RDB 都應該跟一條結束）", "#c00"))
        elif st:
            out.append((f"burst：{st} 起 / {st} 結束（全部已還原正常廣播；done 欄以板講嘅數為準）",
                        "#0a0"))
        else:
            out.append(("burst：本輪未發起過", "#888"))
        if s.radar_burst["reject"]:
            out.append((f"⚠ 板曾拒絕（共 {s.radar_burst['reject']} 次）：{s.radar_last_reject}", "#c00"))
        armed, on = self._radar_num("armed"), self._radar_num("on")
        hb_age = self._radar_age("st")
        if armed == 1:
            if hb_age is None or hb_age > 10.0:
                out.append(("⚠ 已武裝但 10 s 內冇 [RADAR] 心跳 ⇒ 泊車閘未開（P＋速 0＋車況鏈）"
                            "／定映像冇 HUD_GHOST_RADAR", "#e08000"))
            elif on == 0:
                out.append(("⚠ armed=1 而 on=0：盒仍 HIDDEN ⇒ 而家唔係 P＋泊定"
                            "（武裝≠可見，可見閘喺 radarUiUpdate）", "#e08000"))
            else:
                out.append((f"armed=1 on=1：雷達盤可見，心跳 {hb_age:.1f} s 前", "#0a0"))
        elif armed == 0:
            out.append(("armed=0：未武裝（~RD=1 先武裝；武裝後仍要泊車閘先至睇到）", "#888"))
        else:
            out.append(("armed／on：未收返 ⇒ 送一次 ~RD 攞 [RADARUI] 快照", "#888"))
        if self._radar_sent_at:
            gap = time.monotonic() - self._radar_sent_at
            if gap > 3.0 and s.radar_cmd_echo_at < self._radar_sent_at:
                out.append((f"⚠ 送咗 {self._radar_last_cmd}，3 s 後仍冇 [TeslaSerial] cmd: ~RD 回讀 "
                            f"⇒ 命令可能冇入到板（未接對串口／映像冇分支／`HUD_DEBUG_UI=0`）", "#e08000"))
            elif gap > 3.0:
                out.append((f"最後一次送 {self._radar_last_cmd}（{gap - 3.0:.1f} s 前），板有回讀 ✓",
                            "#888"))
        if self._radar_num("ios") == 0 and self._radar_num("other") == 0 \
                and (self._radar_num("seen") or 0) > 0:
            out.append(("見過嘢但當前 0/0 ⇒ 全部已過 RADAR_STALE_MS（雷達窗冇活潑設備）", "#888"))
        return out

    def _radar_poll(self):
        """500 ms：先推格仔＋判詞（必做），再按水位增量畫行（有新增行先碰 Text）。"""
        try:
            s = self.sender
            for key, _label in self.radar_grid:
                val = (s.radar_live.get(key) if s else None) or "—"
                if key == "adv_rej" and val != "—" and val != "0":
                    val = f"{val} !!"
                lbl = self.radar_cell_lbl[key]
                if lbl.cget("text") != val:      # write-only-on-change（本倉一貫口徑）
                    lbl.configure(text=val)
            if s:
                self._radar_set(self.radar_caps_lbl,
                                "板自報參數：" + (s.radar_caps
                                                 or "未見『觀測面就緒』行 ⇒ 雷達未起／映像冇旗標"))
                self._radar_set(self.radar_adv_lbl,
                                "自家 marker 字節（唔係空中完整負載）："
                                + (s.radar_adv_hex or "未發起過 burst"))
                self.radar_stat_lbl.configure(
                    text=f"[RADAR*] 行累計 {s.radar_total}｜buffer {len(s.radar_lines)}"
                         f"｜起={s.radar_burst['start']} 結束={s.radar_burst['end']}"
                         f"｜拒={s.radar_burst['reject']}｜tx_frames={s.tx_frames}")
                total = s.radar_total
                if total != self._radar_seen:
                    new = total - self._radar_seen
                    lines = s.radar_lines
                    self.radar_log.configure(state="normal")
                    if 0 < new <= len(lines):
                        for st, kind, text in lines[-new:]:
                            self.radar_log.insert("end", f"{st}  {text}\n", kind)
                    else:
                        self.radar_log.delete("1.0", "end")
                        for st, kind, text in lines:
                            self.radar_log.insert("end", f"{st}  {text}\n", kind)
                    shown = int(self.radar_log.index("end-1c").split(".")[0]) - 1
                    if shown > 200:
                        self.radar_log.delete("1.0", f"{shown - 150 + 1}.0")
                    self.radar_log.see("end")
                    self.radar_log.configure(state="disabled")
                    self._radar_seen = total
            else:
                self.radar_stat_lbl.configure(text="未連接串口", foreground="#888")
            rows = self._radar_verdicts()
            if self._radar_ver_cache != rows:
                self._radar_ver_cache = rows
                self.radar_verdict.configure(state="normal")
                self.radar_verdict.delete("1.0", "end")
                for i, (text, color) in enumerate(rows):
                    tag = f"v{i}"          # 逐行獨立 tag：共用一個 tag 會俾最後一色蓋晒
                    self.radar_verdict.tag_config(tag, foreground=color)
                    self.radar_verdict.insert("end", "• " + text + "\n", tag)
                self.radar_verdict.configure(state="disabled")
        except tk.TclError:
            return
        self.root.after(500, self._radar_poll)

    # ==================================================================
    # 串口取證 console
    # ------------------------------------------------------------------
    # 舊版 `_read_loop()` 只摘 [LED]／[CFG]，其餘板吐嘅行全部掉咗 ⇒ 想睇
    #   [RAW76]／[FSD86]／[S134G]／[FLUSH_SEG]／[INVCHK] 呢類取證行，一定要殺咗
    #   GUI 先開到 port（串口只認一個使用者），即「注入面」同「取證面」永遠唔能夠時
    #   喺同一個窗口。呢頁就係收呢條缺口：全行留底＋過濾＋計數＋導出。
    # tag 下拉由 `load_log_tags()` 喺 src/ 掃出（唔抄第二份清單）；佢只做建議，
    #   過濾閘係「包含先畫」，冇「唔識就丟」呢種盲點。
    # ==================================================================
    def build_log_tab(self, tab):
        ttk.Label(tab, foreground="#555", justify="left", text=(
            "板吐嘅**每一行**都留底（唔再只係 [LED]/[CFG]）；毫秒時間戳 ⇒ 幀距/節流類判詞先量到。\n"
            "過濾：空格分隔＝AND，例如 `bb=` 定 `[FSD86] 360`；崩潰行（Guru/abort/panic/download mode）標紅＋計數。"
        )).pack(anchor="w", pady=(2, 4))

        r = ttk.Frame(tab); r.pack(fill="x", padx=4)
        ttk.Label(r, text="Tag:").pack(side="left")
        self.log_tag_cb = ttk.Combobox(r, width=18, state="readonly",
                                       values=["（全部）"] + [f"[{t}]" for t in sorted(LOG_TAGS)])
        self.log_tag_cb.set("（全部）")
        self.log_tag_cb.bind("<<ComboboxSelected>>", lambda _e: self._log_redraw())
        self.log_tag_cb.pack(side="left", padx=4)
        ttk.Label(r, text="過濾:").pack(side="left", padx=(8, 0))
        self.log_filter_var = tk.StringVar()
        e = ttk.Entry(r, textvariable=self.log_filter_var, width=30)
        e.pack(side="left")
        e.bind("<KeyRelease>", lambda _ev: self._log_redraw())
        self.log_pause_var = tk.BooleanVar(value=False)
        ttk.Checkbutton(r, text="暫停刷新", variable=self.log_pause_var,
                        command=self._log_resume).pack(side="left", padx=6)
        self.log_autoscroll_var = tk.BooleanVar(value=True)
        ttk.Checkbutton(r, text="自動行到底", variable=self.log_autoscroll_var).pack(side="left")
        ttk.Button(r, text="全量重畫", width=10,
                   command=self._log_redraw).pack(side="left", padx=4)
        ttk.Button(r, text="清除", width=8, command=self._log_clear).pack(side="left")
        ttk.Button(r, text="導出（過濾後）", width=14,
                   command=self._log_export).pack(side="left", padx=4)

        self.log_stat_lbl = ttk.Label(tab, text="未連接串口", foreground="#555")
        self.log_stat_lbl.pack(anchor="w", padx=4)
        self.log_tagcount_lbl = ttk.Label(tab, text="", foreground="#333",
                                          font=("Menlo", 9), wraplength=1080, justify="left")
        self.log_tagcount_lbl.pack(anchor="w", padx=4)

        lf = ttk.Frame(tab); lf.pack(fill="both", expand=True, padx=4, pady=4)
        self.log_text = tk.Text(lf, font=("Menlo", 10), state="disabled",
                                bg="#14141f", fg="#e0e0e0", insertbackground="white",
                                wrap="none")
        sb = ttk.Scrollbar(lf, command=self.log_text.yview)
        self.log_text.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y")
        self.log_text.pack(side="left", fill="both", expand=True)
        self.log_text.tag_configure("crash", foreground="#ff5f56", background="#3a0f0f")
        self._log_shown_rows = 0

    def _log_terms(self):
        terms = []
        t = self.log_tag_cb.get()
        if t and t != "（全部）":
            terms.append(t.lower())
        terms += [w for w in self.log_filter_var.get().lower().split() if w]
        return terms

    def _log_hit(self, text, terms):
        low = text.lower()
        return all(t in low for t in terms)

    def _log_line(self, stamp, text):
        self.log_text.configure(state="normal")
        self.log_text.insert("end", f"{stamp}  {text}\n",
                             "crash" if LOG_CRASH_RE.search(text) else "normal")
        self.log_text.configure(state="disabled")

    def _log_resume(self):
        # 「暫停」期間 buffer 照收；放開時由全量重畫追返，唔靠補水水位（會漏畫）
        if not self.log_pause_var.get():
            self._log_redraw()

    def _log_redraw(self):
        s = self.sender
        self.log_text.configure(state="normal")
        self.log_text.delete("1.0", "end")
        self.log_text.configure(state="disabled")
        self._log_shown_rows = 0
        if s:
            terms = self._log_terms()
            rows = [(st, tx) for st, tx in s.log_lines if self._log_hit(tx, terms)]
            head = max(0, len(rows) - self.log_show_max)
            for st, tx in rows[head:]:
                self._log_line(st, tx)
            self._log_shown_rows = len(rows) - head
            self._log_seen = s.log_total      # 追平水位：之後只 append 新增行
            if self.log_autoscroll_var.get():
                self.log_text.see("end")
        self._log_status()

    def _log_clear(self):
        s = self.sender
        if s:
            s.log_lines.clear()
            s.log_base = s.log_total          # 清空 ⇒ 絕對序號起點推平，水位唔會錯位
            s.log_tags.clear()
            s.log_crash = 0
        self._log_seen = s.log_total if s else 0
        self._log_redraw()

    def _log_export(self):
        s = self.sender
        if not s or not s.log_lines:
            self.log_stat_lbl.configure(text="buffer 冇嘢可以導出")
            return
        fn = filedialog.asksaveasfilename(
            title="導出取證 log",
            initialdir=str(Path(__file__).resolve().parent),
            initialfile=f"hud_serial_{time.strftime('%Y%m%d_%H%M%S')}.log",
            defaultextension=".log",
            filetypes=[("log", "*.log"), ("text", "*.txt")])
        if not fn:
            return
        terms = self._log_terms()
        rows = [(st, tx) for st, tx in s.log_lines if self._log_hit(tx, terms)]
        try:
            with open(fn, "w", encoding="utf-8") as f:
                f.write(f"# TITA HUD 取證 log｜{time.strftime('%Y-%m-%d %H:%M:%S')}\n")
                f.write(f"# 過濾={' '.join(terms) if terms else '（全部）'}｜"
                        f"tx_frames={s.tx_frames}｜命中={len(rows)}/{s.log_total}\n")
                for st, tx in rows:
                    f.write(f"{st}  {tx}\n")
        except OSError as e:
            self.log_stat_lbl.configure(text=f"導出失敗：{e}")
            return
        self.log_stat_lbl.configure(text=f"已導出 {len(rows)} 行 → {fn}")

    def _log_status(self):
        s = self.sender
        if not s:
            self.log_stat_lbl.configure(text="未連接串口", foreground="#888")
            self.log_tagcount_lbl.configure(text="")
            return
        now, last = self._log_at
        total = s.log_total
        rate = (total - last) / (now - last) if now - last > 0.5 else None
        self._log_at = (time.time(), total)
        rtxt = f"{rate:5.1f} 行/秒" if rate is not None else "  --/-- 行/秒"
        self.log_stat_lbl.configure(
            text=(f"板行累計 {total}｜buffer {len(s.log_lines)}（上限 {s.log_max_lines}）｜"
                  f"顯示 {self._log_shown_rows}｜{rtxt}｜⚠ 崩潰/異常 {s.log_crash}"
                  f"｜tx_frames={s.tx_frames}"),
            foreground="#c00" if s.log_crash else "#333")
        hits = sorted(s.log_tags.items(), key=lambda kv: -kv[1])[:12]
        self.log_tagcount_lbl.configure(
            text="tag 計數：" + ("  ".join(f"[{t}]={c}" for t, c in hits) if hits else "（而家冇 [TAG] 行）"))

    def _log_poll(self):
        """250 ms 增量刷新：只喺有新增行先碰 Text（抄 _led_log_poll 嘅水位做法）。"""
        s = self.sender
        if s:
            total = s.log_total
            if total != self._log_seen and not self.log_pause_var.get():
                base = s.log_base
                new = total - self._log_seen
                if 0 < new <= len(s.log_lines) and self._log_seen >= base:
                    terms = self._log_terms()
                    lo = self._log_seen - base
                    for st, tx in s.log_lines[lo:]:
                        if self._log_hit(tx, terms):
                            self._log_line(st, tx)
                            self._log_shown_rows += 1
                    shown = int(self.log_text.index("end-1c").split(".")[0]) - 1
                    if shown > self.log_show_max + 200:
                        self.log_text.configure(state="normal")
                        self.log_text.delete("1.0", f"{shown - self.log_show_max + 1}.0")
                        self.log_text.configure(state="disabled")
                        self._log_shown_rows = self.log_show_max
                    if self.log_autoscroll_var.get():
                        self.log_text.see("end")
                else:
                    # 水位對唔上（截頭截走咗未畫嘅行）⇒ 全量重畫兜底
                    self._log_redraw()
                self._log_seen = total
            self._log_status()
        self.root.after(250, self._log_poll)

    # ==================================================================
    # raw76 幀解碼對帳（「我送咗乜」對「板讀到乜」）
    # ------------------------------------------------------------------
    # 呢個係 `unpack_frame()` 檔頭一直寫「調試/斷言用」但 GUI 從未接嗰條數。
    #   三個方向：①意圖值 vs 線上值 ⇒ 抓「超出欄寬被截位」；②線上值 vs 位表 ⇒ 抓
    #   「欄位重疊／位表漂移」（§91④ 嗰類錯位渲染，呢度喺桌面就見到，唔使上板）；
    #   ③工程單位鏡像 fw_view() ⇒ 「板會畫幾多」直接同目視／[RAW76] 對。
    # 「板實送嘅最後一幀」同「面板 → 幀」要分得清：TPMS／溫度 mux 由 Sender 逐幀覆寫，
    #   面板 dict 係「意圖」，落線嗰幀先係事實。
    # ==================================================================
    def build_frame_tab(self, tab):
        ttk.Label(tab, foreground="#555", justify="left", text=(
            "位表由 `src/Raw76Codec.cpp` 即時解析；「板實送嘅最後一幀」＝真正落線嗰 76 byte（含 TPMS/溫度 mux 覆寫）。\n"
            "口徑：截位＝意圖值超出欄寬；重疊＝兩欄食同一粒 bit（位表漂移）；固件讀到＝signed 欄已符號擴展。\n"
            "🔴＝呢一幀有異常（截位／round-trip 唔齊）；🟠＝結構上玩唔到（面板冇控件、或 codec 根本冇 vdfGet 呢欄）。"
        )).pack(anchor="w", pady=(2, 4))

        r = ttk.Frame(tab); r.pack(fill="x", padx=4)
        ttk.Button(r, text="面板 → 幀", width=12,
                   command=lambda: self._frame_inspect(False)).pack(side="left")
        ttk.Button(r, text="板實送嘅最後一幀", width=16,
                   command=lambda: self._frame_inspect(True)).pack(side="left", padx=4)
        ttk.Button(r, text="複製 hex", width=10, command=self._frame_copy_hex).pack(side="left")
        ttk.Label(r, text="  列法:").pack(side="left")
        self.fmt_view_var = tk.StringVar(value="非零＋警告")
        ttk.OptionMenu(r, self.fmt_view_var, "非零＋警告",
                       "非零＋警告", "全部欄", "只有警告/殭屍",
                       command=lambda _e: self._frame_refresh()).pack(side="left")
        ttk.Label(r, text="搜尋欄名:").pack(side="left", padx=(8, 0))
        self.fmt_search_var = tk.StringVar()
        e = ttk.Entry(r, textvariable=self.fmt_search_var, width=18)
        e.pack(side="left")
        e.bind("<KeyRelease>", lambda _ev: self._frame_refresh())

        self.fmt_hex_lbl = ttk.Label(tab, text="", font=("Menlo", 10), justify="left",
                                     foreground="#333")
        self.fmt_hex_lbl.pack(anchor="w", padx=4, pady=(4, 0))
        self.fmt_sum_lbl = ttk.Label(tab, text="", foreground="#333", font=("Menlo", 10),
                                     wraplength=1080, justify="left")
        self.fmt_sum_lbl.pack(anchor="w", padx=4)

        tf = ttk.Frame(tab); tf.pack(fill="both", expand=True, padx=4, pady=4)
        cols = ("name", "bit", "w", "sign", "want", "wire", "fw", "note")
        self.fmt_tree = ttk.Treeview(tf, columns=cols, show="headings", height=18)
        heads = {"name": ("欄名", 180, "w"), "bit": ("bit", 50, "center"),
                 "w": ("寬", 40, "center"), "sign": ("符號", 50, "center"),
                 "want": ("意圖值", 80, "center"), "wire": ("線上值", 80, "center"),
                 "fw": ("固件讀到", 120, "center"), "note": ("備註／警告", 470, "w")}
        for c, (txt, w, anchor) in heads.items():
            self.fmt_tree.heading(c, text=txt)
            self.fmt_tree.column(c, width=w, minwidth=36, anchor=anchor,
                                 stretch=(c == "note"))
        sb = ttk.Scrollbar(tf, command=self.fmt_tree.yview)
        self.fmt_tree.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y")
        self.fmt_tree.pack(side="left", fill="both", expand=True)
        self.fmt_tree.tag_configure("warn", foreground="#b00020")
        self.fmt_tree.tag_configure("dead", foreground="#a05a00")
        self.fmt_tree.tag_configure("quiet", foreground="#888")
        self._fmt_rows = []
        self._frame_inspect(False)

    def _frame_inspect(self, from_wire):
        mux = bool(self.temp["mux"])
        if from_wire:
            s = self.sender
            if not s or not s.last_wire_frame:
                self.fmt_sum_lbl.configure(
                    text="未連接／板未送過幀 ⇒ 用「面板 → 幀」（佢即時砌幀，唔使串口）")
                return
            frame = s.last_wire_frame
            want = dict(s.last_wire_state)
            mux = bool(s.temp.get("mux"))
            src = (f"來源＝板實送嘅最後一幀｜tx_frames={s.tx_frames}｜"
                   f"{max(0.0, time.time() - s.last_wire_at):.2f} s 之前")
        else:
            state = mux_temp(mux_tpms(self.collect(), self.tpms, 0), self.temp, 0)
            frame, want = pack_frame(state), state
            src = ("來源＝面板即時砌幀（frame_index=0：TPMS 輪=FL、溫度" +
                   ("輪替 idx=0 車內" if mux else "單欄 idx=%s" % state.get("tempIdx")) + "）")

        raws = decode_frame(frame)
        view = fw_view(raws, mux)
        rows, trunc = [], 0
        for name, (bit, width, signed) in sorted(FIELDS.items(), key=lambda kv: kv[1][0]):
            mask = (1 << width) - 1
            w = want.get(name)
            on_wire = raws[name]
            notes, tag, dead = [], "", False
            if w is None:
                want_s = "—"
                notes.append("⚠ 位表有呢欄、DEFAULTS／面板冇對應控件 ⇒ 永遠送 0")
                dead = True
            else:
                want_s = str(w)
                lo = -(1 << (width - 1)) if signed else 0
                hi = (1 << (width - 1)) - 1 if signed else mask
                if not lo <= w <= hi:
                    trunc += 1
                    notes.append(f"⚠ 截位：意圖 {w} 喺 {width}bit 有效區間 [{lo}..{hi}] 之外 "
                                f"⇒ 板食到 {on_wire}")
                    tag = "warn"
                if (w & mask) != unpack_frame(frame, name):
                    notes.append("⚠ round-trip 唔齊：pack→unpack 變咗 ⇒ 位表重疊／工具同映像唔配對")
                    tag = "warn"
            unit, note = view.get(name, ("", ""))
            if note:
                notes.append(note)
            if name not in FIELD_EXTRACTED:
                if not name.startswith("_reserved"):
                    notes.append("⚠ 殭屍欄：codec 冇 `vdfGet(frame, F_%s)` ⇒ 板永遠收唔到，"
                                 "呢個控件只係桌面玩具" % name)
                    dead = True
            elif not FIELD_MENTIONS.get(name):
                notes.append("（線索：除 codec 外冇其他檔出現過呢個欄名；"
                             "codec 會改名落 car.* ⇒ 唔算定案）")
            txt = " ｜ ".join(notes)
            rows.append({"name": name, "bit": bit, "w": width,
                         "sign": "有號" if signed else "", "want": want_s,
                         "wire": str(on_wire), "fw": unit, "note": txt,
                         "tag": tag or ("dead" if dead else "quiet"),
                         "zero": (w or 0) == 0 and on_wire == 0,
                         "annot": bool(txt or unit)})
        self._fmt_rows = rows
        self._frame_render(frame, src, trunc)

    def _frame_render(self, frame, src, trunc):
        lines = [f"{i:3d}  " + " ".join(f"{b:02X}" for b in frame[i:i + 16])
                 for i in range(0, len(frame), 16)]
        self.fmt_hex_lbl.configure(
            text="byte offset｜76 B payload（信封 " + ENVELOPE.hex().upper() + "）\n"
                 + "\n".join(lines))
        conflicts = len(BIT_CONFLICTS)
        warn_rows = sum(1 for r in self._fmt_rows if r["tag"] == "warn")
        dead_rows = sum(1 for r in self._fmt_rows if r["tag"] == "dead")
        detail = ""
        if BIT_CONFLICTS:
            detail = "  ⚠ " + "；".join(f"{a}/{b}@bit{c}" for a, b, c in BIT_CONFLICTS[:6])
        self.fmt_sum_lbl.configure(
            text=(f"{src}｜欄位 {len(FIELDS)} 個／bit 使用 {BITS_USED}/{BITS_TOTAL}"
                  f"｜欄位重疊/出界 {conflicts} 處｜截位 {trunc}｜🔴呢幀異常 {warn_rows}"
                  f"｜🟠結構上玩唔到 {dead_rows}（冇控件／codec 冇 vdfGet）" + detail),
            foreground="#c00" if (conflicts or warn_rows) else "#333")
        self._frame_refresh()

    def _frame_refresh(self, *_ev):
        if not hasattr(self, "fmt_tree"):
            return
        q = self.fmt_search_var.get().strip().lower()
        mode = self.fmt_view_var.get()
        self.fmt_tree.delete(*self.fmt_tree.get_children())
        for r in self._fmt_rows:
            if q and q not in r["name"].lower() and q not in r["note"].lower():
                continue
            if mode == "只有警告/殭屍":
                if r["tag"] not in ("warn", "dead"):
                    continue
            elif mode != "全部欄" and r["tag"] != "warn" and r["zero"]:
                continue
            self.fmt_tree.insert("", "end", values=(r["name"], r["bit"], r["w"], r["sign"],
                                                    r["want"], r["wire"], r["fw"], r["note"]),
                                 tags=(r["tag"],))

    def _frame_copy_hex(self):
        if not self._fmt_rows:
            return
        s = self.sender
        frame = s.last_wire_frame if s and s.last_wire_frame else b""
        if not frame:
            frame = pack_frame(mux_temp(mux_tpms(self.collect(), self.tpms, 0), self.temp, 0))
        self.root.clipboard_clear()
        self.root.clipboard_append(ENVELOPE.hex().upper() + frame.hex().upper())
        self.fmt_sum_lbl.configure(text=f"已複製 {len(ENVELOPE) + len(frame)} byte hex 到剪貼簿")

    def poll_stat(self, bound=None):
        """統計行更新。⚠ 必須行喺 Tk 主線程：之前用背景線程直接 configure/讀
        TkVar，macOS Tk 會隨機 crash／卡死。
        bound 綁緊開鏈時嘅 Sender：只認「自己嗰條鏈」— 否則 Disconnect 後 500 ms
        內速再 Connect，舊鏈見到新 sender 會續跑，每 toggle 一次疊多一條 after 鏈。"""
        s = self.sender
        if not s or (bound is not None and s is not bound):
            return
        n = s.tx_frames
        # Spinbox 俾人打字入咗唔係數嘅嘢 ⇒ TclError 會殺死成條 after 鏈（GUI 永久
        # 停喺「注入中」）；食咗佢，沿用上一個有效 Hz。
        try:
            s.rate = self.rate_var.get()
            s.auto_ts = self.ts_var.get()
            s.sim_charge_kw = self.sim_kw_var.get()   # §111 模擬充電功率（kW）
        except (tk.TclError, ValueError):
            pass
        if s.error:
            self.stat_lbl.configure(text=f"注入中止：{s.error}（串口已釋放）")
            self.root.after(500, lambda: self.poll_stat(s))
            return
        self.stat_lbl.configure(
            text=f"注入中，frames={n}（TPMS 當前輪={TPMS_WHEELS[n % 4]}）")
        self.root.after(500, lambda: self.poll_stat(s))

    # ---------------- preset ----------------
    def preset(self, name):
        base = dict(DEFAULTS)
        tpms_override = None
        if name == "charge":
            base.update(gear=1, uiSpeed=0, chargeStatus=3, chargeHoursRemaining=170,
                        uSOE=97, uiRange=391, lightingState=0)
            # §111：充電 preset 自動開 11 kW 模擬（counter 自增 ⇒ 固件 ~8 s 後差分出
            #   非零 chargingPowerKw：kW 標籤亮、彗星掃速 3000/2.1≈1.4 s/圈）。
            self.sim_kw_var.set(11.0)
        elif name == "charge_door":
            # §106 讓位仲裁：頂層外環帶（ARC_BAND 232 車門弧）可見 ⇒ 充電彗星環
            #   該幀退回 canvas 弄污路徑（提示弧永遠贏過充電環，用家紅線）。
            #   呢粒掣一鍵重現「充電中開 FL 門」，唔使手動拗五個控件。
            base.update(gear=1, uiSpeed=0, chargeStatus=3, uSOE=60,
                        uiRange=300, doorStatusFL=1, lightingState=0)
            self.sim_kw_var.set(11.0)   # §111 同上
        elif name == "drive":
            base.update(gear=4, uiSpeed=52, fusedSpeedLimit=10, uSOE=88, uiRange=350)
        elif name == "reverse":
            # 舵角欄位係 0.1°/tic ⇒ −1200 tic = −120°；倒車示範要見到彎。
            base.update(gear=2, uiSpeed=6, steeringAngle=8192 - 1200)
        elif name == "night_brake":
            base.update(gear=4, uiSpeed=30, lightingState=4, highBeamStatus=0,
                        driverBrakeApply=1, brakeLightStatus=1)
        elif name == "zero":
            base.update(gear=1, uiSpeed=0, steeringAngle=8192, accelPedalPos=0,
                        driverBrakeApply=0, brakeLightStatus=0,
                        lightingState=0, highBeamStatus=0, frontFogStatus=0,
                        rearFogStatus=0, indicatorLeft=0, indicatorRight=0,
                        hazardLightRequest=0, blindSpotRearLeft=0,
                        blindSpotRearRight=0, autopilotState=0,
                        autopilotHandsOnState=0, accState=0,
                        forwardCollisionWarning=0, laneDepartureWarning=0,
                        tcControlLightState=0, tcControlDistance=255,
                        chargeStatus=0, tpmsTellTale=0)
            for key, (_v, kind, _o, _ov) in self.vars.items():
                if kind == "bool" and key not in ("displayOn",):
                    base[key] = 0
            tpms_override = {"enabled": False}
        elif name == "ap_handson":   # AP 扶手提醒＝藍色閃圈場景
            base.update(gear=4, uiSpeed=65, autopilotState=3,
                        autopilotHandsOnState=3, accState=1, fusedSpeedLimit=10)
        elif name == "ap_exit":      # AP 將退出：最高級 hands-on 警報
            base.update(gear=4, uiSpeed=70, autopilotState=4,
                        autopilotHandsOnState=5, accState=1)
        elif name == "aeb":          # AEB 預警＝背景變紅（FCW=3）
            base.update(gear=4, uiSpeed=45, forwardCollisionWarning=3,
                        brakeLightStatus=1, autopilotState=0, accState=0)
        elif name == "tpms_fl_low":  # 胎壓警報：FL 低壓＋硬警報，其他輪正常
            base.update(tpmsTellTale=1)
            tpms_override = {"enabled": True,
                             "pressure": [72, 100, 100, 100],  # FL=1.80 bar
                             "soft": [False, False, False, False],
                             "hard": [True, False, False, False]}
        elif name == "night_lights":  # 夜行全燈
            base.update(gear=4, uiSpeed=20, displayOn=1, isDarkMode=1,
                        displayBrightness=40, lightingState=4, highBeamStatus=1,
                        frontFogStatus=1, rearFogStatus=0, ambientLightColor=0xF800,
                        brakeLightStatus=0)
        elif name == "traffic_red":  # 交通燈紅燈（D 檔，距離 50m）
            base.update(gear=4, uiSpeed=40, tcControlLightState=1, tcControlDistance=50)
        elif name == "traffic_green":  # 交通燈綠燈（D 檔，距離 30m，會觸發閃爍）
            base.update(gear=4, uiSpeed=35, tcControlLightState=2, tcControlDistance=30)

        if tpms_override is not None:
            if "pressure" in tpms_override:
                for i, v, soft, hard in self.tpms_vars:
                    v.set(tpms_override["pressure"][i])
                    soft.set(tpms_override["soft"][i])
                    hard.set(tpms_override["hard"][i])
            self.tpms_enable_var.set(tpms_override["enabled"])
            self.push_tpms()

        self._apply_state(base)


def main():
    root = tk.Tk()
    App(root)
    root.mainloop()

if __name__ == "__main__":
    main()
