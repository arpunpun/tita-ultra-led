#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
HUD 離車調試介面（§83／§83.5）— 唔使落車，喺桌面直接模擬 76-byte raw76 幀注入 TITA HUD。

原理：韌體 TeslaSerial §80 嘅 USB 調試通道狀態機（processStreamByte），信封
前綴 `0xA5 0xA5 0x5A`（**§91④ 起**），跟住 76 byte 先係 payload。
⚠ 版本要夾：§80～§91③ 嘅韌體只認兩粒 A5（冇 check 0x5A），嗰時多送一粒 0x5A
  會變成 payload[0] ⇒ 成幀移位一格、解碼全亂（§83 RXPROBE 實測過）。呢個「移位一格」
  同「USB 漏一粒 byte」係同一個失效形態，而舊狀態機兩者都冇保護 ⇒ 正正係 §5.8
  「欄位竄入（speed=256/380）」嘅根因。§91④ 補咗第三粒同位 byte 之後：漏 byte ⇒
  讀唔到 0x5A ⇒ 丟幀並重新對齊，唔會渲染錯位欄位（偽同機率 1/65,536 → 1/16,777,216）。
  所以**用本工具之前先確認板入面係咪 §91④ 或之後嘅映像**；`inject_scenarios.py
  --selfcheck` 會點名呢條契約（源碼有冇 check 0x5A × ENVELOPE 有冇 3 byte）。
本工具按 Raw76Codec.cpp 嘅 RAW76_FIELDS 位表（LSB-first）即時砌幀，
10Hz 推送 ⇒ 檔位/車速/舵角/燈/煞車/充電/車門/亮度/胎壓/AP 全部可調，目視驗證 UI 渲染。

§83.5 新增：
  * 車機光暗：displayBrightness（位表 7 bit ⇒ 上限 127，非 255）＋ displayOn／
    isDarkMode／ambientLightColor（16bit RGB565 raw）。
  * 胎壓 TPMS：協議係 mux（每幀只報一輪）⇒ 本工具每幀循環
    FL→FR→RL→RR（Raw76Codec.cpp:437 官方編碼 0=FL/1=FR/2=RL/3=RR），
    pressure raw ×0.025 bar（韌體只收 0<raw<200，見同處守門）。
    「模擬TPMS發送」唔打勾 ⇒ tpmsPressure=0（raw=0 俾韌體丟棄 ⇒
    car.tpmsReceived 永遠唔會 set ＝ 無數據態）。
  * 燈效/AP 測試場景控件：autopilotState、handsOnState、accState、
    fusedSpeedLimit、forwardCollisionWarning(0-3)、laneDepartureWarning、
    brakeLightStatus、lightingState(0-7 選單)、highBeamStatus、frontFog、
    hazard、BSM、horn、sentry、simpleLock、chargeStatus、加热電池、odometer。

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
# §91④（2026-10-10）：信封補返第三粒同位 byte 0x5A（§83 嗰條「唔好再 prepend 0x5A」
#   係記錄**舊韌體冇 check** 呢件事，唔係協議設計；而家韌體 check 咗，工具就要送）。
#   ⇒ 信封 = A5 A5 5A，跟住先係 76-byte raw76 payload。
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
# ★ §86⑤（2026-10-09 取證）：欄位「顯示單位 → raw76 tic」嘅增益表
# ----------------------------------------------------------------------------
# raw76 嘅 `steeringAngle` 係 14-bit、0.1°/tic、中心 8192（src/Raw76Codec.cpp:43
# ＋ :195 `raw−8192` ＋ :367 `/10`）。本 GUI 嘅 slider 一直寫「舵角 °」、範圍 ±360，
# 但 collect() 將個數**直接**加 8192 入欄 ⇒ 拖到 360 实际只係 36.0°，差 10 倍。
# 老實講：用家投訴「光毯喺 python 試唔到車上效果」有兩半原因，呢度係其中一半
# （另一半係 D 檔場景車速設 45 km/h ⇒ 光毯根本唔顯示，見 inject_scenarios.py）。
# 修法：slider 以「度」為準，pack 時乘返增益；label 唔使改，因為佢講嘅先至啱。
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

# ---------------------------------------------------------------- 默認车况
DEFAULTS = {
    "protocolVer": 0, "messageType": 0, "isFastFrame": 0,
    "mapRegion": 1, "distanceUnits": 0, "drivetrainType": 0,
    "rightHandDrive": 0,
    "timeStamp": int(time.time()),
    "displayOn": 1, "isSunUp": 0, "isDarkMode": 1, "displayBrightness": 80,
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

# ---------------------------------------------------------------- TPMS mux
# 證據（src/Raw76Codec.cpp）：
#   * :437 註解「官方 location 0FL/1FR/2RL/3RR；UNKNOWN=4 表達唔到（2bit 欄）」。
#   * :439 守門 `tpmsPressureRaw > 0 && < 200 && tpmsLocation <= 3` 先收，
#     raw ×0.025 bar（§65 三源＋§74 官方第四證）⇒ 有效區間 raw 1..199
#     ＝ 0.025..4.975 bar（0.36..72.3 PSI）；raw=0/≥200 俾丟 ⇒ tpmsReceived 唔 set。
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
        self.stop_evt = threading.Event()
        self.state = dict(DEFAULTS)
        self.tpms = tpms_cfg or default_tpms_cfg()
        self.rate = 10.0
        self.auto_ts = True
        self.tx_frames = 0

    def run(self):
        period = lambda: 1.0 / max(1.0, self.rate)
        next_t = time.monotonic()
        while not self.stop_evt.is_set():
            if self.auto_ts:
                self.state["timeStamp"] = int(time.time())
            frame = pack_frame(mux_tpms(self.state, self.tpms, self.tx_frames))
            self.ser.write(ENVELOPE + frame)
            self.tx_frames += 1
            next_t += period()
            dt = next_t - time.monotonic()
            if dt > 0:
                time.sleep(dt)
            else:
                next_t = time.monotonic()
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
        for txt, name in [("P檔充電", "charge"), ("D檔行車", "drive"),
                          ("R檔倒車", "reverse"), ("夜燈煞車", "night_brake"),
                          ("全部熄", "zero")]:
            ttk.Button(row1, text=txt, width=10,
                       command=lambda n=name: self.preset(n)).pack(side="left", padx=3, pady=1)
        row2 = ttk.Frame(pf); row2.pack(anchor="w")
        for txt, name in [("AP 需要扶手", "ap_handson"), ("AP 將退出", "ap_exit"),
                          ("AEB 預警", "aeb"), ("胎壓警報（FL 低）", "tpms_fl_low"),
                          ("夜行全燈", "night_lights")]:
            ttk.Button(row2, text=txt, width=14,
                       command=lambda n=name: self.preset(n)).pack(side="left", padx=3, pady=1)

        nb = ttk.Notebook(root); nb.pack(fill="both", expand=True, padx=8, pady=4)
        drive = ttk.Frame(nb); nb.add(drive, text="行車 / 顯示光暗")
        lights = ttk.Frame(nb); nb.add(lights, text="燈光 / 車門")
        tpmsf = ttk.Frame(nb); nb.add(tpmsf, text="胎壓 TPMS")
        apf = ttk.Frame(nb); nb.add(apf, text="AP / 警示燈效")
        misc = ttk.Frame(nb); nb.add(misc, text="充電 / 其他")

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
        self.check(drive, "手煞 brakePark", "brakePark", one_of=True)
        self.check(drive, "里製單位 mph", "distanceUnits")

        ttk.Label(drive, text="—— 車機螢幕光暗（§81）——").pack(anchor="w", pady=(8, 0))
        # 位表 X(displayBrightness,67,7) ⇒ raw 上限 127（唔係 255；韌體 /127 映射）
        self.slider(drive, "顯示亮度（7bit 欄：0-127 raw，127=最光）",
                    "displayBrightness", 0, 127)
        self.check(drive, "顯示開 displayOn", "displayOn")
        self.check(drive, "深色模式 isDarkMode", "isDarkMode")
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
        self.spin(lights, "煞車燈 brakeLightStatus", "brakeLightStatus", 0, 3)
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
        ttk.Label(apf, text="—— 其他狀態 ——").pack(anchor="w", pady=(8, 0))
        self.check(apf, "喇叭 hornSwitchPressed", "hornSwitchPressed")
        self.spin(apf, "哨兵模式 sentryModeState", "sentryModeState", 0, 7)
        self.spin(apf, "簡易上鎖 simpleLockStatus", "simpleLockStatus", 0, 3)

        # ================================================== 充電 / 其他
        self.slider(misc, "chargeStatus（1-5=充電畫面）", "chargeStatus", 0, 7)
        self.slider(misc, "剩餘充電時間（分鐘，§82 實名）", "chargeHoursRemaining", 0, 4095)
        self.check(misc, "電池加熱 isHeatingBattery", "isHeatingBattery")
        self.slider(misc, "電壓 raw（×0.1V? 未定案，純渲染唔食）", "battVoltage", 0, 65535)
        self.slider(misc, "電流 raw（signed）", "smoothBattCurrent", -32768, 32767)
        ef = ttk.Frame(misc); ef.pack(anchor="w", pady=4)
        ttk.Label(ef, text="里程 odometer（32bit raw km）:").pack(side="left")
        odo = tk.IntVar(value=DEFAULTS["odometer"])
        ttk.Entry(ef, textvariable=odo, width=12).pack(side="left")
        self.var("odometer", odo)
        self.slider(misc, "車頭溫度 temperature raw（純渲染）", "temperature", 0, 2047)

        self.push()

    # ---------------- 控件 helpers ----------------
    def ports(self):
        return [p.device for p in serial.tools.list_ports.comports()
                if "usbmodem" in p.device or "usbserial" in p.device]

    def var(self, key, tkvar, offset=0):
        self.vars[key] = (tkvar, "int", offset, 1)

    @staticmethod
    def to_units(key, raw, offset=0):
        """raw76 欄值 → GUI 顯示單位（§86⑤：steeringAngle 之类 0.1°/tic 欄）。"""
        return int(round((raw - offset) / FIELD_GAIN.get(key, 1)))

    def slider(self, parent, label, key, lo, hi, offset=0):
        f = ttk.Frame(parent); f.pack(fill="x", pady=1)
        # §86⑤：初始值要經「顯示單位」換算，唔可以擺 raw 入 IntVar（否則 8192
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
        # 預設值同步顯示
        cur = DEFAULTS.get(key, 0)
        for idx, (num, _txt) in enumerate(pairs):
            if num == cur:
                cb.current(idx)
        return f

    def check(self, parent, label, key, inline=False, on_value=1, one_of=False):
        v = tk.BooleanVar(value=bool(DEFAULTS.get(key, 0)))
        kw = dict(side="left") if inline else dict(anchor="w")
        cb = ttk.Checkbutton(parent, text=label, variable=v, command=self.push)
        cb.pack(**kw)
        self.vars[key] = (v, "bool", 0, on_value if not one_of else 1)

    def _tpms_lbl(self, v, lbl, i):
        raw = int(v.get())
        bar = raw * TPMS_BAR_PER_RAW
        lbl.configure(text=f"{TPMS_WHEELS[i]}: {bar:.2f} bar / "
                           f"{bar * PSI_PER_BAR:.1f} psi (raw {raw})")
        self.push_tpms()

    # ---------------- 收集 & 發送 ----------------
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
                # §86⑤：顯示單位 × 增益先落欄（steeringAngle：度 → 0.1°/tic）。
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

    def toggle_conn(self):
        if self.sender:
            self.sender.stop_evt.set()
            self.sender = None
            self.conn_btn.configure(text="Connect")
            self.stat_lbl.configure(text="已停止")
            return
        port = self.port_cb.get().strip()
        if not port:
            self.stat_lbl.configure(text="揀咗串口先")
            return
        try:
            self.sender = Sender(port, tpms_cfg=self.snapshot_tpms())
            self.sender.start()
        except Exception as e:
            self.stat_lbl.configure(text=f"連接失敗: {e}")
            self.sender = None
            return
        self.conn_btn.configure(text="Disconnect")
        self.stat_lbl.configure(text=f"注入中 @ {port}")
        threading.Thread(target=self.poll_stat, daemon=True).start()

    def poll_stat(self):
        while self.sender:
            n = self.sender.tx_frames
            self.sender.rate = self.rate_var.get()
            self.sender.auto_ts = self.ts_var.get()
            self.stat_lbl.configure(
                text=f"注入中，frames={n}（TPMS 當前輪={TPMS_WHEELS[n % 4]}）")
            time.sleep(0.5)

    # ---------------- preset ----------------
    def preset(self, name):
        base = dict(DEFAULTS)
        tpms_override = None
        if name == "charge":
            base.update(gear=1, uiSpeed=0, chargeStatus=3, chargeHoursRemaining=170,
                        uSOE=97, uiRange=391, lightingState=0)
        elif name == "drive":
            base.update(gear=4, uiSpeed=52, fusedSpeedLimit=10, uSOE=88, uiRange=350)
        elif name == "reverse":
            # §86⑤：舊寫法 −240 tic 喺 0.1°/tic 之下係 −24°（唔係 −240°）；
            #   倒車示範要見到彎，改做 −120°（= −1200 tic）。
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

        self.gear_var.set({1: "P", 2: "R", 3: "N", 4: "D"}.get(base["gear"], "P"))
        for key, (v, kind, offset, _on_value) in self.vars.items():
            if key not in base:
                continue
            val = base[key]
            if kind == "bool":
                v.set(bool(val))
            else:
                v.set(self.to_units(key, int(val), offset))   # §86⑤

        if tpms_override is not None:
            if "pressure" in tpms_override:
                for i, v, soft, hard in self.tpms_vars:
                    v.set(tpms_override["pressure"][i])
                    soft.set(tpms_override["soft"][i])
                    hard.set(tpms_override["hard"][i])
            self.tpms_enable_var.set(tpms_override["enabled"])
            self.push_tpms()

        for fn in self._refreshers:
            fn()
        self.push()


def main():
    root = tk.Tk()
    App(root)
    root.mainloop()

if __name__ == "__main__":
    main()
