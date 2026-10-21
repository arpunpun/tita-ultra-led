#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""一次性驗證腳本：A5A5 + 76B 幀 10 Hz 注入 → 讀固件**而家真係會吐**嘅解碼行對帳。
跑法：/opt/homebrew/bin/python3 tools/inject_test.py [串口]"""
import sys, time, threading
sys.path.insert(0, str(__import__("pathlib").Path(__file__).resolve().parent))
import hud_simulator as hs
import serial

PORT = sys.argv[1] if len(sys.argv) > 1 else "/dev/cu.usbmodem101"
# ⚠ 開唔到端口要講明走人（照 inject_scenarios.main 嗰個口徑）：舊寫法 SerialException
#   着地變堆疊，而呢個端口隨時係燒錄工具要用嘅（報錯都要確保冇活 fd 留低）。
try:
    ser = serial.Serial(PORT, 115200, timeout=0.05)
except serial.SerialException as e:
    sys.exit(f"開唔到 {PORT}：{e}\n         板未插／被 GUI 或燒錄佔住？先釋放端口再跑。")
# ⚠ 對帳面要食存喺嘅 tag：[RXPROBE]／[RXDEC] 兩粒已隨源碼刪除（扫 src/ 讀唔到），
#   照舊清單跑一定兩格「(none)」— 而呢個形態同「板冇講嘢」睇落一模一樣＝假紅。
#   [Tesla] 行由 Serial.println 落串口（TeslaSerial.cpp:749）⇒ 默認映像都睇到；
#   [RAW76] 行食 flightLogPrintf ⇒ 只有帶 -DFLIGHTLOG_ENABLE=1 嘅 env 先吐（冇唔係故障）。
PROBES = ("[Tesla]", "[RAW76]", "[RXSTALL]")
time.sleep(2)
ser.reset_input_buffer()

vals = dict(hs.DEFAULTS)
vals.update(gear=4, uiSpeed=88, uSOE=66, uiRange=666,
            steeringAngle=hs.STEER_CENTER_RAW + 900, driverBrakeApply=1,
            vehicleHoldTelltaleOn=0, distanceUnits=0)
frame = hs.pack_frame(vals)
print("SENT b0-23:", frame[:24].hex().upper())

stop = threading.Event()
send_err = []
def sender():
    while not stop.is_set():
        # 保單調：直接用整秒，10Hz 重複同秒幀會被 ts 守門丟掉（同秒內重複無害）。
        #   ⚠ 舊寫法先一行 ms 換算再即刻畀下面覆蓋 ⇒ 死碼，用家會誤會「有 ms 精度」。
        vals["timeStamp"] = int(time.time())
        try:
            ser.write(hs.ENVELOPE + hs.pack_frame(vals))
        except Exception as e:
            # 拔線／端口死：只准死一辺，判讀由主迴圈講。
            # ⚠ 正常收工（finally 已 stop.set() 先 close）唔當故障：sender 有可能喺
            #   `time.sleep(0.1)` 期間畀 close 搶先 ⇒ 「Bad file descriptor」係收工噪音，
            #   誤報會令用家以為係板那邊出事（同 V1 reader_error 一口徑）。
            if not stop.is_set():
                send_err.append(repr(e))
            return
        time.sleep(0.1)

t = threading.Thread(target=sender, daemon=True); t.start()

deadline = time.time() + 4.0
hits = {p: [] for p in PROBES}
buf = b""
try:
    while time.time() < deadline:
        buf += ser.read(4096)
        while b"\n" in buf:
            l, buf = buf.split(b"\n", 1)
            s = l.decode("utf-8", "replace").strip()
            for p in PROBES:
                if s.startswith(p):
                    hits[p].append(s)
finally:
    stop.set(); t.join(timeout=1)
    # ⚠ 放串口要喺任何出口都行到（正常跑完／Ctrl-C／read 抛）：呢個 fd 下一步就係燒錄。
    try:
        ser.close()
    except Exception:
        pass

for p in PROBES:
    rows = hits[p]
    print(f"{p:9s} n={len(rows):3d} last: {rows[-1] if rows else '(none)'}")
if send_err:
    print("  ⚠ 寫入中途死（", send_err[0], "）⇒ 上面 n= 只計到死前，唔准讀做「板冇講嘢」")
