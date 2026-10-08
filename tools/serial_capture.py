r"""上車測試時擷取 HUD 串口日誌（帶時間戳，斷線自動重連）。

用法：雙擊 `tools\capture_com3.bat`（唔使打嘢），或者自己行：
    python tools/serial_capture.py [COM3] [115200]
日誌寫入 logs/hud_<時間>.log。停止：Ctrl+C（或直接熄機）。
"""
import os
import sys
import time

import serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
baud = int(sys.argv[2]) if len(sys.argv) > 2 else 115200

log_dir = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "logs")
os.makedirs(log_dir, exist_ok=True)
log_path = os.path.join(log_dir, time.strftime("hud_%Y%m%d_%H%M%S.log"))

t0 = time.time()
partial = b""
ser = None

with open(log_path, "w", encoding="utf-8", buffering=1) as f:
    print(f"擷取 {port} @{baud} → {log_path}\nCtrl+C 或熄機即停止。")
    while True:
        try:
            if ser is None:
                ser = serial.Serial(port, baud, timeout=0.5)
                f.write(f"\n===== [{time.strftime('%H:%M:%S')}] 串口已連線 =====\n")
            chunk = ser.read(4096)
            if not chunk:
                continue
            now = time.strftime("%H:%M:%S")
            lines = (partial + chunk).split(b"\n")
            partial = lines.pop()
            for line in lines:
                text = line.decode("utf-8", "replace").rstrip("\r")
                f.write(f"[{now} {time.time() - t0:8.2f}s] {text}\n")
        except serial.SerialException:
            if ser:
                ser.close()
            ser = None
            f.write(f"\n===== [{time.strftime('%H:%M:%S')}] 串口斷線，3 秒後重連… =====\n")
            time.sleep(3)
        except KeyboardInterrupt:
            break

if ser:
    ser.close()
print(f"已結束，日誌：{log_path}")
