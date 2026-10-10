#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""一次性驗證腳本：A5A5 + 76B 幀 10 Hz 注入 → 讀 [RXPROBE]/[RXDEC]/[Tesla]/[RAW76] 對帳。
跑法：/usr/bin/python3 tools/inject_test.py [串口]"""
import sys, time, threading
sys.path.insert(0, str(__import__("pathlib").Path(__file__).resolve().parent))
import hud_simulator as hs
import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/cu.usbmodem101"
ser = serial.Serial(PORT, 115200, timeout=0.05)
time.sleep(2)
ser.reset_input_buffer()

vals = dict(hs.DEFAULTS)
vals.update(gear=4, uiSpeed=88, uSOE=66, uiRange=666,
            steeringAngle=8192 + 900, driverBrakeApply=1,
            vehicleHoldTelltaleOn=0, distanceUnits=0)
frame = hs.pack_frame(vals)
print("SENT b0-23:", frame[:24].hex().upper())

stop = threading.Event()
def sender():
    while not stop.is_set():
        vals["timeStamp"] = int(time.time() * 1000) % (2**32) // 1000
        # 保單調：直接用秒，10Hz 重複同秒幀會被 ts 守門丟掉 ⇒ 用 ms 換算會倒退，
        # 故每 tick 都送，時間戳用 time.time() 整數秒（同秒內重複無害）。
        vals["timeStamp"] = int(time.time())
        ser.write(hs.ENVELOPE + hs.pack_frame(vals))
        time.sleep(0.1)

t = threading.Thread(target=sender, daemon=True); t.start()

deadline = time.time() + 4.0
lines = []
buf = b""
while time.time() < deadline:
    buf += ser.read(4096)
    while b"\n" in buf:
        l, buf = buf.split(b"\n", 1)
        s = l.decode("utf-8", "replace").strip()
        if s.startswith("[RXPROBE]"): lines.append(s)
        elif s.startswith("[RXDEC]"):  lines.append(s)
        elif s.startswith("[Tesla]"):  lines.append(s)
        elif s.startswith("[RAW76]"):  lines.append(s)
stop.set(); t.join(timeout=1)

probe = [l for l in lines if l.startswith("[RXPROBE]")]
dec   = [l for l in lines if l.startswith("[RXDEC]")]
tesla = [l for l in lines if l.startswith("[Tesla]")]
drop  = [l for l in lines if l.startswith("[RAW76]")]
print("RXPROBE last:", probe[-1] if probe else "(none)")
print("RXDEC   last:", dec[-1] if dec else "(none)")
print("Tesla   last:", tesla[-1] if tesla else "(none)")
print("drops:", drop[-1] if drop else "(none)")
