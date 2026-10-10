#!/usr/bin/env python3
"""讀 HUD 串口 log，過濾 [LED] 行，診斷燈帶連接狀態。"""
import serial
import sys

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/cu.usbmodem101"
ser = serial.Serial(PORT, 115200, timeout=0.1)

print(f"監聽 {PORT}，過濾 [LED] log（Ctrl+C 結束）")
print("=" * 60)

try:
    buf = b""
    while True:
        buf += ser.read(1024)
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            text = line.decode("utf-8", "replace").strip()
            if "[LED]" in text:
                print(text)
except KeyboardInterrupt:
    print("\n結束")
finally:
    ser.close()
