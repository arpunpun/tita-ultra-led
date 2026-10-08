#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
HUD 離車調試介面（§83）— 唔使落車，喺桌面直接模擬 76-byte raw76 幀注入 TITA HUD。

原理：韌體 TeslaSerial §80 嘅 USB 調試通道狀態機（processStreamByte）只以
`0xA5 0xA5` 兩 byte 作前綴，跟住嘅 76 byte 全部照收做 payload（冇第三粒
0x5A 檢查 — §83 實測 RXPROBE 印證：多送 0x5A 會做移位一格、解碼全亂）。
本工具按 Raw76Codec.cpp 嘅 RAW76_FIELDS 位表（LSB-first）即時砌幀，
10Hz 推送 ⇒ 檔位/車速/舵角/燈/煞車/充電/車門 全部可調，目視驗證 UI 渲染。

用法（⚠ 必須用 brew python：系統 /usr/bin/python3 嘅 Tk 8.5 喺新版 macOS
     係出了名嘅「空白窗」bug；brew python 先要 `brew install python-tk@3.14`）：
    /opt/homebrew/bin/python3 tools/hud_simulator.py    # 圖形介面
    揀 port（/dev/cu.usbmodem*）→ Connect → 拉 bar /掟 button。
    （pyserial：/opt/homebrew/bin/python3 -m pip install --user pyserial）

注意：
  * 幀嘅 timeStamp 必須單調遞增（韌體時序守門會丟倒退幀）⇒ 預設「自動時間戳」。
  * 注入期間如果 HUD 同時連緊車嘅 BLE，兩邊會互相蓋寫 — 離車調試請先熄車/斷發射器。
  * 位表以 src/Raw76Codec.cpp 為準：改咗位表，呢度自動跟。
"""
import re
import sys
import time
import threading
import queue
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
# §83 實證：processStreamByte 前綴只認 A5 A5，第三粒 byte 會做 payload[0]。
#   ⇒ 信封 = 兩 byte A5，payload 即成 76-byte raw76 幀，唔好再 prepend 0x5A。
ENVELOPE = bytes([0xA5, 0xA5])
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

# ---------------------------------------------------------------- 发送线程
class Sender(threading.Thread):
    def __init__(self, port, baud=115200):
        super().__init__(daemon=True)
        self.ser = serial.Serial(port, baud, timeout=1)
        self.stop_evt = threading.Event()
        self.state = dict(DEFAULTS)
        self.rate = 10.0
        self.auto_ts = True
        self.tx_frames = 0

    def run(self):
        period = lambda: 1.0 / max(1.0, self.rate)
        next_t = time.monotonic()
        while not self.stop_evt.is_set():
            if self.auto_ts:
                self.state["timeStamp"] = int(time.time())
            self.ser.write(ENVELOPE + pack_frame(self.state))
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
        self.sender = None
        self.lock = threading.Lock()
        self.vars = {}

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

        body = ttk.Frame(root); body.pack(fill="both", expand=True, padx=8)
        left = ttk.LabelFrame(body, text="行車"); left.pack(side="left", fill="both", expand=True)
        right = ttk.LabelFrame(body, text="燈光 / 車門 / 充電"); right.pack(side="left", fill="both", expand=True)

        # —— 檔位 ——
        gf = ttk.Frame(left); gf.pack(anchor="w", pady=2)
        ttk.Label(gf, text="檔位").pack(side="left")
        self.gear_var = tk.StringVar(value="P")
        for g in "PRND":
            ttk.Radiobutton(gf, text=g, value=g, variable=self.gear_var,
                            command=self.push).pack(side="left")

        self.slider(left, "車速 km/h", "uiSpeed", 0, 255)
        self.slider(left, "舵角 °（-360 左 / +360 右）", "steeringAngle", -360, 360, offset=8192)
        self.slider(left, "續航 km", "uiRange", 0, 1023)
        self.slider(left, "SOC %", "uSOE", 0, 127)
        self.slider(left, "加速踏板", "accelPedalPos", 0, 255)
        self.slider(left, "限速牌（0=冇）", "fusedSpeedLimit", 0, 31)
        self.check(left, "HOLD", "vehicleHoldTelltaleOn")
        self.check(left, "踩腳煞 driverBrake", "driverBrakeApply")
        self.check(left, "手煞 brakePark", "brakePark", one_of=True)
        self.check(left, "里製單位 mph", "distanceUnits")

        # —— 燈光 ——
        self.check(right, "大燈/近光 lightingState=4", "lightingState", on_value=4)
        self.check(right, "高燈 highBeamStatus=1", "highBeamStatus", on_value=1)
        self.check(right, "霧燈 frontFog", "frontFogStatus")
        self.slider(right, "左轉向（2=著）", "indicatorLeft", 0, 3)
        self.slider(right, "右轉向（2=著）", "indicatorRight", 0, 3)
        self.slider(right, "雙閃 hazard", "hazardLightRequest", 0, 15)
        self.slider(right, "BSM 左", "blindSpotRearLeft", 0, 3)
        self.slider(right, "BSM 右", "blindSpotRearRight", 0, 3)

        df = ttk.Frame(right); df.pack(anchor="w")
        ttk.Label(df, text="車門").pack(side="left")
        for nm, key in [("FL", "doorStatusFL"), ("FR", "doorStatusFR"),
                        ("RL", "doorStatusRL"), ("RR", "doorStatusRR"),
                        ("前箱", "doorStatusFrunk"), ("尾箱", "doorStatusTrunk")]:
            self.check(df, nm, key, inline=True)

        # —— 充電 ——
        self.slider(right, "chargeStatus（1-5=充電畫面）", "chargeStatus", 0, 7)
        self.slider(right, "剩餘充電時間（分鐘）", "chargeHoursRemaining", 0, 4095)
        self.slider(right, "電壓 raw（×0.1V? 未定案，純渲染唔食）", "battVoltage", 0, 65535)
        self.slider(right, "電流 raw（signed）", "smoothBattCurrent", -32768, 32767)

        pf = ttk.Frame(right); pf.pack(anchor="w", pady=4)
        for txt, cmd in [("P檔充電", lambda: self.preset("charge")),
                         ("D檔行車", lambda: self.preset("drive")),
                         ("R檔倒車", lambda: self.preset("reverse")),
                         ("夜燈煞車", lambda: self.preset("night_brake")),
                         ("全部熄", lambda: self.preset("zero"))]:
            ttk.Button(pf, text=txt, command=cmd).pack(side="left", padx=3)

        self.push()

    def ports(self):
        return [p.device for p in serial.tools.list_ports.comports()
                if "usbmodem" in p.device or "usbserial" in p.device]

    def var(self, key, tkvar, scale=1, offset=0, on_value=1):
        self.vars[key] = (tkvar, scale, offset, on_value)

    def slider(self, parent, label, key, lo, hi, offset=0):
        f = ttk.Frame(parent); f.pack(fill="x", pady=1)
        v = tk.IntVar(value=DEFAULTS.get(key, 0))
        ttk.Label(f, text=f"{label}: {v.get()}").pack(side="left")
        s = ttk.Scale(f, from_=lo, to=hi, variable=v, orient="horizontal", length=200,
                      command=lambda _e: (self.set_lbl(f, label, v), self.push()))
        s.pack(side="left", fill="x", expand=True)
        self.var(key, v, offset=offset)
        f._lbl = f.winfo_children()[0]

    def set_lbl(self, f, label, v):
        f._lbl.configure(text=f"{label}: {int(v.get())}")

    def check(self, parent, label, key, inline=False, on_value=1, one_of=False):
        v = tk.BooleanVar(value=False)
        kw = dict(side="left") if inline else dict(anchor="w")
        cb = ttk.Checkbutton(parent, text=label, variable=v, command=self.push)
        cb.pack(**kw)
        self.vars[key] = (v, "bool", 0, on_value if not one_of else 1)

    def collect(self) -> dict:
        vals = dict(DEFAULTS)
        for key, (v, kind, offset, on_value) in self.vars.items():
            raw = v.get()
            if kind == "bool":
                vals[key] = on_value if raw else 0
            else:
                vals[key] = int(raw) + offset
        g = GEAR_RAW.get(self.gear_var.get(), 1)
        vals["gear"] = g
        return vals

    def push(self):
        if self.sender:
            with self.lock:
                self.sender.state = self.collect()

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
            self.sender = Sender(port)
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
            self.stat_lbl.configure(text=f"注入中，frames={n}")
            time.sleep(0.5)

    def preset(self, name):
        def sq(key, val):
            if key in self.vars:
                v = self.vars[key][0]
                v.set(val)
        st = dict(self.collect())
        st.clear()
        base = dict(DEFAULTS)
        if name == "charge":
            base.update(gear=1, uiSpeed=0, chargeStatus=3, chargeHoursRemaining=170,
                        uSOE=97, uiRange=391, lightingState=0)
        elif name == "drive":
            base.update(gear=4, uiSpeed=52, fusedSpeedLimit=10, uSOE=88, uiRange=350)
        elif name == "reverse":
            base.update(gear=2, uiSpeed=6, steeringAngle=8192 - 240)
        elif name == "night_brake":
            base.update(gear=4, uiSpeed=30, lightingState=4, highBeamStatus=0,
                        driverBrakeApply=1)
        # 將 preset 寫返入 GUI vars（透過 slider/check 嘅 IntVar/BooleanVar）
        self.gear_var.set({1: "P", 2: "R", 3: "N", 4: "D"}.get(base["gear"], "P"))
        for key, tkv in self.vars.items():
            v, kind, offset, on_value = tkv
            if key in base:
                val = base[key]
                if kind == "bool":
                    v.set(bool(val))
                else:
                    v.set(val - offset)
            elif kind != "bool":
                pass
        self.push()


def main():
    root = tk.Tk()
    App(root)
    root.mainloop()

if __name__ == "__main__":
    main()
