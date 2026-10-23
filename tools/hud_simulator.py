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
10Hz 推送 ⇒ 檔位/車速/舵角/燈/煞車/充電/車門/安全帶/亮度/胎壓/AP 全部可調，目視驗證 UI 渲染。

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
import queue
import threading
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
# 注入節奏上下限：Spinbox 嘅 `from_/to` 同 `poll_stat()` 嘅 clamp 共用呢兩粒，
#   唔准各寫一份（打字入 3000 唔過 Spinbox 驗證 ⇒ 舊寫法只有 `max(1.0, rate)` 下限，
#   真係會以 3 kHz 餵 USB-CDC：背壓一起，讀線程同 Tk 主線程一齊執輸，取證面先變耳聾）。
INJECT_HZ_MIN, INJECT_HZ_MAX = 1.0, 20.0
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
# 定義要喺 DEFAULTS 之前（DEFAULTS 食佢）；值由 `fw_view_mirror_vs_firmware()`「舵角中心值」錨點核實。
STEER_CENTER_RAW = 8192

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
TOOLS_DIR = Path(__file__).resolve().parent   # 本檔同 `led_probe_host.cpp` 同目錄
# ⚠ 標籤最短兩粒：§157 起星場／雷達的主力取證行就係 [CS]／[BG] 兩字 tag——舊寫法
#   {2,15}（即成粒標籤最少 3 字）把佢哋兩粒構造性排除咗，V1 console 嘅 tag 下拉＋
#   逐 tag 計數對最新兩條取證鏈全盲（板上明明吐緊，計數面睇落「冇呢粒 tag」）。
# ⚠ 首粒大寫、其餘接受細寫（CamelCase 都算）：[FlightLog]／[TeslaSerial]／
#   [TeslaBleHost]／[Display]／[System]／[FreeRTOS] 六粒就係呢種寫法——舊字面類
#   [A-Z0-9_] 將成條 flash log 鏡射鏈＋BLE host 取證鏈喺下拉清單入面整個抹走（板上吐緊，
#   清單讀做「冇呢粒 tag」），同上面 {2,15} 係同一類口徑盲點，只係方向相反。
#   點解唔准首粒細寫：源碼字面量入面嘅 escaped quote 會砌出假括號
#   （HudPortal.cpp:432 嗰行 `f.opts[o]` 會俾人讀做 tag `[o]`）⇒ 首粒必須大寫先分得嘜真 tag。
TAG_RE = re.compile(r'"[^"\n]*\[\s*([A-Z][A-Za-z0-9_]{1,15})\][^"\n]*"')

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
# ⚠ 同 TAG_RE 用同一份字面類（兩字 [CS]／[BG] 同 CamelCase [FlightLog] 兩邊都要收）：
#   計數面同下拉面食兩份寬度規則就係「清單有、計數冇」或者反過嚟，自己同自己打嘅判詞
#   ——§158 收兩字 tag 嗰輪踩過一次，正則一齊改先至係嗰輪嘅收口口徑。
TAG_IN_LINE_RE = re.compile(r'\[([A-Z][A-Za-z0-9_]{1,15})\]')
# 取證 tag 計數嘅上限＋溢出桶：上限係為住 buffer 唔會因為板吐陌生字而無制限膨漲，
#   但「計唔到」絕對唔准讀做「板冇講」⇒ 逾上限嘅新 tag 一律併入呢條具名桶。
TAG_COUNT_CAP = 96
TAG_OVERFLOW_KEY = "其他(逾上限匯總)"
# 崩潰標記：呢啲行一出现就唔係「睇唔見到」而係「要即刻知」⇒ console 標紅＋計數
LOG_CRASH_RE = re.compile(
    r'Guru Meditation|abort\(\)|panic|Stack canary|__assert_func|Invalid image block|'
    r"can't boot|boot:0x0 \(DOWNLOAD|Rx timeout|download mode")
# 取證行速（行/秒）嘅最短量測窗口：低於呢個長度分母細到被 poll 抖動吃掉，讀數冇意義。
#   `_log_status()` 同 selfcheck 嗰條速率閘共用呢粒，唔准各寫一份 0.5。
LOG_RATE_MIN_WINDOW_S = 0.5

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
    欄序一改就要同步改呢度 ⇒ 呢度係**取證工具**，唔係第二份配置真相。
    ⚠ 欄序由 `cfg_line_mirror_vs_firmware()` 逐格對帳固件條 printf（§170 加咗 `chg=`、
      §175（用家「充電上限刻記 刪除」）連欄位一齊退場 ⇒ 呢度跟住拆：固件改咗格式而呢度
      冇跟，就係將「固件改格式」讀做「配置未落板」＝假紅，白食一輪枱架）。"""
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

# 固件 `hudConfigLog()` 條 printf：抽出佢嘅 key 序列（順序即判據）
# ⚠ 錨點必須係 `[CFG] src=`：HudConfig.cpp 裏頭仲有 `[CFG] clamped=`／`[CFG] save %s`
#   呢類短行，淨係「邊條 printf 含 [CFG]」會先撞到佢哋（實測撞到就係 clamped 嗰條），
#   對帳面對比嘅係完全唔同嘅一行 ⇒ 假紅。
CFG_PRINTF_RE = re.compile(r'Serial\.printf\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)', re.S)
CFG_LIT_RE = re.compile(r'"((?:[^"\\]|\\.)*)"')

def cfg_line_key_seq(line: str):
    """[CFG] 行 → key 序（同 `App._cfg_tokens` 口徑：剝 src=、只留 `k=` 嘅 k）。"""
    seq = []
    for t in line.split():
        if "=" not in t or t.startswith("src="):
            continue
        seq.append(t.split("=", 1)[0])
    return seq

def cfg_line_mirror_vs_firmware():
    """回 (對帳格數, 唔啱清單 [(欄序, 鏡像, 固件)])：逐格比 `cfg_line()` 嘅 key 序
    ⇄ `src/HudConfig.cpp` 度 `hudConfigLog()` 嘅 printf 格式序。
    ⚠ 只抽**格式字串**（%u/%d 食咗邊格係固件個人在場嘅事），正則收唔到結構 ⇒ 格數 0
      要畀 selfcheck 嗰邊當失效，唔准默默「全部通過」（照 LED／CS 兩條閘口徑）。
    讀取證面之前先設護欄：呢條閘一盲，`[CFG]` 板回讀對帳就係一整版假紅。"""
    try:
        txt = CFG_SRC.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return 0, [("讀唔到 src/HudConfig.cpp", "-", "-")]
    fmt = ""
    for m in CFG_PRINTF_RE.finditer(txt):
        joined = "".join(CFG_LIT_RE.findall(m.group(1)))
        if joined.startswith("[CFG] src="):        # hudConfigLog 嗰條，唔係 clamped/save
            fmt = joined
            break
    if not fmt:
        return 0, [("搵唔到 hudConfigLog 條 printf", "-", "-")]
    fw = cfg_line_key_seq(re.sub(r'%[-0-9.]*[usdc]', '0', fmt))
    local = cfg_line_key_seq(cfg_line(cfg_defaults()))
    bad = []
    if len(fw) != len(local):
        bad.append(("欄數", len(local), len(fw)))
    for i, (a, b) in enumerate(zip(local, fw)):
        if a != b:
            bad.append((f"第 {i + 1} 欄", a, b))
    return max(len(fw), len(local)), bad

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
#        ③ 下面呢批鏡像常數（效果 id／kPresets／chargeColor／仲裁特權）由
#           `led_mirror_vs_firmware()` 逐格對帳 `src/LedLink.h`＋`src/LedLink.cpp`
#           （見本檔 LED 鏡像對帳段）⇒ 「鏡像固件」唔再係人眼註解紀律
# ============================================================================
ZENGGE_MARKER = 0x0A
# 2026-10-24：64 → 87。E1 03 每段 4 B（`A1 h s v`），20 段 = 7 + 80 = 87 B；
#   實測 Mac 直送 96 B 幀設備收貨兼全條 140 粒目視全紅（見 tools/hud_simulator.py
#   嘅 zengge_encode_e103 註）。固件 MAX_PAYLOAD 同批改，兩邊口徑由 selfcheck 釘住。
ZENGGE_MAX_PAYLOAD = 87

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
    """RGB888 → Zengge HSV（hue 0-180 ＝ 色相度數 ÷ 2，sat/val 0-0x64）

    鏡像 `src/LedLink.h::rgbToHsv`。刻度係枱架 2026-10-19 逐格目視五點釘死：
      0x00⇒紅 0°／0x0A⇒橙 20°／0x3C⇒綠 120°／0x78⇒藍 240°／0xAA⇒桃紅 340°
    ⇒ 一條直線 `位元組 = 度數 ÷ 2`（四捨五入）。
    ⚠ 舊嘅三段線性映射（Red 0x00／Green 0x3C／Blue 0xAA）立喺「240°→0xAA」呢個錯錨上，
      h≥120° 全段送錯色（送藍出桃紅），已由上面五點否證 ⇒ 唔准返生，
      `--selfcheck` 有閘盯住固件源碼入面嗰句舊註解。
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

    hue = int(h * 0.5 + 0.5) & 0xFF   # 度數 ÷ 2，四捨五入；360° ⇒ 180
    sat = int(s * 100.0)
    val = int(v * 100.0)
    return hue, sat, val

# 枱架五點實據（hue 位元組 → 佢哋實際睇到嘅色相角度）：閘用，唔係註解。
#   對照方法：由角度砌 RGB ⇒ 食 rgb_to_hsv ⇒ 攞返 hue 位元組，逐點核。
ZENGGE_HUE_POINTS = [(0x00, 0.0), (0x0A, 20.0), (0x3C, 120.0),
                     (0x78, 240.0), (0xAA, 340.0)]

def hsv_to_rgb(deg, sat=1.0, val=1.0):
    """色相度數 → RGB888（只俾 hue 刻度閘用，唔係固件路徑）。"""
    import colorsys
    r, g, b = colorsys.hsv_to_rgb((deg % 360.0) / 360.0, sat, val)
    return int(round(r * 255)), int(round(g * 255)), int(round(b * 255))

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


# ---- 具名形色探針（鏡像 src/LedLink.cpp 嘅 encodeRgb74Solid／encodeA0Solid／
#      encodeE103Hsv／encode3B25；逐格 byte 對帳去 `tools/led_probe_host.sh`）--------
# ⚠ `0x74` 構造上只有 20 格 ⇒ 判「全帶」之前要睇實著幾長，唔准當 140 格已铺。
ZENGGE_RGB74_PIX = 20
ZENGGE_A0_MAX_SEG = (ZENGGE_MAX_PAYLOAD - 3) // 8          # 每段 8 B
ZENGGE_E103_MAX_SEG = (ZENGGE_MAX_PAYLOAD - 7) // 4        # 每段 4 B＝[0xA1 hue sat val]


def zengge_encode_rgb74(seq, r, g, b):
    """官方 0x74：`74 + 20×[R,G,B]`（Protocol/b.java:1308-1325）— 冇段數欄、冇地址。"""
    payload = bytes([0x74]) + bytes([r, g, b]) * ZENGGE_RGB74_PIX
    return zengge_encode_frame(seq, payload)


def zengge_encode_a0(seq, n, r, g, b):
    """官方 0xA0：`A0 00 n [00 <idx> R G B 00 00 FF]×n`，**idx 由 1 數起**（a.java:49-73）。"""
    if n < 1 or n > ZENGGE_A0_MAX_SEG:
        return b''
    payload = bytes([0xA0, 0x00, n])
    for i in range(1, n + 1):
        payload += bytes([0x00, i, r, g, b, 0x00, 0x00, 0xFF])
    return zengge_encode_frame(seq, payload)


def zengge_encode_e103(seq, n, hue, sat, val):
    """E1 03 逐段 HSV：`E1 03 00 n 00 00 n` ＋ n × `[0xA1, hue, sat, val]`（A1＝段標記）。

    2026-10-24 目視收口（Mac 直送、同批 byte 對帳）：
      · `[A1 00 64 64]×14` ⇒ 頭 70% 紅、尾舊色；
      · `[A1 00 64 64]×20`（96 B）⇒ 全條 140 粒紅。
    舊 3 B/段流會按 [marker,h,s,v] 旋轉讀成黑／白／紅三相；idx 擺頭／擺尾都唔係呢個形。"""
    if n < 1 or n > ZENGGE_E103_MAX_SEG:
        return b''
    payload = bytes([0xE1, 0x03, 0x00, n, 0x00, 0x00, n]) + bytes([0xA1, hue, sat, val]) * n
    return zengge_encode_frame(seq, payload)


def zengge_encode_e103_zone(seq, zone, r, g, b, brightness=100):
    """E1 03 分區色（鏡像 `LedLink.cpp::encodeE103Zone`，固件色彩主路）。

    永遠 20 段一整幀：FULL＝全條同色；LEFT＝前 10 段亮、後 10 段黑；RIGHT＝反之。
    brightness 乘落 val（0 保持 0，非 0 至少 1 —— 同固件逐字對齊）。"""
    hue, sat, val = rgb_to_hsv(r, g, b)
    bri = min(int(brightness), 100)
    scaled = val * bri // 100
    if val and scaled == 0:
        scaled = 1
    n = ZENGGE_E103_MAX_SEG
    half = n // 2
    split = zone in (ZenggeZone.LEFT, ZenggeZone.RIGHT)
    out = [0xE1, 0x03, 0x00, n, 0x00, 0x00, n]
    for i in range(n):
        lit = (not split) or (i < half if zone == ZenggeZone.LEFT else i >= half)
        out += [0xA1, hue if lit else 0, sat if lit else 0, scaled if lit else 0]
    return zengge_encode_frame(seq, bytes(out))


def zengge_encode_3b25(seq, p=0x00):
    """3B 25（12 B payload，同 param-sweep 形）。⚠ 已證＝電源翻轉，唔係「熄 effect」。"""
    payload = bytes([0x3B, 0x25, p]) + bytes(9)
    return zengge_encode_frame(seq, payload)


# —— 連線狀態文字嘅節拍（V1／V2 面板共用一份；唔准喺兩邊各抄一個常數）——
#   為什麼要工具主動問：板上 `~LED` 快照係**唯一**講得出「而家連唔連得住」嘅取證行，
#   但佢只在有人打 `~LED` 先吐。舊面板嘅「已連線」係對**最後一行 log** 做字串匹配
#   （`"Ready" in last`）⇒ 一条舊 `Ready` 就夠、後面斷咗線都照綠。呢組常數把
#   「定期問板」變成結構，唔係靠用家記得掑「快照」掣。
LED_LOG_POLL_MS = 500           # `_led_log_poll` 輪詢間隔（同一拍先畫 log、先問快照）
LED_SNAP_REQUEST_TICKS = 10     # 每 10 拍（=5 s）向板要一格 `~LED` 快照
LED_SNAP_FRESH_S = 12           # 快照老過兩格問距 ⇒ 標明「唔係而家」（唔准假綠）


def led_probe_commands():
    """`~LED` 具名探針逐條：(命令字面, 幀, 一句天花板)。GUI／取證面只用呢一份清單。

    `maxlen` 守嘅係串口嗰邊嘅硬閘（`TeslaSerial s_cmdBuf[32]` ⇒ 31 字，超長成條丟），
    唔係美觀：加長任何一條探針名或參數位都會令佢構造上發唔出。"""
    out = [("rgb=255,0,0", zengge_encode_rgb74(0, 255, 0, 0),
            "0x74 構造上只覆蓋 20/140 格"),
           ("seg=1,0,255,0", zengge_encode_a0(0, 1, 0, 255, 0),
            "0xA0 官方形·idx 由 1 起"),
           ("segv=20,60,100,100", zengge_encode_e103(0, 20, 60, 100, 100),
            "E1 03 A1 段標記·20 段＝全條 140 粒"),
           ("mode=off", zengge_encode_3b25(0, 0x00),
            "3B 25 已證係電源翻轉·要同 off 對照")]
    bad = [c for c, _f, _n in out if len("~LED=" + c) > 31]
    return out, bad


def led_probe_battery():
    """對帳電池：[(行名, 鏡像幀)]——行名係固件/鏡像兩邊嘅**唯一契約**。

    `tools/led_probe_host.cpp` 逐字印同一組名（佢只准調固件嘅 encode*()，唔准自己砌
    payload）⇒ 加一條探針要兩邊同批改，少一邊即刻紅，構造上冇「靜默少比一格」。
    超界嗰三格期望空幀：固件 `encodeFrame` 回 0、鏡像回 `b''` ⇒ 兩邊守同一個上限。"""
    a_max, e_max = ZENGGE_A0_MAX_SEG, ZENGGE_E103_MAX_SEG
    return [
        ("hsv;0,100,100,50", zengge_encode_static_hsv(0, 0, 100, 100, 50)),
        ("power23;50", zengge_encode_power_on(0, 50)),
        ("power24;-", zengge_encode_power_off(0)),
        ("rgb74;255,0,0", zengge_encode_rgb74(0, 255, 0, 0)),
        ("rgb74;0,255,0", zengge_encode_rgb74(7, 0, 255, 0)),
        ("rgb74;0,0,255", zengge_encode_rgb74(255, 0, 0, 255)),
        ("a0;1,255,0,0", zengge_encode_a0(0, 1, 255, 0, 0)),
        (f"a0;{a_max},0,0,255", zengge_encode_a0(0, a_max, 0, 0, 255)),
        (f"a0;{a_max + 1},255,255,255", zengge_encode_a0(0, a_max + 1, 255, 255, 255)),
        ("e103;1,60,100,100", zengge_encode_e103(0, 1, 60, 100, 100)),
        (f"e103;{e_max},0,100,100", zengge_encode_e103(0, e_max, 0, 100, 100)),
        (f"e103;{e_max + 1},0,100,100", zengge_encode_e103(0, e_max + 1, 0, 100, 100)),
        ("e103z;full,0,255,0,50", zengge_encode_e103_zone(0, ZenggeZone.FULL, 0, 255, 0, 50)),
        ("e103z;left,0,255,0,100", zengge_encode_e103_zone(0, ZenggeZone.LEFT, 0, 255, 0, 100)),
        ("e103z;right,0,255,0,100", zengge_encode_e103_zone(0, ZenggeZone.RIGHT, 0, 255, 0, 100)),
        ("fx;1left", zengge_encode_effect_preset(0, 1)),
        ("fx;2right", zengge_encode_effect_preset(0, 2)),
        ("fx;16full", zengge_encode_effect_preset(0, 16)),
        ("3b25;0", zengge_encode_3b25(0, 0x00)),
        ("3b25;15", zengge_encode_3b25(3, 0x0F)),
        ("color;255,0,0,50", zengge_encode_color(0, 255, 0, 0, 0x32)),
        ("color;0,96,255,50", zengge_encode_color(0, 0, 96, 255, 0x32)),
    ]


def led_probe_vs_firmware(bin_path):
    """跑**固件本體**編出嘅 host 映像，同鏡像逐 byte 對帳 ⇒ 回 (對帳格數, 唔啱清單, 行名清單)。

    呢條先至係「鏡像＝固件」嘅硬證：段①構造上唔食 Arduino ⇒ 譯得咗就睇得到實際出嘅
    byte，唔再係兩份人肉抄本。格數一齊回傳俾閘釘下限（跑唔到／掃空唔准當全綠）。"""
    import subprocess
    try:
        run = subprocess.run([bin_path], capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired) as e:
        return 0, [(f"跑唔到 {bin_path}（先執行 tools/led_probe_host.sh）", "-", repr(e))], []
    if run.returncode != 0:
        return 0, [("host 映像非零返回", run.returncode, run.stderr[-160:])], []
    fw, caps = {}, {}
    for line in run.stdout.splitlines():
        if line.startswith("CAPS="):
            for tok in line[5:].split():
                k, _, v = tok.partition(":")
                if v.isdigit():
                    caps[k] = int(v)
            continue
        name, sep, hexs = line.partition("|")
        if not sep or not name:
            continue
        try:
            fw[name] = bytes.fromhex(hexs)
        except ValueError:
            fw[name] = None            # 亂 hex ⇒ 當唔啱，唔准默默跳過
    bad = []
    rows = led_probe_battery()
    names = {n for n, _f in rows}
    for name, frame in rows:
        if name not in fw:
            bad.append((name, "鏡像有格·固件未印", "-"))
        elif fw[name] != frame:
            bad.append((name, frame.hex(), str(fw[name] and fw[name].hex())))
    for name in sorted(set(fw) - names):
        bad.append((name, "鏡像無此格", "固件多印"))
    want = {"PIX": ZENGGE_RGB74_PIX, "A0": ZENGGE_A0_MAX_SEG, "E1": ZENGGE_E103_MAX_SEG,
            "PAYLOAD": ZENGGE_MAX_PAYLOAD, "FRAME": 7 + 1 + ZENGGE_MAX_PAYLOAD + 1}
    for k, v in sorted(want.items()):
        if caps.get(k) != v:
            bad.append((f"容量常數 {k}", v, caps.get(k, "固件未報")))
    return len(rows) + len(want), bad, [n for n, f in rows]


def led_fw_func_body(cpp, name):
    """由 `src/LedLink.cpp` 攞某個 `size_t name(...)` 嘅函數體（到行首 `}` 為止）。
    搵唔到 ⇒ 回空字串（閘要見紅，唔准默默當「冇呢格所以通過」）。"""
    m = re.search(r"\nsize_t " + re.escape(name) + r"\([^)]*\)\s*\{", cpp)
    if not m:
        return ""
    end = cpp.find("\n}", m.end())
    return cpp[m.end():end if end >= 0 else len(cpp)]


def led_probe_vs_sources():
    """探針**契約面**對帳 ⇒ 回 (格數, 唔啱清單)。

    逐 byte 嗰一半歸 `tools/led_probe_host.sh`（佢譯嘅係固件本體）；呢度食嘅係
    「冇跑 host 編譯都要見紅」嗰一半，因為鏡像路最容易靜默爛喺三格：
      ① 固件段① 冇咗呢個 encoder（改名／拆檔）⇒ 鏡像照印、板上構造上送唔出；
      ② `ZENGGE_MAX_PAYLOAD` ⇄ 固件 `MAX_PAYLOAD` 兩份 87 ⇒ 容量口徑分岔（超界邊境錯判）；
      ③ host 對帳檔少咗一條探針 ⇒ 逐 byte 閘綠俾一組舊格子，新條永遠冇人對。
    再加電池自洽：超界必須空幀、0x74 必須 70 B、每段 8/4 B 嘅斜率要對。"""
    bad, n = [], 0
    try:
        hdr = (SRC_DIR / "LedLink.h").read_text(encoding="utf-8", errors="replace")
        cpp = (SRC_DIR / "LedLink.cpp").read_text(encoding="utf-8", errors="replace")
        host = (TOOLS_DIR / "led_probe_host.cpp").read_text(encoding="utf-8", errors="replace")
    except OSError as e:
        return 0, [("讀唔到 LedLink.h／LedLink.cpp／led_probe_host.cpp", "-", repr(e))]
    fw_cap = re.search(r"MAX_PAYLOAD\s*=\s*(\d+)", hdr)
    n += 1
    if fw_cap is None or int(fw_cap.group(1)) != ZENGGE_MAX_PAYLOAD:
        bad.append(("MAX_PAYLOAD", ZENGGE_MAX_PAYLOAD,
                    fw_cap.group(1) if fw_cap else "固件冇呢粒"))
    heads = {"encodeRgb74Solid": "0x74", "encodeA0Solid": "0xA0",
             "encodeE103Hsv": "0xE1", "encode3B25": "0x3B"}
    for fn, head in sorted(heads.items()):
        n += 3
        if f"size_t {fn}(" not in hdr:
            bad.append((f"{fn} 宣告", "喺 LedLink.h", "搵唔到"))
        body = led_fw_func_body(cpp, fn)
        if not body:
            bad.append((f"{fn} 定義", "喺 LedLink.cpp 段①", "搵唔到/改咗結構"))
        elif f"payload[0] = {head};" not in body:
            bad.append((f"{fn} 頭字節", head, "函數體冇呢粒"))
        if fn not in host:
            bad.append((f"host 對帳檔食 {fn}", "led_probe_host.cpp 有調用", "冇"))
    # 電池自洽（鏡像自己嗰份）：超界空幀＋固定長度＋每段斜率
    rows = dict(led_probe_battery())
    checks = [("rgb74;255,0,0", 8 + 1 + 3 * ZENGGE_RGB74_PIX + 1),
              ("a0;1,255,0,0", 20), ("e103;1,60,100,100", 20),
              (f"e103;{ZENGGE_E103_MAX_SEG},0,100,100",
               8 + 7 + 4 * ZENGGE_E103_MAX_SEG + 1),
              ("3b25;0", 21)]
    for name, want_len in checks:
        n += 1
        if len(rows.get(name, b"")) != want_len:
            bad.append((f"鏡像 {name} 幀長", want_len, len(rows.get(name, b""))))
    n += 1
    if len(rows.get(f"a0;{ZENGGE_A0_MAX_SEG + 1},255,255,255", b"x")):
        bad.append(("鏡像 a0 超界", "空幀（encodeFrame 會拒）", "照吐出幀"))
    n += 1
    if len(rows.get(f"e103;{ZENGGE_E103_MAX_SEG + 1},0,100,100", b"x")):
        bad.append(("鏡像 e103 超界", "空幀（encodeFrame 會拒）", "照吐出幀"))
    cmds, too_long = led_probe_commands()
    n += 1
    if too_long:
        bad.append(("~LED 探針 31 字上限", "≤31 字（s_cmdBuf[32]）", too_long))
    n += 1
    if len(cmds) != 4:
        bad.append(("探針條數", 4, len(cmds)))
    return n, bad


def led_probe_check_main(bin_path):
    """`--led-probe-check` 入口：印逐格結果，有錯回非零。"""
    n, bad, _names = led_probe_vs_firmware(bin_path)
    for name, frame in led_probe_battery():
        print(f"[probe] {name:26s} {len(frame):3d} B  {frame[:12].hex()}…"
              f"{'  ← 超界（期望空幀）' if not frame else ''}")
    print(f"[probe] 固件本體 ⇄ 鏡像逐 byte 對帳: {'OK' if not bad and n >= 20 else 'MISMATCH'} "
          f"格={n} {bad[:6]}")
    return 1 if bad or n < 20 else 0

def charge_led_color(soc):
    """鏡像 LedLink.h chargeColor()：FX_CHARGE_FLOW 實際送嘅色跟 SOC 分級。"""
    if soc <= 8:
        return (255, 0, 0)
    if soc <= 20:
        return (255, 255, 0)
    return (0, 255, 0)

# ============================================================================
# 鏡像 LED 表 ⇄ 固件**逐格對帳**（§162 口徑机械化：把「鏡像固件」呢類註解紀律收做
#   `--selfcheck` 一條硬閘）
# ----------------------------------------------------------------------------
# 點解要呢條：`ZenggeEffect`／`ZENGGE_PRESETS`／`charge_led_color`／`LED_ARB_PRIV` 全部
#   係固件 LED 常數嘅**第二份抄手**，而佢哋唔止係顯示——`[LED] notify:`／`~LED` 快照嘅
#   效果名、`led_test_run` 十步判詞、同 `inject_scenarios` 仲裁劇本「邊粒贏」嘅預期，
#   全部由呢批數派生 ⇒ 固件郁咗一粒而呢度冇跟，工具就指住紅嘅話橙，用家照錯嘅判詞落板
#   （錯嘅判詞比冇判詞更糟，同 §162 CS_* 嗰條紀律一樣）。
# ⚠ 正則只收「純字面量」行：表達式／變量一律唔收，收錯值就係假對帳、壞過冇對帳。
# ⚠ 覆蓋格數必須一齊回傳畀 selfcheck 釘下限：正則失效／源碼改結構 ⇒ 共同欄為零會構造性
#   假 OK（照 §158「讀取證面前先設護欄」口徑）。
# ============================================================================
LED_FX_ID_RE = re.compile(r'\bFX_([A-Z0-9_]+)\s*=\s*(\d+)')
LED_COLOR_RE = re.compile(
    r'constexpr\s+uint8_t\s+([A-Za-z]+)\s*\[\s*3\s*\]\s*=\s*\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\}')
LED_PRESET_RE = re.compile(
    r'\{\s*FX_([A-Z0-9_]+)\s*,\s*ZONE_([A-Z]+)\s*,\s*MODE_[A-Z_]+\s*,\s*color::([A-Za-z]+)\s*,\s*(\d+)\s*,\s*(true|false)\s*\}')
LED_ZONE_ID_RE = re.compile(r'\bZONE_([A-Z]+)\s*=\s*(\d+)')
LED_CHARGE_TIER_RE = re.compile(
    r'if\s*\(\s*socPercent\s*<=\s*(\d+)\s*\)\s*return\s+color::([A-Za-z]+)\s*;')
# 仲裁特權值：固件寫法係 `consider(led::FX_X, ..., 100 - N, cond)`（p 愈細愈贏）。
LED_ARB_STMT_RE = re.compile(r'consider\(\s*led::FX_([A-Z0-9_]+)\b(.*?)\);', re.S)
LED_ARB_PRIV_VALUE_RE = re.compile(r'\b100\s*-\s*(\d+)\b')
LED_ARB_TIEBREAK_RE = re.compile(r'if\s*\(\s*cond\s*&&\s*p\s*(<|<=)\s*best\.prio\s*\)')

# 工具端對仲裁特權值嘅假設（判詞本體：`inject_scenarios.py` 嘅 `led_arb` 劇本逐格講
#   「贏家係邊粒」就係食呢批數；`p < best.prio` 嘅並列「先考慮者勝」語義都要對帳）。
LED_ARB_PRIV = {
    "AEB": 85, "HARD_BRAKE": 80, "BSM_STRONG": 55, "BSM_WARN": 50,
    "DOOR_OPEN": 48, "TURN_LEFT": 45, "TURN_RIGHT": 45, "HAZARD": 42,
    "AP_EXIT": 36, "AP_WEAK": 35, "AP_CRUISE": 30, "CHARGE_FLOW": 30,
}
# 固件考慮次序（並列同 p 時「先考慮者勝」⇒ 呢份次序係判詞一部分，唔係裝飾）
LED_ARB_ORDER = ["HARD_BRAKE", "AEB", "AP_WEAK", "AP_EXIT", "BSM_STRONG", "BSM_WARN",
                 "DOOR_OPEN", "TURN_LEFT", "TURN_RIGHT", "HAZARD", "AP_CRUISE",
                 "CHARGE_FLOW"]


def led_mirror_vs_firmware():
    """回 (對帳格數, 唔啱清單 [(欄名, 鏡像值, 固件值)], 殭屍欄清單)。
    只讀 `src/LedLink.h`＋`src/LedLink.cpp`，唔連板、唔開串口。讀唔到檔 ⇒ 回 0 格，
    由 selfcheck 嗰邊嘅覆蓋下限閘住（唔准默默變「全部通過」）。"""
    bad, orphan = [], []
    try:
        hdr = (SRC_DIR / "LedLink.h").read_text(encoding="utf-8", errors="replace")
        cpp = (SRC_DIR / "LedLink.cpp").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return 0, [("讀唔到 src/LedLink.h 或 src/LedLink.cpp", "-", "-")], []

    n = 0
    # ① 效果 id（固件 `enum Effect` ⇄ `ZenggeEffect`＋`NAMES`）：呢兩份都係**解碼器**，
    #    id↔名 錯一格就係「板上講 AEB、面板顯示 AP_EXIT」。
    fw_fx = {m.group(1): int(m.group(2)) for m in LED_FX_ID_RE.finditer(hdr)}
    for name, fid in sorted(fw_fx.items()):
        attr = getattr(ZenggeEffect, name, None)
        if attr is None:
            orphan.append(f"ZenggeEffect.{name}")       # 固件有、鏡像冇 ⇒ 新效果未跟
            continue
        n += 1
        if int(attr) != fid:
            bad.append((f"FX_{name}", int(attr), fid))
    for fid, name in sorted(ZenggeEffect.NAMES.items()):
        if name not in fw_fx:
            orphan.append(f"NAMES[{fid}]={name}")       # 鏡像有、固件冇 ⇒ 殭屍效果名
            continue
        n += 1
        if fw_fx[name] != fid:
            bad.append((f"NAMES[{fid}]", name, f"FX_{name}={fw_fx[name]}"))

    # ② 顏色常量＋zone id（ZENGGE_PRESETS 嘅 rgb/zone 全靠呢兩張表換算）
    fw_color = {m.group(1): (int(m.group(2)), int(m.group(3)), int(m.group(4)))
                for m in LED_COLOR_RE.finditer(hdr)}
    fw_zone = {m.group(1): int(m.group(2)) for m in LED_ZONE_ID_RE.finditer(hdr)}

    # ③ kPresets 逐行：效果 →（區, 色）。固件行格式唔係純字面量 ⇒ 整行 skip，唔猜值。
    fw_preset = {m.group(1): (fw_zone.get(m.group(2)), fw_color.get(m.group(3)))
                 for m in LED_PRESET_RE.finditer(cpp)}
    for fx, (zid, rgb) in sorted(fw_preset.items()):
        p = ZENGGE_PRESETS.get(fw_fx.get(fx))
        if p is None or zid is None or rgb is None:
            continue          # 鏡像冇呢格／固件行引用咗未知符號 ⇒ 少比一格，唔准比錯
        n += 2
        if int(p[0]) != zid:
            bad.append((f"kPresets[{fx}].zone", int(p[0]), zid))
        if tuple(p[1]) != rgb:
            bad.append((f"kPresets[{fx}].rgb", tuple(p[1]), rgb))
    for fid in sorted(ZENGGE_PRESETS):
        nm = ZenggeEffect.NAMES.get(fid)
        if nm and nm not in fw_preset:
            orphan.append(f"ZENGGE_PRESETS[{fid}]={nm}")

    # ④ chargeColor 分級（FX_CHARGE_FLOW 實際送嘅色，面板／幀解碼雨邊都要食）
    tiers = [(int(m.group(1)), fw_color.get(m.group(2)))
             for m in LED_CHARGE_TIER_RE.finditer(hdr)]
    if tiers:
        # 逐檔取「檔內一點＋跨檔一點」：只校 tier 邊界唔夠，仲要校最後一段 fallthrough
        probes = [0]
        for i, (lim, _c) in enumerate(tiers):
            probes += [lim, lim + 1]
        for soc in sorted(set(probes)):
            want = next((c for lim, c in tiers if soc <= lim), None)
            if want is None:
                continue
            n += 1
            if charge_led_color(soc) != want:
                bad.append((f"chargeColor({soc})", charge_led_color(soc), want))

    # ⑤ 仲裁特權值＋考慮次序：逐條 consider 语句獨立切，一條句入面必須**恰好一粒**
    #    `100 - N`；0 粒（用變量）或多粒（切割失準）⇒ skip 該條，唔准錯配到隔籬嗰條。
    fw_priv, fw_order = {}, []
    for m in LED_ARB_STMT_RE.finditer(cpp):
        vals = LED_ARB_PRIV_VALUE_RE.findall(m.group(2))
        if len(vals) != 1:
            continue
        fw_priv[m.group(1)] = int(vals[0])
        fw_order.append(m.group(1))
    for fx, want in sorted(LED_ARB_PRIV.items()):
        if fx not in fw_priv:
            orphan.append(f"LED_ARB_PRIV[{fx}]")
            continue
        n += 1
        if fw_priv[fx] != want:
            bad.append((f"仲裁特權 {fx}", want, fw_priv[fx]))
    if fw_order:
        n += 1
        if fw_order != LED_ARB_ORDER:
            bad.append(("仲裁次序", tuple(LED_ARB_ORDER), tuple(fw_order)))
        # 次序只喺「並列同 p」先至有意義（严格 `<` ⇒ 先考慮者勝）；固件改做 `<=` 就flip
        #   晒啲並列判詞（例 AP_CRUISE 30 vs CHARGE_FLOW 30），所以要一齊對帳。
        tb = LED_ARB_TIEBREAK_RE.search(cpp)
        if tb is None:
            bad.append(("仲裁並列判據 p < best.prio", "<", "搵唔到/改咗結構"))
        else:
            n += 1
            if tb.group(1) != "<":
                bad.append(("仲裁並列判據", "<", tb.group(1)))
    return n, bad, orphan


# 燈帶排環／讓路嘅固件常數（src/LedLink.cpp 一齊晒喺一舊 constexpr 塊內）。
#   只食 `= 數字`，唔食算式——呢三粒係純字面量，正則食得郁；萬一固件改成算式
#   （例：`170 * 2`），讀唔到會由閘 0f 直接點名，唔會默默返一個舊值。
_LED_LINK_CONST_RE = re.compile(
    r"^[ \t]*(?:static\s+)?(?:constexpr\s+(?:const\s+)?|[ \t]*#\s*define[ \t]+)"
    r"(?:[A-Za-z_][A-Za-z0-9_]*[ \t]+)?(LED_\w+)[ \t]+=[ \t]*(\d+)\s*;", re.M)


def _led_link_consts():
    """現讀 `src/LedLink.cpp` 嘅燈帶節拍常數 → {名: int ms}。

    讀唔到一律**唔畀兜底值**：缺欄係本體，畀個「170」返去就係本閘存在嘅理由
    （抄手變第二份真相，§168④ 口徑）。有欄值但本檔冇講過嘅（LED_CONNECT_GIVEUP 呢類）
    照樣讀得到，唔使本函數識得清單——只由閘 0f 逐條點名要印喺面板嗰三粒。
    """
    try:
        txt = (SRC_DIR / "LedLink.cpp").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return {}
    return {k: int(v) for k, v in _LED_LINK_CONST_RE.findall(txt)}


_LED_PRINT_RE = re.compile(r'Serial\.print(?:f|ln)?\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)')
_LED_FMT_SPEC_RE = re.compile(r"%[-+ #0]*[\d*]*(?:hh|h|ll|l|z|t|j)?(?P<conv>[diuoxXfFeEgGAcsSpn])")

def _led_wildcard(mm):
    """一粒 `%` specifier → 佢**類型**對應嘅萬用段（唔係一律 `.+?`）。

    口徑要收窄先至有用：`retry=%u` 用 `.+?` 會連「0 ackmax=0 ms」都食落 ⇒ 兩條 cmd 行嘅
    樣板互相歧義，帳目閘（0h）就判唔到「呢格樣板其實講緊另一行」。`%u` 得数字、`%d` 帶號
    （rssi 就係呢粒）、`%02x` 得 hex、`%s` 先係任意字。"""
    c = mm.group("conv")
    if c in "di":
        return r"(?s:[-+]?\d+)"      # rssi=%d 係帶號嘅（唔准當純数字 ⇒ 樣板會食唔住自己個行）
    if c == "u":
        return r"(?s:\d+)"
    if c in "xX":
        return r"(?s:[0-9a-fA-F]+)"
    if c in "fFeEgGa":
        return r"(?s:[-+0-9.eE]+)"
    if c == "c":
        return r"(?s:.)"
    if c == "p":
        return r"(?s:0x[0-9a-fA-F]+)"
    if c == "n":
        return r"(?s:)"
    return r"(?s:.+?)"

def led_fw_evidence_patterns():
    """現讀 `src/LedLink.cpp` 全部 `[LED]` Serial 輸出 → [(格式字面, 樣板 regex)]。

    每粒 `%` 換成一粒類型對應嘅萬用段、靜態段逐字 escape 後釘死 ⇒ 板改字（例如「未讓完」
    寫成「未命中」）樣板即刻食唔住。唔用「前綴比對」係因為固件有 `[LED] %s逾 %lu ms 未讓完 → …`
    呢類**靜態文案喺中間**嘅行：前綴一律等於 `[LED] `，改字照樣綠。
    只取第一粒參數係字面嘅 `Serial.print*`；相鄰字面（快照／txgiveup 嗰類）先拼齊再拆。
    `%%`（轉義百分號）本檔暫時冇，遇到要多寫一步，唔准默默當萬用段。"""
    try:
        txt = (SRC_DIR / "LedLink.cpp").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return []
    out = []
    for m in _LED_PRINT_RE.finditer(txt):
        lit = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1)))
        if not lit.startswith("[LED]"):
            continue
        body = lit[:-2] if lit.endswith("\\n") else lit
        parts, pos = [], 0
        for mm in _LED_FMT_SPEC_RE.finditer(body):
            parts.append(re.escape(body[pos:mm.start()]))
            parts.append(_led_wildcard(mm))
            pos = mm.end()
        parts.append(re.escape(body[pos:]))
        out.append((body, re.compile("^" + "".join(parts) + "$")))
    return out


def zengge_encode_effect_preset(seq, effect_id, soc=None):
    """效果預設 → E1 03 分區色（鏡像 `encodeEffectPreset` → `encodeE103Zone`）。

    韌體（ledLinkMapSignals）行全部效果→E1 03 靜態幀，kPresets 嘅 zone **會**落幀
    （左右轉／BSM 只亮半條）；mode/timing 仍然唔落。效果亮度固定 100（唔跟螢幕光暗）。
    CHARGE_FLOW 嘅色由 chargeColor(SOC) 覆寫預設綠，要重現板實際所送請傳 soc。
    FX_OFF（0）唔係色幀：韌體行 `ledLinkStopAll()` ⇒ 鏡像返 3B 24 熄燈。"""
    if effect_id == 0:
        return zengge_encode_power_off(seq)
    p = ZENGGE_PRESETS.get(effect_id)
    if not p:
        return b''
    zone, (r, g, b) = p
    if effect_id == ZenggeEffect.CHARGE_FLOW and soc is not None:
        r, g, b = charge_led_color(soc)
    return zengge_encode_e103_zone(seq, zone, r, g, b, 100)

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

# ------------------------------------------------- 燈帶連線取證（README §25／§26）
# 呢度只解**鏈路事實**（st=／ready=／sub=／gate=／onAir=／tx／drop／retried／ack／
#   ring／gap／yield／ho／notify），唔判顏色亦唔判燈珠：docs/ZENGGE_IOTBT_PROTOCOL.md §12
#   嗰條「命令有 ack、燈珠從未顯示要求嘅顏色」屬**像素層**，一錘定音係用家手機廠商 App
#   嘅 A/B ⇒ 本工具永遠唔准拿 `notify: raw=` 嘅 echo 當「燈珠變咗色」（呢個誤讀 §12 已犯過一次）。
# ⚠ 正則逐條照 `src/LedLink.cpp` 嘅 Serial 輸出抄（錨點用函數名，唔寫行號：行號隨後續改動
#   漂移，已经食過三輪），固件改字就要跟住改；判據只准有一份，唔准喺工具度發明第二套
#   「好似連得上」嘅條件。
LED_SNAPSHOT_RE = re.compile(                       # ledLinkDebugCommand() 快照行
    r"^\[LED\] st=(\S+)\((\d+) ms\) tgt=(\S+) ready=(\d) sub=(\d) gate=(\d) "
    r"onAir=(\d) fromScan=(\d) fails=(\d+) tx=(\d+) drop=(\d+) retried=(\d+) "
    r"ack=(\d+)/(\d+) ms ring=(\d+) gap=(\d+) ms yield=(\d+) ms ho=(\d+)$")
LED_STATE_RE = re.compile(r"^\[LED\] 狀態 (\S+) → (\S+)$")          # ledSetState()
LED_CAND_RE = re.compile(r"^\[LED\] 候選燈帶: (\S+) \((\S+) rssi=(-?\d+)\)$")  # ledAdoptTarget()
LED_CONN_TRY_RE = re.compile(r"^\[LED\] 連線燈帶 (\S+)\.\.\.$")      # ledClientTick() CONNECTING
LED_BLOCK_RE = re.compile(                                          # ledClientTick() connect 計時
    r"^\[BLEBLOCK\] led_connect=(\d+)us ok=(\d) task=(\S+) core=(\d+)$")
LED_SUB_OK_RE = re.compile(r"^\[LED\] FF02 訂閱成功$")               # ledDiscoverChars()
LED_SUB_BAD_RE = re.compile(r"^\[LED\] FF02 訂閱失敗")               # ledDiscoverChars()
LED_READY_RE = re.compile(r"^\[LED\] 就緒 svc=(\S+) chr=(\S+)$")     # ledDiscoverChars()
LED_NOCHR_RE = re.compile(r"^\[LED\] 找不到")                        # ledDiscoverChars()／連線分支
LED_NOTIFY_RE = re.compile(                                          # ledNotifyCallback()
    r"^\[LED\] notify: power=(\S+) raw=([0-9a-fA-F]{2}) ([0-9a-fA-F]{2}) "
    r"([0-9a-fA-F]{2}) nled=(\d+)$")
LED_NOTIFY_UNKNOWN_RE = re.compile(r"^\[LED\] notify（未識格式 (\d+) B）")  # ledNotifyCallback()（全形括號）
LED_CREATEFAIL_RE = re.compile(r"^\[LED\] createClient 失敗")  # ledClientTick()（NimBLE 未就緒／DRAM 唔夠）
LED_CMD_RE = re.compile(r"^\[LED\] cmd: ~LED=(\S+) → (.+)$")         # ledLinkDebugCommand()
# cmd 回讀行入面嗰組簿記（`（ready=… tx=… drop=… retry=…）`）：判「入咗環但冇連線」要食
#   呢一行自己嘅 ready=，唔准食 `p.snap` 嘅ready——快照可能係幾步之前嘅，而回讀行就喺
#   嗰一刻講（呢度正正係 §25⑦「同一判據兩份真相」會踩嘅格）。
LED_CMD_ECHO_RE = re.compile(r"（ready=(\d) tx=(\d+) drop=(\d+) retry=(\d+)")


def ltx_cmd_ready(text):
    """攞 cmd 回讀行**自己**嗰粒 ready。讀唔到 ⇒ None（唔准當 0 亦唔准當 1：
    判詞面 invented 一個讀唔到嘅欄位，就等同將「我哋睇唔明」講成「板話冇連線」）。"""
    m = LED_CMD_ECHO_RE.search(text or "")
    return None if m is None else m.group(1) == "1"
LED_BADCMD_RE = re.compile(r"^\[LED\] cmd: 格式 ")                    # ledLinkDebugCommand()
LED_YIELD_RE = re.compile(r"^\[LED\] (?:車鏈空轉|車鏈優先)逾 (\d+) ms 未讓完 → 放行燈帶掃描一窗$")  # ledScanYieldRequired()
LED_GIVEUP_RE = re.compile(r"^\[LED\] 直連連續 (\d+) 次失敗 → 放低目標")   # ledClientTick()
LED_GATE_OFF_RE = re.compile(r"^\[LED\] 行車門解除")                  # ledLinkSetDriveGate()
# 新舊兩代排環嘅分水嶺：固件送出失敗時會落名講呢一行（ledDrainRing 重送滿 LED_TX_RETRY_MAX）。
LED_TXGIVEUP_RE = re.compile(r"^\[LED\] 寫入連續失敗 (\d+) 次 → 放棄呢格（(\d+) B seq=([0-9a-fA-F]{2})）"
                             r"drop=(\d+) ackmax=(\d+) ms$")
# 斷鏈作廢未送嘅幀（ledRingFlush）：呢行係「drop 升咗但冇寫失敗」嘅另一條解釋，唔准混。
LED_RINGFLUSH_RE = re.compile(r"^\[LED\] 未送 (\d+) 格作廢（(\S+?)）drop=(\d+)$")
# §186 連線等唔到射頻空檔、等滿上限後向車鏈請求收窗（ledClientTick CONNECTING）。
#   呢行係「板由始至终連唔上燈帶」嘅**唯一正面證據**：冇佢，枱架會將「無界等空檔」
#   讀做「協議錯／MAC 錯」，而實情係車況鏈（冇車都）一輪接一輪霸住 NimBLEScan 單例。
LED_HANDOVER_RE = re.compile(r"^\[LED\] 射頻空檔等咗 (\d+) ms（車鏈無聲明）→ 請求收窗 "
                             r"handover=(\d+)$")


class LedLinkProbe:
    """把板上 `[LED]`／`[BLEBLOCK]` 行攞成結構化鏈路事實＋事件計數。

    ⚠ 計數係**單調事件數**，唔係「而家嘅狀態」：狀態以 `snap`（最新 `~LED` 快照）為準，
      事件以計數為準（例：`ev["scan"]` 係「見過入 SCANNING 幾多次」）。測試序列靠「進入
      本步時嘅計數 → 而家嘅計數」嘅增量判有冇新證據，唔准拿歷史計數當本次成功。"""

    def __init__(self):
        self.snap = {}           # 最新快照欄位（st/tgt/ready/…）
        self.snap_line = ""      # 原文（貼喺判詞後面做證據）
        self.snap_at = ""
        self.snap_mono = None    # 快照到嘅一刻（monotonic）：面板要講「幾多秒前」，
                                 #   唔准把舊快照當而家——連線斷咗但快照留低係最常見嘅假綠
        self.ev = {"snap": 0, "scan": 0, "cand": 0, "conn": 0, "ok1": 0, "ok0": 0,
                   "ready": 0, "subok": 0, "subbad": 0, "nochr": 0, "notify": 0,
                   "cmd": 0, "badcmd": 0, "connfail": 0, "yield": 0, "giveup": 0, "gateoff": 0,
                   "txgiveup": 0, "ringflush": 0, "unknown_fmt": 0, "handover": 0}
        self.lines = []          # [(stamp, text)] 全部 LED 相關原文（上限 400）
        self.max_lines = 400
        self.last_block_us = None
        self.last_notify = ""
        self.last_cmd = ""
        self.last_txgiveup = ""
        self.skipped = 0         # buffer 截頭而睇唔到嘅行數（判詞要承認）

    def feed(self, stamp, text):
        m = LED_SNAPSHOT_RE.match(text)
        if m:
            k = ("st", "held_ms", "tgt", "ready", "sub", "gate", "onAir",
                 "fromScan", "fails", "tx", "drop", "retried",
                 "ack_ms", "ack_max_ms", "ring", "gap_ms", "yield_ms", "ho")
            self.snap = dict(zip(k, m.groups()))
            self.snap_line, self.snap_at = text, stamp
            self.snap_mono = time.monotonic()
            self.ev["snap"] += 1
            self._keep(stamp, text)
            return
        m = LED_STATE_RE.match(text)
        if m:
            if m.group(2) == "SCANNING":
                self.ev["scan"] += 1
        elif LED_CAND_RE.match(text):
            self.ev["cand"] += 1
        elif LED_CONN_TRY_RE.match(text):
            self.ev["conn"] += 1
        elif (b := LED_BLOCK_RE.match(text)):
            self.last_block_us = int(b.group(1))
            self.ev["ok1" if b.group(2) == "1" else "ok0"] += 1
        elif LED_SUB_OK_RE.match(text):
            self.ev["subok"] += 1
        elif LED_SUB_BAD_RE.match(text):
            self.ev["subbad"] += 1
        elif LED_READY_RE.match(text):
            self.ev["ready"] += 1
        elif LED_NOTIFY_RE.match(text):
            self.ev["notify"] += 1
            self.last_notify = text
        elif LED_NOTIFY_UNKNOWN_RE.match(text):
            self.ev["unknown_fmt"] += 1
        elif LED_CMD_RE.match(text):
            self.ev["cmd"] += 1
            self.last_cmd = text
        elif LED_BADCMD_RE.match(text):
            self.ev["badcmd"] += 1   # 拒絕行：唔准覆寫 last_cmd（⑧ 判「已入環」會食錯證）
        elif LED_YIELD_RE.match(text):
            self.ev["yield"] += 1
        elif LED_GIVEUP_RE.match(text):
            self.ev["giveup"] += 1
        elif LED_GATE_OFF_RE.match(text):
            self.ev["gateoff"] += 1
        elif LED_TXGIVEUP_RE.match(text):
            self.ev["txgiveup"] += 1     # 寫到攞唔到 ack ⇒ 呢格真係冇到控制器（舊寫法靜默吃掉）
            self.last_txgiveup = text
        elif LED_RINGFLUSH_RE.match(text):
            self.ev["ringflush"] += 1    # drop 升咗但冇寫失敗嘅另一條解釋：斷鏈作廢未送幀
        elif LED_HANDOVER_RE.match(text):
            self.ev["handover"] += 1     # §186：連線等唔到空檔、已向車鏈請求收窗（最快每 LED_CONNECT_WAIT_MAX_MS 一次）
        elif LED_CREATEFAIL_RE.match(text):
            self.ev["connfail"] += 1
        elif LED_NOCHR_RE.match(text):
            self.ev["nochr"] += 1
        if "[LED]" in text or "[BLEBLOCK]" in text:
            self._keep(stamp, text)

    def _keep(self, stamp, text):
        self.lines.append((stamp, text))
        if len(self.lines) > self.max_lines:
            del self.lines[:len(self.lines) - self.max_lines]


# ---- 〔帳目〕固件 `[LED]` 取證行 ⇄ 本檔正則（閘 0h 食）--------------------------------
# 板上每一行 `[LED]` 輸出只有兩種合法去向：
#   ① 判詞面解析 ⇒ 一粒正則 ＋ 一格「今日字面」合成樣板 ＋ 一個可觀察量（`ev` 欄或 snap）；
#   ② 明文承認「只留原文、唔解析」⇒ 喺 KEPT 度講明點解唔讀。
# 兩邊都冇嘅行＝板講緊嘅嘢判詞面構造上睇唔到，而佢會以「冇證據」嘅面孔出現（§186 加
#   「射頻空檔等咗…請求收窗」嗰手就係呢個形態：冇帳目 ⇒ 用家會將「等唔到射頻空檔」讀做
#   「協議錯／MAC 錯」）。反向都要紅：樣板食唔住任何一格固件行 ⇒ 固件已改字／已拆行。
# ⚠ 呢度係**行級**帳目（有冇人認領），欄位級對帳照舊归 0d／0f，唔准互相頂數。
LED_EVIDENCE_PARSED = [
    ("LED_STATE_RE", "[LED] 狀態 IDLE → SCANNING", "scan"),
    ("LED_CAND_RE", "[LED] 候選燈帶: IOTBTCD0 (08:65:F0:20:8C:D0 rssi=-71)", "cand"),
    ("LED_NOTIFY_UNKNOWN_RE", "[LED] notify（未識格式 12 B）: 0a 00 11 22", "unknown_fmt"),
    ("LED_NOTIFY_RE", "[LED] notify: power=on raw=0a ff 80 nled=140", "notify"),
    ("LED_SUB_OK_RE", "[LED] FF02 訂閱成功", "subok"),
    ("LED_SUB_BAD_RE", "[LED] FF02 訂閱失敗（設備可能唔接受命令）", "subbad"),
    ("LED_READY_RE", "[LED] 就緒 svc=0000FFFF-0000-1000-8000-00805F9B34FB "
                     "chr=0000FF01-0000-1000-8000-00805F9B34FB", "ready"),
    ("LED_NOCHR_RE", "[LED] 找不到 FFFF 服務", "nochr"),
    ("LED_NOCHR_RE", "[LED] 找不到 FF01 可寫特徵", "nochr"),
    ("LED_NOCHR_RE", "[LED] 找不到 FF02 通知特徵", "nochr"),
    ("LED_NOCHR_RE", "[LED] 找不到可寫特徵（不是 Zengge IOTBT 燈帶？）", "nochr"),
    ("LED_RINGFLUSH_RE", "[LED] 未送 3 格作廢（鏈斷）drop=7", "ringflush"),
    ("LED_TXGIVEUP_RE", "[LED] 寫入連續失敗 3 次 → 放棄呢格（20 B seq=0A）drop=4 ackmax=140 ms",
     "txgiveup"),
    # 561 嗰格係 `[LED] %s逾 …`：同一行兩種渲染，兩格樣板都要食（正則有交替，少一格即紅）
    ("LED_YIELD_RE", "[LED] 車鏈空轉逾 12000 ms 未讓完 → 放行燈帶掃描一窗", "yield"),
    ("LED_YIELD_RE", "[LED] 車鏈優先逾 30000 ms 未讓完 → 放行燈帶掃描一窗", "yield"),
    ("LED_CONN_TRY_RE", "[LED] 連線燈帶 08:65:F0:20:8C:D0...", "conn"),
    ("LED_CREATEFAIL_RE", "[LED] createClient 失敗（NimBLE 未就绪／內部 RAM 唔夠）", "connfail"),
    ("LED_GIVEUP_RE", "[LED] 直連連續 3 次失敗 → 放低目標（NVS 保留，等掃描重新命中）（呢集唔再自動重連）",
     "giveup"),
    ("LED_GATE_OFF_RE", "[LED] 行車門解除 → 允許掃描/重連（P 檔泊定）", "gateoff"),
    ("LED_SNAPSHOT_RE", "[LED] st=READY(1 ms) tgt=AA:BB ready=1 sub=1 gate=0 onAir=1 fromScan=1 "
                        "fails=0 tx=9 drop=1 retried=2 ack=118/140 ms ring=3 gap=40 ms yield=0 ms ho=0",
     "snap"),
    ("LED_CMD_RE", "[LED] cmd: ~LED=scan → 下一次 IDLE 強制開一窗掃描（略過讓路閘一次）", "cmd"),
    ("LED_CMD_RE", "[LED] cmd: ~LED=clr → 已刪 NVS MAC（人手明確指令先至刪）", "cmd"),
    ("LED_CMD_RE", "[LED] cmd: ~LED=ON → 已入環（ready=1 tx=9 drop=0 retry=0）", "cmd"),
    ("LED_CMD_RE", "[LED] cmd: ~LED=hsv=120,100,100,100 → 已入環（ready=1 tx=1 drop=0 retry=0 ackmax=0 ms）",
     "cmd"),
    # 四條具名形色探針共用一粒结果行字面（`ledPrintProbeSent`）⇒ 帳目只認領一格；
    #   樣板入面嗰粒「70 B」係固件自己報嘅幀長，同 0x74 對帳電池（16 格）同一個數。
    ("LED_CMD_RE", "[LED] cmd: ~LED=rgb=255,0,0 → 已入環（ready=1 tx=2 drop=0 retry=0 ackmax=119 ms）"
                   "·70 B 幀·0x74·構造上只覆蓋 20/140 格", "cmd"),
    ("LED_CMD_RE", "[LED] cmd: ~LED=mode=off → 已入環（ready=1 tx=3 drop=0 retry=0 ackmax=119 ms）"
                   "·21 B 幀·3B 25 p=00·已證係電源翻轉·要同 ~LED=off 對照", "cmd"),
    ("LED_CMD_RE", "[LED] cmd: ~LED=08:65:F0:20:8C:D0 → 釘住目標直連（下次節拍即試，射頻空閒先至連得到）",
     "cmd"),
    ("LED_BADCMD_RE", "[LED] cmd: 格式 ~LED=hsv=<0..255>,<0..100>,<0..100>[,<0..100>]，收到 '~LED=hsv='",
     "badcmd"),
    ("LED_BADCMD_RE", "[LED] cmd: 格式 ~LED=rgb=<r>,<g>,<b>｜seg=<1..10>,<r>,<g>,<b>｜"
                      "segv=<1..20>,<h>,<s>,<v>｜mode=off（r/g/b/h 0..255、s/v 0..100），"
                      "收到 '~LED=seg=11,255,255,255'", "badcmd"),
    ("LED_BADCMD_RE", "[LED] cmd: 格式 ~LED(=?|scan|clr|on|off|hsv=<h>,<s>,<v>[,<bri>]|"
                      "rgb=<r>,<g>,<b>|seg=<n>,<r>,<g>,<b>|segv=<n>,<h>,<s>,<v>|mode=off|"
                      "<xx:xx:xx:xx:xx:xx>)，收到 '~LED=xyz'", "badcmd"),
    ("LED_HANDOVER_RE", "[LED] 射頻空檔等咗 20001 ms（車鏈無聲明）→ 請求收窗 handover=1",
     "handover"),
]
LED_EVIDENCE_KEPT = [
    ("notify 太短", "[LED] notify（錨定命中但太短）", "冇欄位可讀：得返一句「唔夠長」嘅診斷"),
    ("Ready banner", "[LED] Ready — 等待燈效推送",
     "錨點由 tools/monitor_led.py 嘅 READY_TAG 食；判詞面計嘅係 就緒 svc=／snap.ready=，唔准重複計數"),
    ("NVS 記住燈帶", "[LED] NVS 記住燈帶 08:65:F0:20:8C:D0 → 直連模式",
     "目標來源已經反映喺快照 tgt=／fromScan=，呢行只係开机時嘅旁白"),
    ("Client mode enabled", "[LED] Client mode enabled (Zengge IOTBT)", "一次性啓動旁白，冇鏈路事實"),
    ("車鏈讓返射頻", "[LED] 車鏈唔再需要射頻 → 燈帶恢復掃描/重連",
     "係 carLinkWantsRadio() 翻 false 嘅旁白；實際让路證據喺 ④／`yield=`，唔准當第二份放行證據"),
]


def led_evidence_ledger_vs_firmware():
    """固件 `[LED]` 每一格輸出 ⇄ 帳目（PARSED＋KEPT）逐格對帳。

    回 `(n_fw, n_parsed, n_kept, bad[])`。紅嘅四種形態全部要落名：
      ① 固件有、帳目冇 ⇒ 判詞面睇唔到呢行（最貴嘅失效：用家讀做「板冇講」）；
      ② 樣板食唔住任何一格固件行 ⇒ 固件改咗字／拆咗行，抄手過時；
      ③ 一格固件行同時被解析同 KEPT 認領 ⇒ 第二份真相；
      ④ 樣板正則食唔住自己個樣板，或 `feed()` 未將佢路由到講明嘅可觀察量（elif 鏈順序／
         前綴撞咗 ⇒ 正則係「寫咗但永遠唔會升」嘅死欄）。"""
    fw = led_fw_evidence_patterns()
    bad = []
    claim = {}                      # fw 格號 → {認領者名}
    kind = {}                       # fw 格號 → {"parsed"|"kept"}
    for rname, sample, obs in LED_EVIDENCE_PARSED:
        hits = [i for i, (_, pat) in enumerate(fw) if pat.match(sample)]
        if len(hits) != 1:
            bad.append(f"{rname} 樣板食到 {len(hits)} 格固件行: {sample[:44]!r}")
            continue
        i = hits[0]
        claim.setdefault(i, set()).add(rname)
        kind.setdefault(i, set()).add("parsed")
        R = globals().get(rname)
        if R is None or not R.match(sample):
            bad.append(f"{rname} 食唔住自己嘅樣板: {sample[:44]!r}")
            continue
        p = LedLinkProbe()
        p.feed("t", sample)
        got = (1 if (obs == "snap" and p.snap) else p.ev.get(obs, -1))
        if got != 1:
            bad.append(f"{rname}: feed() 未路由到 ev[{obs!r}]（got={got}）⇒ 正則寫咗但唔會升")
        if not any(tx == sample for _, tx in p.lines):
            bad.append(f"{rname}: 原文未入 probe.lines（判詞冇得貼）: {sample[:32]!r}")
    for label, sample, _why in LED_EVIDENCE_KEPT:
        hits = [i for i, (_, pat) in enumerate(fw) if pat.match(sample)]
        if len(hits) != 1:
            bad.append(f"KEPT[{label}] 樣板食到 {len(hits)} 格固件行: {sample[:44]!r}")
            continue
        i = hits[0]
        claim.setdefault(i, set()).add(label)
        kind.setdefault(i, set()).add("kept")
    for i, (lit, _) in enumerate(fw):
        if i not in claim:
            bad.append(f"固件行未入帳目（判詞面睇唔到）: {lit[:52]!r}")
        elif "parsed" in kind[i] and "kept" in kind[i]:
            bad.append(f"同一格固件行有兩份真相: {lit[:52]!r} ← {sorted(claim[i])}")
    return len(fw), len(LED_EVIDENCE_PARSED), len(LED_EVIDENCE_KEPT), bad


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
    "uiSpeed": 0, "steeringAngle": STEER_CENTER_RAW,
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
    # 安全帶 5 格（`[RAW76] belt=%02X`，bit 序見 `BELT_BITS`）：舊 DEFAULTS 只有前兩粒
    #   ⇒ 後三格連「送 0」嘅登記都冇，面板永远送 belt=00。全部 0 baseline 意味
    #   「全部扣好帶」，唔係「冇數據」呢格 raw76 表達唔到，判詞要留意。
    "driverUnbuckled": 0, "passengerUnbuckled": 0,
    "rearLeftUnbuckled": 0, "rearCenterUnbuckled": 0, "rearRightUnbuckled": 0,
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
# 固件語義（codec「—— 溫度：tempIdx 多工溫度感知器」段）：`temperature`（11bit）係**單一感知器讀數**，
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

    §140b⑥ 收口（2026-10-15）：固件喺寫入端加咗 `°C ≤ 127` 閘（codec 溫度段 idx0／idx1 各一條 `if (c <= 127.0f)`），
    超界 ⇒ **唔寫、保留舊值**，所以「+181 °C 睇落 −75 °C」呢種 int8 回繞已唔係板嘅行為。
    呢度跟住改口徑：唔准再預測回繞後嘅假數（預測錯嘅判詞比冇判詞更糟）。
    """
    if not temp_valid(raw):
        return f"raw={raw} ⇒ 固件唔寫入（0／2047＝SNA）⇒ 膠囊維持舊值"
    c = temp_c(idx, raw)
    if c is None:
        return f"idx={idx} raw={raw} ⇒ 固件唔落 car 溫度模型 ⇒ 注入照送、唔上屏"
    if c > TEMP_WRITE_CEILING_C:
        return (f"idx={idx} raw={raw} ⇒ {c:+.1f}°C > {TEMP_WRITE_CEILING_C:.0f} ⇒ 固件唔寫入"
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
# —— `fw_view()` 食嘅换算／守門常量。本檔其他鏡像（LED／CFG／CS／BG）全部有逐格對帳，
#   唯獨呢批以前係散水魔術數字＋人手抄公式 ⇒ 由 `fw_view_mirror_vs_firmware()` 每粒
#   核返 `src/Raw76Codec.cpp`／`src/TeslaSerial.cpp`：固件郁咗閘值而呢度冇跟，
#   selfcheck 即刻見紅，唔會印出「板會畫 X」而板其實畫 Y（錯判詞比冇判詞更糟）。
SPEED_SNA_MAX = 510            # uiSpeed >510 ⇒ 固件唔更新 car.speed（保留舊值）
RANGE_SNA_RAW = 1023           # uiRange 0／1023 ⇒ 當無資料
SOC_MIN, SOC_MAX = 1, 100      # uSOE 收數閘（唯一權威格，唔准由 range 反推）
TPMS_RAW_EXCLUSIVE = 200       # 固件只收 raw < 200（面板上限照 TPMS_RAW_MAX=199）
TPMS_MAX_LOCATION = 3          # 2-bit location：0..3 先落 car.tpms[]
TEMP_WRITE_CEILING_C = 127.0   # §140b⑥ 表示閘：°C > 127 ⇒ 唔寫、保留舊值
LIMIT_TIC_KMH = 5              # 牌面 km/h = fused × 5
LIMIT_CLAMP_KMH = 0xFF
OVERSPEED_NUM, OVERSPEED_DEN = 11, 10   # 超速：speed >= floor(牌 × 11 / 10)
OVERSPEED_MIN_KMH = 60
TC_SNA_MIN = 254               # tcControlDistance >= 254 ⇒ SNA
CHARGE_NOW_MIN = 2             # chargeStatus >= 2 ⇒ isChargingNow
CHARGE_CODE_MAX = 5            # >5 ⇒ chargeStatusCode = 0xFF（未知碼）
CHARGE_CODE_UNKNOWN = 0xFF
CHARGE_CODE_STOP = 5           # chargeStatusCode == 5 ⇒「CHARGE STOPPED」：固件即刻歸零＋拆錨
POWER_KW_DIV = 1e6             # kW = V_raw × A_raw / 1e6
ACCEL_PER_G = 30               # raw / 30 ≈ G（codec 盲點破解段）
MOTOR_POWER_OFFSET = 1024      # kW = raw − 1024（靜止實證）
MOTOR_TORQUE_OFFSET = 4096     # Nm = raw − 4096（靜止實證）
BRAKE_TEMP_OFFSET = 40         # °C = raw − 40（靜止 raw 70 ⇒ 30 °C）
TZ_OFFSET_MIN = 480            # UTC+8：只影響 car.hour/minute/second

def _mph_to_km(raw: int) -> int:
    return (int(raw) * MPH_TO_KM + 500_000) // 1_000_000


def charge_power_live(cs: int, usoe: int) -> bool:
    """固件 §111 差分閘嘅鏡像：邊啲 `chargeStatus` 落嘅 Wh 先至會變成板上 `kw`。
    真相喺 `Raw76Codec.cpp` 嗰句「未插／完成／停止 ⇒ 歸零＋拆錨」，由
    `fw_view_mirror_vs_firmware()` 逐格對帳（`CHARGE_CODE_STOP` 就係由嗰度抽出）。
    ⚠ 舊寫法喺注入側硬鉗 `2 <= cs <= 3`，把固件**會計數**嘅 cs=4／6／7 當做冇充電
      ⇒ 面板掟 11 kW 落去、板上差分永遠 `kw=0`（§170「`tail=` 必須跟 `kw=` 單調爬」
      喺呢啲狀態構造上量唔到）；反过来 cs=2..3 而 SOC≥100 時固件已當 COMPLETE 歸零，
      counter 照升只係餵緊一筆板上食唔到嘅數。"""
    if cs < CHARGE_NOW_MIN or cs == CHARGE_CODE_STOP:
        return False
    return usoe < SOC_MAX          # chargeComplete ⇒ 歸零＋拆錨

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

# ============================================================================
# 安全帶 5 格（raw76 bit264-268）⇒ 固件 `snap.seatbeltBits` → `[RAW76] belt=%02X`（§126④）
# ----------------------------------------------------------------------------
# bit 序**由固件源文派生**，唔准喺呢度抄一份「bit0 係駕駛」：規則同 `load_fields()`
# 食 RAW76_FIELDS 一樣——固件改次序（或改名）就自動跟，跟唔到（解唔出 5 格）就喺
# selfcheck 見紅。之前呢 5 格喺枱架**構造上永遠送 00**：DEFAULTS 只有前兩粒、
# 而嗰兩粒連控件都冇 ⇒ `belt=` 嗰欄任何時候都讀 0，用家根本測唔到「有人扣帶／
# 未扣」呢條喚醒判詞嘅輸入面（§126④ 明言要實車證實語義，枱架先要送得出數）。
# ============================================================================
BELT_LABELS = {  # 欄名 → 面板短標籤（按欄名配，唔按 bit 序 ⇒ 固件轉序都唔會配錯字）
    "driverUnbuckled": "駕駛",
    "passengerUnbuckled": "副駕",
    "rearLeftUnbuckled": "後左",
    "rearCenterUnbuckled": "後中",
    "rearRightUnbuckled": "後右",
}


def load_seatbelt_bits():
    """回 [(欄名, bit 序)]，由 `snap.seatbeltBits = ...` 嗰段砌 bitmask 嘅式子抽出。
    解唔到 ⇒ 回空清單，由 selfcheck 嗰邊見紅（唔准默默當「冇呢欄」）。"""
    txt = (SRC_DIR / "Raw76Codec.cpp").read_text(encoding="utf-8", errors="replace")
    m = re.search(r"snap\.seatbeltBits\s*=\s*([^;]+);", txt, re.S)
    if not m:
        return []
    return [(n, int(s or 0)) for n, s in
            re.findall(r"F_(\w+)\)\s*\)?\s*(?:<<\s*(\d+))?", m.group(1))]


BELT_BITS = load_seatbelt_bits()
BELT_FIELD_BY_BIT = {b: n for n, b in BELT_BITS}

def fw_view(raw: dict, temp_mux: bool = False) -> dict:
    """raw: 由幀解碼出嘅欄值（signed 欄已符號擴展）。回 name -> (顯示值, 備註)。"""
    v = {}
    spd = raw.get("uiSpeed", 0)
    mph = bool(raw.get("distanceUnits", 0))
    # 車速（codec「—— 車速：官方 9-bit」段）：≤510 先收；distanceUnits 置位 ⇒ raw 係英里
    speed_km = _mph_to_km(spd) if mph else spd
    if spd > SPEED_SNA_MAX:
        v["uiSpeed"] = (str(spd), "511+＝SNA ⇒ 固件唔更新 car.speed（維持舊值）")
    else:
        v["uiSpeed"] = (f"{speed_km} km/h", "mph 旗置位 ⇒ 固件 ×1.609344 轉 km/h"
                        if mph else "km/h 直通")
    # 檔位（codec「—— 檔位」段）＋物理仲裁
    #   ⚠ car.gear 嘅**唯一**寫入者係 codec 嗰條 `P＋速>0 ⇒ D`；檔位段註明「唔做 isHold
    #   覆寫」。TeslaSerial 嗰兩條 OVR-SPEED／OVR-HOLD 只填 `decision_basis`（= `[Tesla]`
    #   行嘅 `Basis=` 字串欄），構造上改唔到 car.gear ⇒ hold=1＋速 0 板仍係 P。
    #   呢條分別唔講清，取證面會將「Basis 印 OVR-HOLD」讀做「檔位變咗 D」（判詞錯）。
    g = GEAR_NAME.get(raw.get("gear", 1), "P?")
    if g == "P" and speed_km > 0:
        v["gear"] = ("D", "⚠ 固件仲裁：P＋車速>0 ⇒ 修正做 D（Raw76Codec「—— 檔位」段，car.gear 唯一寫入者）")
    else:
        v["gear"] = (g, "1P/2R/3N/4D；0/5/6/7 ⇒ 落 P"
                        + ("｜hold=1＋速 0 ⇒ car.gear 照係 P；`[Tesla]` 行 Basis=OVR-HOLD 只係诊断字符串"
                           if raw.get("vehicleHoldTelltaleOn") else ""))
    # 時鐘（codec「—— 時間：raw76 只有 Unix 秒」段，tz 預設 UTC+8）
    ts = raw.get("timeStamp", 0)
    if ts:
        v["timeStamp"] = (time.strftime("%H:%M:%S", time.gmtime(ts + TZ_OFFSET_MIN * 60)),
                          f"解碼用 UTC+8（Raw76Codec s_tz_offset_minutes={TZ_OFFSET_MIN}）")
    else:
        v["timeStamp"] = ("0", "0 ⇒ 固件唔更新 car.hour/minute/second")
    # 轉向（codec「—— 轉向」段：raw−8192，0.1°/tic → 度；光毯另有一層 clamp）
    st01 = raw.get("steeringAngle", STEER_CENTER_RAW) - STEER_CENTER_RAW
    deg = lroundf(st01 / 10.0)
    note = "光毯用呢個度數：曲率分母 FSD_PRACTICAL_LOCK_DEG 260°／訊號衛生閘 FSD_STEER_CEIL_DEG ±360°（NaviUI.cpp 兩粒 #define，clamp 喺 updateFsdGeometry）"
    if abs(deg) > 360:
        note = f"⚠ |{deg}°| > 360 ⇒ 光毯俾 FSD_STEER_CEIL_DEG 閘住，只有數字跟住變"
    v["steeringAngle"] = (f"{deg}°", note)
    # SoC／續航（codec「—— SoC」＋「—— 續航」兩段）
    soc = raw.get("uSOE", 0)
    v["uSOE"] = (str(soc), "OK" if SOC_MIN <= soc <= SOC_MAX
                 else f"⚠ 固件只收 {SOC_MIN}..{SOC_MAX} ⇒ 呢格唔落 batterySoc")
    rng = raw.get("uiRange", 0)
    v["uiRange"] = (f"{_mph_to_km(rng)} km" if 0 < rng != RANGE_SNA_RAW else str(rng),
                    "raw 係英里 ⇒ 固件 ×1.609344" if 0 < rng != RANGE_SNA_RAW
                    else f"0／{RANGE_SNA_RAW}(SNA) ⇒ 保留舊值")
    # 燈（codec「—— 轉向：indicator」＋「—— 大燈：lightingState」兩段）
    for k, lbl in (("indicatorLeft", "左"), ("indicatorRight", "右")):
        r = raw.get(k, 0)
        v[k] = (str(r), f"{lbl}燈：固件只当 ==2 係亮（1＝暗階段，唔入 isTurn*）")
    v["lightingState"] = (str(raw.get("lightingState", 0)),
                          "==4 ⇒ isLowBeam" if raw.get("lightingState") == 4 else "近光要 ==4")
    v["highBeamStatus"] = (str(raw.get("highBeamStatus", 0)), "==1 ⇒ isHighBeam")
    v["frontFogStatus"] = (str(raw.get("frontFogStatus", 0)), "==1 ⇒ isFogLight ⇒ 夜間亮度判據")
    ls = raw.get("lightSwitch", 0)
    v["lightSwitch"] = (str(ls), {0: "AUTO", 1: "ON", 2: "PARKING", 3: "OFF", 4: "SNA"}.get(ls, "?"))
    # 顯示（codec「—— 車機螢幕同步」＋「—— 車機主題／日夜旗」兩段）
    v["displayBrightness"] = (str(raw.get("displayBrightness", 0)),
                               "7bit ⇒ 0..127（127=最光）")
    v["isDarkMode"] = (str(raw.get("isDarkMode", 0)), "§93 夜間亮度判據（車燈 OR isDarkMode）")
    v["isSunUp"] = (str(raw.get("isSunUp", 0)), "⚠ 語義未經實車證實 ⇒ 只准取證，唔准入決策")
    # HOLD（codec「—— HOLD」段）
    hold = raw.get("vehicleHoldTelltaleOn", 0)
    v["vehicleHoldTelltaleOn"] = (str(hold),
                                  "⚠ 車速>0 ⇒ 固件強制 isHold=false（codec「—— HOLD」段）"
                                  if hold and speed_km > 0
                                  else "§173：HOLD 顯示已整體退場 ⇒ `isHold` 只留數據模型＋取證欄"
                                       "（`[UI] hold=`／`[RAW76] hold=`），渲染層構造上冇消費者"
                                       "｜⚠ 唔准再按「板有冇畫 HOLD 大字」判好壞（舊判詞已隨 §173 作廢）")
    # 安全帶（codec `snap.seatbeltBits` 段 → `[RAW76] belt=%02X`，§126④）
    #   bit 序由 `BELT_BITS`（讀固件源文）講，呢度只寫判詞：1＝未扣、只准取證。
    for belt_name, belt_bit in BELT_BITS:
        bv = raw.get(belt_name, 0)
        v[belt_name] = (str(bv),
                        f"安全帶 bit{belt_bit}（1＝未扣）⇒ 佢對 `[RAW76] belt=` 嘅貢獻 = {1 << belt_bit}"
                        "（全 5 格位或）｜⚠ 語義未經實車證實 ⇒ 只准取證、唔准入任何決策（§126④）")
    # 限速／超速（codec「—— 限速牌＋超速」段）
    fl = raw.get("fusedSpeedLimit", 0)
    v["fusedSpeedLimit"] = (f"{min(fl * LIMIT_TIC_KMH, LIMIT_CLAMP_KMH)} km/h" if fl else "0",
                            f"牌面 = raw×{LIMIT_TIC_KMH}，clamp 0xFF；超速 = speed≥"
                            f"floor(牌×{OVERSPEED_NUM}/{OVERSPEED_DEN}) 且 ≥{OVERSPEED_MIN_KMH}")
    # 交通燈（codec「—— 交通燈控制」段）
    td = raw.get("tcControlDistance", 255)
    v["tcControlDistance"] = (str(td), f"≥{TC_SNA_MIN}＝SNA ⇒ 有舊值就保留（避免閃爍）"
                              if td >= TC_SNA_MIN else "m")
    # 充電（codec「—— 充電：官方 BMS_uiChargeStatus」段）
    cs = raw.get("chargeStatus", 0)
    v["chargeStatus"] = (str(cs), f"isChargingNow={cs >= CHARGE_NOW_MIN}"
                         + (f"；chargeComplete=1（SOC≥{SOC_MAX} 且 ≥{CHARGE_NOW_MIN}）"
                            if cs >= CHARGE_NOW_MIN and soc >= SOC_MAX else "")
                         # §111 差分閘（`charge_power_live()` 同一條式）：唔收 ⇒「模擬充電
                         #   功率 kW」餵幾多都係板上 `kw=0`，唔好當渲染壞。
                         + f"｜Δ→kw 差分閘={'收' if charge_power_live(cs, soc) else '唔收'}"
                         # 訊號衛生閘（codec `chargeStatusCode = (cs<=5)? cs : 0xFF`）：
                         #   滑桿畀到 0..7（欄寬 3 bit）⇒ 6/7 落板係「未知碼」，唔係另一種充電態。
                         + (f"｜⚠ cs>{CHARGE_CODE_MAX} ⇒ 固件 chargeStatusCode=0xFF（未知）：充電版面照入場"
                            "（判準食 isChargingNow），但食 code 嘅文字判據（COMPLETE／STOPPED）"
                            "構造上命中唔到" if cs > CHARGE_CODE_MAX else ""))
    v["chargeHoursRemaining"] = (str(raw.get("chargeHoursRemaining", 0)),
                                 "欄名係歷史誤名 ⇒ 固件當**分鐘**用（chargeRemainMin）")
    kw = (raw.get("battVoltage", 0) * raw.get("smoothBattCurrent", 0)) / POWER_KW_DIV
    v["battVoltage"] = (str(raw.get("battVoltage", 0)),
                        f"powerKw = V_raw×A_raw/1e6 = {kw:+.1f} kW（codec「—— 功率」段）"
                        f"｜驅動量程 {'135' if raw.get('drivetrainType') else '108'} kW")
    # 溫度（codec「—— 溫度：tempIdx 多工」段 ＋ §140b⑥ 「°C ≤ 127 先寫入」閘）
    idx, traw = raw.get("tempIdx", 0), raw.get("temperature", 0)
    c = temp_c(idx, traw)
    v["temperature"] = (f"{c:+.1f}°C" if c is not None else "無效", temp_line(idx, traw))
    v["tempIdx"] = (str(idx), "0=車內 raw/10−40、1=車外 raw/2−40；2/3/6 唔落 car 模型"
                    + ("｜車內/車外 輪替 mux 已開 ⇒ 呢兩格由 Sender 逐幀覆寫，人手 slider 唔生效"
                       if temp_mux else ""))
    v["brakeTemp"] = (f"{raw.get('brakeTemp', 0) - BRAKE_TEMP_OFFSET}°C",
                      f"°C=raw−{BRAKE_TEMP_OFFSET}（靜止 raw=70 ⇒ 30°C，codec 盲點破解段實證）")
    # 胎壓（codec「—— 胎壓：每幀一輪 mux」段；收數閘 `s.tpmsLocation <= 3`）
    p = raw.get("tpmsPressure", 0)
    loc = raw.get("TPMSLocation", 0)
    bar = p * TPMS_BAR_PER_RAW
    v["tpmsPressure"] = (f"{bar:.2f} bar" if 0 < p < TPMS_RAW_EXCLUSIVE else str(p),
                         f"輪={TPMS_WHEELS[loc]}｜0<raw<200 先收，×0.025 bar"
                         if loc <= TPMS_MAX_LOCATION else "⚠ location>3 ⇒ 固件唔收")
    # G-Force／電機（codec 盲點破解段註解）
    # ⚠ 兩段唔同判詞：G 兩格係 raw76 **協議欄位**（注入照送、解碼帳照計），但 §184 起
    #   固件冇任何 G 視覺載體（HUD_AERO_GYRO 姿態環連檔拆走）；電機四格則一直係
    #   `HUD_AUX_BADGES=0` 嗰段「注入照送、唔上屏」。
    for k in ("accelLongitudinal", "accelLateral"):
        v[k] = (f"{raw.get(k, 0) / ACCEL_PER_G:+.2f} G",
                f"raw/{ACCEL_PER_G} ≈ G ⇒ §184 起呢兩格喺固件**冇載體**（姿態環已連檔刪走，"
                "舊 GMeter「要食變化率先觸發」口徑已 §148 隨球標退場）；欄位照屬協議帳")
    for k, off, unit in (("frontPower", MOTOR_POWER_OFFSET, "kW"),
                         ("rearPower", MOTOR_POWER_OFFSET, "kW"),
                         ("frontTorque", MOTOR_TORQUE_OFFSET, "Nm"),
                         ("rearTorque", MOTOR_TORQUE_OFFSET, "Nm")):
        v[k] = (f"{raw.get(k, 0) - off} {unit}", "⚠ HUD_AUX_BADGES=0：注入照送、唔上屏")
    # 能量／里程
    v["kwhChargeTotal"] = (f"{raw.get('kwhChargeTotal', 0)} Wh",
                           "§111 充電功率由呢個累計計 ≥8 s 窗口差分 ⇒ 要揞 sim kW 先有 kW 讀數")
    v["odometer"] = (f"{raw.get('odometer', 0)} km", "raw 直通")
    v["vehicleHeading"] = (f"{raw.get('vehicleHeading', 0)}°",
                           "0=北、90=西（§117⑦ 實車證逆時針；板上渲染取負做水平鏡像）"
                           "｜⚠ codec「—— 羅盤方位」段檔註仍寫 90=正東 ⇒ 兩份口徑未收口，"
                           "呢格只准取證唔准入決策")
    v["sentryModeState"] = (str(raw.get("sentryModeState", 0)),
                            "⚠ 只證 0=關／1=武裝；其餘語義未定案 ⇒ 渲染閘未接")
    return v


# ============================================================================
# `fw_view()` ⇄ 固件源文 逐格對帳（照 `led_mirror_vs_firmware()` 口徑）
# ----------------------------------------------------------------------------
# 點解要呢條閘：`fw_view()` 係「幀解碼對帳」分頁嘅「固件讀到」欄，V2 面板同
#   `inject_scenarios.py` 嘅判詞都食同一份换算。呢批數字以前靠人眼跟固件 ⇒ 固件郁咗
#   一粒閘值（510／1023／0xFF／127／8192…）而工具冇跟，面板就印出一個「好似真」嘅
#   預期數而板畫另一個數（§170 `chg=` 踩過嘅正正係呢類）。
# 口徑：正則食唔到 ⇒ 當漂移報錯，唔准默默跳過變「全部通過」（同 §158 覆蓋下限護欄）。
# 錨點一律用式子／段名，唔抄行號（行號隨後續改動漂移，§163⑤ 已食過三輪）。
# ============================================================================
FWV_CODEC = "Raw76Codec.cpp"
FWV_TESLA = "TeslaSerial.cpp"
FWV_NAVIUI = "NaviUI.cpp"

# (標籤, 源檔, 正則, [(鏡像常數名, 捕獲序號)…], 必須命中幀數)
#   捕獲清單空＝只校「呢條式喺度」（守門／仲裁類，冇數字可對）。
FWV_ANCHORS = (
    ("車速 SNA 上界", FWV_CODEC, r"if \(s\.uiSpeed <= (\d+)\)",
     [("SPEED_SNA_MAX", 1)], 1),
    ("續航 SNA", FWV_CODEC, r"s\.uiRangeRaw != (\d+)u",
     [("RANGE_SNA_RAW", 1)], 1),
    ("SoC 收數閘", FWV_CODEC, r"if \(s\.uSOE >= (\d+) && s\.uSOE <= (\d+)\)",
     [("SOC_MIN", 1), ("SOC_MAX", 2)], 1),
    ("舵角中心值", FWV_CODEC, r"F_steeringAngle\) - (\d+)u",
     [("STEER_CENTER_RAW", 1)], 1),
    ("牌面 tic", FWV_CODEC, r"s\.fusedSpeedLimit\) \* (\d+)u",
     [("LIMIT_TIC_KMH", 1)], 1),
    ("牌面 clamp", FWV_CODEC, r"\(limitKmh > (0x[0-9A-Fa-f]+)u\)",
     [("LIMIT_CLAMP_KMH", 1)], 1),
    ("超速係數／分母", FWV_CODEC, r"limitKmh \* (\d+)u\) / (\d+)u",
     [("OVERSPEED_NUM", 1), ("OVERSPEED_DEN", 2)], 1),
    ("超速下界", FWV_CODEC, r"car\.speed >= (\d+)\)",
     [("OVERSPEED_MIN_KMH", 1)], 1),
    ("交通燈 SNA", FWV_CODEC, r"if \(s\.tcControlDistance < (\d+)\)",
     [("TC_SNA_MIN", 1)], 1),
    ("充電 code 上限／未知碼", FWV_CODEC,
     r"s\.chargeStatus <= (\d+)\) \? s\.chargeStatus : (0x[0-9A-Fa-f]+)",
     [("CHARGE_CODE_MAX", 1), ("CHARGE_CODE_UNKNOWN", 2)], 1),
    ("isChargingNow 閘", FWV_CODEC, r"car\.isChargingNow\s*=\s*\(s\.chargeStatus >= (\d+)\)",
     [("CHARGE_NOW_MIN", 1)], 1),
    ("chargeComplete 閘（SOC 上界）", FWV_CODEC,
     r"car\.chargeComplete\s*=\s*\(s\.chargeStatus >= \d+ && s\.uSOE >= (\d+)\)",
     [("SOC_MAX", 1)], 1),
    ("充電差分歸零閘（未插／完成／停止 ⇒ kw=0）", FWV_CODEC,
     r"if \(!car\.isChargingNow \|\| car\.chargeComplete \|\| "
     r"car\.chargeStatusCode == (\d+)u\)",
     [("CHARGE_CODE_STOP", 1)], 1),
    ("充電餘時欄接駁（欄名誤名實證）", FWV_CODEC,
     r"car\.chargeRemainMin\s*=\s*s\.chargeHoursRemaining;", [], 1),
    ("功率分母", FWV_CODEC, r"\)\ / (1e\d+)f;", [("POWER_KW_DIV", 1)], 1),
    ("TPMS raw -exclusive 上界", FWV_CODEC, r"s\.tpmsPressureRaw < (\d+) &&",
     [("TPMS_RAW_EXCLUSIVE", 1)], 1),
    ("TPMS bar／raw", FWV_CODEC, r"s\.tpmsPressureRaw\) \* (0\.\d+)f",
     [("TPMS_BAR_PER_RAW", 1)], 1),
    ("溫度 SNA", FWV_CODEC, r"s\.temperatureRaw != (\d+)u",
     [("TEMP_RAW_SNA", 1)], 1),
    ("G 刻度（註解錨點）", FWV_CODEC, r"除以常數 (\d+)", [("ACCEL_PER_G", 1)], 1),
    ("電機功率偏移（註解錨點）", FWV_CODEC, r"kW = raw - (\d+)",
     [("MOTOR_POWER_OFFSET", 1)], 1),
    ("電機扭力偏移（註解錨點）", FWV_CODEC, r"Nm = raw - (\d+)",
     [("MOTOR_TORQUE_OFFSET", 1)], 1),
    ("brakeTemp 偏移（註解錨點）", FWV_CODEC, r"°C = raw - (\d+)",
     [("BRAKE_TEMP_OFFSET", 1)], 1),
    ("tz 偏移分鐘", FWV_CODEC, r"s_tz_offset_minutes = (\d+);",
     [("TZ_OFFSET_MIN", 1)], 1),
    ("車速 mph 极性", FWV_CODEC, r"car\.unitIsMph = s\.distanceUnits;", [], 1),
    ("HOLD 物理仲裁", FWV_CODEC, r"if \(car\.speed > 0\) car\.isHold = false;", [], 1),
    ("檔位仲裁 P＋速>0 ⇒ D", FWV_CODEC,
     r"if \(g == 'P' && car\.speed > 0\) g = 'D';", [], 1),
)

# 必須**命中 0 次**：car.gear 嘅真相只准有 codec 一條路。
#   TeslaSerial 嗰兩條 OVR-SPEED／OVR-HOLD 只填 decision_basis（`[Tesla]` 行嘅 `Basis=`
#   欄）⇒ 萬一日後有人把 resolved_gear 寫返落 car.gear，本檔 gear 判詞（連同 §169
#   `gear_sweep` 嗰四格）就要跟著改口徑，唔准由呢度默默跟過。
FWV_FORBIDDEN = (
    ("诊断唔准寫返 car.gear", FWV_TESLA, r"s_car\.gear\s*=\s*resolved_gear"),
    ("檔位段唔准加 isHold 覆寫", FWV_CODEC, r"if \(g == 'P'[^\n]*isHold[^\n]*\) g = 'D';"),
    # §173（用家「HOLD 介面全面取消」）：渲染層已無 `isHold` 消費者（NaviUI.cpp 嗰段
    #   註解寫明「唔准為咗睇到 HOLD 而翻食呢粒旗」）。本檔 `fw_view()` 嘅 HOLD 判詞
    #   照呢條口徑改寫過 ⇒ 萬一日後有人加返「HOLD」字面字落渲染，呢度見紅、
    #   逼住兩邊（固件同取證面判詞）一齊改口徑，唔准再出現「面板話會畫、板冇畫」
    #   呢類用家誤報回歸（本次审查捉到嘅正正係呢條舊判詞）。
    ("HOLD 大字唔准返喺渲染層（§173 退場）", FWV_NAVIUI, r'"HOLD"'),
)

# 逐幀輪替嘅 mux 落點（工具同固件兩邊都係「每幀一輪」，次序錯一格就係錯輪嘅讀數）
FWV_TPMS_LOC_RE = re.compile(r"s\.tpmsLocation <= (\d+)")
FWV_MPH_RE = re.compile(r"\* (\d+)u \+ 500000u\) / 1000000u")
FWV_TEMP_TIC_RE = re.compile(r"float\(s\.temperatureRaw\) / ([\d.]+)f - ([\d.]+)f")
FWV_TEMP_FENCE_RE = re.compile(r"if \(c <= ([\d.]+)f\)")
FWV_GEAR_CASE_RE = re.compile(r"case (\d): g = '([PRND])'; break;")


def _fwv_num(text: str, want):
    """捕獲字串 → 同鏡像常量比：int 常量食 `0x..`／十進，float 常量食 `0.025`／`1e6`。"""
    if isinstance(want, float):
        return float(text) == want
    return int(text, 0) == want


def fw_view_mirror_vs_firmware():
    """回 (對帳格數, 唔啱清單 [(標籤, 鏡像值, 固件值)])。
    只讀 `src/`，唔連板、唔開串口。讀唔到源文 ⇒ 回 0 格，由 selfcheck 嗰邊嘅
    覆蓋下限閘住（唔准默默變「全部通過」）。"""
    bad = []
    try:
        src = {name: (SRC_DIR / name).read_text(encoding="utf-8", errors="replace")
               for name in (FWV_CODEC, FWV_TESLA, FWV_NAVIUI)}
    except OSError as e:
        return 0, [("讀唔到固件源文", "-", repr(e))]

    n = 0
    for label, fname, pat, specs, need in FWV_ANCHORS:
        ms = list(re.finditer(pat, src[fname]))
        if len(ms) != need:
            bad.append((label, f"源文命中 {len(ms)} 幀（預期 {need}）", pat))
            continue
        if not specs:
            n += 1                     # 守門／仲裁類：式子喺度就係一格
            continue
        for const, group in specs:
            want = globals().get(const)
            if want is None:
                bad.append((label, f"鏡像冇常量 {const}", "-"))
                continue
            n += 1
            got = ms[0].group(group)
            if not _fwv_num(got, want):
                bad.append((label, want, got))

    for label, fname, pat in FWV_FORBIDDEN:
        n += 1
        hit = re.search(pat, src[fname])
        if hit:
            bad.append((label, "必須命中 0 次", hit.group(0).strip()))

    # ① 英里換算式：車速＋續航兩條路必須**同一條式、同一個分子**（抄兩份就係兩份真相）
    mph = FWV_MPH_RE.findall(src[FWV_CODEC])
    if len(mph) != 2 or any(not _fwv_num(x, MPH_TO_KM) for x in mph):
        bad.append(("英里換算式（車速＋續航）", MPH_TO_KM, mph or "搵唔到"))
    else:
        n += 2
    # ② TPMS location 閘：收數同警告位兩條式都要 == 3（少一格就係錯輪寫入）
    locs = FWV_TPMS_LOC_RE.findall(src[FWV_CODEC])
    if len(locs) != 2 or any(not _fwv_num(x, TPMS_MAX_LOCATION) for x in locs):
        bad.append(("TPMS location 閘（兩條式）", TPMS_MAX_LOCATION, locs or "搵唔到"))
    else:
        n += 2
    # ③ 溫度 tic：第 1 幀＝車內、第 2 幀＝車外，兩條嘅 −40 偏移必須一致
    tics = FWV_TEMP_TIC_RE.findall(src[FWV_CODEC])
    if len(tics) != 2 or not _fwv_num(tics[0][0], TEMP_INSIDE_TIC) \
            or not _fwv_num(tics[1][0], TEMP_OUTSIDE_TIC) \
            or tics[0][1] != tics[1][1]:
        bad.append(("溫度 tic（車內 10.0／車外 2.0／同一 −40）",
                    (TEMP_INSIDE_TIC, TEMP_OUTSIDE_TIC), tics or "搵唔到"))
    else:
        n += 2
    # ④ §140b⑥ 表示閘：idx0／idx1 各一條，兩條閘值必須相同
    fence = FWV_TEMP_FENCE_RE.findall(src[FWV_CODEC])
    if len(fence) != 2 or any(not _fwv_num(x, TEMP_WRITE_CEILING_C) for x in fence):
        bad.append(("溫度寫入閘（idx0／idx1 兩條）", TEMP_WRITE_CEILING_C,
                    fence or "搵唔到"))
    else:
        n += 2
    # ⑤ 檔位對映：固件 switch 逐格 ⇄ GEAR_NAME（錯一格就係「板上 R、面板唞 D」）
    fw_gear = {int(m.group(1)): m.group(2) for m in
               FWV_GEAR_CASE_RE.finditer(src[FWV_CODEC])}
    if not fw_gear:
        bad.append(("檔位對映", GEAR_NAME, "搵唔到 switch"))
    else:
        for raw_g, name in sorted(fw_gear.items()):
            n += 1
            if GEAR_NAME.get(raw_g) != name:
                bad.append((f"檔位 raw={raw_g}", GEAR_NAME.get(raw_g), name))
    return n, bad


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
        # §111 模擬充電功率（kW）：>0 且 `charge_power_live()`（鏡像固件差分閘）⇒ run()
        #   逐幀把 kwhChargeTotal 依 P×dt 自增（Wh），令固件 Δ 差分讀到非零 chargingPowerKw。
        self.sim_charge_kw = 0.0
        self.charge_wh = None      # 自增累加器（float；停 ramp 時拆返去食人手欄）
        self.tx_frames = 0
        self.error = None            # 寫串口失敗等致命錯；GUI poll 見到就報
        self.reader_error = None     # 讀線程死因：寫照得但讀死咗＝取證面變耳聾（見 _read_loop）
        # 時間斜坡：(欄名, 起點, 終點, monotonic 起点, 時長秒)。
        #   用家揳「急煞」呢類食「變化率」嘅效果：靜態值永遠唔會觸發韌體取樣環，
        #   需要喺Sender 循環內逐幀插值。任何 GUI push() 會整塊替換 state（斜坡照跑，
        #   起點以當前值為準由 set_ramp 快照），下次再掣就重新起斜坡。
        self.ramp = None
        self.led_lines = []          # [LED] log lines (capped)
        self.led_max_lines = 200
        self.led_total = 0           # 累計行數（單調）⇒ GUI 增量刷新靠佢對數
        self.led_base = 0            # led_lines[0] 嘅絕對序號（截頭移位，照 log_base 口徑）
        # §124：板上 `[CFG]` 行（開機 src=nvs／預設、save 後嘅 clamped 行）全部收埋，
        #   俾「配置」tab 逐格對帳——配置嘅生效值只信板自己講嘅數。
        self.cfg_lines = []
        self.cfg_max_lines = 60
        self.cfg_total = 0
        self.cfg_base = 0            # cfg_lines[0] 嘅絕對序號（照 log_base／led_base 口徑）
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
        self.log_tags = {}          # tag -> 累计行数（只統計 [TAG] 開頭嗰種）
        # 實際落線嘅最後一幀（76B payload）＋嗰幀嘅 mux 後狀態，俾 inspector 對帳
        self.last_wire_frame = b""
        self.last_wire_state = {}
        self.last_wire_at = 0.0
        self._cmd_q = queue.Queue()     # '~' 命令只排唔寫（見 send_cmd 檔頭）
        self._reader = threading.Thread(target=self._read_loop, daemon=True)
        self._reader.start()

    def send_cmd(self, text):
        """'~' 文字命令（TeslaSerial.cpp teslaHandleCommandChar）：~SENT 哨兵閃動、
        ~BYE 告別圖預覽、~D BLE 診斷、~LED 燈帶連線取證。⚠ 只喺 HUD_DEBUG_UI=1 映像生效。

        ⚠ 只排入佇列，唔喺呼叫線程直接 `ser.write()`：幀同命令食同一個 fd，而
        USB-CDC 有背壓時一次 write 可以停幾秒 ⇒ 主線程（Tk button callback）自己寫入
        就係成個 GUI 凍死、要 Ctrl-C 先切到（實測 traceback 釘喺 `with self._wlock:`
        ＝ 佢等緊鎖，唔係写緊嘢）。真正落線由 `run()` 喺同一把鎖之內跟住幀清佇列
        ⇒ 最長延遲一個注入週期（10 Hz＝100 ms），幀／命令嘅落線順序仍然由鎖保證，
        唔會拼出半條命令。"""
        if self.stop_evt.is_set():
            raise RuntimeError("發送線程已收工 ⇒ 命令唔會落線")
        self._cmd_q.put((text.strip() + "\n").encode("ascii"))

    def _flush_cmds(self):
        """喺**已持有 `_wlock`** 嘅前提清佇列（唔准自己再 acquire ⇒ 同一把鎖重入即自鎖）。"""
        while True:
            try:
                data = self._cmd_q.get_nowait()
            except queue.Empty:
                return
            self.ser.write(data)

    def _read_loop(self):
        buf = b""
        while not self.stop_evt.is_set():
            try:
                # ⚠ 唔准寫死 `read(512)`：pyserial 有 timeout 時係「凑夠 512 粒先返，
                #   否則食到 1 s 超時為止」（serialposix `Serial.read()` 條 while）。
                #   板上取證行通常遠低於 512 B/s ⇒ 每一輪都跑滿 1 s 先攞到一批，而
                #   `_push_log()` 係喺**批返嚟嗰一刻**先蓋 time.time() ⇒ 成批行共用同一
                #   個 ms 戳、批同批之間跳 1 s。呢個正好廢咗本 tab 存在嘅理由（L1071 註：
                #   毫秒戳係俾 [S134G] cad/gap 呢類幀距判詞量嘅），枱架會量到「0 ms 間隔」
                #   嘅假象。改讀「而家buffer 裏頭有幾多」；冇嘢時 read(1) 照住超時瞓，
                #   空轉成本同舊寫法一樣。
                chunk = self.ser.read(self.ser.in_waiting or 1)
            except Exception as e:
                # ⚠ 正常收工（Disconnect 關 fd）唔當故障；意外死就要留痕：讀線程
                #   無痕 break ⇒ 取證 console 永久靜默，而面板照睇落「注入中」—
                #   呢個「板講緊嘢但取證面睇唔到」形態同 §168 餓死雷達嗰條係同一類。
                if not self.stop_evt.is_set():
                    self.reader_error = repr(e)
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
                    overflow = len(self.led_lines) - self.led_max_lines
                    if overflow > 0:
                        # ⚠ 截頭必須原地 del ＋移 led_base（照 _push_log 口徑）：舊寫法
                        #   rebind 成新 list ⇒ GUI 手入面嘅舊 list 永遠追唔上即时
                        #   led_total，連兜底全量重畫都畫緊死參考嘅舊行。
                        del self.led_lines[:overflow]
                        self.led_base += overflow
                elif "[CFG]" in text:
                    # §124 配置取證行：只收 `[CFG]`（src=／save／clamped／config mode 事件）
                    ts = time.strftime("%H:%M:%S")
                    self.cfg_lines.append(f"[{ts}] {text}")
                    self.cfg_total += 1
                    overflow = len(self.cfg_lines) - self.cfg_max_lines
                    if overflow > 0:
                        del self.cfg_lines[:overflow]
                        self.cfg_base += overflow

    def _push_log(self, text: str):
        """取證 console 嘅寫入點：帶毫秒時間戳＋tag 計數。
        ⚠ 截頭會令索引移位 ⇒ buffer 用 `log_base`（第 0 格嘅絕對序號）做基準，
          GUI 嗰邊個水位先至可以一直用絕對序號比对，唔會因為溢出而错畫／漏畫。"""
        now = time.time()
        stamp = f"{time.strftime('%H:%M:%S', time.localtime(now))}" \
                f".{int((now % 1) * 1000):03d}"
        self.log_lines.append((stamp, text))
        self.log_total += 1
        if LOG_CRASH_RE.search(text):
            self.log_crash += 1
        for m in TAG_IN_LINE_RE.finditer(text):
            t = m.group(1)
            if t in self.log_tags or len(self.log_tags) < TAG_COUNT_CAP:
                self.log_tags[t] = self.log_tags.get(t, 0) + 1
            else:
                # 逾上限嘅新 tag 併入具名桶：舊寫法直接唔計 ⇒ 「[新tag] 一次都冇上線」
                # 喺判詞面同「板構造上冇講過呢行」冇分別（呢檔檔頭反複警告嗰類誤讀）。
                self.log_tags[TAG_OVERFLOW_KEY] = self.log_tags.get(TAG_OVERFLOW_KEY, 0) + 1
        overflow = len(self.log_lines) - self.log_max_lines
        if overflow > 0:
            del self.log_lines[:overflow]
            self.log_base += overflow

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
        # 上下限喺呢度一次過鉗死（檔頭 `INJECT_HZ_MIN/MAX` 嗰條契約）：GUI 嘅 `poll_stat`
        #   雖然已經鉗過，但 `s.rate` 係公開字段，任何脚本直接擺 3000 入去就會以 3 kHz 餵
        #   USB-CDC ⇒ 背壓一起，讀線程同 Tk 主線程一齊執輸，取證面先變耳聾。
        period = lambda: 1.0 / min(INJECT_HZ_MAX, max(INJECT_HZ_MIN, self.rate))
        next_t = time.monotonic()
        last_t = next_t      # 上一幀起手時刻 ⇒ 實際幀距（唔係名義 1/rate）
        # ⚠ 寫入失敗（拔線/驅動炸）唔可以穿線程：舊版 exception 直接杀死 run()，
        #   ser.close() 行唔到 ⇒ 串口被活 fd 佔住，燒錄工具食 Resource busy。
        #   finally 保證無論點死都放串口；error 交俾 poll_stat 顯示。
        try:
            while not self.stop_evt.is_set():
                t_frame = time.monotonic()
                dt_real = max(0.0, t_frame - last_t)
                last_t = t_frame
                if self.auto_ts:
                    self.state["timeStamp"] = int(time.time())
                self._advance_ramp()   # 逐幀插值（急煞等食變化率嘅效果）
                # §111 模擬充電功率：只有固件「會計數」嘅充電態先升 counter
                #   （判據見 `charge_power_live()`，唔准喺呢度再寫一份 cs 範圍）。
                #   1 kW × 1 s = 1000/3600 Wh = 1/3.6 Wh；ΔWh = kW × **實際幀距** / 3.6。
                #   累加器 float 保留小數（低 kW/高 Hz 時 int 增量會歸 0 餓死差分）。
                #   ⚠ 名義 1/rate 講唔準：`ser.write()` 有背壓時一筆可以停幾秒（見
                #     send_cmd 檔頭實測），嗰段時間幀少咗但牆鐘照行 ⇒ 舊寫法加少 Wh，
                #     板 §111 差分（ΔWh/Δt 牆鐘）读出嘅 kW 就低過面板設定点。
                #   ⚠ ramp 進行中本欄由自增攞權：人手改 kwhChargeTotal 下一幀即被覆寫；
                #     停 ramp（kW=0 或 cs 出咗差分閘）先交還人手值重新起錨。
                cs = self.state.get("chargeStatus", 0)
                if self.sim_charge_kw > 0 and charge_power_live(
                        cs, self.state.get("uSOE", 0)):
                    if self.charge_wh is None:
                        self.charge_wh = float(self.state.get("kwhChargeTotal", 0))
                    self.charge_wh += self.sim_charge_kw * dt_real / 3.6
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
                        self._flush_cmds()   # 命令喺同一把鎖之內跟幀落線（唔准喺呢度以外寫）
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
        # 連線狀態文字嘅自問節拍（`led_snap_request`）：tick 計數＋排入失敗留痕
        self._led_snap_tick = 0
        self._led_snap_err = ""
        # §124 配置頁：[CFG] 增量水位＋「上次套用落板嘅一組值」（diff 用）
        self._cfg_seen = 0
        self._cfg_applied = None
        # §26 燈帶連線測試：probe 由取證 buffer 餵食（唔另開串口、唔抄第二份判據）
        self.probe = LedLinkProbe()
        self._ltx_seen = 0        # 已餵入 probe 嘅絕對序號水位（log_total 口徑）
        self._ltx = None          # 進行中嘅序列（None＝未跑／已跑完／已停）
        # 刷新鏈出錯留痕（見 `_arm`）：異常食咗但一定要睇到，唔准靜默
        self.poll_err = None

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
        ttk.Spinbox(top, from_=INJECT_HZ_MIN, to=INJECT_HZ_MAX,
                    textvariable=self.rate_var, width=4).pack(side="left")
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
        # —— 任意 `~` 命令（取證用；面板啲掣每粒嘅參數都係固定值，但判「色族通唔通」
        #    經常要改中間嗰個數：`~LED=seg=1,…` 只鋪 7 粒，段 1 落喺睇唔到嗰端就永遠
        #    「完全冇」；同族 `seg=7` 一次鋪 49 粒先有意思。⚠ 只係「排入」，
        #    有冇落線一律睇板自己嘅 echo／回讀行）——
        row5 = ttk.Frame(pf); row5.pack(anchor="w")
        ttk.Label(row5, text="任意 ~ 命令:").pack(side="left")
        self.tilde_var = tk.StringVar(value="~LED=seg=7,0,255,0")
        _te = ttk.Entry(row5, textvariable=self.tilde_var, width=26)
        _te.pack(side="left", padx=4)
        ttk.Button(row5, text="送", width=4,
                   command=lambda: self.send_text_cmd(self.tilde_var.get().strip())
                   ).pack(side="left")
        _te.bind("<Return>", lambda _e: self.send_text_cmd(self.tilde_var.get().strip()))

        nb = ttk.Notebook(root); nb.pack(fill="both", expand=True, padx=8, pady=4)
        drive = ttk.Frame(nb); nb.add(drive, text="行車 / 顯示光暗")
        lights = ttk.Frame(nb); nb.add(lights, text="燈光 / 車門")
        tpmsf = ttk.Frame(nb); nb.add(tpmsf, text="胎壓 TPMS")
        apf = ttk.Frame(nb); nb.add(apf, text="AP / 警示燈效")
        misc = ttk.Frame(nb); nb.add(misc, text="充電 / 其他")
        ledtab = ttk.Frame(nb); nb.add(ledtab, text="LED 燈帶")
        ledtest = ttk.Frame(nb); nb.add(ledtest, text="LED 連線測試")
        logtab = ttk.Frame(nb); nb.add(logtab, text="串口取證 log")
        frmtab = ttk.Frame(nb); nb.add(frmtab, text="幀解碼對帳")
        cfgtab = ttk.Frame(nb); nb.add(cfgtab, text="§124 配置 / WiFi config")
        self.build_config_tab(cfgtab)
        self.build_led_test_tab(ledtest)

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
                              "steeringAngle", -360, 360, offset=STEER_CENTER_RAW)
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
        # ★ 盲點破解（2026-10-10；口徑 §117⑦ 2026-10-19 跟正）：vehicleHeading 係羅盤
        #   方位角 0=正北，實車取證係**逆時針** ⇒ 90=正西（板上渲染層取負做水平鏡像）
        self.slider(drive, "羅盤方位 vehicleHeading °（0=北、90=西、180=南、270=東）",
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

        # 安全帶（§126④ `[RAW76] belt=%02X`）：控件清單由 `BELT_BITS`（讀固件源文）派生
        #   ⇒ 固件轉序／改名就自動跟，解唔到就喺呢度寫明「送唔到數」，唔准默默無控件。
        bf = ttk.Frame(lights); bf.pack(anchor="w", pady=4)
        if BELT_BITS:
            ttk.Label(bf, text="安全帶 unbuckled").pack(side="left")
            for name, bit in BELT_BITS:
                self.check(bf, f"{BELT_LABELS.get(name, name)}(bit{bit})",
                           name, inline=True)
            ttk.Label(lights, foreground="#555", text=(
                "口徑：1＝未扣（unbuckled）；打勾順序即 `[RAW76] belt=` 嘅 bitmask 位"
                "（例：扣「駕駛＋後中」⇒ 板讀 belt=09）。⚠ 語義未經實車證實（空位 vs "
                "坐住未扣能否分嘅係呢格）⇒ 只准取證、唔准入任何決策（固件 §126④ 同一條紅線）。"
            )).pack(anchor="w")
        else:
            ttk.Label(bf, foreground="#c00", text=(
                "⚠ 解唔到 `snap.seatbeltBits` ⇒ 安全帶 5 格送唔到數（固件源文改咗形態，"
                "本檔要跟著改；selfcheck [belt] 閘會見紅）")).pack(anchor="w")

        # ================================================== 胎壓 TPMS
        ttk.Label(tpmsf, foreground="#555", justify="left", text=(
            "協議每幀只報一輪（mux）：模拟器自動 FL→FR→RL→RR 循環發送，\n"
            "10Hz 下 0.4 秒一轉（location 編碼 0=FL/1=FR/2=RL/3=RR，codec「—— 胎壓：每幀一輪 mux」段）。\n"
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
            "警告框只食呢兩粒 mux 位。⚠ tpmsTellTale 係死格（位表有欄、固件冇 vdfGet）"
            "⇒ 拉佢板上構造上唔會有反應，唔准攞佢判渲染好壞。"
        )).pack(anchor="w", pady=4)
        self.spin(tpmsf, "胎壓警告燈 tpmsTellTale（死格：固件冇讀呢欄）", "tpmsTellTale", 0, 3)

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
            "固件 codec「—— 溫度：tempIdx 多工」段：temperature 係**單一感知器讀數**，tempIdx 先話佢係邊個——\n"
            "  0=車內 raw/10−40 °C、1=車外 raw/2−40 °C、2/3=電池包、6=壓縮機（後两者唔落 car 溫度模型）。\n"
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
        # ⚠ §184（2026-10-22）用家直令「全面刪除 g force 效果」⇒ 呢兩格喺固件**冇載體**：
        #   HUD_AERO_GYRO 姿態環連檔拆走、舊 G-Force 球標已 §148 撤回。滑桿保留只做信令層
        #   注入（欄位仍係 raw76 協議帳一部分），唔准當「上屏嘅 G 視覺」。
        self.slider(misc, "縱向 G-Force accelLongitudinal（signed，÷30≈G）⇒ §184 唔上屏",
                    "accelLongitudinal", -128, 127)
        self.slider(misc, "橫向 G-Force accelLateral（signed，÷30≈G）⇒ §184 唔上屏",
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
        # §111 模擬充電功率：>0 且 cs 喺固件 Δ→kw 閘**收**嘅狀態（`charge_power_live()`：
        #   cs≥2、cs≠5、SOC<100）⇒ 上面 counter 逐幀自增
        #   （固件要食足 ~8 s 差分窗先出第一個 kW 讀數；掃速倍率 f=1+kW/10、4× 封頂）。
        sim_kw = tk.DoubleVar(value=0.0)
        self.sim_kw_var = sim_kw
        ef2b = ttk.Frame(misc); ef2b.pack(anchor="w", pady=2)
        ttk.Label(ef2b, text="模擬充電功率 kW (0=停；cs 出咗 Δ→kw 閘 ⇒ 唔自增):").pack(side="left")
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

        # -- 形色探針（繞過映射層，直接叫固件自己條推送路徑出幀）--
        ttk.Label(ledtab, text="—— 形色探針（~LED 具名命令·唔經 ledLinkMapSignals）——").pack(anchor="w", pady=(6, 0))
        ttk.Label(ledtab, foreground="#a40", justify="left", text=(
            "上面「燈效測試」經 `ledLinkMapSignals()` 編成 **E1 03**（20 段 A1 標記）；2026-10-24\n"
            "上板目視：`~LED=segv=20,60,100,100` ⇒ 全條 140 粒綠 ⇒ 呢排而家真係出到色。\n"
            "下面探針係逐條形色對照（0x74／0xA0／E1 03／3B 25），用嚟分「色路唔通」定「映射層冇派單」。"
        )).pack(anchor="w", padx=4)
        pr = ttk.Frame(ledtab); pr.pack(fill="x", padx=4)
        self.led_probe_buttons(pr)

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
        # 連線狀態一行＝固件 `~LED` 快照逐欄（工具每 5 s 主動問，唔使記得掑掣）
        self.led_link_label(lf, anchor="w")
        self._led_log_poll()

        self.build_log_tab(logtab)
        self.build_frame_tab(frmtab)
        self._log_poll()
        self.push()
        # 收窗一定要自己過一道放串口（V2 `_on_close` 已有，V1 係用家講明嘅回退路徑，
        #   唔准留低「窗已無、串口未放」）
        root.protocol("WM_DELETE_WINDOW", self._on_close)

    def _on_close(self):
        """收窗：先條件式放串口（內含 join），最後先至 destroy。

        ⚠ 舊寫法冇 WM_DELETE 處理 ⇒ 掯 X 係靠 daemon 線程隨進程陪葬：釋放順序交畀
          直譯器收尾，而 `ser.write()` 喺 USB-CDC 背壓下可以停幾秒（見 `send_cmd` 檔頭）
          ⇒「窗已無、串口未放」呢段窗口就係燒錄食 Resource busy 嘅來源。Disconnect
          掣嗰條路本来就有 join（`toggle_conn`），呢度照抄同一條，唔另發第二套收工路徑。"""
        if self.sender is not None:
            try:
                self.toggle_conn()
            except Exception:
                pass      # 收工路上 widget 可能已拆 ⇒ 唔好為報錯留低未關嘅窗
        self.root.destroy()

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
        """主線程排入 '~' 文字命令（未連接就提示，唔會抛）。

        ⚠ 「已排入」≠「已落線」：真正寫入喺發送線程入面，判「命令有冇入到板」只准
        睇串口有冇板自己嘅 echo／回讀行，唔准拿呢個 label 當證據。"""
        if self.sender:
            try:
                self.sender.send_cmd(cmd)
                self.stat_lbl.configure(text=f"已排入 {cmd}（等落線，睇串口回讀）")
            except Exception as e:
                self.stat_lbl.configure(text=f"排 {cmd} 失敗: {e}")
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

    # ---------------- 形色探針＋連線狀態文字（V1／V2 兩個面板共用）----------------
    def led_probe_feed(self):
        """由取證 ring 增量餵 `self.probe`（V1 `_ltx_poll` 同 V2 `_led_log_poll` 共用）。

        水位 `self._ltx_seen` 全檔只有一個 ⇒ 兩條輪詢鏈同時跑（V1 兩個 tab 齊開）都只
        食一次，構造上唔會雙計 scan/notify。V2 冇 §26 連線測試 tab、唔行 `_ltx_poll`，
        要靠呢句先有快照——冇佢，V2 嘅連線狀態文字會構造性停在「未取證」。"""
        s = self.sender
        if not s:
            return
        total, base = s.log_total, s.log_base
        if total < self._ltx_seen:
            # 新 Sender ⇒ log_total/log_base 一齊歸零：重新起錨，**唔計**丟行（唔係截頭）
            self._ltx_seen = base
        elif base > self._ltx_seen:
            # 截頭：`[base-1]` 之前嘅行已經俾 ring 丟走 ⇒ 老實登記幾多行睇唔到，
            #   再由 base 繼續食留存行（舊寫法呢度連留存行都唔餵 ⇒ 判詞會誤報「板上冇講」）
            self.probe.skipped += base - self._ltx_seen
            self._ltx_seen = base
        new = total - self._ltx_seen
        if new <= 0:
            return
        # ⚠ 前錨＋封頂（照 §166① `_log_poll` 同口徑，並修返舊 overflow 分支由
        #   0 食起嘅錯：lo>0 時喂成個 list 會把已餵過嘅行再餵一次）：total 起錨
        #   之後讀線程仲喺度 append，食晒 `rows[lo:]` 會將新行提前入 probe，而
        #   水位又回退唔到 ⇒ 下一輪同一行再計一次，scan/notify 計數翻倍＝判詞錯。
        lo = self._ltx_seen - base
        rows = s.log_lines[lo:lo + new]
        missing = lo + new - len(rows)
        if missing > 0:
            # ring 溢出食走咗未餵嘅行 ⇒ 老實登記，唔准假裝「板上冇講」
            self.probe.skipped += missing
        for st, tx in rows:
            if "[LED]" in tx or "[BLEBLOCK]" in tx:
                self.probe.feed(st, tx)
        self._ltx_seen = total

    def led_probe_buttons(self, parent):
        """一排 `~LED=` 具名形色探針（V1／V2 共用；清單只准嚟自 `led_probe_commands()`）。

        點解要同「燈效測試」分開擺：嗰排經 `ledLinkMapSignals()` 編成 **E1 03**
        （20 段 A1 標記，2026-10-24 已目視全條出到色）；呢排係逐條形色對照，
        繞過映射層、直接叫固件佢自己條推送路徑出 0x74／0xA0／E1 03／3B 25，
        用嚟分得開「色路唔通」定「映射層冇派單」。"""
        rows, too_long = led_probe_commands()
        if too_long:
            ttk.Label(parent, text=f"⚠ 探針超出 31 字串口上限：{too_long}",
                      foreground="#f00").pack(anchor="w")
        for cmd, _frame, note in rows:
            ttk.Button(parent, text=cmd, width=22,
                       command=lambda c=cmd, n=note: self.led_send_probe(c, n)
                       ).pack(side="left", padx=2, pady=1)
        # 電源兩粒（`3B 23/24`）：**唔帶色**，唯一用途係把「而家係唔係開燈態」變成可操作嘅格。
        #   為什麼一定要擺喺同一排：色命令唔會開燈，熄燈態下任何色都係「完全冇反應」——
        #   呢個係已經寫入口徑嘅假紅源（見 memory「判顏色類格之前先確認開燈態」），
        #   之前 V2 面板冇呢兩粒 ⇒ 用家構造上冇辨法排除它。
        for cmd, label in (("on", "開燈 on"), ("off", "熄燈 off")):
            ttk.Button(parent, text=label, width=10,
                       command=lambda c=cmd: self.led_send_probe(c, "3B 23/24 電源·唔帶色")
                       ).pack(side="left", padx=2, pady=1)
        self.led_probe_note_lbl = ttk.Label(parent, text="", foreground="#888")
        self.led_probe_note_lbl.pack(anchor="w")

    def led_send_probe(self, cmd, note):
        """送一格探針：先講明「呢条形嘅天花板」，唔准把「冇反應」讀做「命令冇送」。"""
        if getattr(self, "led_probe_note_lbl", None) is not None:
            self.led_probe_note_lbl.configure(
                text=f"~LED={cmd} ⇒ {note}；判詞只睇板上目視＋固件 echo 行，ack 唔算數")
        self.send_text_cmd("~LED=" + cmd)

    def led_link_label(self, parent, **pack_kw):
        """一行文字＝固件自報嘅燈帶連線狀態（食 `~LED` 快照，唔係工具猜）。"""
        self.led_link_lbl = ttk.Label(parent, text="燈帶連線：未取證（等第一格 [LED] st= 快照）",
                                      foreground="#888")
        self.led_link_lbl.pack(**pack_kw)

    def led_link_status_update(self):
        """狀態文字＝固件自己吐嘅 `~LED` 快照逐欄照抄（唔加任何工具側推論）。

        ⚠ 只准食 `self.probe.snap`（唯一餵食源喺 `_ltx_poll`）；呢度再 parse 一次
          `[LED]` 原文就係第二份真相。"""
        lbl = getattr(self, "led_link_lbl", None)
        if lbl is None:
            return
        sp = self.probe.snap
        err = getattr(self, "_led_snap_err", "")
        if not sp:
            lbl.configure(text="燈帶連線：未取證（等板回第一格 ~LED 快照）"
                                + ("｜未連接串口，問唔到板" if not self.sender else "")
                                + (f"｜排入 ~LED 失敗: {err}" if err else ""),
                          foreground="#888")
            return
        age = (None if self.probe.snap_mono is None
               else max(0, int(time.monotonic() - self.probe.snap_mono)))
        live = (bool(self.sender) and sp["st"] == "READY" and sp["ready"] == "1"
                and (age is None or age <= LED_SNAP_FRESH_S))
        lbl.configure(foreground=("#0c0" if live else "#f80"),
                      text=(f"燈帶連線：st={sp['st']}({int(sp['held_ms']) // 1000} s) "
                            f"ready={sp['ready']} sub={sp['sub']} tgt={sp['tgt']} "
                            f"tx={sp['tx']} drop={sp['drop']} retry={sp['retried']} "
                            f"ring={sp['ring']} gap={sp['gap_ms']}ms ho={sp['ho']}"
                            + (f"｜快照 {age} s 前" if age is not None else "")
                            + ("" if live else
                               "｜⚠ 唔係而家（" +
                               ("串口未連接" if not self.sender else "快照過期／未連住") + "）")
                            + (f"｜排入 ~LED 失敗: {err}" if err else "")))

    def led_snap_request(self):
        """每 `LED_SNAP_REQUEST_TICKS` 拍排一格 `~LED`（問板「你而家點連」）。

        行徑照 `send_text_cmd`：只當「已排入」，真正落線喺發送線程；判「板有冇答」
        一律睇有冇新快照入 `probe.snap`，唔准把排入成功當連線證據。"""
        self._led_snap_tick += 1
        if self._led_snap_tick % LED_SNAP_REQUEST_TICKS != 1:
            return
        try:
            self.sender.send_cmd("~LED")
            self._led_snap_err = ""
        except Exception as e:
            # 寫串口拋嘢 ⇒ 留喺狀態文字上面，下一拍照跟問（唔准静默停問）
            self._led_snap_err = repr(e)

    def _tl_update(self):
        """更新 Zengge frame hex 預覽。"""
        try:
            fx_text = self.tl_fx_cb.get()
            fx_id = int(fx_text.split()[0])
        except (ValueError, AttributeError):
            fx_id = 0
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
            used_zone = ZENGGE_PRESETS.get(fx_id, (ZenggeZone.FULL, None))[0]
            zone_name = ZenggeZone.NAMES.get(used_zone, str(used_zone))
            note = (f"{fx_name} zone={zone_name}（E1 03·20 段 A1 標記；"
                    f"zone 用 kPresets 自帶，只對左右轉／BSM 落幀）")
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
            self.sender.led_base = self.sender.led_total   # 清空 ⇒ 序號起點推平（照 _log_clear）
            self._led_seen = self.sender.led_total

    def _arm(self, ms, fn, label):
        """Tk 輪詢鏈唯一嘅「排下一拍」入口（`_led_log_poll`／`_ltx_poll`／
        `_cfg_log_poll`／`_log_poll`／`poll_stat` 全部食呢條）。

        ⚠ 存在的理由：舊寫法將 `root.after(...)` 排喺每個 poll 函數**最後一句**、
        前面冇任何保護 ⇒ 任何一次拋錯就係成條鏈永久靜默，而面板顶欄照寫「注入中」。
        實證路徑：`_log_status()` 直接 `sorted(sender.log_tags.items())`，而
        `log_tags` 由**讀線程**逐行 append（`_push_log`）⇒
        `RuntimeError: dictionary changed size during iteration`，取證 console 同
        tag 計數當場耳聾（形態同 §168「餓死雷達但面板照睇落正常」、本檔
        `_read_loop` 無痕退出嗰兩條係同一類，判詞面最難取證嗰類）。
        口徑：食住異常、喺 stat 行見紅留痕、**照排下一拍**。
        只有呢度例外——異常發生喺 `fn()` 入面 ⇒ `fn` 自己嗰句 re-arm 執行唔到 ⇒
        呢度補排，所以每一拍永遠恰好一次排程（唔會雙排）。"""
        def step():
            try:
                fn()
            except Exception as e:
                self.poll_err = f"{label}: {e!r}"
                self.root.after(ms, step)
        self.root.after(ms, step)

    def _led_log_poll(self):
        """定期刷新 [LED] log 同狀態標籤。增量式：只喺有新增行時碰 Text widget
        （舊版每 500 ms 無條件 delete+重插 50 行，空轉都食 Tk 開銷）。"""
        if self.sender:
            lines = self.sender.led_lines
            total = self.sender.led_total
            if total != self._led_seen:
                base = self.sender.led_base
                new = total - self._led_seen
                self.led_log.configure(state="normal")
                if 0 < new <= len(lines) and self._led_seen >= base:
                    # ⚠ 前錨＋封頂切片（照 §166① `_log_poll` 同口徑）：舊寫法 `lines[-new:]`
                    #   係尾錨——total 起錨之後讀線程再 append ⇒ 尾窗向後移位，食返已經畫過
                    #   嘅行、下一輪水位又照畫多一次 ⇒ 判據面多幾條重複 notify（而
                    #   「有幾多條 notify」正正係 LED 取證嘅計數面）。
                    lo = self._led_seen - base
                    self.led_log.insert("end", "\n".join(lines[lo:lo + new]) + "\n")
                    self._led_seen = total
                else:
                    # 水位對唔上（截頭截走咗未畫嘅行）⇒ 全量重畫兜底；水位追即時
                    #   led_total 新讀，唔准食舊 snapshot total（照 §166①：回退就係重複畫）
                    self.led_log.delete("1.0", "end")
                    self.led_log.insert("end", "\n".join(lines) + "\n")
                    self._led_seen = self.sender.led_total
                shown = int(self.led_log.index("end-1c").split(".")[0]) - 1
                if shown > 120:            # 過百行先一次性截頭，攤薄 delete 開銷
                    self.led_log.delete("1.0", f"{shown - 80 + 1}.0")
                self.led_log.see("end")
                self.led_log.configure(state="disabled")
            if lines:
                # ⚠ 呢格從「字串匹配最後一行」升級做**尾行摘要**，判「連唔連得住」一律睇
                #   下面 `led_link_lbl`（食固件 `~LED` 快照）。舊寫法 `"Ready" in last → 已連線`
                #   係一條舊 log 就綠一世：斷線後最後一行永遠留低「Ready — 等待燈效推送」，
                #   同 §168「面板睇落正常」嗰類失效同一形。
                last = lines[-1]
                txt = last if len(last) <= 88 else "…" + last[-87:]
                self.led_status_lbl.configure(text="log 尾行 " + txt, foreground="#888")
            else:
                self.led_status_lbl.configure(text="暫無 [LED] log", foreground="#888")
            # 連線狀態文字：先餵 probe（同 §26 鏈共用水位）→ 照節拍問板一格快照 → 畫。
            #   順序要咁：本拍問嘅快照最快下一拍先入 probe，第一格會遲 500 ms，
            #   結構上可接受（換「用家記得自己掑快照掣」唔划算）。
            self.led_probe_feed()
            self.led_snap_request()
            self.led_link_status_update()
        else:
            self.led_status_lbl.configure(text="未連接串口", foreground="#888")
            self.led_link_status_update()
        self._arm(LED_LOG_POLL_MS, self._led_log_poll, "_led_log_poll")

    # ---------------- §26 燈帶連線測試 ----------------
    def build_led_test_tab(self, tab):
        ttk.Label(tab, foreground="#555", justify="left", text=(
            "呢度只測**連線層**（NimBLE 掃描／連線／探索特徵／訂閱／入環），判詞全部係板自己講嘅鏈路事實。\n"
            "⚠ 「燈珠有冇變色」永遠唔喺本測試嘅範圍：docs/ZENGGE_IOTBT_PROTOCOL.md §12 嗰條「命令有 ack、\n"
            "燈珠從未顯示要求嘅顏色」屬**像素層**，一錘定音係用家手機廠商 App 嘅 A/B（App 出唔到純色 ⇒ 燈珠\n"
            "IC 時序唔匹配；App 出到 ⇒ 我哋命令集唔齊）。⚠ `~LED` 系指令只喺 HUD_DEBUG_UI=1 嘅映像存在。"
        )).pack(anchor="w", padx=4, pady=(6, 2))

        r = ttk.Frame(tab); r.pack(fill="x", padx=4)
        for cmd, label in (("~LED", "快照 ~LED"),
                           ("~LED=scan", "~LED=scan 插隊開一窗"),
                           ("~LED=on", "~LED=on"),
                           ("~LED=off", "~LED=off"),
                           ("~LED=clr", "~LED=clr 清 NVS")):
            ttk.Button(r, text=label,
                       command=lambda c=cmd: self.send_text_cmd(c)).pack(side="left", padx=2, pady=2)
        ttk.Label(r, text="釘住 MAC:").pack(side="left", padx=(10, 2))
        self.ltx_mac_var = tk.StringVar(value="08:65:F0:20:8C:D0")
        ttk.Entry(r, textvariable=self.ltx_mac_var, width=20).pack(side="left")
        ttk.Button(r, text="~LED=<mac>",
                   command=lambda: self.send_text_cmd(
                       "~LED=" + self.ltx_mac_var.get().strip())).pack(side="left", padx=2)

        # `~LED=hsv=` 一格：用固件**自己條**推送路徑直接出色（唔靠 Mac 接管、唔靠車況映射間接路）。
        #   h 欄係**原始 hue 位元組**＝色相度數÷2（枱架五點實證），唔係角度；面板度俾用家
        #   同時睇到兩個口徑，就唔使心算（送藍要 120 而唔係 240）。
        rh = ttk.Frame(tab); rh.pack(fill="x", padx=4)
        ttk.Label(rh, text="hsv（h=度數÷2）:").pack(side="left")
        self.ltx_h_var = tk.StringVar(value="60")
        self.ltx_s_var = tk.StringVar(value="100")
        self.ltx_v_var = tk.StringVar(value="100")
        self.ltx_bri_var = tk.StringVar(value="50")
        for v, w, lbl in ((self.ltx_h_var, 5, "h"), (self.ltx_s_var, 4, "s"),
                          (self.ltx_v_var, 4, "v"), (self.ltx_bri_var, 4, "bri")):
            ttk.Label(rh, text=lbl).pack(side="left", padx=(6, 1))
            ttk.Entry(rh, textvariable=v, width=w).pack(side="left")
        self.ltx_deg_lbl = ttk.Label(rh, text="", foreground="#666")
        self.ltx_deg_lbl.pack(side="left", padx=6)
        self.ltx_h_var.trace_add("write", lambda *_: self.led_hsv_echo())
        self.led_hsv_echo()
        ttk.Button(rh, text="~LED=hsv 送一格",
                   command=self.led_send_hsv).pack(side="left", padx=2)
        for hv, name in ((0, "紅"), (0x0A, "橙"), (0x3C, "綠"), (0x78, "藍"), (0xAA, "桃紅")):
            ttk.Button(rh, text=name,
                       command=lambda x=hv: self.led_hsv_preset(x)).pack(side="left", padx=1)

        r2 = ttk.Frame(tab); r2.pack(fill="x", padx=4, pady=(4, 2))
        self.ltx_run_btn = ttk.Button(r2, text="跑連線測試序列", command=self.led_test_run)
        self.ltx_run_btn.pack(side="left")
        ttk.Button(r2, text="停", command=self.led_test_stop).pack(side="left", padx=4)
        ttk.Button(r2, text="清判詞", command=self.led_test_clear).pack(side="left")
        self.ltx_state_lbl = ttk.Label(r2, text="未跑", foreground="#888")
        self.ltx_state_lbl.pack(side="left", padx=10)

        self.ltx_snap_lbl = ttk.Label(tab, justify="left", foreground="#333", text="快照：（未收）")
        self.ltx_snap_lbl.pack(anchor="w", padx=6, pady=(6, 0))

        ff = ttk.Frame(tab); ff.pack(fill="both", expand=True, padx=4, pady=4)
        self.ltx_out = tk.Text(ff, height=22, font=("Menlo", 10), wrap="word",
                               state="disabled", bg="#111", fg="#ddd")
        sb = ttk.Scrollbar(ff, command=self.ltx_out.yview)
        self.ltx_out.configure(yscrollcommand=sb.set)
        self.ltx_out.pack(side="left", fill="both", expand=True)
        sb.pack(side="right", fill="y")
        for tag, colour in (("PASS", "#3f6"), ("WARN", "#fc3"),
                            ("FAIL", "#f55"), ("INFO", "#8ad"), ("EVID", "#999")):
            self.ltx_out.tag_configure(tag, foreground=colour)
        ttk.Label(tab, foreground="#666", justify="left", text=(
            "判詞口徑：PASS＝板講嘅鏈路事實符合預期；WARN＝符合但有意義嘅限制（例：行車門鎖住）；\n"
            "FAIL＝不符合（要返串口原文取證）；INFO＝**構造上判唔到**（例：notify 係 report-on-change，\n"
            "冇 notify ≠ 命令冇實作 ⇒ 唔准當 FAIL）。每步進入時拍事件計數做基準 ⇒ 判「本次有冇新證據」，\n"
            "唔准拿之前開機嘅歷史計數當本次成功。"
        )).pack(anchor="w", padx=6, pady=(0, 6))
        self._ltx_poll()

    def led_hsv_echo(self):
        """h 欄改動即reflect 成角度＋預期色块說明，防止用家心算錯刻度（送藍要 120 唔係 240）。"""
        try:
            h = int(self.ltx_h_var.get(), 0)
        except (ValueError, TypeError):
            self.ltx_deg_lbl.configure(text="h 要係數字")
            return
        self.ltx_deg_lbl.configure(text=f"h={h} ⇒ {h * 2}°（0..180 覆蓋 0..360°）")

    def led_hsv_preset(self, hue):
        self.ltx_h_var.set(str(hue))
        self.led_send_hsv()

    def led_send_hsv(self):
        try:
            h = int(self.ltx_h_var.get(), 0)
            s = int(self.ltx_s_var.get(), 0)
            v = int(self.ltx_v_var.get(), 0)
            bri = int(self.ltx_bri_var.get(), 0)
        except (ValueError, TypeError):
            self.stat_lbl.configure(text="hsv 四欄要全部係數字")
            return
        # 校驗口徑同固件 `ledLinkDebugCommand()` 嗰條一致（h≤255／s,v,bri≤100）：
        #   工具放行咗、板拒絕 ⇒ 判詞面會變做「板唔聽」，實則係我哋送咗一條無效命令。
        if not (0 <= h <= 255 and 0 <= s <= 100 and 0 <= v <= 100 and 0 <= bri <= 100):
            self.stat_lbl.configure(text=f"hsv 越界 {h},{s},{v},{bri}（h 0..255／s,v,bri 0..100）")
            return
        self.send_text_cmd(f"~LED=hsv={h},{s},{v},{bri}")

    def _ltx_write(self, kind, text):
        self.ltx_out.configure(state="normal")
        self.ltx_out.insert("end", f"{kind:>4}  {text}\n", kind)
        n = int(self.ltx_out.index("end-1c").split(".")[0]) - 1
        if n > 400:
            self.ltx_out.delete("1.0", f"{n - 300}.0")
        self.ltx_out.see("end")
        self.ltx_out.configure(state="disabled")

    def _ltx_evidence(self, n=3):
        """貼最近 n 行 LED／BLEBLOCK 原文做證據（判詞一定要指到板上講過嘅嘢）。"""
        for st, tx in self.probe.lines[-n:]:
            self._ltx_write("EVID", f"      [{st}] {tx}")

    def led_test_clear(self):
        self.ltx_out.configure(state="normal")
        self.ltx_out.delete("1.0", "end")
        self.ltx_out.configure(state="disabled")

    def led_test_stop(self):
        if self._ltx:
            self._ltx_write("INFO", "序列已人手中止（已判咗嘅步照留）")
        self._ltx = None
        self.ltx_state_lbl.configure(text="未跑", foreground="#888")
        self.ltx_run_btn.configure(state="normal")

    def led_test_run(self):
        if not self.sender:
            self._ltx_write("FAIL", "未連接串口 ⇒ 冇嘢可測（Connect 先）")
            return
        p = self.probe
        # 判詞文案食固件現值（唔抄死 170／12／3）：郁咗常數而面板繼續印舊數，
        #   用家就會照住一個固件早已唔再做嘅節拍去解讀 `gap=`／`yield=` 嗰手實測。
        lc = _led_link_consts()
        def _lcv(name, div=1, unit="ms"):
            v = lc.get(name)
            return f"{v // div} {unit}" if v is not None else "常數讀唔到"
        steps = [
            dict(name="① 命令入到板未（基線快照）", key="snap", cmd="~LED", tmo=5.0,
                 judge=lambda a: ("PASS", f"板自己印咗快照：{p.snap_line}")
                     if p.ev["snap"] > a["base"]["snap"] else None,
                 tmo_v=("FAIL", "5 s 內冇 [LED] st= 快照行 ⇒ 命令根本未入到板。"
                               "先核：① 燒緊嘅映像有冇 HUD_DEBUG_UI=1（~LED 系指令出廠唔存在）；"
                               "② 串口有冇第二把 handle（lsof）；③ 命令係 ASCII＋\\n。"),
                 note="呢步係其後所有判詞嘅前提：連快照都攞唔到，後面全部唔准當已驗證。"),
            dict(name="② 行車門（§86①：R／D／行車期間構造上唔准掃描）", tmo=0.0,
                 judge=lambda a: ("INFO", "① 未過 ⇒ 冇本次快照，本步判唔到（唔准食開機時嘅舊快照當 PASS）。")
                     if "snap" not in a["pass"] else
                     (("PASS", "gate=0 ⇒ 未俾行車門鎖住，可以繼續")
                      if p.snap.get("gate") == "0" else
                      ("WARN", "gate=1 ⇒ 行車／倒車門鎖住（呢個係**設計**，唔係 bug）。"
                               "返 P 泊定，串口見 `[LED] 行車門解除` 先至重跑。")),
                 tmo_v=("INFO", "冇快照 ⇒ 判唔到（①已 FAIL，本步無效）")),
            dict(name="③ 目標來源（NVS／順風車 adopted／人手釘）", tmo=0.0,
                 judge=lambda a: ("INFO", "① 未過 ⇒ 冇本次快照，本步判唔到")
                     if "snap" not in a["pass"] else
                     (("PASS", f"tgt={p.snap.get('tgt','—')} fromScan={p.snap.get('fromScan','—')} "
                               f"fails={p.snap.get('fails','—')}")
                      if p.snap.get("tgt") not in (None, "", "(未定)") else
                      ("INFO", "tgt=(未定) ⇒ 未有任何目標；要靠 ④ 掃描窗或 ~LED=<mac> 釘住。")),
                 tmo_v=("INFO", "冇快照 ⇒ 判唔到")),
            dict(name="④ 掃描窗開唔到？（根因 1：讓路閘）", cmd="~LED=scan", tmo=25.0,
                 judge=lambda a: ("PASS", "掃描窗開咗（見過 狀態 → SCANNING／候選燈帶／放行一窗 三者之一）")
                     if (p.ev["scan"] > a["base"]["scan"] or p.ev["cand"] > a["base"]["cand"]
                         or p.ev["yield"] > a["base"]["yield"]) else None,
                 tmo_v=("FAIL", "25 s 內未見過入 SCANNING／候選／放行 ⇒ 讓路閘仍然食住。"
                               f"判別：`yield=` 有冇喺 LED_SCAN_YIELD_MAX_MS({_lcv('LED_SCAN_YIELD_MAX_MS', 1000, 's')}) 之後自己歸零放行一窗；"
                               "若車況鏈正在搵 TITA（d.scanHit）則**應該**唔放行（紅線：車況優先）。"),
                 note="~LED=scan 係**略過讓路閘一次**嘅插隊（用家明確要求先至可以做），所以本步判嘅係「插隊之後開唔開到窗」，唔係「自動放行」。"),
            dict(name="⑤ 連線嘗試＋阻塞實數（[BLEBLOCK]）", tmo=35.0,
                 judge=lambda a: ("PASS", f"connect ok=1（led_connect={p.last_block_us} us）")
                     if p.ev["ok1"] > a["base"]["ok1"] else
                     (("FAIL", f"connect ok=0（led_connect={p.last_block_us} us）；onAir={p.snap.get('onAir','—')} "
                               f"fails={p.snap.get('fails','—')} ⇒ onAir=0 時最可能係俾 Mac 搶連"
                               "（BLE 點對點），唔係 MAC 錯；閂晒 Mac 側連線再跑。")
                      if p.ev["ok0"] > a["base"]["ok0"] else None),
                 tmo_v=("FAIL", "35 s 內未見過 [LED] 連線燈帶…／led_connect= ⇒ 根本未進入連線分支。"
                               "睺 ④ 有冇開到窗、tgt 有冇來源、gate 有冇鎖。"
                               f"若已入 CONNECTING 但俾車況鏈霸住射頻，§186 會喺 {lc.get('LED_CONNECT_WAIT_MAX_MS','—')} ms "
                               f"後落名請求收窗（累计 handover={p.ev['handover']}、快照 ho= 欄）⇒ 有 handover 行＝"
                               "「等空檔」有實據，唔准再讀做「協議錯／MAC 錯」。"),
                 note="⚠ 呢條呼叫喺 taskReadSerial（Core 1／pri 5），`connect(2500)` 上限 2.5 s 係**阻塞**；led_connect 接近 2.5 s 就係壓住車況 RX 嘅證據。"
                      "⚠ §本批起排環改做 write-with-response，同一條任務會多一個阻塞點（NimBLE 嗰邊等 ack＝`portMAX_DELAY`，"
                      f"靠回包／斷鏈先醒）⇒ 固件用「每 tick 最多一幀＋LED_TX_MIN_GAP_MS({_lcv('LED_TX_MIN_GAP_MS')})」收口，"
                      "判詞面睇 `ack=`／`ackmax=`（同 [RXSTALL]／[BLEBLOCK] 對起來睇）。"),
            dict(name="⑥ 服務／特徵探索（FFFF＋FF01 可寫）", tmo=12.0,
                 judge=lambda a: ("FAIL", f"createClient 失敗（{p.ev['connfail']} 行）⇒ NimBLE 未就緒／"
                                         "內部 DRAM 唔夠（同 §124 WiFi／OTA 搶同一舊 DRAM 就係呢類症狀）。")
                     if p.ev["connfail"] > a["base"]["connfail"] else
                     (("PASS", "就緒行出現（搵到 FFFF 服務＋FF01 可寫特徵）")
                      if p.ev["ready"] > a["base"]["ready"] else
                      (("FAIL", f"找不到服務／可寫特徵（新增 {p.ev['nochr'] - a['base']['nochr']} 行）"
                                "⇒ 連到嘅唔係 Zengge IOTBT，或者佢唔喺可寫狀態。")
                       if p.ev["nochr"] > a["base"]["nochr"] else None)),
                 tmo_v=("FAIL", "12 s 內冇 就緒 svc= 亦冇 找不到／createClient ⇒ 連線未完成（睺 ⑤）")),
            dict(name="⑦ FF02 訂閱（設備先至會接受命令）", tmo=10.0,
                 judge=lambda a: ("PASS", "FF02 訂閱成功")
                     if p.ev["subok"] > a["base"]["subok"] else
                     (("WARN", "FF02 訂閱失敗 ⇒ 寫得入但設備可能唔接受命令（docs §5：要先訂閱）。")
                      if p.ev["subbad"] > a["base"]["subbad"] else None),
                 tmo_v=("INFO", "冇見到訂閱成敗行 ⇒ 可能喺 ⑥ 之前已斷；唔當 FAIL，亦唔當已證。")),
            dict(name="⑧ 推送路徑寫入（固件自己條環，唔靠 Mac 接管）", cmd="~LED=on", tmo=8.0,
                 judge=lambda a: ("FAIL", f"板回『格式 ~LED(...)』⇒ 呢條命令喺**本映像**入面唔存在／唔認得"
                                          f"（新增 {p.ev['badcmd'] - a['base']['badcmd']} 行拒絕）。")
                     if p.ev["badcmd"] > a["base"]["badcmd"] else
                     # 入環 ≠ 寫入成功：而家固件逐條 write-with-response，攞唔到 ack 會落名講
                     #   （ledDrainRing 重送滿 LED_TX_RETRY_MAX 先放棄）⇒ 呢行係「幀真係冇到
                     #   控制器」嘅第一手證據，舊寫法（no-response ＋失敗照推 tail）構造上睇唔到。
                     (("FAIL", f"寫入失敗：{p.last_txgiveup}｜retried={p.snap.get('retried','—')} "
                               f"ackmax={p.snap.get('ack_max_ms','—')}ms")
                      if p.ev["txgiveup"] > a["base"]["txgiveup"] else
                      (("PASS", f"已入環：{p.last_cmd}（ready=1 ⇒ 等排環出線；tx= 有冇跟住升先算寫到）")
                       if (p.ev["cmd"] > a["base"]["cmd"] and "已入環" in p.last_cmd
                           and ltx_cmd_ready(p.last_cmd) is True) else
                       (("FAIL", f"入環但冇連線：{p.last_cmd} ⇒ 回讀行自己講 ready=0，呢格構造上寫唔出"
                                 "（斷鏈時由 ledRingFlush 作廢，drop= 會跟住升）")
                        if (p.ev["cmd"] > a["base"]["cmd"] and "已入環" in p.last_cmd
                            and ltx_cmd_ready(p.last_cmd) is False) else
                       (("FAIL", f"入環失敗：{p.last_cmd}（幀無效／編碼器冇吐出嚟）")
                        if (p.ev["cmd"] > a["base"]["cmd"] and "入環失敗" in p.last_cmd) else None)))),
                 tmo_v=("FAIL", "8 s 內冇 [LED] cmd: ~LED= 回讀 ⇒ 命令未入板（同 ① 同一條根因）。"),
                 note="⚠ 「已入環」＝排入固件 8 格環（ledLinkSend），唔係 GATT 寫成功；真正寫結果"
                      "反映喺 tx=／drop=／retried= 三欄（tx++ 只喺 writeValue 攞到 ack 嗰一刻）。"
                      "环滿時固件丟**最旧**嗰格（狀態語義：最後一格先係應該亮嘅色），所以 drop= 有升"
                      "唔再等於「呢格冇送出」。"),
            dict(name="⑨ 回報（notify: power=／raw=／nled=）", tmo=12.0,
                 judge=lambda a: ("PASS", f"{p.last_notify}（錨定 01 00 AD 先至讀得啱偏移）")
                     if p.ev["notify"] > a["base"]["notify"] else
                     (("INFO", f"收到 notify 但格式未識（新增 {p.ev['unknown_fmt'] - a['base']['unknown_fmt']} 行）"
                               "⇒ 板已印 hex dump，唔准假裝讀懂，亦唔准當冇回。")
                      if p.ev["unknown_fmt"] > a["base"]["unknown_fmt"] else None),
                 tmo_v=("INFO", "冇 notify ⇒ **唔可以**判 FAIL：docs §5 講明 report 係 report-on-change，"
                                "冇變化就唔會吐行。想强制變化就送 ~LED=off 再跑本步。"),
                 note="⚠ `raw=` 嗰三粒係設備自報嘅**原位元組**，欄位順序未收口（成對樣本指佢係 (sat, val, hue)"
                      "兼滯後一條命令）⇒ 唔准當「燈珠變咗色」嘅證據，亦唔准當已經讀懂（docs §12 就係咁錯過一次）。"
                      "`nled=` 先係燈珠數（錨定後 p[17..18] BE16；枱架條 180／用家條 140）。"),
            dict(name="⑩ 像素層邊界（明確唔測）", tmo=0.0,
                 judge=lambda a: ("INFO", "顏色／燈珠屬像素層：本測試**永遠唔判**，判詞只准嚟自用家手機廠商 App 嘅 A/B（docs §12）。"),
                 tmo_v=("INFO", "—")),
        ]
        self._ltx = {"steps": steps, "i": -1, "deadline": 0.0,
                     "base": dict(p.ev), "sent": False, "pass": set(),
                     "tally": {"PASS": 0, "WARN": 0, "FAIL": 0, "INFO": 0}}
        self.led_test_clear()
        self._ltx_write("INFO", f"序列開始（probe 已有事件：snap={p.ev['snap']} ok1={p.ev['ok1']} "
                               f"notify={p.ev['notify']}）⇒ 以下只認**新增**證據")
        if p.skipped:
            self._ltx_write("WARN", f"取證 buffer 曾截頭：{p.skipped} 行未餵入 probe ⇒ "
                                    "本序列嘅『未見過』可能係睇唔到而唔係板上冇講")
        self._ltx_advance()
        self.ltx_run_btn.configure(state="disabled")

    def _ltx_advance(self):
        st = self._ltx
        if not st:
            return
        st["i"] += 1
        if st["i"] >= len(st["steps"]):
            self._ltx_summary()
            return
        step = st["steps"][st["i"]]
        st["base"] = dict(self.probe.ev)   # 基準拍喺進入本步嗰一刻（唔准食歷史計數）
        st["deadline"] = time.time() + step.get("tmo", 0.0)
        st["sent"] = False
        self._ltx_write("INFO", f"— {step['name']}")
        if step.get("note"):
            self._ltx_write("INFO", f"      {step['note']}")
        self.ltx_state_lbl.configure(
            text=f"第 {st['i'] + 1}/{len(st['steps'])} 步", foreground="#0af")

    def _ltx_verdict(self, st, step, res):
        """判詞落盤＋計數：PASS 先至會俾 ②／③ 呢類「食上一步證據」嘅步引用。"""
        kind, text = res
        self._ltx_write(kind, text)
        self._ltx_evidence()
        st["tally"][kind] = st["tally"].get(kind, 0) + 1
        if kind == "PASS" and step.get("key"):
            st["pass"].add(step["key"])

    def _ltx_tick(self):
        st = self._ltx
        if not st:
            return
        step = st["steps"][st["i"]]
        if step.get("cmd") and not st["sent"]:
            self.send_text_cmd(step["cmd"])
            st["sent"] = True
        res = None
        try:
            res = step["judge"](st)
        except Exception as e:                      # 判詞本身抛錯 ⇒ 當 INFO 講出嚟，唔准靜吞
            res = ("INFO", f"判詞評估抛錯: {e}（唔當已證）")
        if res is None:
            if time.time() >= st["deadline"]:
                res = step["tmo_v"]
                if res:
                    self._ltx_verdict(st, step, res)
                    self._ltx_advance()
            return
        self._ltx_verdict(st, step, res)
        self._ltx_advance()

    def _ltx_summary(self):
        n = self._ltx["tally"]
        self._ltx_write("INFO", f"序列完：PASS {n.get('PASS', 0)}／WARN {n.get('WARN', 0)}／"
                               f"FAIL {n.get('FAIL', 0)}／INFO {n.get('INFO', 0)}"
                               f"（只計判詞行，唔計步驟標題）｜"
                               "鏈路層以外（顏色／燈珠）一律未判")
        self._ltx = None
        self.ltx_state_lbl.configure(text="已跑完", foreground="#3f6")
        self.ltx_run_btn.configure(state="normal")

    def _ltx_poll(self):
        """250 ms：由取證 buffer 增量餵 probe（唔另開串口），再推序列一步。"""
        self.led_probe_feed()
        if self.probe.snap:
            sp = self.probe.snap
            self.ltx_snap_lbl.configure(
                text=(f"最新快照 @{self.probe.snap_at}｜st={sp['st']}({sp['held_ms']}ms) "
                      f"tgt={sp['tgt']} ready={sp['ready']} sub={sp['sub']} gate={sp['gate']} "
                      f"onAir={sp['onAir']} fromScan={sp['fromScan']} fails={sp['fails']} "
                      f"tx={sp['tx']} drop={sp['drop']} retried={sp['retried']} "
                      f"ack={sp['ack_ms']}/{sp['ack_max_ms']}ms ring={sp['ring']} "
                      f"gap={sp['gap_ms']}ms yield={sp['yield_ms']}ms ho={sp['ho']}"))
        if self._ltx:
            self._ltx_tick()
        self._arm(250, self._ltx_poll, "_ltx_poll")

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
            self.sender = Sender(port, tpms_cfg=self.snapshot_tpms(),
                                 temp_cfg=self.snapshot_temp())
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
    #   （配置只喺開機套用），呢頁就係围绕嗰兩條指令做「編輯 → 落板 → 重啟 →
    #   讀返 [CFG] 逐字對帳」呢個閉環。
    # 欄位定義唔抄第二份：全部由 `src/HudConfig.cpp` 嘅 kCfgFields 即時解析
    #   （CFG_ROWS）⇒ 固件加一個設定項，呢頁自動多一行，唔會漏改模擬器。
    # ==================================================================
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
        self._cfg_hold_key = None   # 按住時實際落車的欄名：release 必用同一粒（中途改 trig_src 下拉 ⇒ 重解析會零錯欄、舊欄永留幀上）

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
        # ⚠ 校長先過晒全部命令，至准落佇列：舊次序係逐項 check-as-send，第 3 項超長
        #   ⇒ 首 2 項已經送咗落板，標籤卻話「冇送出」兼 _cfg_applied 唔更新 ⇒ 下次
        #   diff 又當未送過，重復送同一批。全部預校驗先報，先係真「冇送出」。
        cmds = []
        for k, v in dirty:
            cmd = f"~CFGSET={k}={v}"
            if len(cmd) > 31:          # 固件 s_cmdBuf[32]：超長會被截尾 ⇒ 寧願喺呢邊報
                self.stat_lbl.configure(text=f"{cmd} 超過固件命令欄 31 字 ⇒ 冇送出（全部未送）")
                return
            cmds.append((k, v, cmd))
        sent = []
        for k, v, cmd in cmds:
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
        bit, width, _s = FIELDS.get(key, (None, None, None))
        del bit
        if width is None:
            # 位表改咗名而 TRIG_SOURCES 未跟 ⇒ 舊寫度呢度 KeyError，長按掣無效兼且
            # Cause 只喺 terminal 有 traceback（面板睇落「按住咗但冇反應」）。
            # selfcheck 嗰邊有「TRIG_SOURCES ⊂ 位表」閘做定案，呢度只係唔派生第二個 surprises。
            return None
        hi = (1 << width) - 1
        return key, min(code, hi), hi

    def _cfg_hold_press(self, _event=None):
        spec_trig = self._cfg_trig_spec()
        if spec_trig is None:
            self.cfg_hold_lbl.configure(
                text="來源欄名唔喺 raw76 位表 ⇒ 位表已改名、本工具未跟，唔送到（見 selfcheck [trig] 閘）",
                foreground="#c00")
            return
        key, value, hi = spec_trig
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
        # 上一粒未放（例：自動長按排程中再人手揳）⇒ 先零返舊欄，否則佢永遠留喺每幀
        if self._cfg_hold_key is not None and self._cfg_hold_key != key:
            old = self.vars.get(self._cfg_hold_key)
            if old is not None:
                old[0].set(0)
        self._cfg_hold_key = key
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
        # ⚠ 用 press 時釘低嘅欄名，唔准再食 _cfg_trig_spec() 重解析：按住期間用家改
        #   trig_src 下拉 ⇒ 重解析出欄 B、欄 A 嘅非零值永遠留喺每一幀（發到板上就係
        #   「放咗手但觸發燈唔熄」呢類假象）。無釘值（未 press 就收到 release）⇒ 唔做嘢。
        key = self._cfg_hold_key
        self._cfg_hold_key = None
        if key is None:
            return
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
            self.sender.cfg_base = self.sender.cfg_total   # 清空 ⇒ 序號起點推平（照 _log_clear）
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
            self._arm(500, self._cfg_log_poll, "_cfg_log_poll")
            return
        lines = s.cfg_lines
        total = s.cfg_total
        if total != self._cfg_seen:
            base = s.cfg_base
            new = total - self._cfg_seen
            self.cfg_log.configure(state="normal")
            if 0 < new <= len(lines) and self._cfg_seen >= base:
                # ⚠ 前錨＋封頂切片：同 §166① `_log_poll`／本檔 `_led_log_poll` 一口徑
                #   （尾錨 `lines[-new:]` 會食 total 起錨後嘅新行 ⇒ 重複畫，而 [CFG]
                #   行嘅有冇重複正正影響「板 == 本地」對帳嘅判讀）。
                lo = self._cfg_seen - base
                self.cfg_log.insert("end", "\n".join(lines[lo:lo + new]) + "\n")
                self._cfg_seen = total
            else:
                # 水位對唔上（截頭截走未畫嘅行）⇒ 全量重畫兜底＋追即時 total
                self.cfg_log.delete("1.0", "end")
                self.cfg_log.insert("end", "\n".join(lines) + "\n")
                self._cfg_seen = self.sender.cfg_total
            shown = int(self.cfg_log.index("end-1c").split(".")[0]) - 1
            if shown > 100:
                self.cfg_log.delete("1.0", f"{shown - 70 + 1}.0")
            self.cfg_log.see("end")
            self.cfg_log.configure(state="disabled")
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
        self._arm(500, self._cfg_log_poll, "_cfg_log_poll")

    # ==================================================================
    # 串口取證 console
    # ------------------------------------------------------------------
    # 舊版 `_read_loop()` 只摘 [LED]／[CFG]，其餘板吐嘅行全部掉咗 ⇒ 想睇
    #   [RAW76]／[FSD86]／[S134G]／[FLUSH_SEG]／[INVCHK] 呢類取證行，一定要殺咗
    #   GUI 先開到 port（串口只認一個使用者），即「注入面」同「取證面」永遠唔能够時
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
        """畫一行。**状态翻轉归调用方成批做一次**：舊寫法每行 configure normal/disabled
        兩趟 Tcl 往返 ⇒ 全量重畫 1200 行＝2400 次冇用嘅開銷（取證行生猛嗰陣先最傷）。"""
        self.log_text.insert("end", f"{stamp}  {text}\n",
                             "crash" if LOG_CRASH_RE.search(text) else "normal")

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
            self.log_text.configure(state="normal")   # 成批只翻一次狀態
            try:
                for st, tx in rows[head:]:
                    self._log_line(st, tx)
            finally:
                self.log_text.configure(state="disabled")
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
        anchor_at, anchor_total = self._log_at
        cur = time.time()
        total = s.log_total
        # ⚠ 分母必須係「而家 − 上次起錨時刻」。舊寫法食 `(now - last)`，而 `_log_at`
        #   嘅兩格係 (wall clock, log_total)——兩個唔同單位相減 ⇒ 分母永遠係 epoch 級
        #   （~1.79e9），rate 恆約 1e-7，面板永遠印「0.0 行/秒」。呢條係取證面自己
        #   講假話：用家照呢個數判「板上吐得慢」，而構造上佢永遠慢。
        elapsed = cur - anchor_at
        if total < anchor_total:
            # 新 Sender（Disconnect→Connect）會將 log_total 歸零 ⇒ 旧水位之下嘅差值係負數，
            #   印出「-10.0 行/秒」呢種構造上唔可能存在嘅讀數（幀距/節流判詞會照佢講嘢）。
            #   重新起錨即可，呢一輪唔報速率。
            self._log_at = (cur, total)
            rate = None
        elif elapsed > LOG_RATE_MIN_WINDOW_S:
            rate = (total - anchor_total) / elapsed
            self._log_at = (cur, total)
        else:
            # 窗口未夠長 ⇒ 呢一輪唔報，但**唔准起新錨**（起咗就永遠凑唔夠
            #   LOG_RATE_MIN_WINDOW_S，速率讀數會永久停留喺 --/--）。
            rate = None
        rtxt = f"{rate:5.1f} 行/秒" if rate is not None else "  --/-- 行/秒"
        self.log_stat_lbl.configure(
            text=(f"板行累計 {total}｜buffer {len(s.log_lines)}（上限 {s.log_max_lines}）｜"
                  f"顯示 {self._log_shown_rows}｜{rtxt}｜⚠ 崩潰/異常 {s.log_crash}"
                  f"｜tx_frames={s.tx_frames}"
                  + (f"｜⚠ 讀線程已退出: {s.reader_error}" if s.reader_error else "")),
            foreground="#c00" if (s.log_crash or s.reader_error) else "#333")
        # ⚠ 必須攞快照：`log_tags` 由讀線程逐行 append（`_push_log`），而本函數喺 Tk
        #   主線程迭代 ⇒ 直接 `sorted(s.log_tags.items())` 會撞中
        #   「dictionary changed size during iteration」。呢度係舊寫法唯一一條
        #   「構造上必然間唔中炸」嘅路徑，炸完就係 `_arm` 檔頭寫嗰個形態。
        hits = sorted(dict(s.log_tags).items(), key=lambda kv: -kv[1])[:12]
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
                rows = s.log_lines
                if 0 < new <= len(rows) and self._log_seen >= base:
                    terms = self._log_terms()
                    lo = self._log_seen - base
                    # ⚠ 切片必須封頂 lo+new：讀線程喺 total 起錨之後還在 append，
                    #   食晒 `rows[lo:]` 會畫多嘅行、下一輪水位追唔上 ⇒ 同一段取證
                    #   行重複入 Text（判據面睇落多幾條重複 notify）。
                    self.log_text.configure(state="normal")   # 增量成批只翻一次狀態
                    try:
                        for st, tx in rows[lo:lo + new]:
                            if self._log_hit(tx, terms):
                                self._log_line(st, tx)
                                self._log_shown_rows += 1
                    finally:
                        self.log_text.configure(state="disabled")
                    shown = int(self.log_text.index("end-1c").split(".")[0]) - 1
                    if shown > self.log_show_max + 200:
                        self.log_text.configure(state="normal")
                        self.log_text.delete("1.0", f"{shown - self.log_show_max + 1}.0")
                        self.log_text.configure(state="disabled")
                        self._log_shown_rows = self.log_show_max
                    if self.log_autoscroll_var.get():
                        self.log_text.see("end")
                    self._log_seen = total
                else:
                    # 水位對唔上（截頭截走咗未畫嘅行）⇒ 全量重畫兜底
                    #   （_log_redraw 自己會把 _log_seen 追到即時 log_total；
                    #    呢度唔准再用快照 total 回退水位 ⇒ 又係重複畫）
                    self._log_redraw()
            self._log_status()
        self._arm(250, self._log_poll, "_log_poll")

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
                # ⚠ 判詞要講「呢一幀冇帶呢欄」而唔係「面板冇控件」：本 tab 嘅 `want` 係
                #   `collect()`（＝DEFAULTS ∪ self.vars）嘅輸出，所以「冇 DEFAULTS 登記」
                #   同「冇控件」兩格會合併成一句假話——swcLeftButton／swcleftScroll／
                #   swcRightButton／swcRightScroll 四格係配置頁 `spin()` 現登記嘅控件
                #   （`_cfg_hold_press()` 就食佢哋模擬長按），照舊文案會喺取證面被讀做
                #   「送唔到數」，而板上 HudPortal.cpp 實實在在食緊其中三格。
                #   口徑同 §179「唔准把取證欄講錯當板上冇發生」：寫實嗰半句（呢幀係 0），
                #   後果交返俾真正嘅判據（codec 有冇提取 ⇒ 下面嗰條先係可證嘅死欄）。
                notes.append("⚠ 呢一幀冇帶呢欄（唔喺 DEFAULTS、亦未由面板控件登記）⇒ 板上食到 0"
                             "｜⚠ 只代表「當前呢一幀」，唔准讀做「面板構造上送唔到」")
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
        bound 綁紧開鏈時嘅 Sender：只認「自己嗰條鏈」— 否則 Disconnect 後 500 ms
        內速再 Connect，舊鏈見到新 sender 會續跑，每 toggle 一次疊多一條 after 鏈。"""
        s = self.sender
        if not s or (bound is not None and s is not bound):
            return
        n = s.tx_frames
        # Spinbox 俾人打字入咗唔係數嘅嘢 ⇒ TclError 會殺死成條 after 鏈（GUI 永久
        # 停喺「注入中」）；食咗佢，沿用上一個有效 Hz。
        try:
            hz = self.rate_var.get()
            if not (INJECT_HZ_MIN <= hz <= INJECT_HZ_MAX):
                # 打緊字嘅中途（例如得「3」）照佢行；只有明顯越界先鉗返，並寫回面板
                # ⇒ 用家见到嘅數字就係板上收到嘅節奏（唔准面板寫 3000、實際另外鉗）。
                hz = min(max(hz, INJECT_HZ_MIN), INJECT_HZ_MAX)
                self.rate_var.set(hz)
            s.rate = hz
            s.auto_ts = self.ts_var.get()
            s.sim_charge_kw = self.sim_kw_var.get()   # §111 模擬充電功率（kW）
        except (tk.TclError, ValueError):
            pass
        if s.error:
            self.stat_lbl.configure(text=f"注入中止：{s.error}（串口已釋放）")
            self._arm(500, lambda: self.poll_stat(s), "poll_stat")
            return
        self.stat_lbl.configure(
            text=f"注入中，frames={n}（TPMS 當前輪={TPMS_WHEELS[n % 4]}）"
                 + (f"｜⚠ 刷新鏈出過錯：{self.poll_err}" if self.poll_err else ""))
        self._arm(500, lambda: self.poll_stat(s), "poll_stat")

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
            # §106 讓位仲裁：頂層外環帶（ARC_BAND 232 車門弧）可见 ⇒ 充電彗星環
            #   該幀退回 canvas 弄污路徑（提示弧永遠贏過充電環，用家紅線）。
            #   呢粒掣一鍵重現「充電中開 FL 門」，唔使手動拗五個控件。
            base.update(gear=1, uiSpeed=0, chargeStatus=3, uSOE=60,
                        uiRange=300, doorStatusFL=1, lightingState=0)
            self.sim_kw_var.set(11.0)   # §111 同上
        elif name == "drive":
            base.update(gear=4, uiSpeed=52, fusedSpeedLimit=10, uSOE=88, uiRange=350)
        elif name == "reverse":
            # 舵角欄位係 0.1°/tic ⇒ −1200 tic = −120°；倒車示範要見到彎。
            base.update(gear=2, uiSpeed=6, steeringAngle=STEER_CENTER_RAW - 1200)
        elif name == "night_brake":
            base.update(gear=4, uiSpeed=30, lightingState=4, highBeamStatus=0,
                        driverBrakeApply=1, brakeLightStatus=1)
        elif name == "zero":
            base.update(gear=1, uiSpeed=0, steeringAngle=STEER_CENTER_RAW, accelPedalPos=0,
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
            # ⚠ 警告框由下方 soft/hard mux 位驅動（codec 胎壓段 soft||hard）；
            #   舊寫法照得拗 tpmsTellTale=1——死格（固件冇 vdfGet），照 inject §163④ 口徑撤走。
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


def _ltx_selfcheck() -> int:
    """§26 連線測試序列本身嘅回歸測試：唔開 Tk、唔開串口，逐格餵**固件原文**（逐條
    照抄 `src/LedLink.cpp` 嘅 Serial 輸出），再斷言每一步嘅判詞類別。

    ⚠ 點解要寫喺本檔而唔係外部腳本：判詞 lambdas 全部係 `led_test_run()` 入面嘅 closure
      （佢哋食同一個 `p = self.probe`），外面抄一份就係紅線 8 講嘅第二份真相。
    ⚠ 時序全部靠 deadline 歸零強制到期 ⇒ 呢度唔 sleep、唔食牆鐘，結果必須可重現。
    ⚠ 本 selfcheck 只證「判詞分類啱」，唔證「板嘅行為啱」；未燒之前一切仍以串口實數為準。
    """
    class Out:
        def __init__(self): self.rows = []
        def configure(self, **k): pass
        def insert(self, pos, text, tags=None): self.rows.append((tags, text))
        def index(self, pos): return f"{len(self.rows) + 1}.0"
        def delete(self, a, b): pass
        def see(self, pos): pass
        def tag_configure(self, *a, **k): pass

    class W:
        def configure(self, **k): pass

    class Sender:
        def __init__(self):
            self.stop_evt = threading.Event()

    def verdicts(out):
        got = []
        for kind, text in out.rows:
            if kind not in ("PASS", "WARN", "FAIL", "INFO"):
                continue
            # `_ltx_write` 落盤格式係 f"{kind:>4}  {text}" ⇒ 首 6 字係標籤＋間距，要剝走先至判得到
            body = text[6:] if len(text) > 6 else text
            if body.startswith("— ") or body.startswith("      "):
                continue      # 步驟標題／註解行唔係判詞
            if "序列開始" in body or "序列完" in body or "取證 buffer" in body:
                continue
            got.append((kind, body))
        return got

    # 固件嗰三粒節拍常數只喺呢度讀一次，下面 cases 文案同閘 0f 食同一份（唔准兩邊各抄一手）
    lc = _led_link_consts()
    lcr = lambda k: lc.get(k, 0)
    cases = [
        ("A 全程順利（掃描→連線→訂閱→入環→notify）",
         [
             ["[LED] st=IDLE(120 ms) tgt=(未定) ready=0 sub=0 gate=0 onAir=0 "
              "fromScan=0 fails=0 tx=0 drop=0 retried=0 ack=0/0 ms ring=0 gap=0 ms yield=0 ms ho=0"],
             [],          # ② gate=0 ⇒ PASS（食 ① 嗰份快照）
             [],          # ③ tgt=(未定) ⇒ INFO
             ["[LED] cmd: ~LED=scan → 下一次 IDLE 強制開一窗掃描（略過讓路閘一次）",
              "[LED] 狀態 IDLE → SCANNING",
              "[LED] 候選燈帶: IOTBTCD0 (08:65:F0:20:8C:D0 rssi=-71)"],
             ["[LED] 連線燈帶 08:65:F0:20:8C:D0...",
              "[BLEBLOCK] led_connect=2499876us ok=1 task=taskReadSerial core=1"],
             ["[LED] 就緒 svc=0000FFFF-0000-1000-8000-00805F9B34FB "
              "chr=0000FF01-0000-1000-8000-00805F9B34FB"],
             ["[LED] FF02 訂閱成功", "[LED] 狀態 SCANNING → READY"],
             # 回讀行而家自己附帶 retry= 欄（⑧ 判 ready 就食呢行，唔食上面嗰份舊快照）
             ["[LED] cmd: ~LED=ON → 已入環（ready=1 tx=3 drop=0 retry=0）"],
             ["[LED] notify: power=on raw=0a ff 80 nled=140"],
             [],
         ],
         ["PASS", "PASS", "INFO", "PASS", "PASS", "PASS", "PASS", "PASS", "PASS", "INFO"]),
        ("B 命令根本未入板（映像冇 HUD_DEBUG_UI）",
         [[], [], [], [], [], [], [], [], [], []],
         ["FAIL", "INFO", "INFO", "FAIL", "FAIL", "FAIL", "INFO", "FAIL", "INFO", "INFO"]),
        ("C 俾 Mac 搶連（gate=0、onAir=0、connect ok=0）",
         [
             ["[LED] st=IDLE(840 ms) tgt=08:65:F0:20:8C:D0 ready=0 sub=0 gate=0 onAir=0 "
              "fromScan=1 fails=2 tx=0 drop=0 retried=0 ack=0/0 ms ring=0 gap=0 ms yield=0 ms ho=0"],
             [], [],
             ["[LED] cmd: ~LED=scan → 下一次 IDLE 強制開一窗掃描（略過讓路閘一次）",
              "[LED] 狀態 IDLE → SCANNING"],
             ["[LED] 連線燈帶 08:65:F0:20:8C:D0...",
              "[BLEBLOCK] led_connect=2500001us ok=0 task=taskReadSerial core=1"],
             [], [],
             # ⚠ 入環唔查連線：ledLinkSend 只排環 ⇒ 板照講「已入環」，但回讀行自己寫住
             #   ready=0 ⇒ ⑧ 要食呢粒判 FAIL（舊寫法靠「丟棄（未連線／環滿）」措辭，而家冇呢句）。
             ["[LED] cmd: ~LED=ON → 已入環（ready=0 tx=0 drop=0 retry=0）"],
             [], [],
         ],
         # ⑥ FAIL＝ok=0 之後根本冇探索特徵；⑦ INFO＝構造上判唔到；⑧ FAIL＝板自己講 ready=0
         ["PASS", "PASS", "PASS", "PASS", "FAIL", "FAIL", "INFO", "FAIL", "INFO", "INFO"]),
        ("D 連到但唔係 Zengge（找不到服務）／冇 notify（report-on-change）",
         [
             ["[LED] st=IDLE(50 ms) tgt=(未定) ready=0 sub=0 gate=1 onAir=1 "
              "fromScan=0 fails=0 tx=0 drop=0 retried=0 ack=0/0 ms ring=0 gap=0 ms yield=0 ms ho=0"],
             [], [],
             ["[LED] 狀態 IDLE → SCANNING"],
             ["[LED] 連線燈帶 08:65:F0:20:8C:D0...",
              "[BLEBLOCK] led_connect=120000us ok=1 task=taskReadSerial core=1"],
             ["[LED] 找不到可寫特徵（不是 Zengge IOTBT 燈帶？）"],
             [],
             ["[LED] cmd: ~LED=ON → 已入環（ready=0 tx=0 drop=0 retry=0）"],
             [], [],
         ],
         ["PASS", "WARN", "INFO", "PASS", "PASS", "FAIL", "INFO", "FAIL", "INFO", "INFO"]),
        # E ＝本批新形態：鏈路全部同 A 一樣順利、幀入咗環，但 write-with-response 攞唔到 ack。
        #   舊寫法（no-response＋失敗照推 tail）構造上**永远**入唔到呢一格 ⇒ 板上
        #   「送咗幀但燈帶黑」分唔開係丟包定協議錯；而家呢行會落名講，判詞面先有得判。
        #   ⇒ 期望只有 ⑧ 由 PASS 翻 FAIL，其餘同 A 逐格相同（唔准靠「唔判」混過關）。
        (f"E 連住、入環，但寫入攞唔到 ack（write-with-response 重送滿 {lcr('LED_TX_RETRY_MAX')} 次）",
         [
             ["[LED] st=IDLE(120 ms) tgt=(未定) ready=0 sub=0 gate=0 onAir=0 "
              "fromScan=0 fails=0 tx=0 drop=0 retried=0 ack=0/0 ms ring=0 gap=0 ms yield=0 ms ho=0"],
             [], [],
             ["[LED] cmd: ~LED=scan → 下一次 IDLE 強制開一窗掃描（略過讓路閘一次）",
              "[LED] 狀態 IDLE → SCANNING",
              "[LED] 候選燈帶: IOTBTCD0 (08:65:F0:20:8C:D0 rssi=-71)"],
             ["[LED] 連線燈帶 08:65:F0:20:8C:D0...",
              "[BLEBLOCK] led_connect=2499876us ok=1 task=taskReadSerial core=1"],
             ["[LED] 就緒 svc=0000FFFF-0000-1000-8000-00805F9B34FB "
              "chr=0000FF01-0000-1000-8000-00805F9B34FB"],
             ["[LED] FF02 訂閱成功", "[LED] 狀態 SCANNING → READY"],
             ["[LED] cmd: ~LED=ON → 已入環（ready=1 tx=9 drop=0 retry=0）",
              "[LED] 寫入連續失敗 3 次 → 放棄呢格（20 B seq=0A）drop=1 ackmax=140 ms"],
             ["[LED] notify: power=on raw=0a ff 80 nled=140"],
             [],
         ],
         ["PASS", "PASS", "INFO", "PASS", "PASS", "PASS", "PASS", "FAIL", "PASS", "INFO"]),
    ]

    bad = 0
    # 0) 鏡像 LED 表 ⇄ 固件**逐格對帳**（要喺最前面：下面所有判詞都靠效果名／色／仲裁
    #    特權呢批抄手派生 ⇒ 固件郁咗一粒而呢度冇跟，十步判詞會集体過時，面板就會指住
    #    紅嘅話橙（錯嘅判詞比冇判詞更糟，同 §162 CS_* 嗰條紀律一樣）。
    n_led, led_bad, led_orphan = led_mirror_vs_firmware()
    print(f"[led] 鏡像表 == 固件: {'OK' if not led_bad else 'MISMATCH'} "
          f"compared={n_led} {led_bad[:4]}")
    if led_bad:
        bad += 1
    # 覆蓋下限：正則失效／源碼改結構 ⇒ 共同欄為零會構造性假 OK（照 §158 護欄口徑）
    ok_cov = n_led >= 60
    print(f"[led] 對帳覆蓋唔准空轉: {'OK' if ok_cov else 'MISMATCH'} compared={n_led}")
    if not ok_cov:
        bad += 1
    # 鏡像有、固件冇（或反之）嘅殭屍欄：對唔住數，唔准靠「唔比較」當無事發生
    print(f"[led] 鏡像／固件欄名互相存在: {'OK' if not led_orphan else 'MISMATCH'} "
          f"{led_orphan[:6]}")
    if led_orphan:
        bad += 1
    # 0b) `cfg_line()` ⇄ 固件 `hudConfigLog()` 欄序逐格對帳（同上面 LED 一條道理：
    #     呢行係「板回讀 [CFG] 對帳」嘅本地預測面。固件加／刪／改一格而呢度冇跟 ⇒
    #     枱架見到嘅係「欄數唔同」呢條假紅，判詞會將「固件改咗格式」讀做「配置未落板」，
    #     成頁 §124 對帳作廢（§170 加 `chg=` 就係實際踩過嘅一格）。
    n_cfg, cfg_bad = cfg_line_mirror_vs_firmware()
    ok_cfg = not cfg_bad and n_cfg >= 10
    print(f"[cfg] cfg_line == hudConfigLog 欄序: {'OK' if ok_cfg else 'MISMATCH'} "
          f"compared={n_cfg} {cfg_bad[:4]}")
    if not ok_cfg:
        bad += 1
    # 0c) hue 刻度 ⇄ 固件**一條直線**（位元組＝度數÷2）。枱架 2026-10-19 逐格目視五點全中：
    #     0x00 紅 0°／0x0A 橙 20°／0x3C 綠 120°／0x78 藍 240°／0xAA 桃紅 340°。
    #     舊三段映射立喺「Blue(240°)→0xAA(170)」呢個錯錨上 ⇒ h≥120° 全段送錯色（送藍出桃紅），
    #     已被五點否證 ⇒ 本閘同時釘兩樣：① 固件源碼唔准再出現嗰句錨／兩段斜率（否證過嘅
    #     假設唔准返生）；② 鏡像函數要逐點還原五格目視結果。
    try:
        hdr_txt = (SRC_DIR / "LedLink.h").read_text(encoding="utf-8", errors="replace")
    except OSError:
        hdr_txt = ""
    zombie = [s for s in ("(h - 120.0f) * 110.0f", "(h - 240.0f) * 85.0f", "110.0f / 120.0f")
              if s in hdr_txt]
    hue_anchor_ok = "h * 0.5f + 0.5f" in hdr_txt
    hue_pt_bad = []
    for hb, deg in ZENGGE_HUE_POINTS:
        got = rgb_to_hsv(*hsv_to_rgb(deg))[0]
        if got != hb:
            hue_pt_bad.append(f"{deg:.0f}°→{got:#04x}(期望 {hb:#04x})")
    ok_hue = bool(hdr_txt) and hue_anchor_ok and not zombie and not hue_pt_bad
    print(f"[led] hue=度數÷2 == 固件五點: {'OK' if ok_hue else 'MISMATCH'} "
          f"錨={hue_anchor_ok} 殭屍分段={zombie} 錯點={hue_pt_bad}")
    if not ok_hue:
        bad += 1
    # 0d) `[LED]` 取證行**欄序** ⇄ 固件（同 0b 一條道理：正則漂咗 ⇒ 判詞面會將「板講緊新欄」
    #     讀做「冇呢格」）。本批快照加咗 retried/ack/ring/gap 四粒、notify 改 raw=／nled=、
    #     排環多咗「寫入連續失敗」同「未送 N 格作廢」兩條新行、§186 再多咗快照 `ho=` 欄＋
    #     「射頻空檔等咗…請求收窗」一行 ⇒ 全部要食得到先算有判詞面。
    pr = LedLinkProbe()
    pr.feed("t", "[LED] st=READY(1 ms) tgt=AA:BB ready=1 sub=1 gate=0 onAir=1 fromScan=1 "
                 "fails=0 tx=9 drop=1 retried=2 ack=118/140 ms ring=3 gap=40 ms yield=0 ms ho=0")
    pr.feed("t", "[LED] notify: power=on raw=0a ff 80 nled=140")
    pr.feed("t", "[LED] 寫入連續失敗 3 次 → 放棄呢格（20 B seq=0A）drop=4 ackmax=140 ms")
    pr.feed("t", "[LED] 未送 3 格作廢（鏈斷）drop=7")
    pr.feed("t", "[LED] 射頻空檔等咗 20001 ms（車鏈無聲明）→ 請求收窗 handover=1")
    pr.feed("t", "[LED] cmd: ~LED=ON → 已入環（ready=1 tx=9 drop=0 retry=0）")
    want_keys = {"st", "held_ms", "tgt", "ready", "sub", "gate", "onAir", "fromScan",
                 "fails", "tx", "drop", "retried", "ack_ms", "ack_max_ms", "ring",
                 "gap_ms", "yield_ms", "ho"}
    ok_probe = (set(pr.snap) == want_keys and pr.snap["ack_ms"] == "118"
                and pr.snap["ack_max_ms"] == "140" and pr.snap["ring"] == "3"
                and pr.snap["ho"] == "0"
                and pr.ev["notify"] == 1 and pr.ev["txgiveup"] == 1
                and pr.ev["ringflush"] == 1 and pr.ev["handover"] == 1
                and ltx_cmd_ready(pr.last_cmd) is True)
    print(f"[led] [LED] 行欄序 == 固件: {'OK' if ok_probe else 'MISMATCH'} "
          f"keys={sorted(set(pr.snap) ^ want_keys)} ev="
          f"{[pr.ev[k] for k in ('notify', 'txgiveup', 'ringflush', 'handover')]}")
    if not ok_probe:
        bad += 1
    # 0e) `fw_view()` 嘅换算／守門常量 ⇄ 固件源文**逐格對帳**（同上面 0/0b 一條道理：
    #     呢欄係「幀解碼對帳」嘅「固件讀到」判詞來源，V2 面板同 inject 判詞都食佢。
    #     固件郁咗一粒閘值（510／1023／0xFF／127／8192…）而呢度冇跟 ⇒ 面板印出
    #     「板會畫 X」而板其實畫 Y；正則空轉唔准當全部通過，覆蓋下限一齊釘。
    n_fwv, fwv_bad = fw_view_mirror_vs_firmware()
    ok_fwv = not fwv_bad and n_fwv >= 25
    print(f"[fwv] fw_view == 固件换算／守門: {'OK' if ok_fwv else 'MISMATCH'} "
          f"compared={n_fwv} {fwv_bad[:4]}")
    if not ok_fwv:
        bad += 1
    # 0e1) 通用「死欄」匯總行（0e2 教訓嘅一般化，唔係 belt 專用閘）：codec 有提取、
    #      DEFAULTS 冇登記 ⇒ 頭幀必然 0；能不能送非零只取決於本檔有冇其他地方識呢格
    #      （控件／劇本參數／觸發清單）。只食 FIELDS／FIELD_EXTRACTED／DEFAULTS 三份
    #      現狀 ＋ 本檔源文一讀，唔准抄欄名清單（抄一份就係第二份真相）。呢條嘅價值：
    #      固件往後新增一格 vdfGet 而工具未跟，喺每次 selfcheck 都要露名，唔准靜默
    #      送 0（belt 舊形態「位表 5 格／DEFAULTS 得 2／控件 0」就係咁瞓咗成個 §126④）。
    #      ⚠ `unreachable` 刻意唔判死：嗰四格（tpmsTypeAuto／exteriorColor／
    #      vdcTelltaleOn／tcTelltaleOn）嘅語義未實車證實、控件未拍板 ⇒ 先確保取證可見，
    #      唔准為咗「行數變靚」默默登記 DEFAULTS（冇控件嘅登記正正係假安心來源）。
    dead_nd = sorted(n for n in FIELD_EXTRACTED if n in FIELDS and n not in DEFAULTS)
    self_src = Path(__file__).resolve().read_text(encoding="utf-8", errors="replace")
    dead_known = [n for n in dead_nd if f'"{n}"' in self_src]
    dead_unreach = [n for n in dead_nd if f'"{n}"' not in self_src]
    ok_fields = len(FIELD_EXTRACTED) >= 50   # 正則空轉 ⇒ 匯總行會變「全部通過」假象
    print(f"[fields] 死欄匯總（codec 提取／DEFAULTS 冇登記）: "
          f"{'OK' if ok_fields else 'MISMATCH'} extracted={len(FIELD_EXTRACTED)} "
          f"本檔已識={dead_known} 構造上送唔到={dead_unreach}")
    if not ok_fields:
        bad += 1
    # 0e2) 安全帶 5 格：派生 bit 序、DEFAULTS 登記、codec 提取、`[RAW76] belt=` 取證欄
    #      四邊要同存同在。呢條閘存在嘅理由係舊形態「位表有 5 格／DEFAULTS 得 2 格／
    #      面板 0 格控件」本檔任何一條既有閘都捉唔到（`[fwv]` 只核换算常量、
    #      `check_raw76_alignment.py` 只核 DEFAULTS ⊂ 位表）⇒ 枱架靜默送 belt=00，
    #      用家以為自己測過 §126④ 嗰格。
    try:
        tesla_txt = (SRC_DIR / "TeslaSerial.cpp").read_text(
            encoding="utf-8", errors="replace")
    except OSError:
        tesla_txt = ""
    belt_bad = [] if len(BELT_BITS) == 5 else [
        f"snap.seatbeltBits 解出 {len(BELT_BITS)} 格（預期 5）"]
    belt_bad += [f"{n} 唔喺位表" for n, _b in BELT_BITS if n not in FIELDS]
    belt_bad += [f"{n} 冇 DEFAULTS 登記" for n, _b in BELT_BITS if n not in DEFAULTS]
    belt_bad += [f"{n} codec 冇 vdfGet" for n, _b in BELT_BITS if n not in FIELD_EXTRACTED]
    if [b for _n, b in BELT_BITS] != list(range(len(BELT_BITS))):
        belt_bad.append("bit 序唔係 0..n-1 遞增 ⇒ 面板標籤同派生式要一齊改口徑")
    if "belt=%02X" not in tesla_txt:
        belt_bad.append("[RAW76] 行冇 belt= 欄")
    ok_belt = not belt_bad
    print(f"[belt] 安全帶 5 格注入面 == 固件: {'OK' if ok_belt else 'MISMATCH'} "
          f"bits={[b for _n, b in BELT_BITS]} {belt_bad[:4]}")
    if not ok_belt:
        bad += 1
    # 0e3) 長按觸發模擬嘅來源清單 ⇄ 固件：欄名要喺位表（改名 ⇒ `_cfg_trig_spec()`
    #      舊寫法會 KeyError，長按掣無效兼cause 只喺 terminal 有 traceback），
    #      數目＋次序要對得起 `kTrigSourceOpts`（下拉由 CFG_FIELDS 派生，兩邊錯一格
    #      就係「面板揀右滾輪、板上按住嘅係左控制鍵」）。
    trig_bad = [f"{n} 唔喺位表" for n, _lbl in TRIG_SOURCES if n not in FIELDS]
    trig_opts = (CFG_FIELDS.get("trig_src") or {}).get("opts")
    if trig_opts is None:
        trig_bad.append("CFG_FIELDS 解唔到 trig_src 下拉")
    elif len(trig_opts) != len(TRIG_SOURCES):
        trig_bad.append(f"固件 {len(trig_opts)} 格／工具 {len(TRIG_SOURCES)} 格")
    ok_trig = not trig_bad
    print(f"[trig] 觸發來源清單 == 固件: {'OK' if ok_trig else 'MISMATCH'} "
          f"sources={len(TRIG_SOURCES)} {trig_bad[:4]}")
    if not ok_trig:
        bad += 1
    # 0f) 面板判詞文案入面嗰組**固件節拍常數** ⇄ src/LedLink.cpp（照 0／0b／0e 口徑）：
    #     ④／⑤ 兩步嘅 tmo_v／note 文案同 case E 個名一向人手抄住「170 ms」「12 s」「3 次」。
    #     固件調過呢三粒（重送節拍正正係本批 §170 調嘅嘢）而面板照印舊數 ⇒ 用家會照住
    #     一個固件早已唔再做嘅節拍去解讀 `gap=`／`ackmax=` 嗰手實數；最壞係「冇抄到」
    #     當「冇呢閘」。故常數讀唔到即紅，唔畀兜底值。
    need_c = ("LED_TX_MIN_GAP_MS", "LED_TX_RETRY_MAX", "LED_SCAN_YIELD_MAX_MS")
    miss_c = [k for k in need_c if k not in lc]
    # 單位守門：gap 一旦 ≥ 1 s，文案嗰粒「ms」就係錯單位（唔係固件唔郁，係本檔讀錯口徑）
    ok_unit = lc.get("LED_TX_MIN_GAP_MS", 1) < 1000
    ok_pos = all(lc.get(k, 0) > 0 for k in need_c)
    ok_lc = not miss_c and ok_unit and ok_pos
    print(f"[led] 排環節拍常數 == 固件: {'OK' if ok_lc else 'MISMATCH'} "
          f"gap={lc.get('LED_TX_MIN_GAP_MS')} retry={lc.get('LED_TX_RETRY_MAX')} "
          f"yield={lc.get('LED_SCAN_YIELD_MAX_MS')}ms 缺={miss_c}")
    if not ok_lc:
        bad += 1
    # 0g) tag 口徑閘（下拉清單 `LOG_TAGS` ＋計數面 `TAG_IN_LINE_RE`）：呢兩粒正則冇任何
    #     固件常數可以對帳 ⇒ 佢哋收窄係**靜默**嘅失效形態：板明明吐緊 [FlightLog]，
    #     下拉清單睇落「冇呢粒 tag」（§158 兩字 tag 嗰輪同一類，只係方向相反）。
    #     三条規則全部用**合成樣本**釘，唔准喺呢度釘死固件嘅 tag 名（固件改名會假紅）：
    #       ① 兩字（[CS]／[BG]）兩邊都要收；② CamelCase（[FlightLog]／[TeslaSerial]）兩邊都要收；
    #       ③ 首粒細寫／單粒（[o]／[info]）兩邊一律唔准收——源碼 escaped quote 砌出嘅假括號
    #          （HudPortal.cpp `f.opts[o]`）一旦入列，下拉就俾垃圾佔位，真 tag 反而擠唔落。
    #     再加一條**獨立參照**：只喺 `Serial.print*("[TAG] …` 呢個位取 tag（位勢唔同、
    #     字面類 independently 寫），佢食到而清單食唔到 ⇒ 逐粒點名。實測本閘用舊
    #     [A-Z0-9_] 類會紅（點名 Display/FlightLog/FreeRTOS/System/TeslaBleHost/TeslaSerial），
    #     唔係永綠嘅空閘。最後照 0b／0e 口徑釘一條覆蓋下限，防掃描結構性空轉。
    tag_cases = [("CS", True), ("BG", True), ("S134G", True),
                 ("FlightLog", True), ("TeslaBleHost", True), ("FreeRTOS", True),
                 ("o", False), ("info", False), ("x1", False)]
    tag_shape_bad = []
    for tok, want in tag_cases:
        line = f"[{tok}] notify: power=on"
        got_count = TAG_IN_LINE_RE.search(line) is not None
        got_scan = TAG_RE.search('"' + line + '"') is not None
        if got_count != want or got_scan != want:
            tag_shape_bad.append(f"{tok}: scan={got_scan} count={got_count} want={want}")
    tag_ref_re = re.compile(r'Serial\.(?:print\w*|printf)\(\s*"\[\s*'
                            r'([A-Za-z][A-Za-z0-9_]{0,15})\]')
    ref_tags = set()
    for pth in sorted(SRC_DIR.glob("*.[ch]")) + sorted(SRC_DIR.glob("*.cpp")):
        try:
            ref_tags.update(m.group(1) for m in
                            tag_ref_re.finditer(pth.read_text(encoding="utf-8",
                                                                errors="replace")))
        except OSError:
            continue
    tag_blind = sorted(t for t in ref_tags if t[0].isupper() and t not in LOG_TAGS)
    ok_tag = not tag_shape_bad and not tag_blind and len(LOG_TAGS) >= 40
    print(f"[tag] 取證 tag 口徑（下拉==計數，CamelCase 要收、細寫首粒唔准收）: "
          f"{'OK' if ok_tag else 'MISMATCH'} 清單={len(LOG_TAGS)} 參照={len(ref_tags)} "
          f"盲粒={tag_blind} 形態={tag_shape_bad}")
    if not ok_tag:
        bad += 1
    # 0h) `[LED]` 取證行**帳目** ⇄ 固件（§186 老實交：呢粒閘係本批踩出嚟嘅洞先補起嘅）。
    #     0d 只釘快照嗰一行嘅欄序、0g 只釘 tag 口徑 ⇒ 「新加一行固件輸出」呢件事構造上冇人
    #     問：本批补咗「射頻空檔等咗…請求收窗」嘅正則，但**冇閘驗證佢食到**。漏補嘅形態係
    #     「板上講緊等唔到射頻空檔、判詞面當佢冇講」⇒ 用家會將佢讀做「協議錯／MAC 錯」。
    #     規則：固件每一格 `Serial.print*("[LED] …")` 都要喺 PARSED（正則＋今日字面樣板＋
    #     可觀察量，並要真經 feed() 路由到）或 KEPT（明文承認「只留原文、唔解析」＋講明點解）
    #     出現；樣板食唔住任何一格＝固件已改字（紅）、同一格兩份認領＝第二份真相（紅）。
    #     覆蓋下限照 0／0b／0g 口徑：掃唔到行（固件改結構）唔准當全綠。
    n_fw_led, n_parsed, n_kept, ledger_bad = led_evidence_ledger_vs_firmware()
    ok_ledger = (not ledger_bad and n_fw_led >= 25 and n_parsed + n_kept >= n_fw_led)
    print(f"[led] [LED] 取證行帳目（每格都要有人認領）: {'OK' if ok_ledger else 'MISMATCH'} "
          f"固件行={n_fw_led} 解析={n_parsed} 只留原文={n_kept} {ledger_bad[:4]}")
    if not ok_ledger:
        bad += 1
    # 0i) 具名形色探針（0x74／0xA0／E1 03／3B 25）嘅**契約面** ⇄ 固件段①（§187）。
    #     0h 只證「板講嘅行有人認領」，唔證「呢條探針固件真有 encode」：呢批正正係
    #     「Mac 工具印得出幀、板上條路根本唔存在」最容易復發嘅格 ⇒ 呢度釘宣告＋頭字節＋
    #     host 對帳檔覆蓋＋容量口徑（兩份 MAX_PAYLOAD 就係兩份真相）。
    #     逐 byte 嗰一半喺 `bash tools/led_probe_host.sh`（譯固件本體，非抄本）。
    n_src, src_bad = led_probe_vs_sources()
    ok_probe = (not src_bad and n_src >= 20)
    print(f"[led] 具名探針契約面（固件段① 真有 encoder／容量同口徑）: "
          f"{'OK' if ok_probe else 'MISMATCH'} 格={n_src} {src_bad[:4]}")
    if not ok_probe:
        bad += 1
    for name, script, expect in cases:
        app = App.__new__(App)
        app.sender = Sender()
        app.probe = LedLinkProbe()
        app._ltx_seen = 0
        app._ltx = None
        app.ltx_out = Out()
        app.ltx_state_lbl = W()
        app.ltx_run_btn = W()
        app.ltx_snap_lbl = W()
        app.ltx_mac_var = W()
        app.sent = []
        app.send_text_cmd = lambda c: app.sent.append(c)
        app.root = W()
        app.led_test_run()
        for lines in script:
            for i, tx in enumerate(lines):
                app.probe.feed(f"00:00:0{i}.500", tx)
            before = len(app.ltx_out.rows)
            app._ltx_tick()
            if len(app.ltx_out.rows) == before:      # 本步 judge 未回 ⇒ 用時鐘到期收口
                app._ltx["deadline"] = 0.0
                app._ltx_tick()
        got = [k for k, _ in verdicts(app.ltx_out)]
        ok = got == expect
        print(f"[ltx] {name}: {'OK' if ok else 'MISMATCH'} got={got} expect={expect}")
        if not ok:
            bad += 1

    # —— 餵食水位（`_ltx_poll`）：呢度錯嘅話判詞會「板上講過但工具冇見過」，最難取證 ——
    class _Null:
        def configure(self, **k): pass
        def after(self, ms, fn): pass
    class Ring:
        def __init__(self):
            self.log_lines = []
            self.log_total = 0
            self.log_base = 0
            self.log_max = 3000      # 同 Sender.log_max_lines 同一口徑（截頭會移 base）
            self.stop_evt = threading.Event()
        def push(self, text):
            self.log_lines.append(("00:00:00.000", text))
            self.log_total += 1
            over = len(self.log_lines) - self.log_max
            if over > 0:
                del self.log_lines[:over]
                self.log_base += over
    ring = Ring()
    app = App.__new__(App)
    app.sender = ring
    app.probe = LedLinkProbe()
    app._ltx_seen = 0
    app._ltx = None
    app.ltx_snap_lbl = _Null()
    app.root = _Null()
    ring.push("[RAW76] 唔關事嘅行")
    ring.push("[LED] 狀態 IDLE → SCANNING")
    ring.push("[LED] notify: power=on raw=0a ff 80 nled=140")
    app._ltx_poll()
    ok = (app.probe.ev["scan"] == 1 and app.probe.ev["notify"] == 1 and app._ltx_seen == 3)
    print(f"[ltx] 餵食增量: {'OK' if ok else 'MISMATCH'} ev={app.probe.ev['scan']},"
          f"{app.probe.ev['notify']} seen={app._ltx_seen}")
    bad += 0 if ok else 1
    # 截頭（ring 溢出）⇒ 要承認睇唔到幾多行，並照食留存行，唔准假裝「板上冇講」
    ring.log_max = 2
    for i, tx in enumerate(("[LED] 車鏈空轉逾 12000 ms 未讓完 → 放行燈帶掃描一窗",
                            "[LED] createClient 失敗（NimBLE 未就绪／內部 RAM 唔夠）",
                            "[LED] FF02 訂閱成功")):
        ring.push(tx)                 # 序號 3,4,5；留存 [4,5]、base=4 ⇒ 第 3 行真係睇唔到
    app._ltx_poll()
    ok2 = (app.probe.skipped == 1 and app.probe.ev["connfail"] == 1
           and app.probe.ev["subok"] == 1 and app._ltx_seen == 6)
    print(f"[ltx] 截頭承認: {'OK' if ok2 else 'MISMATCH'} skipped={app.probe.skipped} "
          f"connfail={app.probe.ev['connfail']} subok={app.probe.ev['subok']} "
          f"seen={app._ltx_seen}")
    bad += 0 if ok2 else 1
    # 新 Sender（計數歸零）唔准計入 skipped
    ring.log_lines = [("00:00:09.000", "[LED] 狀態 IDLE → SCANNING")]
    ring.log_total = 1
    ring.log_base = 0
    app._ltx_seen = 6
    app._ltx_poll()
    ok3 = (app.probe.skipped == 1 and app.probe.ev["scan"] == 2 and app._ltx_seen == 1)
    print(f"[ltx] 新會話起錨: {'OK' if ok3 else 'MISMATCH'} skipped={app.probe.skipped} "
          f"scan={app.probe.ev['scan']} seen={app._ltx_seen}")
    bad += 0 if ok3 else 1

    # —— `_led_log_poll` 簿記（§166① 同類收口，照 §167 V2 9b 口徑用假 sender＋假 Text）——
    #   判詞：正常增量由**前錨** lo=seen-base 切片（尾錨 lines[-new:] 喺 total 起錨後
    #   再 append 會食返已畫行 ⇒ 重複 notify 入判據面）；截頭截走未畫行 ⇒ 兜底全量
    #   重畫＋水位追即時 total（食舊 snapshot 就係第二次重複畫）。
    #   §189 加多兩格：同一條 poll 現在仲要①餵 probe＋②每 LED_SNAP_REQUEST_TICKS 拍
    #   排一格 `~LED`＋③畫連線狀態文字 ⇒ 假 sender 要照真 `Sender` 一齊有 led／log 兩面
    #   同 `send_cmd`，唔准靠「嗰面冇事做」過閘。
    class LedRing:
        def __init__(self):
            self.led_lines, self.led_total, self.led_base = [], 0, 0
            self.led_max_lines = 4
            self.log_lines, self.log_total, self.log_base = [], 0, 0
            self.sent = []                    # send_cmd 落嘅字面（只證「已排入」）
        def send_cmd(self, text):
            self.sent.append(text)
        def push(self, text):
            # 兩面各自嘅原文口徑照真 `Sender`：log 面留裸行（probe 食呢面），
            #   led 面留工具打咗時間戳嘅行（面板畫呢面）。ok4/ok5 斷言嘅係裸行，
            #   呢度加前綴會令兩條舊閘紅 ⇒ 要改就照真_sender_兩面一齊改，唔准單改一面。
            self.log_lines.append((f"00:00:{self.log_total:02d}.000", text))
            self.log_total += 1
            self.led_lines.append(text)
            self.led_total += 1
            over = len(self.led_lines) - self.led_max_lines
            if over > 0:
                del self.led_lines[:over]      # 同 Sender._read_loop：原地 del＋移 base
                self.led_base += over
    class _Txt:
        def __init__(self):
            self.rows = []
        def configure(self, **_k): pass
        def insert(self, _pos, text):
            self.rows.extend(t for t in text.split("\n") if t)
        def delete(self, _a, b):
            if b == "end":
                self.rows = []
            else:
                self.rows = self.rows[int(b.split(".")[0]) - 1:]
        def see(self, _p): pass
        def index(self, _p): return f"{len(self.rows) + 1}.0"
    class _Lbl:
        def __init__(self):
            self.text, self.fg = "", ""
        def configure(self, **kw):
            self.text = kw.get("text", self.text)
            self.fg = kw.get("foreground", self.fg)
    lring = LedRing()
    app2 = App.__new__(App)
    app2.sender = lring
    app2._led_seen = 0
    app2.led_log = _Txt()
    app2.led_status_lbl = _Null()
    app2.root = _Null()
    app2.probe = LedLinkProbe()
    app2._ltx_seen = 0
    app2._led_snap_tick = 0
    app2._led_snap_err = ""
    app2.led_link_lbl = _Lbl()
    for tx in ("[LED] a", "[LED] b", "[LED] c", "[LED] d", "[LED] e", "[LED] f"):
        lring.push(tx)                 # cap=4 ⇒ base=2，留存 c,d,e,f（絕對 2..5）
    app2._led_seen = 2                 # 面板已畫 a,b ⇒ 正常路徑應該只補 c,d,e,f 各一次
    app2._led_log_poll()
    ok4 = (app2.led_log.rows == ["[LED] c", "[LED] d", "[LED] e", "[LED] f"]
           and app2._led_seen == 6)
    print(f"[ltx] LED 面板前錨增量: {'OK' if ok4 else 'MISMATCH'} rows={app2.led_log.rows} "
          f"seen={app2._led_seen}")
    bad += 0 if ok4 else 1
    lring.push("[LED] g")
    lring.push("[LED] h")              # total=8, base=4 ⇒ 绝对 1..3 已被截走
    app2._led_seen = 1                 # 水位落後至 base 之前 ⇒ 構造上無法增量，必須兜底重畫
    app2.led_log.rows = []
    app2._led_log_poll()
    ok5 = (app2.led_log.rows == ["[LED] e", "[LED] f", "[LED] g", "[LED] h"]
           and app2._led_seen == 8)
    print(f"[ltx] LED 截頭兜底重畫: {'OK' if ok5 else 'MISMATCH'} rows={app2.led_log.rows} "
          f"seen={app2._led_seen}")
    bad += 0 if ok5 else 1

    # —— §189 連線狀態文字三格閘（主動問板／節拍／餵食源）——
    #   呢度守嘅失效形態：①「已連線」由字串匹配最後一行得嚟 ⇒ 一條舊 `Ready` 綠一世；
    #   ②用家要自己記得掑「快照」掣先有狀態；③V2 冇 §26 tab ⇒ 冇人餵 probe，連線行
    #   構造性永久「未取證」。判詞全部算式化，唔靠目視面板。
    ok6 = lring.sent == ["~LED"] and app2._led_snap_tick == 2
    for _ in range(LED_SNAP_REQUEST_TICKS - 1):
        app2._led_log_poll()           # tick 追到下一整數倍嗰拍先再問一次
    ok7 = (lring.sent == ["~LED", "~LED"]
           and app2._led_snap_tick == 2 + LED_SNAP_REQUEST_TICKS - 1)
    print(f"[ledsnap] 問板節拍（第一拍即問＋之後每 {LED_SNAP_REQUEST_TICKS} 拍一格）: "
          f"{'OK' if ok6 and ok7 else 'MISMATCH'} tick={app2._led_snap_tick} "
          f"sent={lring.sent}")
    bad += 0 if (ok6 and ok7) else 1
    lring.push("[LED] st=READY(1234 ms) tgt=08:65:F0:20:8C:D0 ready=1 sub=1 gate=1 "
               "onAir=1 fromScan=1 fails=0 tx=6 drop=0 retried=0 ack=59/121 ms "
               "ring=0 gap=0 ms yield=0 ms ho=0")
    app2._led_log_poll()               # 餵食源：_led_log_poll 都要餵到 probe（V2 靠呢條）
    sp = app2.probe.snap
    ok8 = (sp.get("st") == "READY" and sp.get("ring") == "0"
           and "st=READY" in app2.led_link_lbl.text and app2.led_link_lbl.fg == "#0c0")
    print(f"[ledsnap] 快照入 probe＋狀態文字照欄渲染（唔係字串猜）: "
          f"{'OK' if ok8 else 'MISMATCH'} snap={sp.get('st')} lbl={app2.led_link_lbl.text[:60]!r}")
    bad += 0 if ok8 else 1
    # 斷線（sender 無）⇒ 舊快照唔准繼續綠（過期警告必須出現）
    app2.sender = None
    app2._led_log_poll()
    ok9 = ("⚠" in app2.led_link_lbl.text and app2.led_link_lbl.fg == "#f80")
    print(f"[ledsnap] 斷線後舊快照唔准假綠: {'OK' if ok9 else 'MISMATCH'} "
          f"lbl={app2.led_link_lbl.text[:70]!r}")
    bad += 0 if ok9 else 1

    # —— `_log_status()` 行速算式閘（取證面「行/秒」呢格嘅讀數契約）——
    #   舊寫法分母食 `(now - last)`＝wall clock 減 log_total（兩個唔同單位相減），
    #   分母永遠係 epoch 級 ⇒ rate 恆 1e-7、面板永遠印「0.0 行/秒」。呢個唔係「冇讀到
    #   嘢」而係「讀到一個構造上永遠慢嘅假數」：用家會照呢格判板吐得慢。
    #   判詞：①間隔 1 s、累計 37 行 ⇒ 讀數必須落喺 30~45（舊算式即刻 0.0）；
    #   ②窗口未夠 LOG_RATE_MIN_WINDOW_S ⇒ 報 --/-- **且唔准起新錨**（起咗就永遠凑唔夠，
    #     呢格會構造性永久 --/--）；③新 Sender（total 歸零）⇒ 報 --/--。
    #   唔開真 port：假 sender 只求 log_total/log_lines/log_tags/log_crash 四格齊。
    class _StatLbl:
        def __init__(self): self.text = ""
        def configure(self, **kw): self.text = kw.get("text", self.text)
    class _StatSender:
        def __init__(self, total):
            self.log_total = total
            self.log_lines = ["x"] * total
            self.log_max_lines = 3000
            self.log_crash = 0
            self.tx_frames = 0
            self.reader_error = None
            self.log_tags = {"RAW76": total}
    app3 = App.__new__(App)
    app3.log_stat_lbl = _StatLbl()
    app3.log_tagcount_lbl = _StatLbl()
    app3._log_shown_rows = 0
    app3.sender = _StatSender(37)
    app3._log_at = (time.time() - 1.0, 0)
    app3._log_status()
    m_rate = re.search(r"(-?\d+\.\d) 行/秒", app3.log_stat_lbl.text)
    rate_val = float(m_rate.group(1)) if m_rate else -1.0
    ok_lr = 30.0 <= rate_val <= 45.0
    print(f"[ltx] 取證行速算式（1 s/37 行 ⇒ ~37 行/秒，舊算式恆 0.0）: "
          f"{'OK' if ok_lr else 'MISMATCH'} rate={rate_val} text={app3.log_stat_lbl.text[:70]}")
    bad += 0 if ok_lr else 1

    # ②短窗口：唔報＋唔起錨 ⇒ 下一拍湊夠長度先至報得出嚟（起咗錨就永遠 --/--）
    app3._log_at = (time.time(), 0)
    app3._log_status()
    short_ok = "  --/-- 行/秒" in app3.log_stat_lbl.text
    still_anchored = app3._log_at[1] == 0 and (time.time() - app3._log_at[0]) < 0.4
    ok_ls = short_ok and still_anchored
    print(f"[ltx] 短窗口唔報、亦唔准起新錨: {'OK' if ok_ls else 'MISMATCH'} "
          f"no_rate={short_ok} anchor_kept={still_anchored}")
    bad += 0 if ok_ls else 1

    # ③新 Sender：log_total 歸零 ⇒ 唔准印負數速率（「-10.0 行/秒」構造上唔可能存在），
    #   重新起錨、呢一輪唔報就係全部。
    app3.sender = _StatSender(0)
    app3._log_at = (time.time() - 1.0, 999)
    app3._log_status()
    neg_rate = re.search(r"-\d+\.\d 行/秒", app3.log_stat_lbl.text)
    ok_ln = "  --/-- 行/秒" in app3.log_stat_lbl.text and neg_rate is None
    print(f"[ltx] 新 Sender total 歸零唔准印負速率: "
          f"{'OK' if ok_ln else 'MISMATCH'} text={app3.log_stat_lbl.text[:70]}")
    bad += 0 if ok_ln else 1

    # 收窗路徑：`_on_close` 要嘛經過 `toggle_conn` 嗰條 join（確定放串口），要嘛
    #   喺放嘅過程炸咗都要 destroy（唔准為報錯留低未關嘅窗）。呢度唔開真 port，
    #   只校接線次序：stop → join → destroy。舊寫法冇 WM_DELETE 處理，呢段係源頭。
    class _CloseEvt:
        def __init__(self, rec): self.rec = rec
        def set(self): self.rec.append("stop")
    class _CloseReader:
        def join(self, timeout=None): pass
        def is_alive(self): return False
    class _CloseSender:
        def __init__(self, rec, boom=False):
            self.rec = rec; self.boom = boom
            self.stop_evt = _CloseEvt(rec); self._reader = _CloseReader()
        def join(self, timeout=None):
            if self.boom:
                raise OSError("假串口：join 之前炸")
            self.rec.append("join")
        def is_alive(self): return False
    class _CloseRoot:
        def __init__(self): self.destroyed = 0
        def destroy(self): self.destroyed += 1

    rec = []
    cr = _CloseRoot()
    appc = App.__new__(App)
    appc.root = cr; appc.conn_btn = _Null(); appc.stat_lbl = _Null()
    appc.sender = _CloseSender(rec)
    appc._on_close()
    ok6 = cr.destroyed == 1 and rec == ["stop", "join"]
    print(f"[ltx] 收窗經過放串口（stop→join→destroy）: "
          f"{'OK' if ok6 else 'MISMATCH'} rec={rec} destroyed={cr.destroyed}")
    bad += 0 if ok6 else 1

    cr2 = _CloseRoot()                       # 放串口半路炸 ⇒ 窗照樣要關到
    appc2 = App.__new__(App)
    appc2.root = cr2; appc2.conn_btn = _Null(); appc2.stat_lbl = _Null()
    appc2.sender = _CloseSender([], boom=True)
    try:
        appc2._on_close()
        ok7 = cr2.destroyed == 1
    except Exception:
        ok7 = False
    print(f"[ltx] 放串口失敗仍收到窗: {'OK' if ok7 else 'MISMATCH'} "
          f"destroyed={cr2.destroyed}")
    bad += 0 if ok7 else 1
    return bad


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "--selfcheck":
        sys.exit(1 if _ltx_selfcheck() else 0)
    if len(sys.argv) > 1 and sys.argv[1] == "--led-probe-check":
        # 對帳用**固件本體**編出嘅 host 映像（`tools/led_probe_host.sh` 一鍵編＋跑）
        if len(sys.argv) < 3:
            raise SystemExit("用法：--led-probe-check <tools/led_probe_host.bin>"
                             "（或直接跑 tools/led_probe_host.sh）")
        sys.exit(led_probe_check_main(sys.argv[2]))
    root = tk.Tk()
    App(root)
    root.mainloop()

if __name__ == "__main__":
    main()
