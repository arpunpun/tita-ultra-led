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
import threading
from pathlib import Path

try:
    import tkinter as tk
    from tkinter import ttk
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

# ---------------------------------------------------------------- 发送线程
class Sender(threading.Thread):
    def __init__(self, port, baud=115200, tpms_cfg=None):
        super().__init__(daemon=True)
        self.ser = serial.Serial(port, baud, timeout=1)
        self._wlock = threading.Lock()   # raw76 幀與 '~' 命令共用同一串口，逐次寫入要排隊
        self.stop_evt = threading.Event()
        self.state = dict(DEFAULTS)
        self.tpms = tpms_cfg or default_tpms_cfg()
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
                    frame = pack_frame(mux_tpms(self.state, self.tpms, self.tx_frames))
                    with self._wlock:
                        self.ser.write(ENVELOPE + frame)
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
        drive = ttk.Frame(nb); nb.add(drive, text="行車 / 顯示光暗")
        lights = ttk.Frame(nb); nb.add(lights, text="燈光 / 車門")
        tpmsf = ttk.Frame(nb); nb.add(tpmsf, text="胎壓 TPMS")
        apf = ttk.Frame(nb); nb.add(apf, text="AP / 警示燈效")
        misc = ttk.Frame(nb); nb.add(misc, text="充電 / 其他")
        ledtab = ttk.Frame(nb); nb.add(ledtab, text="LED 燈帶")
        cfgtab = ttk.Frame(nb); nb.add(cfgtab, text="§124 配置 / WiFi config")
        self.build_config_tab(cfgtab)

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
        self.slider(misc, "車頭溫度 temperature raw（純渲染）", "temperature", 0, 2047)
        # ★ 盲點破解（2026-10-10）：tempIdx 多工溫度感知器
        self.option(misc, "溫度源 tempIdx（多工器）", "tempIdx",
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

        self.push()

    # ---------------- 控件 helpers ----------------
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
        f = ttk.Frame(parent); f.pack(fill="x", pady=1)
        v = tk.IntVar(value=DEFAULTS.get(key, 0))
        lbl = ttk.Label(f, text=label, width=42, anchor="w")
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
        f = ttk.Frame(parent); f.pack(fill="x", pady=1)
        ttk.Label(f, text=label, width=42, anchor="w").pack(side="left")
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
