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
# ⚠ baud 要食得落先至准開串口：舊寫法 `int("115200x")` 直接 ValueError 堆疊穿窗，
#   而 `capture_com3.bat` 雙擊開嘅控制台即刻收皮，用家睇唔到個口徑講乜。
try:
    baud = int(sys.argv[2]) if len(sys.argv) > 2 else 115200
except ValueError:
    sys.exit(f"baud 唔係整數：{sys.argv[2]!r}（用法：python tools/serial_capture.py [端口] [波特率]）")

log_dir = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "logs")
os.makedirs(log_dir, exist_ok=True)
log_path = os.path.join(log_dir, time.strftime("hud_%Y%m%d_%H%M%S.log"))

t0 = time.time()
partial = b""
ser = None
reconnect_at = 0.0      # 重連節拍用 monotonic deadline（唔食牆鐘，執 clock 唔會跳）

try:
    with open(log_path, "w", encoding="utf-8", buffering=1) as f:
        print(f"擷取 {port} @{baud} → {log_path}\nCtrl+C 或熄機即停止。")
        while True:
            try:
                # ⚠ 瞓呢一瞇必須喺 try 之內：舊寫法把 `sleep(3)` 寫喺 except 入面，
                #   Ctrl+C 撞落斷線重連嗰 3 秒 ⇒ KeyboardInterrupt 冇人接、堆疊穿窗
                #   （呢檔通常係雙擊 .bat 開嘅窗，用家見到嘅係紅色錯誤而唔係「已結束」）。
                dt = reconnect_at - time.monotonic()
                if dt > 0:
                    time.sleep(dt)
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
            except serial.SerialException as e:
                # 斷線重連：`ser.close()` 自己都有機會抛（設備已唔喺總線上嘅 fd），
                # 舊寫法未護住 ⇒ 堆疊穿咗個 except，下面 `if ser: ser.close()` 永遠行唔到。
                if ser is not None:
                    try:
                        ser.close()
                    except Exception:
                        pass
                    ser = None
                f.write(f"\n===== [{time.strftime('%H:%M:%S')}] 串口斷線（{e}），3 秒後重連… =====\n")
                reconnect_at = time.monotonic() + 3.0
            except KeyboardInterrupt:
                break
except Exception as e:
    # 寫日志失敗（disk 滿／目錄被删）之类未預期錯：照樣要放串口，唔准為報錯留低活 fd。
    print(f"擷取中止：{type(e).__name__}: {e}")
finally:
    # ⚠ 本腳本最常見嘅下游係「錄完即刻燒板」：fd 未放 ⇒ esptool 食 Resource busy，
    #   要用家手工執查邊個佔住端口。無論點死都要放（同 hud_simulator Sender.run
    #   嘅 finally 一口徑）。
    if ser is not None:
        try:
            ser.close()
        except Exception:
            pass
print(f"已結束，日誌：{log_path}")
