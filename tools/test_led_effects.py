#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""LED 燈帶快速測試：逐個燈效推送，每個 hold 3 秒。

用法：/opt/homebrew/bin/python3 tools/test_led_effects.py [串口]
"""
import sys, time
sys.path.insert(0, str(__import__("pathlib").Path(__file__).resolve().parent))
import hud_simulator as hs
import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/cu.usbmodem101"
ser = serial.Serial(PORT, 115200, timeout=0.05)
time.sleep(2)

# 測試燈效序列（每個效果 hold 3 秒）
EFFECTS = [
    ("迎賓燈（藍）", dict(gear=1, uiSpeed=0, displayOn=1)),
    ("充電流水（綠）", dict(gear=1, uiSpeed=0, chargeStatus=2, uSOE=60, displayOn=1)),
    ("AP 巡航（藍彩虹）", dict(gear=4, uiSpeed=60, autopilotState=3, displayOn=1)),
    ("轉向燈左（綠閃）", dict(gear=4, uiSpeed=40, indicatorLeft=2, displayOn=1)),
    ("轉向燈右（綠閃）", dict(gear=4, uiSpeed=40, indicatorRight=2, displayOn=1)),
    ("雙閃（黃呼吸）", dict(gear=4, uiSpeed=40, hazardLightRequest=1, displayOn=1)),
    ("BSM 左（橙閃）", dict(gear=4, uiSpeed=50, blindSpotRearLeft=1, displayOn=1)),
    ("BSM 強左（紅閃）", dict(gear=4, uiSpeed=50, blindSpotRearLeft=1, indicatorLeft=2, displayOn=1)),
    ("車門開（黃閃）", dict(gear=1, uiSpeed=0, doorStatusFL=1, displayOn=1)),
    ("AEB（橙紅閃）", dict(gear=4, uiSpeed=35, forwardCollisionWarning=2, displayOn=1)),
    ("急剎車（紅快閃）", dict(gear=4, uiSpeed=80, driverBrakeApply=1, displayOn=1)),
]

print("LED 燈帶測試開始（每個效果 3 秒）")
print("=" * 50)

for label, state in EFFECTS:
    print(f"\n▶ {label}")
    vals = dict(hs.DEFAULTS)
    vals.update(state)
    
    # 推送 30 幀（3 秒 @ 10Hz）
    for i in range(30):
        vals["timeStamp"] = int(time.time())
        ser.write(hs.ENVELOPE + hs.pack_frame(vals))
        time.sleep(0.1)
    
    print(f"  ✓ 完成")

print("\n" + "=" * 50)
print("測試完成！")
ser.close()
