#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
§85 tools/inject_scenarios.py — 腳本化場景注入（唔使開 GUI 逐個拖 slider）。

用法：
    python3 tools/inject_scenarios.py <scenario> [port] [seconds]
    scenario ∈ 見 SCENARIOS（跑完列全部）

每个場景以 10 Hz 推送 A5A5＋76B raw76 幀（timeStamp  realtime 遞增，過韌體單調閘），
並印回讀到嘅 `[Tesla] ...`  diag 行，供實機目視＋串口對帳兩用。
底層 pack/mux 一律复用 hud_simulator（位表由 Raw76Codec.cpp 自動解析，唔抄寫）。
"""
import sys, time, threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hud_simulator as hs
import serial

PORT_DEFAULT = "/dev/cu.usbmodem101"


def base(**over):
    st = dict(hs.DEFAULTS)
    st["timeStamp"] = 0                      # sender loop 每幀覆寫
    st.update(over)
    return st


def sweep_state(sec=12, gear=4, speed=45):
    """回傳 generator：舵角 -360→+360 平滑往返（每幀 +12°，10Hz ⇒ 120°/s）。"""
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        ph = ((time.monotonic() - t0) / sec) * 2
        ang = (-360 + 720 * ph) if ph < 1 else (360 - 720 * (ph - 1))
        yield base(gear=gear, uiSpeed=speed, steeringAngle=8192 + int(ang))


def seq_state(items, hold=2.0):
    """依序每個 state 推 hold 秒（items = [(label, state_dict), ...]）。"""
    for label, st in items:
        t_end = time.monotonic() + hold
        while time.monotonic() < t_end:
            yield st


SCENARIOS = {
    # ---- 光毯流暢度（item 4）：±360 平滑掃，120°/s，視覺应無一格一格
    "carpet_sweep_d":  lambda: sweep_state(12, gear=4, speed=45),
    "carpet_sweep_r":  lambda: sweep_state(12, gear=2, speed=6),
    # ---- 檔位/字級（item 2/3）
    "gear_P":          lambda: iter([base(gear=1, uiSpeed=0)] * 200),
    "gear_P_charge":   lambda: iter([base(gear=1, uiSpeed=0, chargeStatus=2,
                                          uSOE=62, smoothBattCurrent=-300,
                                          chargeHoursRemaining=95)] * 200),
    "gear_N":          lambda: iter([base(gear=3, uiSpeed=0)] * 200),
    "gear_R_speed":    lambda: iter([base(gear=2, uiSpeed=9)] * 200),
    "speed_1digit":    lambda: iter([base(gear=4, uiSpeed=8)] * 200),
    "speed_3digit":    lambda: iter([base(gear=4, uiSpeed=125)] * 200),
    # ---- TPMS PSI（item 6）：讀数以 PSI 顯示（Bar×14.503774）
    #   正常 108 raw = 2.70 bar ≈ 39 PSI｜低壓 72 = 1.80 bar ≈ 26 PSI（+硬警報）
    #   無氣 8 = 0.20 bar ≈ 3 PSI（+軟警報）｜過高 140 = 3.50 bar ≈ 51 PSI
    "tpms_low":        lambda: _tpms_seq([72, 108, 108, 108], hard=[1, 0, 0, 0]),
    "tpms_flat":       lambda: _tpms_seq([8, 108, 108, 108], soft=[1, 0, 0, 0]),
    "tpms_high":       lambda: _tpms_seq([108, 140, 108, 108]),
    "tpms_all":        lambda: _tpms_seq([108, 112, 106, 115]),
    # ---- BSM 紅漸變（item 8）：L1→L2→L3 逐級＋同側打燈
    "bsm_levels":      lambda: _bsm_seq(),
    # ---- AP（item 10/11）：官方 DAS 兩條列舉分級（§74 DBC）
    #   扶手提醒（藍 500ms 閃圈）＝ handsOn 3 REQD_VISUAL／4 CHIME_1
    "ap_attention":    lambda: iter([base(gear=4, uiSpeed=60, autopilotState=3,
                                          autopilotHandsOnState=4, accState=1)] * 250),
    #   即退出提醒（琥珀 400ms 閃圈＋琥珀頂帶）＝ handsOn 5 CHIME_2／6 REQD_SLOWING
    #   或 autopilotState 8 ABORTING
    "ap_quit":         lambda: iter([base(gear=4, uiSpeed=60, autopilotState=4,
                                          autopilotHandsOnState=5)] * 250),
    "ap_aborting":     lambda: iter([base(gear=4, uiSpeed=60, autopilotState=8,
                                          autopilotHandsOnState=2)] * 250),
    #   接管級（紅 250ms 閃圈＋紅頂帶脈動）＝ autopilotState 14 FAULT
    "ap_fault":        lambda: iter([base(gear=4, uiSpeed=60, autopilotState=14)] * 250),
    #   ACC 巡航（灰常亮圈，唔閃）＝ autopilotState 2
    "ap_acc":          lambda: iter([base(gear=4, uiSpeed=70, autopilotState=2,
                                          accState=1)] * 200),
    # ---- AEB（item 12）：fcw=2 背景常亮紅／fcw=3 背景 300ms 脈動紅
    "aeb_warn":        lambda: iter([base(gear=4, uiSpeed=45, forwardCollisionWarning=2)] * 250),
    "aeb":             lambda: iter([base(gear=4, uiSpeed=35, forwardCollisionWarning=3,
                                          driverBrakeApply=1)] * 250),
    # ---- 車燈/煞車（回歸）
    "lights_night":    lambda: iter([base(gear=4, uiSpeed=60, isDarkMode=1,
                                          lightingState=4, highBeamStatus=1,
                                          frontFogStatus=1, displayBrightness=40)] * 200),
    "brake":           lambda: _brake_seq(),
    # ---- alert 膠囊是否存在（item 1 回歸：應無任何文字警告膠囊）
    "alert_checks":    lambda: _alert_seq(),
    # ---- 全指示燈/門/充電一齊 push（stress）
    "stress":          lambda: _stress_seq(),
}


# 場景自訂胎壓 cfg（item 13 重檢搵到嘅缺陷：舊版 main() 每幀都用
# hs.default_tpms_cfg()，把 _tpms_seq 建立嘅低壓/警報 cfg 直接丟掉 ⇒ tpms_low
# 場景實際上一直推送四輪 2.5 bar 正常值，測試情境根本注入唔到。現行改為
# 場景自己註冊 TPMS_CFG，main() 每幀讀返呢個 cfg。）
TPMS_CFG = None


def _tpms_seq(press, soft=None, hard=None):
    global TPMS_CFG
    cfg = hs.default_tpms_cfg()
    cfg["pressure"] = list(press)
    if soft: cfg["soft"] = [bool(x) for x in soft]
    if hard: cfg["hard"] = [bool(x) for x in hard]
    TPMS_CFG = cfg
    end = time.monotonic() + 12
    while time.monotonic() < end:
        yield base(gear=4, uiSpeed=0)


def _bsm_seq():
    hold = 2.5
    cases = [
        dict(gear=4, uiSpeed=50, blindSpotRearLeft=1),
        dict(gear=4, uiSpeed=50, blindSpotRearLeft=2),
        dict(gear=4, uiSpeed=50, blindSpotRearLeft=3),
        dict(gear=4, uiSpeed=50, blindSpotRearLeft=2, indicatorLeft=1),
        dict(gear=4, uiSpeed=50, blindSpotRearRight=2, indicatorRight=2),
    ]
    for c in cases:
        end = time.monotonic() + hold
        while time.monotonic() < end:
            yield base(**c)


def _brake_seq():
    # 恆速 → 急減速（decel window）＋ driverBrakeApply
    v = 80
    while v > 0:
        v = max(0, v - 12)
        yield base(gear=4, uiSpeed=v, driverBrakeApply=1, brakeLightStatus=2)
    end = time.monotonic() + 3
    while time.monotonic() < end:
        yield base(gear=4, uiSpeed=0, driverBrakeApply=1, brakeLightStatus=3)


def _alert_seq():
    """§85① 回歸：舊版呢啲情境會彈文字膠囊（DOOR OPEN / BSM ALERT / PAY ATTENTION /
    TAKE OVER NOW / AP SUSPENDED / TPMS LOW）。全部逐一注入，屏幕**應該只剩**
    非文字視覺：6 區車門紅弧、BSM 紅漸變帶＋弧、AP 圓框（藍/琥珀/紅閃）、
    接管／退出頂帶、AEB 紅背景、四角胎壓膠囊。逐個情境Hold 2.5 秒方便目視。"""
    cases = [
        dict(gear=4, uiSpeed=40, doorStatusFL=1),
        dict(gear=4, uiSpeed=40, doorStatusFR=1, doorStatusRL=1),
        dict(gear=4, uiSpeed=40, doorStatusFrunk=1),
        dict(gear=4, uiSpeed=40, doorStatusTrunk=1),
        dict(gear=4, uiSpeed=40, blindSpotRearLeft=2, indicatorLeft=2),
        dict(gear=4, uiSpeed=40, autopilotState=3, autopilotHandsOnState=3),   # 舊 PAY ATTENTION
        dict(gear=4, uiSpeed=40, autopilotState=4, autopilotHandsOnState=5),   # 舊 APPLY STEERING/CHIME_2
        dict(gear=4, uiSpeed=40, autopilotState=8),                            # 舊 AP IS QUITTING
        dict(gear=4, uiSpeed=40, autopilotState=14),                           # 舊 TAKE OVER NOW
        dict(gear=4, uiSpeed=40, autopilotState=9),                            # 舊 AP SUSPENDED
        dict(gear=4, uiSpeed=40, laneDepartureWarning=3),
        dict(gear=4, uiSpeed=40, forwardCollisionWarning=2),
        dict(gear=1, uiSpeed=0, tpmsTellTale=2),
    ]
    for c in cases:
        end = time.monotonic() + 2.5
        while time.monotonic() < end:
            yield base(**c)


def _stress_seq():
    hold = 1.5
    cases = [
        dict(gear=4, uiSpeed=88, autopilotState=3, accState=1, lightingState=4,
             blindSpotRearLeft=1, indicatorLeft=1, steeringAngle=8192 + 120,
             chargeStatus=0),
        dict(gear=2, uiSpeed=6, steeringAngle=8192 - 240, radarDistanceM=120),
        dict(gear=1, uiSpeed=0, chargeStatus=3, uSOE=41, chargeHoursRemaining=180,
             displayBrightness=127),
        dict(gear=3, uiSpeed=0, isHeadlightOnUnused=0, highBeamStatus=1),
    ]
    for c in cases:
        end = time.monotonic() + hold
        while time.monotonic() < end:
            yield base(**c)


def main():
    args = [a for a in sys.argv[1:]]
    if not args or args[0] in ("-h", "--list"):
        print("scenarios:", ", ".join(sorted(SCENARIOS)))
        return
    name = args[0]
    port = args[1] if len(args) > 1 else PORT_DEFAULT
    if name not in SCENARIOS:
        print(f"unknown scenario {name!r}; see --list")
        sys.exit(2)

    ser = serial.Serial(port, 115200, timeout=0.05)
    rx_lines = []

    def reader():
        buf = b""
        while not stop.is_set():
            chunk = ser.read(256)
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                s = line.decode("utf-8", "replace").strip()
                if s:
                    rx_lines.append(s)
                    print("  <", s)

    stop = threading.Event()
    rt = threading.Thread(target=reader, daemon=True)
    rt.start()

    gen = SCENARIOS[name]()
    tx = 0
    t_next = time.monotonic()
    print(f"[inject] scenario={name} port={port} @10Hz")
    try:
        while True:
            try:
                st = next(gen)
            except StopIteration:
                break
            st["timeStamp"] = int(time.time())
            tpms_cfg = TPMS_CFG or hs.default_tpms_cfg()
            frame = hs.pack_frame(hs.mux_tpms(st, tpms_cfg, tx))
            ser.write(hs.ENVELOPE + frame)
            tx += 1
            t_next += 0.1
            dt = t_next - time.monotonic()
            if dt > 0:
                time.sleep(dt)
            else:
                t_next = time.monotonic()
    except KeyboardInterrupt:
        pass
    finally:
        stop.set()
        time.sleep(0.1)
        ser.close()
    diag = [l for l in rx_lines if l.startswith("[Tesla]")]
    print(f"[done] tx_frames={tx} rx_lines={len(rx_lines)} [Tesla] lines={len(diag)}")
    if diag:
        print("  last:", diag[-1])
        if not any("Gear:" in l for l in diag):
            print("  ⚠ 無 Gear: 欄 — diag 格式可能變咗，檢查 TeslaSerial print")


if __name__ == "__main__":
    main()
