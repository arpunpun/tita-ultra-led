#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
腳本化場景注入（唔使開 GUI 逐個拖 slider）。

用法：
    python3 tools/inject_scenarios.py <scenario> [port] [seconds]
    scenario ∈ 見 SCENARIOS（跑完列全部）

每个場景以 10 Hz 推送 A5A55A＋76B raw76 幀（timeStamp realtime 遞增，過韌體單調閘），
並印回讀到嘅 `[Tesla] ...`  diag 行，供實機目視＋串口對帳兩用。
底層 pack/mux 一律复用 hud_simulator（位表由 Raw76Codec.cpp 自動解析，唔抄寫）。
⚠ 信封第三粒同位 byte `0x5A`：韌體 processStreamByte() 會 check 佢，漏一粒 byte 就
  成幀欄位移位一格 ⇒ 工具＋映像要同一批。`--selfcheck` 嘅 ⑥ 信封閘會點名
  源碼／ENVELOPE 有冇漂移。
"""
import sys, os, time, threading, random, itertools, re
from math import isqrt
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hud_simulator as hs
import hud_simulator_v2 as hv
import serial

PORT_DEFAULT = "/dev/cu.usbmodem101"


def base(**over):
    st = dict(hs.DEFAULTS)
    st["timeStamp"] = 0                      # sender loop 每幀覆寫
    st.update(over)
    return st


# ============================================================================
# ★ raw76 嘅 `steeringAngle` 欄係 **0.1°/tic**，中心 8192（見 Raw76Codec.cpp：
#   位表 X(steeringAngle,137,14,false) ＋ 解碼 `raw−8192` ＋ 落狀態模型時再 `/10`）。
#   所以：
#       raw 8192±360  ⇒  韌體睇到嘅係 **±36°**，唔係 ±360°！
#   `updateFsdGeometry` 嘅 clamp／K 分母係 ±360° ⇒ 得 10% 行程時光毯彎度
#   `K = (36/360)×55° = 5.5°`，喺圓屏上幾乎睇唔出弧度。
#   ⇒ 本檔（同 GUI）一律經 `steer(deg)` 換算，唔准手寫 `8192 + 度數`。
# ============================================================================
def steer(deg):
    """角度（度，正=右）→ raw76 `steeringAngle` 欄值（0.1°/tic、中心 8192）。"""
    return hs.STEER_CENTER_RAW + int(
        round(float(deg) * hs.FIELD_GAIN["steeringAngle"]))


def sweep_state(sec=12, gear=4, speed=8):
    """回傳 generator：舵角 -360→+360 平滑往返（每幀 +12°，10Hz ⇒ 120°/s）。
    speed 預設 8（唔係 45）：D 檔 show_fsd 閘門係 `speed <= 15`，預設若係 45，
    漏傳 speed 嘅 D 檔呼叫就驗證咗一個空（見 SCENARIOS 嘅 carpet_sweep_d 註）。"""
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        ph = ((time.monotonic() - t0) / sec) * 2
        ang = (-360 + 720 * ph) if ph < 1 else (360 - 720 * (ph - 1))
        yield base(gear=gear, uiSpeed=speed, steeringAngle=steer(ang))


def seq_state(items, hold=2.0):
    """依序每個 state 推 hold 秒（items = [(label, state_dict), ...]）。"""
    for label, st in items:
        t_end = time.monotonic() + hold
        while time.monotonic() < t_end:
            yield st


def _r_stress_seq(sec=20.0):
    """重現倒車嘅**真實載荷組合**（倒車 hang 機嘅對測場景）：
      · R 檔 ⇒ 光毯常駐（show_fsd 閘門对 R 唔設車速上限）
      · 車速喺 0..8 km/h 逐幀跳 ⇒ 主速數（uni_270）近乎每幀都變
      · 舵角慢掃 ±120°＋±3° 抖動 ⇒ 相鄰幀峰對峰 6°，跨過 3° 噪音閘
        （NaviUI.cpp `FSD_ANGLE_DEADBAND_DEG`）
      ⇒ 光毯每拍都重算幾何（呢條就係「最惡載荷」：慢扭＋抖動）
      · 大燈著＋同側 BSM ⇒ 再加紅漸變帶 invalidate
    ⚠ 掃得太快（120°/s）對節拍嚟講等於「每 3 拍先跨一度」，反而測唔出慢扭＋抖動
      先係最惡嘅載荷 ⇒ 要驗 hang 就用呢條。
    """
    t0 = time.monotonic()
    i = 0
    while time.monotonic() - t0 < sec:
        i += 1
        ph = (time.monotonic() - t0) / sec
        base_ang = 120.0 * (2.0 * ph - 1.0)
        jitter = 3.0 if (i % 2) else -3.0
        spd = (i % 9)                      # 0..8 km/h 逐幀變（倒車實測就係咁跳）
        yield base(gear=2, uiSpeed=spd, steeringAngle=steer(base_ang + jitter),
                   lightingState=4,
                   blindSpotRearLeft=1 if (i % 4 == 0) else 0,
                   indicatorLeft=1 if (i % 4 == 0) else 0)


def _carpet_noise_r_seq(sec=12.0):
    """噪音閘對測之一：R 檔＋恆速 4 km/h，舵角喺中心（0°）附近只擺 ±1°。
    抖動係**有界隨機行**（每幀位移 ≤1°、幅度 ≤1° ⇒ 相鄰幀峰對峰 ≤2°），近似
    實車方向盤嘅高頻微抖。固件舵角死區係 3°（NaviUI.cpp `FSD_ANGLE_DEADBAND_DEG`）
    ⇒ 呢 12 秒（10Hz ≈ 120 幀）光毯重繪次數必須係 **0** —— 校對方法係串口
    `[FSD86] cb=…` 行，唔係目視。
    ⚠ 幅度揀 ±1° 而唔係 ±2° 嘅理由：死區比嘅係**相鄰兩幀嘅峰對峰**，±2° 有界行
      最壞可以一幀跳 4°（−2→+2），已經跨過 3° 閘 ⇒ 條測試會自我打face。
    ⚠ 實車如果<[FSD86] cb> 唔趨零，即實測抖動峰對峰 >3° ⇒ 收語義唔係「調大死區」
      就算，要睇住「死區大過實際轉彎速率／拍數」嘅取捨。
    """
    rnd = random.Random(0x8192)
    t0 = time.monotonic()
    off = 0
    while time.monotonic() - t0 < sec:
        off = max(-1, min(1, off + rnd.choice((-1, 0, 1))))
        yield base(gear=2, uiSpeed=4, steeringAngle=steer(off))


def _carpet_slowturn_d_seq(sec=24.0):
    """噪音閘對測之二（counter-test）：D 檔 speed=8（過 `<= 15` 閘門，
    光毯真係喺螢幕上），舵角由中心每幀 **+1°** 單調扭到 +120° 再扭返入（三角波，
    10Hz ⇒ 上行 12 秒＋下行 12 秒）。每幀 delta 只有 1°（< 3° 死區），但韌體係
    同**插值/上次重繪角**比較 ⇒ 偏差逐幀累積，跨過 3° 就必須重繪 —— 慢扭實際
    轉向要照跟。若呢條都零重繪，即死區實裝有 bug（把累積誤差吞咗）。
    """
    t0 = time.monotonic()
    i = 0
    while time.monotonic() - t0 < sec:
        ph = i % 240                       # 0..120 上，120..240 落
        ang = ph if ph <= 120 else 240 - ph
        i += 1
        yield base(gear=4, uiSpeed=8, steeringAngle=steer(ang))


def _carpet_pedal_stress_seq(sec=26.0):
    """§128b 減壓對測專用：**壓力源同被壓嘅寫入要同時存在**，否則閘門無嘢可擋。
    單跑 `carpet_sweep_d`（pressure 最高，gap 141–148 ms）入面冇任何低優先級
    幾何寫入；單跑 `pedal_ramp`（有帶高寫入）speed=40 ⇒ 光毯唔上屏、gap 唔跨線。
    ⇒ 呢條將兩者疊埋：
      · gear=D、uiSpeed=8 ⇒ 光毯常駐（D 檔 `speed<=15` 閘門過咗）
      · 舵角三角波 ±120° 每幀 +1° ＋ ±3° 抖動 ⇒ 逐幀跨 3° 死區，光毯幾何**每拍重繪**
        （即 `carpet_slowturn_d` × `r_stress` 嘅最惡載荷口徑）
      · 功率帶行程同 `_pedal_ramp_seq`（輸出 0→135 kW→回收 0→−81 kW→放回）
        ⇒ 每拍都有「帶高」呢個低優先級幾何寫入俾閘門擋
    判詞（`[UI]` 行）：`-gov` 應該見到 `gov=<降檔幀>/<壓住寫入數>` **兩者都 >0**；
    `-mf` 永远 `gov=0/0u`。對照 `fps=`／`[FLUSH_STAT]` 先係真正嘅 A/B。
    ⚠ 光毯（高優先級）喺呢度照樣每拍寫 ⇒ 閘門「凍幾何唔凍色」，轉向要照跟舵，
      呢條同時係**誤傷檢查**：若舵角明顯滯後，即閘門連高優先級都擋咗。
    """
    V_RAW = 38400
    I_OUT_FULL = int(round(135.0 * 1e6 / V_RAW))
    I_REGEN_FULL = -int(round(81.0 * 1e6 / V_RAW))
    t0 = time.monotonic()
    i = 0
    while time.monotonic() - t0 < sec:
        el = time.monotonic() - t0
        if el < 8.0:
            cur = int(I_OUT_FULL * el / 8.0)
        elif el < 10.0:
            cur = I_OUT_FULL
        elif el < 14.0:
            cur = int(I_REGEN_FULL * (el - 10.0) / 4.0)
        elif el < 16.0:
            cur = I_REGEN_FULL
        elif el < 20.0:
            cur = int(I_REGEN_FULL * (1.0 - (el - 16.0) / 4.0))
        else:
            cur = 0
        ph = i % 240                        # 0..120 上、120..240 落（三角波）
        ang = (ph if ph <= 120 else 240 - ph) + (3.0 if (i % 2) else -3.0)
        i += 1
        yield base(gear=4, uiSpeed=8, steeringAngle=steer(ang),
                   accelPedalPos=min(255, abs(cur) // 14),
                   battVoltage=V_RAW, smoothBattCurrent=cur)


def _p_layout_seq(sec=20.0, charge=False):
    """P 檔圓幕版面重疊回歸：把「P＋四輪胎壓＋時間／續航＋能量條」呢一屏做成一個
    指令可重放嘅場景，唔使開 GUI 逐個拖 slider。

    欄位值：gear=P、SOC 95（uSOE 7-bit 原值）、uiRange=380 ⇒ 解碼 612 km
    （`uiRangeRaw × 1.609344`，見 Raw76Codec.cpp）、四輪 36 PSI。
    ⚠ 胎壓 raw 一定要用 **100**（2.500 bar ⇒ 36 PSI），唔准改 99：`tpms_low` 門檻係
      `car.tpms[i] < 2.5f`（NaviUI.cpp），99 ⇒ 2.475 bar 會踩中「無氣」分級 ⇒
      膠囊轉紅 500ms 呼吸，同「暗膠囊常態讀數」唔係同一版面，目視會誤判。

    點解要呢一條（而唔係直接用 `gear_P`）：`gear_P` 數值上其實已經係呢一屏
    （`hs.DEFAULTS` 本身 uSOE=95、uiRange=380 ⇒ 612 km；`default_tpms_cfg()`
    pressure=100 ⇒ 2.5 bar ⇒ 36 PSI），但佢係 `iter([...]*200)` 嘅固定 200 幀
    burst（推完就收，實車目視要幾輪先睇得完一個版面），而且冇「正常 P」同
    「充電 P」**連續對照**嘅用法 ⇒ 呢條可連續回放 20 s。
    `charge=True` 就係充電版面（大時鐘＋續航），用嚟核對「充電時四角膠囊暫退」
    係咪真係生效（應該睇唔到任何膠囊）。
    """
    global TPMS_CFG
    cfg = hs.default_tpms_cfg()
    cfg["pressure"] = [100, 100, 100, 100]
    TPMS_CFG = cfg
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        if charge:
            yield base(gear=1, uiSpeed=0, uSOE=95, uiRange=380,
                       chargeStatus=2, displayOn=1)
        else:
            yield base(gear=1, uiSpeed=0, uSOE=95, uiRange=380, displayOn=1)


def _turn_flush_seq(sec=16.0):
    """把左右轉向嘅**亮滅相位**照實車 raw76 語義打出具備驗嘅場景。
    `indicator*==2` 先係亮階段（見 Raw76Codec.cpp 轉向段），
    1↔2 交替即原廠 ~1.43 Hz 閃爍 ⇒ 10Hz 注入以「每 7 幀一循環、其中 4 幀為 2」重現。
    排程：左 4 s → 右 4 s → 雙閃(hazardLightRequest=1) 4 s → 熄 4 s，成 16 s。

    判詞（目視・§100① 黑框）：綠芯外緣要**直接吃到圓幕邊**，左右兩側企喺正前方望落去
    都要齊平。黑框底（舊 r 214..233 黑弧）已刪 ⇒ 綠芯內側（r 214..219）應該見到背景，
    **唔再見到任何黑框**；若外緣出現「flat 切角＋一條暗縫」即屏幕可視半徑實細於 233
    ⇒ 要收 `TURN_ARC_FG_RADIUS`（見 src/NaviUI.h）。

    判詞（§101⑤ 取消閃動＋先黃後綠）：
      · 左／右兩段（seg 0、1）⇒ 弧要**常亮唔好閃**（1↔2 只係相位，渲染食 level!=0）；
        每段開頭 ~400 ms 琥珀，之後轉綠直到收燈。
      · 雙閃段（seg 2）⇒ **照舊閃**（hazard 語意就係要閃），顏色同樣先琥珀後綠。
      · 熄燈段（seg 3）⇒ 兩側全熄。
    串口對帳：`Tlvl:` 要見到 `L1↔L2`（level 非 0 全程），而 `Turn:`（相位）喺
      seg 0/1 都係 1↔0 跳 ⇒ 兩者唔同先至證明「渲染改食 level」生效。
    """
    t0 = time.monotonic()
    i = 0
    while time.monotonic() - t0 < sec:
        el = time.monotonic() - t0
        seg = int(el / 4.0) % 4                 # 0=L 1=R 2=hazard 3=off
        lit = 2 if (i % 7) < 4 else 1           # 1↔2 交替 = 硬件閃爍相位
        L = lit if seg in (0, 2) else 0
        R = lit if seg in (1, 2) else 0
        hz = 1 if seg == 2 else 0
        i += 1
        yield base(gear=4, uiSpeed=30, indicatorLeft=L, indicatorRight=R,
                   hazardLightRequest=hz)


def _pedal_ramp_seq(sec=26.0):
    """驗「功率／動能回收 ⇒ 下半屏漸變帶」全行程＋D 檔四角胎壓版面。

      · gear=D、speed=40 ⇒ 光毯唔喺屏（D 檔 `speed<=15` 閘門），畫面得返「車速＋四角
        膠囊＋功率漸變帶」，先至睇清膠囊搬咗 10px 之後同帶重疊嚴唔嚴重。
      · 四輪胎壓一律 raw=100（0.025 bar ⇒ 2.5 bar，見下 ⚠）⇒ 四顆全部「有效讀數」態。
      · ⚠ §109② 修正：呢條場景**舊版只掟 `accelPedalPos`**，而 §94④ 起帶食嘅係
        `car.powerKw = battVoltageRaw × smoothBattCurrentRaw / 1e6`（DEFAULTS 兩個
        raw 都係 0 ⇒ powerKw 恆 0 ⇒ lvl 恆 0 ⇒ 帶永遠 HIDDEN）。即係話 §94④／§109②
        嘅「枱架驗證」過去注入嘅係**空場景**。而家真係掟功率：
        38400 rawV ⇒ 384.0 V，電流 raw = 10 A/tic ⇒ kW = 38400×rawI/1e6 = 0.0384×rawI。
      · 行程（輸出 135 kW 滿刻度／回收 81 kW 滿刻度，同 NaviUI `full` 對齊）：
          0–8 s   輸出 0→135 kW（rawI 0→3515）：帶 40→233px 逐級向上
          8–10 s  滿功率 hold（8 級、紅橙端色）
          10–14 s 回收 0→−81 kW（rawI 0→−2110）：**跨級＋翻regen** ⇒ 帶即刻變綠端
          14–16 s 滿回收 hold
          16–20 s 放回 0（帶收返屏中心、最終 HIDDEN）
          20–26 s idle（必須完全冇帶：閒時零寫入）
        ⇒ §109② 判詞：端色應該係**暗咗一檔**嘅琥珀 #B86B07（輸出）／綠 #049756
          （回收），亮度大約係舊滿色（#FF9500／#06D278）嘅 72%；帶嘅**長度階級**
          一字冇改 ⇒ 1 級都係一条清晰嘅帶，唔准返轉「淡到睇唔到」。
    ⚠ 呢條場景**唔使**注入 `driverBrakeApply`：煞車紅環嘅**力度**係短窗車速斜率推估
      （protocol 只有 1-bit 旗標，見 NaviUI.cpp 煞車效果段）⇒ 旗標只決定「有冇紅環」，
      要見到粗亮嘅紅環就要令車速同時跌，唔好指望掟旗標本身有漸變。
    ⚠ pressure raw=100 ⇒ 100×0.025 = **2.5 bar**，正好企喺 `tpms_low[i] = tpms[i] < 2.5f`
      嘅**邊緣之外**（2.5 唔細過 2.5 ⇒ 唔入紅底呼吸態）。想測紅色警示请用 `tpms_low`。
    """
    global TPMS_CFG
    cfg = hs.default_tpms_cfg()
    cfg["pressure"] = [100, 100, 100, 100]
    TPMS_CFG = cfg
    V_RAW = 38400                      # 384.0 V（rawV=/100）
    I_OUT_FULL = int(round(135.0 * 1e6 / V_RAW))    # ⇒ 135 kW
    I_REGEN_FULL = -int(round(81.0 * 1e6 / V_RAW))  # ⇒ −81 kW
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        el = time.monotonic() - t0
        if el < 8.0:                                   # 踩落：輸出 0→135 kW
            cur = int(I_OUT_FULL * el / 8.0)
        elif el < 10.0:                                # 滿功率 hold
            cur = I_OUT_FULL
        elif el < 14.0:                                # 轉回收 0→−81 kW
            cur = int(I_REGEN_FULL * (el - 10.0) / 4.0)
        elif el < 16.0:                                # 滿回收 hold
            cur = I_REGEN_FULL
        elif el < 20.0:                                # 放回 0
            cur = int(I_REGEN_FULL * (1.0 - (el - 16.0) / 4.0))
        else:                                          # idle（帶必須 HIDDEN）
            cur = 0
        yield base(gear=4, uiSpeed=40, accelPedalPos=min(255, abs(cur) // 14),
                   battVoltage=V_RAW, smoothBattCurrent=cur)


def _charge_restyle_seq(sec=24.0):
    """一條場景行晒充電版面三個狀態，等目視有得逐項核：

      0–4 s   chargeStatus=1（插咗槍、未入電）⇒ 環軌跡＋進度照 SOC，但**流水全淡、
              閃電唔見**（`actively_charging` 要 false，否則未入電都話緊「入緊電」）
      4–18 s  chargeStatus=2 ＋ SOC 3→100（每秒 +8）⇒ 閃電出現、6 粒沿環追逐、
              進度環由 **12 點鐘順時針**填（LVGL 8 角度映射 0°=3 點 ⇒ 起點旋轉 270°）
      18–24 s chargeStatus=4 ＋ SOC=100 ⇒ `chargeComplete` ⇒ 狀態字 CHARGE COMPLETE，
              流水＋閃電**一齊企住**

    取證判詞：
      · `[UI] gear=P ... mode=` 照落檔；無 Guru/rst/brownout。
      · §101②「灰↔白閃動」：4–18 s 入電段、SOC>25 之後，數字要 500 ms 一拍喺
        白／暗灰（0x8A93A0）之間跳；SOC ≤25（紅／琥珀兩檔）**唔准閃**（低電量語意
        要睇得清），18–24 s COMPLETE 段都要企住唔閃（`actively_charging` 已經 false）。
      · flush 增量 ≈ **5/s**（流水 4/s，250 ms 節拍 ＋ SOC 1/s）——呢個係設計上嘅成本，
        唔係回歸：HUD_FULL_REFRESH=1 ⇒ 每次失效就係一筆 434 KB 全幀推送。
        ⚠ §101② 會再多 2/s（灰白兩拍），屬預期內。
      · 呢段 `lightingState` 恆 0 ⇒ 行「早上」模式，`[DISP]` 應該得返一條
        `bright=216 night=0 ls=0 dp=1 br=80`（車機預設 br=80 ⇒ 80×2+56=216，
        托底 200 冇觸發；夜晚先至會見到 `night=1 bright=75`）。
    """
    global TPMS_CFG
    cfg = hs.default_tpms_cfg()
    cfg["pressure"] = [100, 100, 100, 100]      # 四輪有效讀數（同 p_full）
    TPMS_CFG = cfg
    t0 = time.monotonic()
    i = 0
    while time.monotonic() - t0 < sec:
        i += 1
        el = time.monotonic() - t0
        if el < 4.0:
            soc, chg = 3, 1                      # 未入電
        elif el < 18.0:
            soc, chg = min(100, 3 + int(el - 4.0) * 8), 2   # 每秒 +8
        else:
            soc, chg = 100, 4                    # COMPLETE
        yield base(gear=1, uiSpeed=0, uSOE=soc, uiRange=380,
                   chargeStatus=chg, chargeHoursRemaining=95, displayOn=1)


def _charge_power_seq():
    """§111 充電功率差分劇本（~72 s，跑前 `seconds` 給 ≥75）。板端算式（Raw76Codec
    充電段）：kW = ΔkwhChargeTotal×3600/Δms，窗口 ≥8 s 先重算、EMA α=0.5 ⇒ 每段
    頭一個窗口係起錨（讀 0 屬預期）。⚠ 功率讀數**只由 kwhChargeTotal 差分決定**，
    battVoltage×smoothBattCurrent 嗰條式唔入呢個計數 ⇒ 舊劇本（pedal_ramp／
    charge_restyle）從唔攞 ramp，板端 chargingPowerKw 構造上釘住 0。

    ramp 一律由**牆鐘 elapsed × Wh/s** 顯式算出（唔准逐幀 +定值）：`ser.write()`
    背壓食咗時間（§161 V1 同一條賬），逐幀累加會少加 ⇒ 板端读出嘅 kW 低過設定点。

      ① 0–8 s    chargeStatus=1（未入電）⇒ 面板 kW 必須 0（歸零＋拆錨點分支）
      ② 8–32 s   chargeStatus=2、uSOE=50、ramp 25 Wh/s ⇒ 窗口穩定後 kW≈90.0
      ③ 32–48 s  **照插槍但 counter 凍結**（ramp 停）⇒ ΔWh=0 ⇒ kW 落返 0
                   （呢格同①唔係重復：①係 status 歸零拆錨，③差分路徑食 0）
      ④ 48–64 s  以凍結值為新起點、6.4 Wh/s 再爬 ⇒ kW≈23.0（驗重新起錨唔吃舊值）
      ⑤ 64–72 s  chargeStatus=4 ⇒ COMPLETE 分支歸零
    """
    WH_A, WH_B = 25.0, 6.4          # ②／④ 段設定点（Wh/s）；kW=Wh/s×3.6
    t0 = time.monotonic()
    while time.monotonic() - t0 < 72.0:
        el = time.monotonic() - t0
        kw = dict(gear=1, uiSpeed=0, uSOE=50, displayOn=1)
        if el < 8.0:
            kw.update(chargeStatus=1, kwhChargeTotal=0)
            lbl, want = "① 未入電", "kW=0"
        elif el < 32.0:
            kw.update(chargeStatus=2, kwhChargeTotal=int(WH_A * (el - 8.0)))
            lbl, want = f"② ramp {WH_A} Wh/s", "首窗 0 ⇒ kW≈90.0"
        elif el < 48.0:
            kw.update(chargeStatus=2, kwhChargeTotal=int(WH_A * 24.0))
            lbl, want = "③ counter 凍結", "kW→0（ΔWh=0 路徑）"
        elif el < 64.0:
            kw.update(chargeStatus=2,
                      kwhChargeTotal=int(WH_A * 24.0 + WH_B * (el - 48.0)))
            lbl, want = f"④ 再爬 {WH_B} Wh/s", "首窗 0 ⇒ kW≈23.0"
        else:
            kw.update(chargeStatus=4, uSOE=100,
                      kwhChargeTotal=int(WH_A * 24.0 + WH_B * 16.0))
            lbl, want = "⑤ COMPLETE", "kW=0（狀態分支歸零＋拆錨）"
        if int(el * 10) % 50 == 0:   # 每 5 s 講一次目前段，方便對 [Tesla] log 時間軸
            print(f"[chgkw] {lbl} el={el:5.1f}s 預期 {want}")
        yield base(**kw)


def _led_arb_seq():
    """LED 燈帶仲裁碰撞劇本（~23 s）：四条「兩三粒候選同時成立」嘅疊加情境，
    逐格目視燈帶**實際生效嗰粒**（判據表見 LedLink.cpp 仲裁段 `consider()`，
    p=100−特權值，愈細愈贏：AEB85 > 硬煞80 > BSM強55 > BSM warning50 > 門48 >
    轉向45 > 雙閃42 > AP36/35/30 > 充電30）。串口旁證：`[LED] notify: power=on
    raw=.. .. .. nled=…`（有連燈帶先有呢行）。⚠ 三色係 raw 三元組唔係 hsv：三元組
    **順序未收口**，固件已將成欄改名 `raw=`（LedLink.cpp ledNotifyCallback）⇒ 唔准
    照舊 grep `hsv=`，會將「report-on-change 冇變所以冇行」誤判做「notify 冇實作」。
    末檔留 3 s 全清 ⇒ 燈帶返回 idle。
    ⚠ 上面呢批特權值唔係人眼抄手：`tools/hud_simulator.py` 嘅 `LED_ARB_PRIV`＋
      `LED_ARB_ORDER` 喺 `--selfcheck` 逐格對帳 `LedLink.cpp` 仲裁段（含 `p < best.prio`
      並列「先考慮者勝」一條）⇒ 固件郁咗一粒，selfcheck 即報，判詞唔會靜靜過時。

      A 0–5 s   BSM 強（blindSpotRearLeft=2）＋打左燈＋車門開＋雙閃
                ⇒ 贏家 BSM_STRONG 紅（55 壓過 門48／雙閃42）
      B 5–10 s  AEB（forwardCollisionWarning=2）＋車門開
                ⇒ 贏家 FX_AEB OrangeRed {255,64,0}（85 壓過 門48）
      C 10–16 s 行車中急煞（先 60 巡航 1 s，再瞬間落到 0＋driverBrake）＋BSM 強＋門開
                ⇒ 贏家 FX_HARD_BRAKE 紅 {255,0,0}（80；同 A 格同樣係「紅」，
                  分界靠節奏：硬煞 50 ms 快閃 vs BSM 350 ms 側閃）。⚠ 60→0 嗰一下
                  先食到 decel 窗（decelSince(300)≥8），成段恆 0 構造上減速=0 ⇒
                  硬煞條件唔會成立
      D 16–21 s AP  engage（autopilotState=3＋handsOn=2）＋充電中（chargeStatus=2）
                ⇒ 贏家 AP_CRUISE 藍雨虹（p=70 並列壓過充電 70：consider 用嚴格
                  `p < best.prio`，先考慮者勝）。⚠ handsOn 必須 ≤2：`apAttention` 係
                  handsOn 3–5，一置起就多出 AP_WEAK（p=65）贏咗 AP_CRUISE ⇒ 成格變咗
                  測「AP_WEAK>充電」；apEngaged 亦唔係 autopilotState=2（嗰檔只入
                  apSteeringState，LED 口徑見 Raw76Codec AP 段 `apEngaged` 一條式）
      E 21–24 s 全清 ⇒ 冇候選
    ⚠ C 格「instant 60→0」係本檔慣用嘅構造急煞（見 _stress_seq 同款），decelSince
      窗食得到；若燈帶未連（IDLE／BACKOFF），本劇本只能靠串口行驗邏輯、目視判詞失效。
    """
    def hold(sec, **kw):
        end = time.monotonic() + sec
        while time.monotonic() < end:
            yield base(gear=4, **kw)
    yield from hold(5, uiSpeed=40, blindSpotRearLeft=2, indicatorLeft=2,
                    doorStatusFL=1, hazardLightRequest=1)
    yield from hold(5, uiSpeed=40, forwardCollisionWarning=2, doorStatusFL=1)
    # C：先畀 1 s 嘅 60 km/h 巡航樣本（decel 窗要食到「之前嘅速度」），再瞬間落 0
    yield from hold(1, uiSpeed=60, driverBrakeApply=0)
    yield from hold(4, uiSpeed=0, driverBrakeApply=1, brakeLightStatus=3,
                    blindSpotRearLeft=2, doorStatusFL=1)
    yield from hold(5, uiSpeed=40, autopilotState=3, autopilotHandsOnState=2,
                    chargeStatus=2, uSOE=62)
    yield from hold(3, uiSpeed=0)


def _bright_mode_seq(sec=32.0):
    """四個亮度模式接連出現，而 `[DISP]` 只喺**狀態轉換嗰下**印一條 ⇒ log 直接對數，
    唔使靠目視猜：

      0–8 s   冇燈＋**淺色主題**（dm=0）＋br=30 ⇒ 30×2+56=116 ⇒ **托底 200**，`night=0`
     8–16 s   冇燈＋**深色主題**（dm=1）＋br=30 ⇒ 60 ⇒ **夜間托底 75**，`night=1 dm=1 headlight=0`
              ★ §93 新路徑：正正係用家報嘅「晚上冇開大燈但屏太亮」呢格
     16–24 s  近光（lightingState=4）＋dm=0＋br=30 ⇒ 60 ⇒ 夜間托底 75，`night=1 headlight=1`
     24–32 s  冇燈＋dm=0＋br=100 ⇒ 256 ⇒ **上限 254**，`night=0`

    預測：`bright=200` → `75` → `75` → `254`，四條，每條一次。
    ⚠ 段 2 同段 3 **要分得開**：兩者都 `night=1`，但段 2 必須 `headlight=0 dm=1`、
      段 3 必須 `headlight=1 dm=0` ⇒ 先至證到「深色主題係獨立第二條腿」而唔係
      燈號滲位（`isDarkMode` bit66 對邻欄係 bit65 `isSunUp`／bit67..73 `displayBrightness`，
      段 2 br=30 若滲位就會改 br／或者 night 判據變）。
    ⚠ 用 `lightingState`（燈號）而唔係 `lightSwitch=1`（開關位）做「晚上」，係要順便
      證「只靠燈號一条路就夠」；實車如果佢成日擺 AUTO 而夜間都係 AUTO ⇒ mode 判據
      照樣靠 `isHeadlightOn`／`isDarkMode` 命中，`ls=` 就係喺度睇真值嘅欄（唔使再估）。
    ⚠ 用 D 檔＋speed 40：熄屏證據全部要「P 檔＋速 0」或斷流，行車中永不熄屏
      ⇒ 呢條場景唔會因為亮度測試而意外熄屏。
    """
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        el = time.monotonic() - t0
        if el < 8.0:
            yield base(gear=4, uiSpeed=40, lightingState=0, isDarkMode=0, isSunUp=1,
                       displayBrightness=30, displayOn=1)
        elif el < 16.0:
            yield base(gear=4, uiSpeed=40, lightingState=0, isDarkMode=1, isSunUp=0,
                       displayBrightness=30, displayOn=1)
        elif el < 24.0:
            yield base(gear=4, uiSpeed=40, lightingState=4, isDarkMode=0, isSunUp=0,
                       displayBrightness=30, displayOn=1)
        else:
            yield base(gear=4, uiSpeed=40, lightingState=0, isDarkMode=0, isSunUp=1,
                       displayBrightness=100, displayOn=1)


def _lights_probe_seq(sec=20.0):
    """位對位探針（分清「相鄰欄滲位」定「韌體 stale 路徑自己改值」）：

      0–5 s   lightSwitch=0 lightingState=0  br=30 ⇒ 日：bright=200 `ls=0`
      5–10 s  lightSwitch=2 lightingState=0  br=30 ⇒ PARKING 當晚上：bright=75 `ls=2`
     10–15 s  lightSwitch=0 lightingState=7  br=60 ⇒ 燈號 SNA：bright=200 `ls=0`
     15–20 s  lightSwitch=1 lightingState=0  br=30 ⇒ 開關 ON：bright=75 `ls=1`

    ⚠ 段 3 係關鍵：`lightingState`(bit192,4) 同 `lightSwitch`(bit196,3) 係相鄰欄，
      如果呢度讀到 `ls!=0`，即 raw76 位映射有問題（唔係亮度邏輯問題），要落
      `tools/check_raw76_alignment.py` 跟；读到 `ls=0` 就證明「SNA 時 ls=1」係
      **斷流時韌體自己嘅 fallback**，同封包無關。
    預測：`ls=0`→`ls=2`→`ls=0`→`ls=1`，`bright` 200→75→200→75，各一次。
    """
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        el = time.monotonic() - t0
        seg = int(el // 5.0)
        if seg == 0:
            yield base(gear=4, uiSpeed=40, lightSwitch=0, lightingState=0,
                       displayBrightness=30, displayOn=1)
        elif seg == 1:
            yield base(gear=4, uiSpeed=40, lightSwitch=2, lightingState=0,
                       displayBrightness=30, displayOn=1)
        elif seg == 2:
            yield base(gear=4, uiSpeed=40, lightSwitch=0, lightingState=7,
                       displayBrightness=60, displayOn=1)
        else:
            yield base(gear=4, uiSpeed=40, lightSwitch=1, lightingState=0,
                       displayBrightness=30, displayOn=1)


def _heading_sweep_seq(sec=36.0):
    """羅盤方位指示器（§92／§100⑥：D 檔先重新顯示）：vehicleHeading 0→360° 勻速掃
    （10°/s，10Hz ⇒ 每幀 +1°），一圈 36 s。判詞（目視）：三角形指標跟住轉、
    0=正北喺頂；R/N/P 檔唔應該見到指示器。GUI 得 slider 逐格拖，呢條先至見到連續動向。
    """
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        el = time.monotonic() - t0
        yield base(gear=4, uiSpeed=40, vehicleHeading=int(el * 10.0) % 360)


def _traffic_light_seq(sec=30.0):
    """交通燈圈 §118「成個圈同時閃」驗證場景（5 s 一輪，紅→綠轉換發生 6 次）。

    每輪節拍：
      0.0–1.5 s  紅燈泊定（speed=0 ⇒ 目標尺寸 419 全開）
      1.5–3.5 s  轉綠＋即刻起步（speed 0→20、距離 50 m ⇒ 目標由 419 跌返 ~259）
                 ⇒ 1.2 s 閃爍窗口同「尺寸縮細」重疊：舊版跟隨器喺閃爍期照樣每
                 60 ms 寫 set_size，用家見到「边缘郁緊＋閃、唔係同時閃」；
                 §118 凍結後应该是**成個圈定大細、纯粹黄/绿闪**。
      3.5–4.5 s  綠燈行車（閃完先開始連續收細）
      4.5–5.0 s  返紅燈（為下一輪紅→綠做準備）
    """
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        el = (time.monotonic() - t0) % 5.0
        if el < 1.5:
            yield base(gear=4, uiSpeed=0,
                       tcControlLightState=1, tcControlDistance=50)
        elif el < 3.5:
            k = (el - 1.5) / 2.0
            yield base(gear=4, uiSpeed=int(20 * k),
                       tcControlLightState=2, tcControlDistance=50)
        elif el < 4.5:
            yield base(gear=4, uiSpeed=20,
                       tcControlLightState=2, tcControlDistance=50)
        else:
            yield base(gear=4, uiSpeed=0,
                       tcControlLightState=1, tcControlDistance=50)


def _s135_combo_seq(sec=30.0):
    """§135 用家回報組合（交通燈＋光毯＋速度＋BSM 四者同時）——殘影／卡帧嘅複載重現。

    為咩要砌成一條：之前所有量測都係**單物件載荷**（`carpet_sweep_d` 得光毯、
    `traffic_light` 得圈、`bsm_levels` 得弧），而用家目視講嘅係四樣疊埋一齊。
    複載下失效面先會浮現：髒矩形多過 LVGL `LV_INV_BUF_SIZE` ⇒ 併成全屏、
    光毯兩條提交矩形同交通燈／BSM 邊沿互相覆蓋。

    節拍（5 s 一輪，跑 6 輪）：
      · 舵角：±300° 連續往返（120°/s，跨 §132 見頂平台 ⇒ 同時驗平台段）
      · 車速：uiSpeed=8 **恆定**（D 檔光毯閘門 `speed<=15`，而且速度數字唔郁
              ⇒ 將「數字每幀都變」呢個變因剔走，剩幾何疊加）
      · 交通燈：0–2.5 s 紅(tc=1)／2.5–5 s 綠(tc=2)，距離 50 m 固定（尺寸唔變 ⇒
              只验閃色，唔把「凍尺寸」混入本次判詞）
      · BSM：每 2.5 s 換一档（0 → L1 黃 → L2 紅 → 同側打燈），左右交替
    判詞（配 `env:…-inv` 嘅 `[INVCHK] ghost=… bbox=`）：
      · ghost bbox 落喺光毯帶（y≥200 且 x 隨舵角移）⇒ 光毯 canvas 清零面積唔蓋到繪圖面積；
      · bbox 落喺圓周弧（BSM／交通燈）⇒ 邊沿物件自己冇 invalidate；
      · ghost=0 而用家仍見殘影 ⇒ 殘影喺**面板／推送**層，唔喺 invalidate 層。
    """
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        el = (time.monotonic() - t0) % 5.0
        ph = ((time.monotonic() - t0) % 2.5) / 2.5
        ang = (-300 + 600 * ph) if ph < 1 else (300 - 600 * (ph - 1))
        cyc = int((time.monotonic() - t0) // 2.5) % 4
        bsm = [dict(), dict(blindSpotRearLeft=1), dict(blindSpotRearRight=2),
               dict(blindSpotRearLeft=2, indicatorLeft=2)][cyc]
        st = dict(gear=4, uiSpeed=8, steeringAngle=steer(ang),
                  tcControlDistance=50,
                  tcControlLightState=1 if el < 2.5 else 2)
        st.update(bsm)
        yield base(**st)


def _s138_tail_seq(hold=4.0):
    """§138 尾段台階：舵角逐檔**釘住**（240→260→280→300→320→340→360→240）。
    判詞預案（唔靠目視「有冇郁」）：每檔 hold 4 s ⇒ 串口至少印兩行 `[FSD86] bb=`，
      · §138 後（clamp＝`FSD_STEER_CEIL_DEG` 360）⇒ 260..360 每檔 bbox **單調變**；
      · §132 舊 clamp（±260）⇒ 260/280/300/320/340/360 六檔 bbox **逐字相同**（死區）。
    揀 20° 一檔：插值步長 `max(5°, |Δ|×0.65)` 由 240 跨到 260 只需 2 幀，4 s 內一定收斂。
    檔位同 `carpet_sweep_d`（D＋speed 8 ≤15，過 `show_fsd` 閘門）。
    """
    for deg in (240.0, 260.0, 280.0, 300.0, 320.0, 340.0, 360.0, 240.0):
        print(f"[s138] hold angle={deg:+.0f}")
        st = base(gear=4, uiSpeed=8, steeringAngle=steer(deg))
        t_end = time.monotonic() + hold
        while time.monotonic() < t_end:
            yield st


# ============================================================================
# §149 G-Force 台階（AeroGyro 唯一合法消費者；要 `pio run -e …-gyro` 嘅映像先測到）
#   口徑照 `src/AeroGyro.h` 檔頭：raw76 `accelLongitudinal/accelLateral` 係 int8 tic，
#   固件 Q8 = raw·128/15 ⇒ **raw 30 ≡ 1.00 G（lon=256）**、`AG_G_CEIL_Q8 768` ≡ raw ±90（±3 G）。
#   ⇒ 每檔嘅預期 `[AG]` 數字（判詞靠數字唔靠眼）：
#     raw=0→lon=0｜+15→128｜+30→256｜+60→512｜+90→768｜+127→**768（鉗位，唔准 1083）**
#     −30→−256（呢格同時推色表到「綠（回收）」family）｜−127→−768
#     橫向同式：lat=raw·128/15；兩粒 G 一律食**顯示鉗 ±384（±1.5 G）**先至落姿態。
#   ⚠ 前提全部係「構造上唔會錯」嘅閘，漏一條就係假「冇反應」：
#     · 檔位必須 **D**（`AeroGyro::updateTelemetry` 嘅 `want_on = (gear=='D')`；P/N/R ⇒ level 歸零、
#       早返，兩粒 G slider 乜都唔會發生）；
#     · 入場要 ~2 s 淡入（`AG_FADE_STEP_PER_S 8`／`AG_LEVELS 16`）⇒ hold 2.5 s 先攞到穩態；
#     · default env 冇 `-DHUD_AERO_GYRO=1` ⇒ 粒環根本唔喺映像入面（度砌都唔會郁）；
#     · **車速構造上唔係輸入**（規格書 `drawMode7AeroGyro()` 冇食 speed ⇒ 呢度嘅 `uiSpeed`
#       只係為咗隔住光毯/其他版面，唔准當成一條賬；V2 selfcheck 閘 7a 釘住鏡像簽名）。
#   尾檔 deliberately 落 P：測 §152 self-erase（`act=0` 之後面板唔准留殘影）。
#   ⚠ 尾檔 gear P **一定要連車速歸零**：固件仲裁「P＋車速>0 ⇒ 修正做 D」
#     （`TeslaSerial::ingestRaw76` 檔位段 `OVR-SPEED` 分支；行號會漂移，用分支名做錨，
#     GUI 顯示端同一句提示見 `hud_simulator.py` fw_view 嘅 gear 欄）——
#     本次第一次跑就中咗呢個坑：送 P＋40 km/h ⇒ 板仍然當 D，`lvl` 釘住 16 唔退場，
#     睇落似「self-erase 壞咗」，其實係場景構造錯。
# ============================================================================
def _ag_expect_q8(raw):
    """固件 Q8 預期值：raw·128/15 後照 AG_G_CEIL_Q8 鉗位（+127 tic ⇒ 768，唔准印 1083）。
    ⚠ 常數唔喺呢度抄第三份手：全部食 hud_simulator_v2 嗰份鏡像
    （AG_ACCEL_NUM_Q8／AG_ACCEL_DEN／AG_G_CEIL_Q8），鏡像⇄固件由 selfcheck 閘 ⑧
    `ag_mirror_vs_firmware()` 逐格對帳；cdiv 保 C 向零截斷（int 除同佢一致）。"""
    return hv.clampi(hv.cdiv(int(raw) * hv.AG_ACCEL_NUM_Q8, hv.AG_ACCEL_DEN),
                     -hv.AG_G_CEIL_Q8, hv.AG_G_CEIL_Q8)


def _s149_g_steps_seq(hold=2.5):
    steps = [
        ("baseline 0g",        4, 40, 0, 0),
        ("lon +0.5G",          4, 40, 15, 0),
        ("lon +1.0G",          4, 40, 30, 0),
        ("lon +2.0G",          4, 40, 60, 0),
        ("lon +3.0G (=ceil)",  4, 40, 90, 0),
        ("lon +127tic over",   4, 40, 127, 0),
        ("lon -1.0G brake",    4, 40, -30, 0),
        ("lon -3.0G brake",    4, 40, -90, 0),
        ("lon -127tic over",   4, 40, -127, 0),
        ("lat +1.0G",          4, 40, 0, 30),
        ("lat +3.0G",          4, 40, 0, 90),
        ("lat -1.5G",          4, 40, 0, -45),
        ("lat+1G & lon-2G",    4, 40, -60, 30),
        ("exit -> P (self-erase)", 1, 0, 0, 0),
    ]
    for label, gear, spd, lon, lat in steps:
        gname = "PRND"[gear - 1]
        print(f"[g149] {label}: gear={gname} v={spd} rl={lon:+4d} rr={lat:+4d}  "
              f"預期 lon={_ag_expect_q8(lon)}(固件鉗±768) lat={_ag_expect_q8(lat)}")
        st = base(gear=gear, uiSpeed=spd, steeringAngle=hs.STEER_CENTER_RAW,
                  accelLongitudinal=lon, accelLateral=lat)
        # 淡出時長現讀常數（同 ⑤ 嗰邊 `fade_ms` 同一條式）：固件郁咗 AG_LEVELS／
        #   AG_FADE_STEP_PER_S 而呢度抄死 2.0 ⇒ 退場檔唔夠時長，lvl≠0 會被讀成固件淡出 bug。
        t_end = time.monotonic() + hold + (
            hv.AG_LEVELS / hv.AG_FADE_STEP_PER_S if gear == 1 else 0.0)
        while time.monotonic() < t_end:
            yield st


def _ag_expect(lon=0, lat=0, frames=120, dt=100, fb_lon=0, fb_lat=0):
    """§172 目測判詞嘅**預期值**：直接跑 tools/hud_simulator_v2.py 嘅 `AgGPMirror`
    （鏡像 ⇄ 固件常數由 selfcheck 閘 ⑧ 逐格對帳），呢度唔准再抄一份數字進文案。
    回鏡像實例（`pitch_px / bank_q16 / fam / level` 全部現算）；`level` 直接推到滿級
    跳過 2 s 淡入窗 ⇒ 本函數只答「穩定態」形態，淡入本身由 ① 格嘅實時行程去判。"""
    m = hv.AgGPMirror()
    m.level = hv.AG_LEVELS            # 跳過淡入窗（同上面口徑）
    for _ in range(frames):
        m.update("D", lon, lat, dt, fb_lon=fb_lon, fb_lat=fb_lat)
    return m


def _s172_gyro_demo_seq():
    """§172 姿態環**目測演示**（只枱架，判詞＝用家對屏講嘢；串口行只係旁證）。
    同 `g_force_steps` 嘅分別：嗰條係**訊號對帳台階**（逐檔验 lon=/lat= 數值），
    本條係**視覺行程**，逐格答一條「呢次改動到底分唔分得開」嘅賬。

    ⚠ 必須 -gyro 映像（default env 冇 HUD_AERO_GYRO ⇒ 粒環唔編譯）。
    ⚠ §159 訊號來源（真值優先＋推算兜底）：每格 `rl/rr` 係**總線真值**，`er=` 先係落屏嗰格
      ⇒ ⑤b 格故意 `rr=0` 但舵角＋車速有數，答「raw76 耳背嘅時候環郁唔郁」呢條板上判詞
      （用家原話③「20–30 km/h 轉彎完全冇反應」嘅修法就喺餵方，唔喺環入面）。
    ⚠ 「跨格邊界會有一下 pitch 衝擊」呢句**板級唔成立**（§172b 實測改口徑）：`Δv·849/dt` 只喺
      |raw_q8| < AG_FB_MIN_Q8 先有資格上位，而本劇本每格都帶非零 raw ⇒ 真值構造上贏，
      邊界睇到嘅只有 EMA 追態（例如 ⑤b→⑥ 首行 `lat=95 bank=-1741`＝上格橫向回落）。
      判詞照舊只喺**穩定態**對帳（每格末段先攞數）；要量衝量得另外排「rl=0 rr=0 而車速跳變」嗰格。
    ⚠ 除 ①／②（v≤15 有光毯）外，全程 speed > 15 ⇒ `show_fsd` 閘門閉，屏上只剩
      姿態環＋中軸版面，先至分得到「邊粒推翻滾、邊粒推平移」。

    §172 三口徑分工（HTML 規格書 `drawMode7AeroGyro()` 就係呢三條，冇第四條）：
      · 橫 G → **只推成盤翻滾** bank（Q16 環形角，±1.5 G 顯示鉗）；
      · 縱 G → **只推梯級平移** pitch px（奇函數，正負對稱）；
      · |G|² → **只推 family 翻色**（青→琥珀→紅；縱 G 夠負先轉「綠（回收）」）；
      · 車速構造上唔係輸入（旧星場條 flow 賬已連粒子池一齊刪走）。
    ⇒ 每一格只郁一條，用家先至答到「郁嘅係邊樣」；兩條互相串就等于規格書行錯。
    預期值一律由 `_ag_expect()` 現算現印（`[gyro]` 行），唔准喺文案抄死；
    板上落筆色一律現讀 `src/AeroGyro.cpp` 嘅四張具名 LUT（`hv.ag_frame_colors`）。

    ⚠ 未收口（要枱架目測，唔准當已證，三條全部有掣、唔准靠改幾何答）：
      · **翻滾符號**：`AG_LAT_SIGN` ⇒ ⑤ 段判「彎道向左定向右倒」，符號改唔到串口 ⇒
        一定要重燒先答得到；
      · **工作點斜率**：`AG_ROLL_K_Q16`／`AG_PITCH_PX_PER_G`／`AG_DISP_CEIL_Q8` ⇒
        ⑥／⑧ 段判「±1.5 G 鉗位頂得太早定太晚、翻得夠唔夠」；
      · **圓盤裁剪 vs HTML 整格跳過**：梯級出圈時固件唔畫，規格書係整段 skip ⇒
        枱架目視大角度翻滾時梯級有冇缺角。
    """
    def step(sec, spd, lon=0, lat=0, steer_deg=0.0, label=""):
        # §159 穩定態兜底：本檔每格**車速恆定** ⇒ 縱向冇 Δv 樣本（fb_lon 構造上 0）；
        #   橫向係連續量，由「車速＋舵角」現算（同固件 NaviUI 段一條式，唔准喺呢度抄 tic）。
        fb_st = hv.ag_fallback_state()
        fb_lon, fb_lat = hv.ag_fallback_tics(fb_st, spd, "D", steer_deg, 1000)
        m = _ag_expect(lon, lat, fb_lon=fb_lon, fb_lat=fb_lat)
        cols = hv.ag_frame_colors(hv.AG_LEVELS, m.fam)
        col = f" 落筆色=粗0x{cols[0]:04X}" if cols else " 落筆色=（讀唔到固件色表）"
        print(f"[gyro] {label}: gear=D v={spd}舵={steer_deg:+.0f}° rl={lon:+4d} rr={lat:+4d}  "
              f"兜底 fb_lat={fb_lat:+3d} tic  "
              f"預期 el={hv.ag_tic_disp(m.eff_lon_q8):+3d} er={hv.ag_tic_disp(m.eff_lat_q8):+3d} tic"
              f"(固件鉗±768q8)  "
              f"pitch={m.pitch_px:+d}px "
              f"bank={hv.ag_bank_disp_q16(m.bank_q16):+d}（板上欄；環形 q16={m.bank_q16} "
              f"≡ {m.bank_deg_signed:+.1f}°） "
              f"fam={m.fam}（{m.fam_name}）幼刻度={'有' if m.minor_on else '冇'}"
              f"{col}｜[AG] rows 恆 ≥{m.band_rows_floor}")
        st = base(gear=4, uiSpeed=spd, steeringAngle=steer(steer_deg),
                  accelLongitudinal=lon, accelLateral=lat)
        t_end = time.monotonic() + sec
        while time.monotonic() < t_end:
            yield st

    # ① 淡入＋零 G（v=8）：盤水平、青表、幼刻度構造上未出（level<AG_MINOR_MIN_LEVEL）。
    #    呢格係「G=0 唔准憑空翻檔」嘅基線，判詞＝環有冇慢慢浮出、有冇一上来就紅。
    yield from step(4.0, 8, label="① 淡入 水平基線 v=8 rl=0 rr=0")
    # ② 城市 0→60 緩速（14 s，rl=+4 全程 ≈0.13 G）：用家 2026-10-19 判詞「城市中 0–60
    #    都會緩速～想見到更好嘅效果」嗰個工況本體。§172 嘅答案唔再係流速／丝長——
    #    pitch 恆 +4 px、色唔准翻檔 ⇒ 判詞＝「細 G 有冇可見嘅抬頭」，車速構造上唔入環。
    t0 = time.monotonic()
    m4 = _ag_expect(4)
    print(f"[gyro] ② city 0→60 in 14 s (rl=+4 tic ≈0.13G)：pitch 恆 {m4.pitch_px:+d} px"
          f"（+4 tic 食 AG_PITCH_PX_PER_G，唔食車速）｜fam={m4.fam}（{m4.fam_name}）"
          "⇒ 呢段判「慢加速有冇讀到」，唔判流速")
    while time.monotonic() - t0 < 14.0:
        spd = int(60 * (time.monotonic() - t0) / 14.0)
        yield base(gear=4, uiSpeed=min(60, spd), steeringAngle=hs.STEER_CENTER_RAW,
                   accelLongitudinal=4, accelLateral=0)
    # ③ 城市 tip-in（紅綠燈一踩）：rl=+17＝0.57 G ⇒ 過 AG_G2_AMBER_Q16 翻琥珀、pitch 抬頭
    #    ⇒ 「右腳有反應」嘅主判詞段（呢档同時食「色幾時翻」＋「抬得夠唔夠」兩條賬）
    yield from step(4.0, 30, lon=17, label="③ 城市 tip-in v=30 rl=+17(0.57G)")
    # ④ 實車加速真值（Raw76Codec 一日樣本 ≈+25 tic＝0.83 G）⇒ pitch 更大、已入紅表
    yield from step(5.0, 40, lon=25, label="④ 實車全油門 tic +25(0.83G)")
    # ⑤ 彎道：橫 G **只**經翻滾落屏（rl=0 ⇒ pitch 構造上恆 0）。呢格先係 AG_LAT_SIGN
    #    嘅判詞格，符號改咗一定要重燒先答到
    yield from step(6.0, 40, lat=17, label="⑤ 彎道橫滚 v=40 rr=+17(0.57G) rl=0")
    # ⑤b §159 兜底格：**總線 rr=0（耳背）**＋舵角滿＋v=40 ⇒ 橫向由「舵角＋車速」頂上。
    #     呢格先係用家判詞③「20–30 km/h 轉彎完全冇反應」嘅收口證據欄：`er=` 有數、
    #     `bank=` 要頂到 ±1.5 G 顯示極；`er=0` 就係餵方接錯線（唔係環畫錯）。
    #     §172b 板上已量到：`rr=0 er=90 lat=768 bank=-7041 fam=3 pitch=0`（見 tech-brief §8b）。
    yield from step(6.0, 40, steer_deg=360.0,
                    label="⑤b 兜底上位 v=40 rr=0 舵=+360")
    # ⑥ 用家參考圖嗰一档：160 km/h @ +1.35 G（rl=+41）⇒ pitch 未頂鉗、色＝紅
    yield from step(5.0, 160, lon=41, label="⑥ 參考圖档 v=160 rl=+41(1.35G)")
    # ⑦ 實車回收真值（≈−19 tic）⇒ 回收閘排喺琥珀**之前**：g² 已過琥珀閘都係綠
    #    ＋ pitch 向下 ⇒ 「綠＋低頭」同 ⑥「紅＋抬頭」分得開
    yield from step(5.0, 40, lon=-19, label="⑦ 實車回收 tic -19")
    # ⑧ 生鉗對帳：raw +90 與 +127 都要落喺**同一組極值**（顯示鉗 ±1.5 G ⇒ 同一 pitch）
    m90, m127 = _ag_expect(90), _ag_expect(127)
    print(f"[gyro] ⑧ 生鉗對帳 rl=+90 vs +127：pitch {m90.pitch_px:+d} == {m127.pitch_px:+d}"
          "（顯示鉗 ±1.5 G ⇒ 超量程唔准再抬）｜横 G 同式見 [AG] lat=")
    yield from step(3.0, 40, lon=127, label="⑧ 超量程 rl=+127（照鉗位極值）")
    # ⑨ 退 P ⇒ self-erase（判词＝面板全黑：`lvl=0 rows=0 px=0`）
    print("[gyro] ⑨ exit -> P (self-erase)：預期 lvl→0 rows=0 px=0")
    st = base(gear=1, uiSpeed=0, steeringAngle=hs.STEER_CENTER_RAW)
    t_end = time.monotonic() + 4.0
    while time.monotonic() < t_end:
        yield st



# ============================================================================
# §169 檔位横扫演示（R→N→D→P）：2026-10-19 一批四格版面改動嘅**逐格對帳**劇本
#   覆盖：①R 檔收溫度膠囊（`NaviUI.cpp` 成組閘 `want_hidden` 新加 `(car.gear=='R')`）
#        ②CONNECTING 綠外框刪除（`s_p_loading_arc` 兩條 stroke 全拆）
#        ③P 檔中間車身圖刪除（`s_bg_car_img` 成組刪除 ⇒ P 背景構造上恆純黑）
#        ④底部檔位徽章 −43（盒 379..423，R/N/D 共用同一盒 ⇒ 三檔一齊落 1 px）
#          ＋ D 框 0x00E676→0x00B85C（只郁邊框）
#   口徑要點（漏一條就係假「冇反應」）：
#     · **溫度逐幀 mux**：raw76 得一個 `temperature` 感知器欄，`tempIdx` 先話佢係車內定車外
#       （`Raw76Codec.cpp` 溫度段）。DEFAULTS 係 tempIdx=0／temperature=0 ⇒ 0 係「無效值」、
#       而且車外永遠唔會 valid ⇒ 若照送，R 檔「唔見膠囊」根本分唔出係檔位閘食咗定根本冇讀數。
#       本劇本奇數幀送車內 raw 640（=640/10−40=**24 °C**）、偶數幀送車外 raw 96
#       （=96/2−40=**8 °C**）⇒ 兩粒都 valid，N／P 檔要**兩粒都見到**（藍 24／橙 8）。
#     · **車速恆 0**＋`vehicleHoldTelltaleOn=0`：固件仲裁「P＋車速>0 ⇒ 修正做 D」
#       （`TeslaSerial::ingestRaw76` 檔位段 `OVR-SPEED`）、同一支閘仲有 `OVR-HOLD`
#       （`hold_prev = car.isHold` ⇄ `vehicleHoldTelltaleOn`）⇒ 兩條都要釘死，
#       否則 P 檔一格會俾人改成 D，判詞③④全部失效（§149 已踩過 OVR-SPEED）。
#     · 舵角置中 8192：R 檔 `show_fsd` 唔設車速上限 ⇒ 光毯照畫，置中先至係「一條直條」，
#       唔好同「邊粒贏」嘅判詞混埋。
#     · 能耗條（`HUD_AUX_BADGES`）預設 **0** ⇒ 本映像根本唔建呢粒，判詞唔准提佢。
#   取證：串口 `[UI] gear=%c` 1 Hz 行＋`[Tesla] ... Gear:` 判詞行係旁證（證 board 食到邊檔）；
#   格 ② 唔係切檔可測（loading 態只喺開機／重連嗁陣出现）⇒ 演示後另用
#   `bash tools/bench_reset.sh` 脈衝一次 hard_reset，用家目視 CONNECTING 有冇綠圈。
# ============================================================================
def _gear_sweep_seq(hold=6.0):
    TEMP_IN_RAW = 640    # 車內：°C = raw/10 − 40 ⇒ 24 °C
    TEMP_OUT_RAW = 96    # 車外：°C = raw/2 − 40 ⇒ 8 °C
    phases = [
        ("① R", 2,
         "溫度膠囊**冇**（頂槽 y60..85 空）｜徽章「R」紅框 0xFF1E38、盒 379..423（底緣 −43）"
         "｜光毯常駐＋舵角置中 ⇒ 一條直條"),
        ("② N", 3,
         "溫度膠囊**有、兩粒**（頂槽 y60..85：藍 24／橙 8）⇒ 呢格係「讀數喺度」對照組，"
         "證 R／D 嗰兩格唔見係檔位閘唔係冇數據｜徽章「N」橙框 0xFF9500 同盒 −43"),
        ("③ D", 4,
         "溫度膠囊**冇**（§117④ 行車中冇意義）｜徽章「D」邊框變暗綠 0x00B85C，"
         "底色 0x052814 同「D」字 0x00E676 照舊留亮（只郁框）｜盒同樣 −43"),
        ("④ P", 1,
         "溫度膠囊**有**但落 P 槽 y312..338，而且下面係**純黑**（車身圖已刪，冇墨帶冇陰影）"
         "｜徽章成粒隱藏（P 唔畫）｜中軸版面 時鐘／SOC／續航／狀態 照舊"),
    ]
    i = 0
    for label, gear, verdict in phases:
        gname = "PRND"[gear - 1]
        print(f"[sweep] {label}: gear={gname} v=0 hold=0 tempIdx 逐幀 0/1"
              f"（車內 24 °C／車外 8 °C）")
        print(f"[sweep]   預期：{verdict}")
        t_end = time.monotonic() + hold
        while time.monotonic() < t_end:
            idx = i % 2
            yield base(gear=gear, uiSpeed=0, vehicleHoldTelltaleOn=0,
                       steeringAngle=hs.STEER_CENTER_RAW, tempIdx=idx,
                       temperature=(TEMP_IN_RAW if idx == 0 else TEMP_OUT_RAW))
            i += 1
    print("[sweep] 完：格 ②（CONNECTING 冇綠框）唔喺呢度判 ⇒ "
          "`bash tools/bench_reset.sh` 重開一次用家目視")


# ============================================================================
# §179 P 檔鏈路演示（泊車 ⇄ 行車：亮屏基線 → 車機熄 → 喚醒 → 掇 D → 退 P → 斷流 → 重連）
#   起念係用家 2026-10-21 嗰問「P 切 D 要等大約 25 秒，係咪卡住」。§172c 一次性探針已經
#   喺板上量過一次（`[SWITCH] P>D first=28 bg=1 ag=1830`、D 邊沿後 1.34 s 嘅 `[UI] gear=D`）
#   ⇒ 面板本身唔慢，慢要慢喺鏈路。本條把探針變成**可重放劇本**：逐格講清「呢一格嘅數
#   喺邊條取證行」，25 s 先可以分段歸因（熄屏政策／喚醒安全網／交棒淡入／鏈路積壓），
#   而唔係用眼睇一句「慢咗」。
#   ⚠ 全部時限**現讀固件**（`_p_policy_consts()`＋`_radio_consts()`）⇒ 本檔唔准抄「5 秒／8 秒／180 秒／3 秒」。
#   ⚠ 唔使 -gyro 都跑到 ⑤／⑥ 以外嘅全部判詞；只有 ⑤ 嘅 `ag=` 同 `[AG]` 欄要
#     `HUD_AERO_GYRO=1`——default env 構造上印 `-1`，而 `-1`＝「本次唔適用」唔係「未收齊」
#     （`0` 先係 3 s 窗口收唔齊，讀法見 `src/main.cpp` `[SWITCH]` 嗰段欄位語義）。
#   ⚠ 同 §169 `gear_sweep` 嘅分工：嗰條判「邊檔改咗邊粒版面」，本條判「隔幾多毫秒」。
#   ⚠ `vehicleHoldTelltaleOn` 全程 0：固件仲裁有 `OVR-HOLD`（`hold_prev` ⇒ P 改 D），
#     唔釘死就 ①／③／⑥ 三格嘅「P」全部失效（§169 已踩過 OVR-SPEED 同一坑）。
#   ⚠ 判詞寫法紀律：`[UI]` 行喺 `src/main.cpp` 係 **snprintf 入 ui_line**（唔係
#     `Serial.printf`），selfcheck 閘 ⑪ 嗰份「固件欄名池」抽唔到 gear=／linked=／park=
#     ⇒ 本劇本一律寫做「`[UI]` 行 gear=P」而唔准入返引號組（`[UI] linked=0` 係假紅）。
#     唔准為咗過閘去放寬 V1 嗰份共用正則：佢同時係 `[cfg] compared` 嘅抽取器，
#     放寬就係一次改晒全倉取證帳。
# ============================================================================
_MAIN_CPP = Path(__file__).resolve().parent.parent / "src" / "main.cpp"
_HUD_CFG_CPP = Path(__file__).resolve().parent.parent / "src" / "HudConfig.cpp"
# kCfgFields 行入面嘅 key → 呢條鏈食邊粒時限（預設值先係判詞基準）
_P_CFG_KEYS = (("off_idle", "link_idle_off_s"), ("off_nopkt", "no_pkt_force_off_s"),
               ("off_frozen", "data_frozen_off_s"), ("off_egress", "egress_off_s"),
               ("telem_ms", "telem_apply_min_ms"))


def _p_policy_consts():
    """現讀 P 檔鏈路嘅政策時限：`src/main.cpp` 三粒 `#define` ＋
    `src/HudConfig.cpp` 五條 `kCfgFields` 預設（min／max／def 三個位置數食 **def**）。
    ⚠ 缺欄即抛 KeyError：正則一失效就係判詞變錯數，唔准靜靜食預設。"""
    main_txt = _MAIN_CPP.read_text(encoding="utf-8", errors="replace")
    out = {}
    for k in ("HUD_FAREWELL_MS", "HUD_WAKE_FRAME_MAX_MS", "HUD_FREEZE_MS"):
        m = re.search(rf"^#define\s+{k}\s+(\d+)u?\b", main_txt, re.M)
        if not m:
            raise KeyError(f"{k} 喺 {_MAIN_CPP.name} 搵唔到（改名／搬檔 ⇒ 本劇本判詞作廢）")
        out[k] = int(m.group(1))
    cfg_txt = _HUD_CFG_CPP.read_text(encoding="utf-8", errors="replace")
    for key, field in _P_CFG_KEYS:
        m = re.search(r'\{\s*"' + re.escape(key) + r'"\s*,\s*"[^"]*"\s*,\s*"[^"]*"\s*,'
                      r'\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,', cfg_txt)
        if not m:
            raise KeyError(f"{key} 喺 {_HUD_CFG_CPP.name} 讀唔到預設（欄位序改過 ⇒ 判詞冇基準）")
        out[field] = int(m.group(3))
    return out


# §180 射頻擁有權嘅兩粒時限（判「呢一輪有冇真攞到掃描窗」要用實際窗長對帳 `gap=`）：
#   寫死「3 秒／3000」就係第二份真相 ⇒ 一律現讀源碼，讀唔到即抛（正則一失效判詞就變錯數）。
_RADIO_CONST_SPECS = (("LED_SCAN_ON_MS", "src/LedLink.cpp"),
                      ("CAR_RX_STALE_MS", "src/TeslaSerial.cpp"))


def _radio_consts():
    """現讀 §180 射頻讓路鏈嘅兩粒 `static constexpr uint32_t`：
      · `LED_SCAN_ON_MS`＝燈帶單次掃描窗長（10 s→3 s 呢一改就係本劇全部 `gap=` 判詞嘅尺）；
      · `CAR_RX_STALE_MS`＝封包靜幾耐先算「車機要返射頻」。
    ⚠ 缺欄即抛 KeyError：改名／搬檔 ⇒ 判詞冇基準，唔准靜靜食預設。"""
    out = {}
    for name, rel in _RADIO_CONST_SPECS:
        path = Path(__file__).resolve().parent.parent / rel
        m = re.search(r"static\s+constexpr\s+uint32_t\s+" + name + r"\s*=\s*(\d+)",
                      path.read_text(encoding="utf-8", errors="replace"))
        if not m:
            raise KeyError(f"{name} 喺 {rel} 讀唔到（改名／搬檔 ⇒ 本劇本射頻判詞作廢）")
        out[name] = int(m.group(1))
    return out


def _s179_p_chain_seq():
    """§179 P 檔鏈路八格行程（判詞＝板上取證行＋用家目視，串口行唔係目測替代品）。"""
    c = _p_policy_consts()
    r = _radio_consts()
    fade_ms = 1000 * hv.AG_LEVELS // hv.AG_FADE_STEP_PER_S   # 淡入＝淡出，同一組常數
    # 熄屏段要長過告別圖，否則構造上睇唔到「落熄屏指令」嗰一行
    off_s = max(8.0, c["HUD_FAREWELL_MS"] / 1000.0 + 4.0)
    d_s = max(9.0, fade_ms / 1000.0 + 4.0)          # 俾足淡入＋穩態取樣
    exit_s = max(4.0, fade_ms / 1000.0 + 2.0)       # 淡出跑完先攞到 lvl=0
    # 斷流段：長過「斷流熄屏」先夠證 is_active fall，短過「無封包熄屏」先夠證唔准熄
    dead_s = int(min(max(c["link_idle_off_s"] + 4, 12), max(c["no_pkt_force_off_s"] - 5, 12)))
    m4 = _ag_expect(4)

    def hold(sec, **over):
        st = base(vehicleHoldTelltaleOn=0, steeringAngle=hs.STEER_CENTER_RAW,
                  uSOE=95, uiRange=380, **over)
        t_end = time.monotonic() + sec
        while time.monotonic() < t_end:
            yield st

    print(f"[p179] 政策基準（現讀固件）：告別圖={c['HUD_FAREWELL_MS']}ms "
          f"喚醒安全網={c['HUD_WAKE_FRAME_MAX_MS']}ms 渲染逾時閘={c['HUD_FREEZE_MS']}ms｜"
          f"斷流熄屏={c['link_idle_off_s']}s 無封包熄屏={c['no_pkt_force_off_s']}s "
          f"指紋凍結={c['data_frozen_off_s']}s 落車={c['egress_off_s']}s "
          f"套用節流={c['telem_apply_min_ms']}ms｜AG 淡入設計值={fade_ms}ms")
    print(f"[p179] 射頻基準（現讀固件）：燈帶掃描窗={r['LED_SCAN_ON_MS']}ms "
          f"車機索還封包靜默閘={r['CAR_RX_STALE_MS']}ms"
          "⇒ 兩粒就係 ⑤／⑧ 嗰兩格 `gap=` 嘅尺（窗長一改，判詞阈值跟住改，唔准抄死）")

    # ① P 亮屏基線
    print("[p179] ① P 亮屏基線：預期 `[UI]` 行 gear=P、linked=1＋`[AG] lvl=0 act=0 rows=0 px=0`"
          "（want_on 只喺 D ⇒ 環構造上唔得上屏）｜徽章 P 唔畫（§169 格 ④）"
          "⚠ `[UI]` 行嗰格 park= 係 autoParkFlag，唔係「而家係咪 P 檔」，"
          "唔准攞佢當檔位證據")
    yield from hold(6.0, gear=1, uiSpeed=0, displayOn=1)

    # ② OVR-SPEED 防呆格（P＋車速>0）
    print("[p179] ② P＋車速>0 防呆：送 gear=1 v=8 ⇒ 板上要見 `[Tesla] ... Gear: D | "
          "Basis: OVR-SPEED`（`TeslaSerial::ingestRaw76` 檔位段）。呢格係**排除項**："
          "仲裁喺解碼那一刻改口，構造上冇任何倒數 ⇒ 「25 秒先見 D」唔可能慢喺呢度；"
          "①見 P 而呢格唔見 D ⇒ 位表或仲裁改過，後面全部判詞作廢")
    yield from hold(4.0, gear=1, uiSpeed=8, displayOn=1)

    # ③ 車機熄（raw76 bit64=0）⇒ 告別圖 ⇒ 落熄屏指令
    print(f"[p179] ③ 車機熄（displayOn=0，P＋速 0，封包照 fresh）{off_s:.0f}s："
          f"呢段必須長過告別圖 {c['HUD_FAREWELL_MS']}ms，否則構造上睇唔到熄屏行｜"
          "預期 `[FAREWELL] 告別圖上路：<ms> ms 後落熄屏指令` 跟住"
          "`[DISP] OFF bright=0 ... why=raw76_off`｜其間 `[UI]` 照印但 `flush=`／`frames=`"
          "唔准遞增（§97 熄屏期間停推屏）⇒ flush 喺呢段爬＝熄屏政策冇生效，唔係渲染壞")
    yield from hold(off_s, gear=1, uiSpeed=0, displayOn=0)

    # ④ 車機亮返 ⇒ 喚醒鏈（等首幀放行）
    print(f"[p179] ④ 車機亮返（displayOn=1）：預期 `[DISP] ON bright=... why= wake=<ms>`，"
          f"`wake=` 上限={c['HUD_WAKE_FRAME_MAX_MS']}ms；尾綴 `t`＝等唔到首幀食咗安全網"
          "（寧見舊幀唔見黑屏）⇒ 見到 `t` 先係渲染鏈案，唔好再改政策秒數"
          "｜檔位冇變 ⇒ 呢段唔准出 `[SWITCH]` 行"
          "⚠ GRAM 留返瞓前幀 ⇒ `wake=` 細唔等於「即刻見新內容」，判據要連 `[UI]` 行嗰格 gear= 一齊睺")
    yield from hold(5.0, gear=1, uiSpeed=0, displayOn=1)

    # ⑤ P→D 交棒（呢格先係用家嗰 25 秒嘅正面格）
    print(f"[p179] ⑤ P→D 交棒 {d_s:.0f}s：預期 `[SWITCH] P>D first=<ms> bg=<ms> ag=<ms>`，"
          f"`ag=` 設計值={fade_ms}ms（AG_LEVELS={hv.AG_LEVELS}÷AG_FADE_STEP_PER_S="
          f"{hv.AG_FADE_STEP_PER_S}）⇒ 交棒 delay 嘅第三條載體喺呢格；§172c 板上實數 "
          "first=28／ag=1830（同格對住，唔准直接引用做基準）"
          f"｜姿態環現算 el={hv.ag_tic_disp(m4.eff_lon_q8):+d} tic "
          f"pitch={m4.pitch_px:+d}px bank={hv.ag_bank_disp_q16(m4.bank_q16)}"
          "｜同一刻 `[Tesla] ... Gear: D | Basis: CAN-D` 要喺 1 Hz 取證窗內出現："
          f"面板已亮但 `[UI]` 行 gear= 遲过呢個數 ⇒ 慢喺鏈路；有 `[FREEZE] idle=` 行 ⇒ "
          "慢喺調度（iter 超閘），兩者判詞唔同，唔准混做「卡住」")
    # §180 之後呢一格唔使再靠「逐條睇其他行再猜」：板自己吐一行把三條路嘅證據擺埋一齊。
    print(f"[p179] ⑤′ 射頻歸因（§180 新增，呢格先係「25 秒」嘅主判格）：檔位邊沿一刻板上出 "
          f"`[GEARLAG] P>D gap= link= ever= radio= st= soff= why= spd=` ⇒ 讀法三段：① "
          f"`gap=`（邊沿一刻距上一粒封包嘅毫秒）對住燈帶窗 {r['LED_SCAN_ON_MS']}ms——"
          f"gap≈窗長（或 `radio=1`）⇒ 慢喺射頻，幀根本冇到；② `gap=` 細（幀到咗）但 `soff=1` "
          f"＋`why=` 有字 ⇒ 慢喺熄屏政策（屏判住唔醒；`why=-` 就係屏已亮，唔係冇數）；③ "
          f"`gap=` 細、`soff=0` 而面板照舊 ⇒ 先係渲染／佇列鏈，`st=` 只係旁證（BLE 而家喺邊個狀態）"
          f"｜旁證 `[RADIO] car-scan 讓路：射頻被佔 ref= ever= pktgap=`（1 Hz 節流）："
          f"`ref=` 逐拍爬＝車機嗰邊真俾人霸住窗；呢一行**唔出先係正常**（冇人霸就唔使講讓路），"
          f"唔准讀做「取證壞」；`radio=1` 而 `pktgap=` 未過 {r['CAR_RX_STALE_MS']}ms ⇒ 擁有權判詞改過"
          "⚠ `[LED]` 行格式唔准食呢啲數（車況 priority 嘅證據一律放 `[GEARLAG]`）")
    yield from hold(d_s, gear=4, uiSpeed=40, displayOn=1, accelLongitudinal=4,
                    accelLateral=0)

    # ⑥ D→P 退場
    print("[p179] ⑥ D→P 退場：預期 `[SWITCH] D>P first=<ms> bg=-1 ag=-1`（上一檔唔係 P ⇒ "
          "冇雷達退場賬；返 P ⇒ 冇入場賬）｜`[AG] lvl→0 rows=0 px=0`＝self-erase，"
          "盘上留渣係缺陷（§152）｜呢格要俾足淡出時間，見 lvl 卡喺中間唔係慢，係取样太早")
    yield from hold(exit_s, gear=1, uiSpeed=0, displayOn=1)

    # ⑦ 斷流防呆格（一幀都唔送）
    print(f"[p179] ⑦ 斷流 {dead_s}s（`_hold`＝一幀都唔注入）：`[UI]` 行 linked=0、"
          f"`[DISP] frozen=` 會逐秒爬；預期**面板照亮**——`!is_active` 之後仲要"
          f"`long_dead`（無封包 {c['no_pkt_force_off_s']}s）先有資格熄屏，"
          f"{c['link_idle_off_s']}s 斷流構造上熄唔到（呢條就係「行車中永不熄屏」紅線）。"
          "呢段見到 `[DISP] OFF ... why=ev1_link` ＝防呆失效；"
          "成段冇 OFF 行先係正確，25 s 黑屏唔可以歸因喺呢度")
    # ⑥ 已經把板留在 P＋速 0 ⇒ 呢度直接静默，唔使再補一幀（補就係第二份真相）
    yield {"_hold": dead_s * 10}

    # ⑧ 重連行車（最像實車「上車掇 D」嗰一下）
    print("[p179] ⑧ 重連行車：封包一返嚟 ⇒ `[UI]` 行 linked=1＋`[SWITCH] P>D first=`。"
          "呢格先係 25 秒最像嘅形狀：**鏈路返到**先至有數落狀態模型，面板無辜。"
          "量法＝第一行帶 `Gear: D` 嘅 `[Tesla]` 對住邊沿嘅 host 時間差 ⇒ "
          "差幾耐就係鏈路積壓幾耐（唔准改口做「渲染慢」）"
          "｜⑤′ 嗰三段喺呢格照用，而且係主場：`[GEARLAG]` 嗰行 `link=`／`ever=` "
          "就係「幀有冇到」嘅第一手，`ever=0`＋`radio=1` ⇒ 枱架從未連過而車機又未起掃，"
          "呢個形態係**正常讓路**唔係卡死（§180 枱架逃生口）")
    yield from hold(6.0, gear=4, uiSpeed=30, displayOn=1)

    print("[p179] 完：八格逐格有取證行；用家嗰 25 秒要邊格嘅數先判得到喺邊一層 ⇒ "
          "`LOOP=2 python3 tools/inject_scenarios.py p_gear_demo` 再對 host 時間戳")


# ============================================================================
# §168 星系雷達演示（圓粒三帶＋呼吸＋掃描扇＋脈衝）：本條劇本嘅主角係「**唔注入**」
#   ⚠ 呢條同全部 raw76 劇本都唔同：注入**會餓死**雷達。口徑見 §168 枱架第一輪實測
#     ——raw76 一到，車況鏈 link 常駐 ⇒ `requestObservedScanWindow` 永遠被拒
#     （`refuse` 一直爬）、射頻俾連線 scan 佔實 ⇒ 雷達食唔到順風車 ⇒ `alive=0`、
#     `tier=0/0/0`。嗰一格喺板上睇落同「渲染壞咗」一模一樣，但錯嘅係劇本，唔係板。
#     ⇒ 粒子格一律 `{"_hold": N}`（一幀都唔送，等車況鏈自己重連掃描餵料）；
#        只有**檔位切換格**先至真係注入（要板食到 D／P 先改到檔）。
#   ⚠ 必須 -blegalaxy／-bgalaxy-rdiag 映像（`HUD_BLEGALAXY=1`，否則成粒場唔編譯）；
#     ③／⑥ 兩格要 -gyro（`HUD_AERO_GYRO=1`）先分得到「P 檔場清咗、D 檔姿態環接手」。
#   預期值一律由 `_bg_consts_168()` 喺**固件頭**現讀現算（同 `_ag_expect_q8` 食鏡像
#     一樣口徑），文案零抄死數字；常數漂移由 selfcheck 閘 ⑨ 點名。
#   取證旁證：`~BLE` dump 嘅 `tier=近/中/外`＝分帶實數（判據同 bg_step_node 食同一對
#     `BG_TIER_*`）、`plots`＝本幀落筆嘗試（擦＋畫兩遍）、`rows`＝推送帶行數（成本大頭）、
#     `pend=0 / push 凍住 / prows 凍住`＝self-erase 收斂（退 P 之後一筆都唔准留）。
# ============================================================================
_BG_H = Path(__file__).resolve().parent.parent / "src" / "BleGalaxyRadar.h"
_BG_CONST_NAMES = ("BG_TIER_NEAR_R", "BG_TIER_MID_R", "BG_RAD_NEAR", "BG_RAD_MID",
                   "BG_RAD_FAR", "BG_RAD_MIN", "BG_BREATH_PERIOD_MS",
                   "BG_SWEEP_PERIOD_MS", "BG_SWEEP_ARC_DEG", "BG_SWEEP_LEVELS",
                   "BG_SWEEP_STEP_R", "BG_SWEEP_BLIP_TH", "BG_TIER_DASH_MASK",
                   "BG_R_DATA_MIN", "BG_R_DATA_MAX", "BG_RSSI_CEIL", "BG_RSSI_FLOOR",
                   "BG_R_IN", "BG_R_OUT", "BG_SCREEN", "BG_MAX_NODES",
                   "BG_TRAIL_N", "BG_TRAIL_ARC_PX", "BG_EXCITE_HOLD_MS",
                   "BG_BURST_PERIOD_MS", "BG_BURST_SPEED_PX_S")


def _bg_consts_168():
    """由固件頭 `src/BleGalaxyRadar.h` 讀 §168 常數（`#define BG_x 12` ＋行尾註一律食晒）。
    ⚠ 一律食**字面**嗰啲：`BG_R_SPAN_Q8`／`BG_RSSI_SPAN_Q4` 係算式（`(A-B)*256`），
      正則食唔到 ⇒ 要跨度就由本函數食到手嘅端點自己減（同固件 `bg_step_node` 同一条式），
      唔准喺本檔抄死 162／960 呢類第二份真相。
    缺欄 ⇒ 抛 KeyError 畀 selfcheck 閘 ⑨ 點名（正則失效就係鏡像漂咗，判詞即刻變錯數）。"""
    txt = _BG_H.read_text(encoding="utf-8", errors="replace")
    out = {}
    for k in _BG_CONST_NAMES:
        m = re.search(rf"^#define\s+{k}\s+\(?\s*(-?\d+)u?\s*\)?", txt, re.M)
        if not m:
            raise KeyError(f"{k} 喺 {_BG_H.name} 搵唔到（常數改名／刪欄 ⇒ 本檔判詞作廢）")
        out[k] = int(m.group(1))
    return out


def _bg_disc_px(r):
    """半徑 r 實心圓嘅**格點數**（＝呢粒圓盤嘅落筆賬，同固件逐層中點圓口徑對得住）。
    純整數 isqrt，唔准喺文案抄呢個數。"""
    return sum(2 * isqrt(r * r - dx * dx) + 1 for dx in range(-r, r + 1))


def _bg_dbm_at_r(c, r):
    """顯示半徑 r px ⇒ 對應 RSSI（dBm）。固件口徑（`bg_step_node` 射頻→半徑段）：
    r = R_MIN + (−rssi − 35)·(R_SPAN / RSSI_SPAN)，兩條跨度一律由端點現算
    （R_SPAN = MAX−MIN、RSSI_SPAN = CEIL−FLOOR），唔准抄 Q4／Q8 嗰啲算式常數。"""
    span_r = c["BG_R_DATA_MAX"] - c["BG_R_DATA_MIN"]
    span_s = c["BG_RSSI_CEIL"] - c["BG_RSSI_FLOOR"]
    return c["BG_RSSI_CEIL"] - (r - c["BG_R_DATA_MIN"]) * span_s // span_r


def _bg_r_at_dbm(c, dbm):
    """反方向：RSSI（dBm）⇒ 顯示半徑 px（固件 `bg_step_node` 原式，純整數）。
    用嚟量「參考圖嗰−45/−65 dBm 嘅分帶界搬落板係幾多 px」⇒ 拍板先有數。"""
    span_r = c["BG_R_DATA_MAX"] - c["BG_R_DATA_MIN"]
    span_s = c["BG_RSSI_CEIL"] - c["BG_RSSI_FLOOR"]
    return c["BG_R_DATA_MIN"] + (c["BG_RSSI_CEIL"] - dbm) * span_r // span_s


def _bg_ring_px(rr, dash_mask):
    """分帶「度尺環」一圈嘅落筆點數：**照抄**固件 `bg_field_pixels()` 嗰條中點圓迴圈
    （8 對稱點 × duty 閘 `((x+y) & mask)==0`），唔准用圓周長估（估數會把「虛線密度」
    同「落筆賬」混做談談）。"""
    x, y, d, n = 0, rr, 3 - 2 * rr, 0
    while x <= y:
        for px, py in ((x, -y), (-x, -y), (x, y), (-x, y),
                       (y, -x), (-y, -x), (y, x), (-y, x)):
            if ((px + py) & dash_mask) == 0:
                n += 1
        if d < 0:
            d += 4 * x + 6
        else:
            d += 4 * (x - y) + 10
            y -= 1
        x += 1
    return n


def _bg_field_px(c):
    """掃描場每幀落筆嘗試（**單邊**）：13 條輻條徑向取樣＋兩條分帶虛線環。
    前緣（級 0）徑向 step=2 加密、其餘 12 級 step=BG_SWEEP_STEP_R ⇒ 同固件同一口徑。
    呢個數乘 2 就係「擦＋畫」兩遍——§168 第一版紅線 snapshot 錯咗位置，實測正正係
    一手 1131（單邊）而非 2262，判「場有冇每幀都畫」就食呢條。"""
    lo, hi = c["BG_R_IN"] + 1, c["BG_R_OUT"] - 1
    spokes = (hi - lo) // 2 + 1
    spokes += ((hi - lo) // c["BG_SWEEP_STEP_R"] + 1) * (c["BG_SWEEP_LEVELS"] - 1)
    rings = sum(_bg_ring_px(rr, c["BG_TIER_DASH_MASK"])
                for rr in (c["BG_TIER_NEAR_R"], c["BG_TIER_MID_R"]))
    return spokes + rings


def _s168_radar_demo_seq():
    TICK = 10                       # 10 Hz ⇒ ticks = 秒 × 10
    c = _bg_consts_168()
    dbm_n = _bg_dbm_at_r(c, c["BG_TIER_NEAR_R"])
    dbm_m = _bg_dbm_at_r(c, c["BG_TIER_MID_R"])
    disc_n, disc_m, disc_f = (_bg_disc_px(c[k])
                              for k in ("BG_RAD_NEAR", "BG_RAD_MID", "BG_RAD_FAR"))
    field1 = _bg_field_px(c)
    # §170 want-on 第二格條件（現讀固件，唔准抄 1..5）：呢條劇本有兩格係 `{"_hold": N}`
    #   ＝**一幀都唔送** ⇒ 板上 `chargeStatus` 係上一條劇本/面板留低嘅值，讀做「P 檔就應該有場」
    #   會將「入電即讓路」誤診做「渲染壞咗」（§168 嗰輪講過同一個形態）。
    try:
        bg_gear, bg_block, bg_safe = hv.bg_want_on_from_firmware()
        want_on = (f"want-on 兩格條件（§170 現讀固件）：檔位 {bg_gear} ＋ chargeStatus 唔准喺 "
                   f"{sorted(bg_block)}（安全值得 {sorted(bg_safe)}）")
    except Exception as e:
        bg_block, bg_safe = set(), set()
        want_on = f"⚠ §170 want-on 條件讀唔到固件（{type(e).__name__}: {e}）⇒ 唔准當「P 檔就活躍」"

    def phase(sec, label, verdict):
        print(f"[bg168] {label}（{sec:.0f} s｜掃描 {sec * 1000.0 / c['BG_SWEEP_PERIOD_MS']:.1f} 轉"
              f"｜呼吸 {sec * 1000.0 / c['BG_BREATH_PERIOD_MS']:.1f} 週期）")
        print(f"[bg168]   預期：{verdict}")
        return {"_hold": int(sec * TICK)}

    print(f"[bg168] 口徑（全部現讀自 {_BG_H.name}，改常數唔使改本檔）："
          f"三帶半徑 {c['BG_RAD_NEAR']}/{c['BG_RAD_MID']}/{c['BG_RAD_FAR']} px ⇒ 實粒 "
          f"{disc_n}/{disc_m}/{disc_f} px，外加兩圈光暈（r+1、r+2）；下限 "
          f"{c['BG_RAD_MIN']} px；分帶界 {c['BG_TIER_NEAR_R']}/{c['BG_TIER_MID_R']} px ⇔ "
          f"{dbm_n}/{dbm_m} dBm（近場要手機貼身先食到）；呼吸週期 "
          f"{c['BG_BREATH_PERIOD_MS']} ms（±1 px）；掃描一轉 {c['BG_SWEEP_PERIOD_MS']} ms、"
          f"張角 {c['BG_SWEEP_ARC_DEG']}°、{c['BG_SWEEP_LEVELS']} 級輻條；"
          f"前緣 blip 窗 {c['BG_SWEEP_BLIP_TH'] * 360 // 65536}°；"
          f"拖尾 {c['BG_TRAIL_N']} 格 × 弧長 {c['BG_TRAIL_ARC_PX']} px"
          f"（由圓盤外沿 r px 起手）；節點上限 {c['BG_MAX_NODES']} 粒、"
          f"場環帶 r∈[{c['BG_R_IN'] + 1}, {c['BG_R_OUT'] - 1}]（幕 {c['BG_SCREEN']} px、"
          f"中心 {c['BG_SCREEN'] // 2}）；場每幀單邊落筆 ≈{field1}（擦＋畫＝{field1 * 2}）；"
          f"{want_on}")

    # ① 主角格：P 檔＋**唔注入** ⇒ 順風車食料，睇圓粒三帶＋呼吸＋掃描扇同台
    yield phase(22, "① P 檔 ambient（唔注入，雷達靠車況鏈重連掃描餵料）",
                f"alive>0、vis>0、`tier=近/中/外` 三檔都有數（上一輪枱架實測 ≈1-2/10-11/8-10）；"
                f"掃描扇前緣最亮、背後 {c['BG_SWEEP_LEVELS']} 級遞暗；"
                f"逐粒大細喺 ±1 px 呼吸（相位＝幀時基＋節點 id 哈希 ⇒ 成屏唔准同步閃）；"
                f"串口旁證（上一輪實測）：plots≈8.5k、rows≈390、push/s≈20、"
                f"render p50≈40 ms；"
                f"⚠ 前置：呢格一幀都唔送 ⇒ 板上充電欄食住上一格留低嘅值，"
                f"`p=0`／`alive=0` 首先疑 §170「入電即讓路」"
                f"（chargeStatus 喺 {sorted(bg_block)}）而非渲染壞；要清就用 "
                f"V2 雷達 tab 嗰粒「P 檔預設」（已連 chargeStatus 一齊清返 0）")

    # ② 脈衝插隊 ×2（同場同台：證掃描線唔會啃走粒子、粒子永遠壓喺扇上）
    yield {"_cmd": "~BLE", "_hold": 2}
    yield {"_cmd": "~BLE=burst", "_hold": int(6 * TICK)}
    yield {"_cmd": "~BLE=burst", "_hold": int(7 * TICK)}
    sweep_s = ((c["BG_R_OUT"] - 1) - c["BG_R_DATA_MIN"]) / c["BG_BURST_SPEED_PX_S"]
    print(f"[bg168] ② 脈衝插隊 ×2（相隔 6 s，期間照唔注入；⚠ **§181 起自動排程已停** ⇒ "
          f"`BG_BURST_PERIOD_MS={c['BG_BURST_PERIOD_MS']}` 只係舊規格殘留，唔落 cmd 就**永遠冇波**）")
    print(f"[bg168]   預期：burst=1、r 由 {c['BG_R_DATA_MIN']}→{c['BG_R_OUT'] - 1} px"
          f"（{c['BG_BURST_SPEED_PX_S']} px/s ⇒ 成場掃一圈 ≈{sweep_s:.2f} s）、"
          f"掃到嘅粒閃白＋腫一格（激發窗 {c['BG_EXCITE_HOLD_MS']} ms，前緣 blip 共用）；"
          f"plots 峰 ≈10k、pb=0/1；扇色同粒子色零重疊 ⇒ 冇互相擦走")

    # ③ 退 P：self-erase 主判詞格（要真注入，板先至食到 D 檔）
    print("[bg168] ③ 切 D 檔（注入 raw76 gear=D）")
    print("[bg168]   預期：plots=0、pend=0、push/prows **凍住**（最後一筆包含待擦場像素）"
          "⇒ 面板冇一圈青痕、冇缺角圓盤；接手嘅係 D 檔姿態環（要 -gyro 映像）")
    for _ in range(int(10 * TICK)):
        yield base(gear=4, uiSpeed=8, steeringAngle=hs.STEER_CENTER_RAW)

    # ④ 對照格：P 檔但**連住車** ⇒ 雷達構造上食唔到料，場照轉
    print("[bg168] ④ 切返 P（繼續注入 ⇒ link 常駐，射頻俾連線 scan 佔實）")
    print(f"[bg168]   預期：alive=0、vis=0、`tier=0/0/0`（呢格係「冇料」唔係「渲染壞」，"
          f"判詞要同 ① 對住睇）；掃描場照轉：plots≈{field1 * 2}（擦＋畫兩遍）、"
          f"rows≈341-396、push/s≈20 ⇒ 呢格答「場每幀幾多成本、同粒子有冇関係」")
    for _ in range(int(12 * TICK)):
        yield base(gear=1, uiSpeed=0, steeringAngle=hs.STEER_CENTER_RAW)

    # ⑤ 放返開：順風車重新餵到 ⇒ 證 ④ 嗰格空嘅係料唔係碼
    yield phase(18, "⑤ 停注入（返順風車，粒子返嚟）",
                "`ing=` 由呢一刻繼續爬、alive 重新>0、`tier=` 又有數"
                "⇒ ④ 嗰格嘅 0/0/0 就係「冇料」嘅實證，唔係渲染壞")
    yield {"_cmd": "~BLE", "_hold": 2}

    # ⑥ 收尾：再一次退 P 清場（用家最後一眼要係純黑幕＋無残影）
    print("[bg168] ⑥ 收尾：再切 D 檔清場（self-erase 第二證）")
    print("[bg168]   預期：同 ③——plots=0、push 凍住；面板得返 D 檔版面")
    for _ in range(int(8 * TICK)):
        yield base(gear=4, uiSpeed=8, steeringAngle=hs.STEER_CENTER_RAW)
    r45 = _bg_r_at_dbm(c, -45)
    r65 = _bg_r_at_dbm(c, -65)
    print(f"[bg168] 完：未收口兩條要用家答——(a) 近場帶要把手機貼到板先至見到 "
          f"{c['BG_RAD_NEAR']} px 半徑嗰粒（枱架 ambient 全部弱訊號，中距帶先係主角）；"
          f"(b) 分帶界 {c['BG_TIER_NEAR_R']}/{c['BG_TIER_MID_R']} px（{dbm_n}/{dbm_m} dBm）"
          f"vs 參考圖 −45/−65 dBm（換算 {r45}/{r65} px）未拍板；收緊 ⇒ 枱架多數粒跌返外圍帶")


# ============================================================================
# §170 充電「能量向心匯聚場」（ChargeEnergyField）＋雷達讓路交替劇本
# ----------------------------------------------------------------------------
# 點解要有呢條：§170 嗰批嘅判詞**全部**係「檔位／充電態交替」形態判（platformio.ini
#   [env:esp32-s3-devkitc-1-charge] 把 -gyro／-blegalaxy／-charge-field 三粒旗刻意同開，
#   講明「拆開燒就量唔到讓路＋退場」），而本檔兩條舊充電劇本各食一半——`charge_restyle`
#   睇文字排版、`charge_power` 睇 kW 差分路徑，兩條都**從未**喺同一趟跑里面接住
#   「入電 ⇒ 雷達讓路（[BG] p=0）」＋「拔槍 ⇒ 場 self-erase（[CF] pend=0）」呢組連環。
#   固件側又係「未燒未枱架」⇒ 呢條劇本就係下一步取證嘅入口，唔係多一條報告。
#
# ⚠ 口徑紀律（照 §168 嗰兩條同一份）：
#   · 場物理（vr／vt／tail 條斜率）嘅鏡像係 `tools/charge_field_host.cpp`——佢食**真碼**
#     翻譯單元，本檔構造上唔准開第四份 ⇒ 呢度只印「邊個推邊個」嘅關係同**鉗位界限**，
#     一律唔報「板應該吐嘅 vr=幾多」呢類抄死數。
#   · 「邊格 chargeStatus 算充電中／會令雷達讓路」委托 V2 嗰份
#     `bg_want_on_from_firmware()`（現讀 NaviUI.cpp＋BleGalaxyRadar.cpp＋Raw76Codec.cpp），
#     唔喺呢度重寫 1..5（同一條式抄手變三份就白做）。
#   · 幾何／時間常數全部現讀 `src/ChargeEnergyField.h` ＋ `HudFeatures.h`，改常數唔使改本檔。
# ============================================================================
_CF170_H = Path(__file__).resolve().parent.parent / "src" / "ChargeEnergyField.h"
_HUD_FEATURES_H = Path(__file__).resolve().parent.parent / "src" / "HudFeatures.h"

# 只食**字面**嗰啲：CF_R_IN2／CF_R_OUT2 係 (r*r)、CF_DC_KW_Q8 係 (HUD_DC_PROXY_KW*256)、
# CF_TAIL_DEN 呢類分母本檔唔鏡像 ⇒ 正則食唔到亦**唔准**抄死，要斜率去 host 嗰份真碼。
_CF170_CONST_NAMES = (
    "CF_SCREEN", "CF_C", "CF_R_IN", "CF_R_OUT",
    "CF_R_SPAWN_MIN", "CF_R_SPAWN_MAX", "CF_MAX_PARTICLES",
    "CF_V_R_BASE_Q8", "CF_V_T_BASE_Q8",
    "CF_TAIL_BASE", "CF_TAIL_MAX",
    "CF_LEVELS", "CF_FADE_STEP_PER_S",
    # §171：核心呼吸環（CF_HALO_R/AMP/PERIOD/LI_BASE）連 `halo=` 欄一齊刪走 ⇒ 呢度唔准留名，
    #   留低就係「判詞唸緊板上冇嘅欄」呢條閘自己踩自己立檔要防嘅坑。
    "CF_PUSH_MIN_MS",
)


def _cf_consts_170():
    """由固件頭 `src/ChargeEnergyField.h` 讀 §170 常數（`#define CF_x 12`／`(12u)` 都食）。
    缺欄 ⇒ 抛 KeyError 畀 selfcheck 閘 ⑩ 點名：正則失效同「判詞變錯數」係同一件事。"""
    txt = _CF170_H.read_text(encoding="utf-8", errors="replace")
    out = {}
    for k in _CF170_CONST_NAMES:
        m = re.search(rf"^#define\s+{k}\s+\(?\s*(-?\d+)u?\s*\)?", txt, re.M)
        if not m:
            raise KeyError(f"{k} 喺 {_CF170_H.name} 搵唔到（常數改名／刪欄 ⇒ 本檔判詞作廢）")
        out[k] = int(m.group(1))
    return out


def _hud_dc_proxy_kw():
    """AC／DC 代理線（`HudFeatures.h` 嘅 `HUD_DC_PROXY_KW`）。§170 口徑：一個數字、兩個
    消費者（前景「⚡ NNN kW」副行色＋場嘅翻表閘）⇒ 工具側照樣只准讀一次，唔准抄 25。"""
    txt = _HUD_FEATURES_H.read_text(encoding="utf-8", errors="replace")
    m = re.search(r"^#define\s+HUD_DC_PROXY_KW\s+\(?\s*(\d+)", txt, re.M)
    if not m:
        raise KeyError(f"HUD_DC_PROXY_KW 喺 {_HUD_FEATURES_H.name} 搵唔到 ⇒ 翻色判詞冇基準")
    return int(m.group(1))


# (格名, 秒, chargeStatus, uSOE, 設定点 kW)——kw=0 ⇒ counter 凍結（唔再爬）
# ⚠ uSOE 一律 <100：`chargeComplete = (chargeStatus>=2 && uSOE>=100)` 會把
#   `chargingPowerKw` **強制歸零**＋拆錨（Raw76Codec.cpp §111 段）⇒ uSOE 一旦 100，
#   ②③④ 三格嘅 kW／dc／tail 判詞構造上全部量唔到，仲會睇落同「差分路徑壞咗」一樣。
# ⚠ ⑤ 用 chargeStatus=5：固件嗰邊 `chargeStatusCode==5 ⇒ kw 即刻 0 並拆錨`，而
#   `charge_view_active` 照樣係真（1..5 域）⇒ 呢格先係「kw=0 但場未退」嘅乾淨證據。
#   用「凍結 counter」唔得：EMA α=0.5 每 8 s 先半衰一次，由 250 kW 落到 25 kW 以下要
#   ~4 個窗口（32 s），劇本會為咗一格判詞多食 20 s 牆鐘。
CF170_PHASES = (
    ("① 未插槍（場構造上唔准上屏）",               8.0, 0, 45,   0.0),
    ("② 入電 12 kW（低功率都要係活場）",            24.0, 2, 45,  12.0),
    ("③ 60 kW（跨 AC／DC 代理線 ⇒ 翻色）",          24.0, 2, 46,  60.0),
    ("④ 250 kW（尾長封頂＋推送賬上限）",            24.0, 2, 47, 250.0),
    ("⑤ chargeStatus=5 停（kw 即刻歸零、場未退）",  14.0, 5, 47,   0.0),
    ("⑥ 拔槍（退場 self-erase 收口）",             10.0, 0, 47,   0.0),
)

# 劇本自己嘅簿記：每吐一格就記 (格序, 設定点 kW, chargeStatus, 實際落線嘅 kwhChargeTotal)。
#   閘 ⑩ 靠佢校「kw>0 格嘅 counter 必須嚴升／kw=0 格必須凍住」——呢條先係 §111 最贵嘅案底
#   （ramp 冇郁 ⇒ 板差分永遠讀 0，判詞變賭；反之上幀照爬 ⇒ 「counter 凍結」嗰格嘅判詞係假）。
#   口徑同 TPMS_CFG：只喺**迭代時**寫入，每次起新劇本重新起錨。
CF170_TRACE = []
# 邊一格送過 `~BLE` dump（格序列表）。`p=` 係 want-on 位而你**只喺 dump 行有** ⇒
#   閘 ⑩ 靠呢份簿記校「判詞寫咗 `p=` 嘅格要咪自己有 dump」，唔准叫用家喺睇唔到呢粒欄嘅格搵佢。
CF170_DUMPS = []


def _s170_charge_field_seq():
    """§170 充電場＋雷達讓路交替劇本（≈104 s，跑前 `seconds` 給 ≥115）。
    映象前置：`-e esp32-s3-devkitc-1-charge`（HUD_CHARGE_FIELD＋HUD_BLEGALAXY＋
    HUD_AERO_GYRO＋HUD_DEBUG_UI）。判詞主面係屏（用家目視），`[CF]`／`[BG]` 兩行係旁證。
    ⚠ 場功率只食 `kwhChargeTotal` 差分（§111 嗰條賬），battVoltage×current 入唔到數；
      ramp 一律由**牆鐘 elapsed × Wh/s** 顯式算（同 _charge_power_seq 同一條式：
      `ser.write()` 背壓食時間 ⇒ 逐幀 +定值會少加，板读出嘅 kW 低過設定点）。
    ⚠ `LOOP=2` 跑第二輪時 counter 由零再起（本函數每次重新累加）⇒ 板見 ΔWh<0 會歸零拆錨，
      第二輪首個窗口讀 `kw=0` 屬預期，唔准當斷鏈（閘 ⑩ 只校**單個 generator 內**嘅逐格升降）。
    """
    c = _cf_consts_170()
    CF170_TRACE.clear()
    CF170_DUMPS.clear()
    dc_kw = _hud_dc_proxy_kw()
    fade_s = float(c["CF_LEVELS"]) / float(c["CF_FADE_STEP_PER_S"])
    total_s = sum(p[1] for p in CF170_PHASES)
    try:
        cf_gear, cf_block, cf_safe = hv.bg_want_on_from_firmware()
        want_on = (f"讓路基準（現讀固件）：檔位 {cf_gear} ＋ chargeStatus 喺 "
                   f"{sorted(cf_block)} 先算「有充電語意」（安全值 {sorted(cf_safe)}）")
    except Exception as e:
        cf_block, cf_safe = frozenset(), frozenset()
        want_on = (f"⚠ want-on 條件讀唔到固件（{type(e).__name__}: {e}）"
                   f"⇒ 「P 檔就應該有場」呢句唔准當判詞")

    def dump(tag, expect):
        """~BLE dump：`p=` 係 want-on 位（讀的是板上狀態位，唔使等扫描窗）。"""
        print(f"[cf170] {tag}（送 `~BLE` dump，只瞓 1 tick＝0.1 s，注入節拍不斷）")
        print(f"[cf170]   預期：{expect}")
        CF170_DUMPS.append(idx)   # 簿記邊一格有 `p=` 可睇（閘 ⑩ 食）
        return {"_cmd": "~BLE", "_hold": 1}

    print(f"[cf170] 口徑（現讀 {_CF170_H.name}／{_HUD_FEATURES_H.name}，改常數唔使改本檔）："
          f"場環帶 r∈[{c['CF_R_IN']}, {c['CF_R_OUT']}] px、重生帶 {c['CF_R_SPAWN_MIN']}.."
          f"{c['CF_R_SPAWN_MAX']}、屏 {c['CF_SCREEN']} px／圓心 {c['CF_C']}；"
          f"粒數上限 {c['CF_MAX_PARTICLES']}；尾長鉗 {c['CF_TAIL_BASE']}.."
          f"{c['CF_TAIL_MAX']} px；kw=0 時 `vr=`／`vt=` 基準 {c['CF_V_R_BASE_Q8']}／"
          f"{c['CF_V_T_BASE_Q8']} Q8（向心／切向速度，兩者都必須跟 kw 單調爬）；"
          "§171 刪走核心呼吸環 ⇒ 時間唔推任何形態，「場有冇上屏」只准睇 `px=`／`rows=`；"
          f"淡入／退場 {c['CF_LEVELS']} 級 ÷ "
          f"{c['CF_FADE_STEP_PER_S']} 級/s ≈ {fade_s:.1f} s；自主補推間隔 "
          f"{c['CF_PUSH_MIN_MS']} ms（≈{1000.0 / c['CF_PUSH_MIN_MS']:.0f} Hz）；"
          f"翻色線 {dc_kw} kW（AC 霓綠／DC 冰青）；全場 ≈{total_s:.0f} s；{want_on}")

    wh = 0.0
    for idx, (label, sec, cs, usoe, kw) in enumerate(CF170_PHASES):
        if idx == 0:
            verdict = (f"`[CF]` 照印（1 Hz）但 `lvl=0 act=0`、`pend=0`、`px=0`、`rows=0`"
                       "⇒ 場構造上唔喺面板上；`[BG] p=1`（未讓路，呢格先係讓路判詞嘅基準；"
                       "⚠ 呢粒欄只喺本格結尾 ①' 嗰次 `~BLE` dump 行有，1 Hz 條 [BG] 冇）。"
                       "場帶睇唔到任何青／綠粒")
        elif idx == 1:
            verdict = (f"首個 ≥8 s 差分窗口係起錨（讀 `kw=0` 屬預期），收斂後 `kw≈{kw:.0f}`；"
                       f"`dc=0`（未跨 {dc_kw} kW 代理線，AC 霓綠表）、`act=1 lvl={c['CF_LEVELS']}`"
                       f"（淡入 ≈{fade_s:.1f} s 已完成）、`tail=` 貼住下限 "
                       f"{c['CF_TAIL_BASE']} 而**唔係 0**（低功率都係活場）；"
                       "`px=`>0 先係「屏上有墨」嘅正向證據（§171 案底③：呼吸環刪咗之後"
                       "場冇第二個載體可以掩蓋『粒子根本畫唔到』，`lvl=`／`act=` 照綠但 "
                       "`px=`＝0 就係全場無筆）；`[BG] p=0` ⇒ 入電即讓路")
        elif idx == 2:
            verdict = (f"`kw` 由 {CF170_PHASES[1][4]:.0f} EMA 爬向 {kw:.0f}（每窗口半衰一半，"
                       f"唔係一步到）⇒ 跨過 {dc_kw} kW 嗰一刻 `dc` 由 0 翻 **1**"
                       f"（AC 霓綠→DC 冰青，呢格就係「|kw| 只推翻色」同「kw 推流速／尾長」"
                       "兩條路同時食數嘅證據）；`tail=` 必須跟住**單調變長**且 ≤ "
                       f"{c['CF_TAIL_MAX']}（kw 升而 tail 唔升＝鏈斷咗）")
        elif idx == 3:
            verdict = (f"`kw≈{kw:.0f}`（鉗住 300 kW 物理上限以下）、`dc=1`、`tail=` 到封頂 "
                       f"{c['CF_TAIL_MAX']} px（續加 kW 唔准再變長）；`rows=` 照 §171 host 包絡 "
                       "345..427 行（§170 嗰版 183..189 係「粒粒喺環帶外、淨返一圈呼吸環」"
                       "量出来嘅，已經成帳作廢）⇒ 逾屏高 "
                       f"{c['CF_SCREEN']} 就係幾何漂咗，先查重生帶加尾跡有冇越過外緣 "
                       f"{c['CF_R_OUT']} px 閘；`px=` 除幀率＝每幀光柵格數，唔准靠目測計成本")
        elif idx == 4:
            verdict = (f"`chargeStatus=5`（CHARGE STOPPED）⇒ 固件把 `kw` **即刻**歸零並拆錨"
                       f"（唔使等 EMA 半衰）：`kw=0 dc=0`、`vr=/vt=` 落返 base "
                       f"{c['CF_V_R_BASE_Q8']}/{c['CF_V_T_BASE_Q8']}、`tail=` 返 "
                       f"{c['CF_TAIL_BASE']}；**但** `act=1 lvl={c['CF_LEVELS']}` 照轉"
                       "（5 仲喺 1..5 充電語意域）⇒ 呢格先係「入場閘食狀態、流速／色食 kw」"
                       "兩條路分開嘅唯一證據；屏上文字呢一刻應該係 CHARGE STOPPED")
        else:
            verdict = (f"chargeStatus=0 ⇒ `on=0`，場照每幀被呼叫（呼叫點唔收進 P 分支）"
                       f"⇒ {fade_s:.1f} s 內 `lvl`→0，之後 `pend=0`、`px=0`、`rows=0`"
                       "（`lvl=0` 而 `pend>0` 就係「簿記話清淨、盤上仲有渣」＝即判死）；"
                       "同一刻雷達接手 `[BG] p=1`，屏上唔准留低一圈青痕或缺角圓盤")
        print(f"[cf170] {label}（{sec:.0f} s｜chargeStatus={cs} uSOE={usoe} 設定点 "
              f"{'凍結' if kw == 0 else f'{kw:.0f} kW'}）")
        print(f"[cf170]   預期：{verdict}")
        t0 = time.monotonic()
        wh0 = wh
        while True:
            el = time.monotonic() - t0
            if el >= sec:
                break
            if kw > 0:
                wh = wh0 + kw * el / 3.6
            st = base(gear=1, uiSpeed=0, uSOE=usoe, displayOn=1,
                      chargeStatus=cs, kwhChargeTotal=int(wh))
            CF170_TRACE.append((idx, kw, cs, int(st["kwhChargeTotal"])))
            yield st
        if kw > 0:
            wh = wh0 + kw * sec / 3.6
        # 讓路三頭對照：① 未插槍（p=1 基準）／② 入電中（p=0）／⑥ 退場後（p=1 接手）。
        #   ⚠ `p=` 只喺 `~BLE` dump 嗰行有（1 Hz 條 [BG] 構造上冇呢粒欄，見
        #   `BleGalaxyRadar.cpp` 條 dump printf 同 NaviUI 1 Hz printf 嘅欄名差異）⇒ 邊一格嘅
        #   判詞寫咗 `p=`，嗰一格就要咪自己送 dump，唔准叫用家喺「睇唔到呢粒欄」嘅格入面
        #   搵佢（失效形態同 §168「注入餓死雷達」嗰條一樣：板冇事、判詞永遠收唔到口）。
        #   ①' 同 ②' 相隔成格 24 s 牆鐘，唔係「前后 0.1 s」，基準有佢自己嘅價值。
        if idx == 0:
            yield dump("①' 讓路基準取證（未插槍）",
                       "`p=1`（未讓路，雷達照 want-on）＋ `[CF] lvl=0 act=0 px=0` 同一刻成立 ⇒ "
                       "呢一刻係②' `p=0` 嘅**基準**；`plots=`／`prows=` 有數（場未上屏，"
                       "雷達仲佔住屏）")
        elif idx == 1:
            yield dump("②' 雷達讓路取證（入電中）",
                       f"`p=0`、`plots=0`／`prows=0` 凍住（場唔再上屏）；"
                       "⚠ 呢度只校 want-on 位，唔校 `alive=`——注入令車況鏈常駐 ⇒ 扫描窗照拒"
                       "（§168 第一輪實測嗰條），`alive=0` 喺呢格係預期唔係故障")
        elif idx == len(CF170_PHASES) - 1:
            yield dump("⑥' 退場＋接手取證（拔槍後）",
                       "`p=1`（雷達 want-on 返嚟）＋ `[CF] lvl=0 pend=0` 同一刻成立 ⇒ "
                       "讓路＋退場兩條收口齊；`ing=` 由呢一刻繼續爬")
    print(f"[cf170] 完：三條未收口要板上答——(a) `rows=`／`px=` 實數只喺 host 模型有證"
          "（固件未燒未枱架）；(b) 塊板舊 NVS 嘅 `ring_r_out=232` 唔會自己改口，"
          "要 `bash tools/bench_reset.sh` 先食到新幾何 224；(c) AC／DC 25 kW 係**代理線**"
          "（總線冇載體），翻色唔准當車嘅事實")


SCENARIOS = {
    # ---- §168 星系雷達演示（**必須 -blegalaxy 映像**；粒子格靠「唔注入」食順風車料）
    #   判詞＝用家對屏講嘢；串口 `~BLE` 嘅 `tier=近/中/外`／`plots`／`rows`／`pend`／`pb`
    #   ＋ [FRAMESTAT] render p50 係旁證（預期數字由 _bg_consts_168() 現讀現算）。
    "radar_demo":      lambda: _s168_radar_demo_seq(),
    # ---- §169 檔位横扫（R→N→D→P）四格版面改動逐格對帳（判詞見 _gear_sweep_seq）
    "gear_sweep":      lambda: _gear_sweep_seq(),
    # ---- §135 複載重現（交通燈＋光毯＋速度＋BSM）：配 -inv env 攞 [INVCHK] ghost bbox
    "combo_s135":      lambda: _s135_combo_seq(),
    # ---- 光毯流暢度：±360 平滑掃，120°/s，視覺应無一格一格
    #   ⚠ speed 必須 ≤15：D 檔 show_fsd 閘門係 `speed <= 15`（src/NaviUI.cpp），
    #     高速下光毯根本唔會上屏（R 檔無速度閘，carpet_sweep_r 維持原樣）。
    "carpet_sweep_d":  lambda: sweep_state(12, gear=4, speed=8),
    "carpet_sweep_r":  lambda: sweep_state(12, gear=2, speed=6),
    # ---- §138 尾段台階（判詞＝260..360 每檔 `[FSD86] bb=` 要單調變，唔准逐字相同）
    "carpet_tail_s138": lambda: _s138_tail_seq(),
    # ---- §149 G-Force 台階（**必須 -gyro 映像**：default env 冇 HUD_AERO_GYRO ⇒ 粒環唔編譯）
    #   判詞＝每檔 `[AG] lon=/lat=/lvl=/act=/rl=/rr=` 對帳 raw·128/15（±768 鉗位）
    "g_force_steps":   lambda: _s149_g_steps_seq(),
    # ---- §172 姿態環目測演示（**必須 -gyro 映像**）：水平基線→城市 0–60 細 G 抬頭→
    #   城市 tip-in（翻琥珀）→實車全油門→彎道橫滚→參考圖档(1.35G)→實車回收→超量程→退 P。
    #   判詞＝用家對屏講嘢；串口 `[AG] pitch=/bank=/fam=/rows=/px=` 只係旁證（pitch= 係
    #   縱 G 落嘅梯級平移 px、bank= 係橫 G 落嘅 Q16 環形角；呢兩格由 `_ag_expect()` 現算印出）。
    "gyro_demo":       lambda: _s172_gyro_demo_seq(),
    # ---- 死區噪音閘對測（fw 舵角死區 3°）：
    #   carpet_noise_r ⇒ ±2° 抖動必須零重繪（睇串口 `[FSD86] cb=…` 行核對）
    #   carpet_slowturn_d ⇒ 每幀 1° 慢扭仍要跟住舵（delta 對插值角累積跨過 3°）
    "carpet_noise_r":    lambda: _carpet_noise_r_seq(),
    "carpet_slowturn_d": lambda: _carpet_slowturn_d_seq(),
    # ---- §128b 閘門減壓對測：光毯每拍重繪（壓力源）＋功率帶每拍改高（被壓嘅低優先級
    #      幾何寫入）同時存在 ⇒ 先至量到 `gov=<降檔幀>/<壓住寫入數>`
    "carpet_pedal_stress": lambda: _carpet_pedal_stress_seq(),
    # ---- 倒車載荷重現
    "r_stress":        lambda: _r_stress_seq(),
    # ---- 轉向弧貼邊（左右＋雙閃，16 s 一轮）
    "turn_flush":      lambda: _turn_flush_seq(),
    # ---- 功率／回收漸變帶全行程＋D 檔四角胎壓版面（26 s：輸出 8／hold 2／回收 4／
    #      hold 2／放回 4／idle 6。§109② 起真正掟 battVoltage×smoothBattCurrent）
    "pedal_ramp":      lambda: _pedal_ramp_seq(),
    # ---- 充電版面三態（未入電→入電 SOC 3→100→COMPLETE），24 s
    "charge_restyle":  lambda: _charge_restyle_seq(),
    # ---- §111 充電功率差分劇本（kW 讀數只食 kwhChargeTotal ramp；判詞見 docstring）
    "charge_power":    lambda: _charge_power_seq(),
    # ---- §170 充電能量向心場＋雷達讓路交替（**必須 -charge 映像**：HUD_CHARGE_FIELD＋
    #   HUD_BLEGALAXY＋HUD_AERO_GYRO 三粒旗刻意同開，拆開燒就量唔到「讓路＋退場」）。
    #   判詞＝屏（用家目視）＋串口 `[CF] kw=/lvl=/dc=/vr=/vt=/tail=/rows=/pend=/px=`
    #   同 `[BG] p=`（界限／基準由 _cf_consts_170()／_hud_dc_proxy_kw() 現讀固件，
    #   場物理斜率一律唔喺本檔鏡像——嗰份真相係 tools/charge_field_host.cpp 食真碼）。
    "charge_field_demo": lambda: _s170_charge_field_seq(),
    # ---- LED 仲裁碰撞（AEB>硬煞>BSM>門>轉向>雙閃>AP>充電 逐格壓對家）
    "led_arb":         lambda: _led_arb_seq(),
    # ---- 亮度模式四段（§93）：預測 [DISP] 四條：200 → 75(dm=1) → 75(headlight=1) → 254
    "bright_mode":     lambda: _bright_mode_seq(),
    # ---- 位對位探針：`lightSwitch`(bit196,3) 同 `lightingState`(bit192,4) 相鄰，
    #   把兩欄拆開逐段送（腳本送咩，[DISP] 就要讀到咩）。
    "lights_probe":    lambda: _lights_probe_seq(),
    # ---- 檔位/字級
    "gear_P":          lambda: iter([base(gear=1, uiSpeed=0)] * 200),
    # ---- §179 P 檔鏈路八格（亮屏基線→車機熄→喚醒→掇 D→退 P→斷流→重連）：
    #   判「P 切 D 要等幾耐」呢類賬要用**毫秒邊沿**逐格歸因，唔係版面有冇改；
    #   政策時限全部現讀固件（`_p_policy_consts()`），時限漂移由判詞行自己講。
    #   ⚠ `ag=`／`[AG]` 兩格要 -gyro；default env 印 -1＝唔適用，唔係未收齊。
    "p_gear_demo":     lambda: _s179_p_chain_seq(),
    "gear_P_charge":   lambda: iter([base(gear=1, uiSpeed=0, chargeStatus=2,
                                          uSOE=62, smoothBattCurrent=-300,
                                          chargeHoursRemaining=95)] * 200),
    # ---- §122 充電×車門弧像素共存取證（20 s 五段，判詞見 _charge_door_seq docstring）
    "charge_door":     lambda: _charge_door_seq(),
    # ---- 圓幕版面重疊回歸（P＋四輪胎壓＋時間／續航＋能量條）
    "p_full":          lambda: _p_layout_seq(),
    "p_charge_full":   lambda: _p_layout_seq(charge=True),
    "gear_N":          lambda: iter([base(gear=3, uiSpeed=0)] * 200),
    "gear_R_speed":    lambda: iter([base(gear=2, uiSpeed=9)] * 200),
    "speed_1digit":    lambda: iter([base(gear=4, uiSpeed=8)] * 200),
    "speed_3digit":    lambda: iter([base(gear=4, uiSpeed=125)] * 200),
    # ---- TPMS PSI：讀数以 PSI 顯示（Bar×14.503774）
    #   正常 108 raw = 2.70 bar ≈ 39 PSI｜低壓 72 = 1.80 bar ≈ 26 PSI（+硬警報）
    #   無氣 8 = 0.20 bar ≈ 3 PSI（+軟警報）｜過高 140 = 3.50 bar ≈ 51 PSI
    "tpms_low":        lambda: _tpms_seq([72, 108, 108, 108], hard=[1, 0, 0, 0]),
    "tpms_flat":       lambda: _tpms_seq([8, 108, 108, 108], soft=[1, 0, 0, 0]),
    "tpms_high":       lambda: _tpms_seq([108, 140, 108, 108]),
    "tpms_all":        lambda: _tpms_seq([108, 112, 106, 115]),
    # ---- BSM 分級顏色：L1 鮮黃／L2·L3·打燈 紅（逐級 Hold 2.5 s＋同側打燈）
    "bsm_levels":      lambda: _bsm_seq(),
    # ---- 羅盤方位指示器（§92/§100⑥ D 檔顯示）：0→360° 勻速掃 36 s
    "heading_sweep":   lambda: _heading_sweep_seq(),
    # ---- 交通燈圈（§118）：紅→綠起步重疊閃爍窗口，驗「成個圈同時閃」
    "traffic_light":   lambda: _traffic_light_seq(),
    # ---- AP：官方 DAS 兩條列舉分級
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
    # ---- §126 人在場／落車語義三段判詞（上車坐住唔熄／正字落車會熄／踩煞救援）
    "presence":        lambda: _presence_seq(),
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
    """BSM 分級逐段 Hold 2.5 s。 分級顏色：L1（blindSpot*=1）＝**鮮黃 255,230,0**
    （弧 12px＋黃漸變帶），L2／「打燈＋盲區」／L3(≥2 歸 L2)＝亮紅 255,30,56。
    判詞（目視）：case 1 同 case 6 嘅弧＋漸變帶要係黃（呢批之前係橙 255,165,0），
    case 2/3/4/5 紅；case 4 嘅 `indicatorLeft=1` 唔算「亮階段」（codec 只當 2 係亮）⇒
    「打燈＋盲區」用 case 5 先至睇到同硬件同相位嘅閃紅。
    """
    hold = 2.5
    cases = [
        dict(gear=4, uiSpeed=50, blindSpotRearLeft=1),
        dict(gear=4, uiSpeed=50, blindSpotRearLeft=2),
        dict(gear=4, uiSpeed=50, blindSpotRearLeft=3),
        dict(gear=4, uiSpeed=50, blindSpotRearLeft=2, indicatorLeft=1),
        dict(gear=4, uiSpeed=50, blindSpotRearRight=2, indicatorRight=2),
        dict(gear=4, uiSpeed=50, blindSpotRearRight=1),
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


def _presence_seq():
    """§126「P 檔未落車就自動關屏」三段判詞場景（~190 s，跑前 `seconds` 給 ≥200）。
    舊映像（§126 前）vs 新映像嘅**行為差分**，全部喺 [DISP] 行（`why=`／`wake=`）睇到：

      s1 上車段：driver 門 開2s→關，之後 55 s 完全靜（P＋速0＋指紋唔郁）。
         舊：關門邊沿即刻記做落車 ⇒ +45 s `why=ev4_egress` 熄屏 ❌（就係用家回報）
         新：冇「行前證」⇒ 成段必須一直亮 ✅
      s2 行駛段：D 30 km/h 6 s → 返 P 靜 5 s（立行前證＋清錨點）。
      s3 落車段（正字）：門 開2s→關 之後靜 55 s ⇒ 舊同新都要 ~+45 s 熄
         （告別圖 5 s → 熄，`why=ev4_egress`）——證 §126③ 冇誤殺正常流程 ✅
      s4 熄後踩煞救援：熄咗之後 inject driverBrakeApply=1 8 s ⇒ 新映像**即刻醒返**
         （②硬性豁免＋①指紋刷新；舊映像 foot-on-brake 醒唔返 ev4 倒數照跑 ❌）；
         放煞再靜 50 s ⇒ 應該**再次熄屏**（人確實唔喺車，AMOLED 保護冇被削弱）✅
    """
    def hold(sec, **kw):
        end = time.monotonic() + sec
        while time.monotonic() < end:
            yield base(**kw)
    yield from hold(5,  gear=1, uiSpeed=0)                       # s0 落定
    yield from hold(2,  gear=1, uiSpeed=0, doorStatusFL=1)       # s1 上車開門
    yield from hold(55, gear=1, uiSpeed=0)                       #    關門坐住唔郁（舊版呢度 45 s 就熄 ❌）
    yield from hold(6,  gear=4, uiSpeed=30)                      # s2 行駛段（行前證）
    yield from hold(5,  gear=1, uiSpeed=0)                       #    泊返 P
    yield from hold(2,  gear=1, uiSpeed=0, doorStatusFL=1)       # s3 落車開門
    yield from hold(55, gear=1, uiSpeed=0)                       #    關門 ⇒ ~45 s 時應該熄（兩版都要熄）
    yield from hold(8,  gear=1, uiSpeed=0, driverBrakeApply=1, brakeLightStatus=2)  # s4 踩煞救援
    yield from hold(50, gear=1, uiSpeed=0)                       #    放煞 ⇒ 45 s 後應該再熄


def _alert_seq():
    """警報視覺回歸：呢啲情境屏幕**應該只剩**非文字視覺：6 區車門紅弧、BSM 紅漸變帶＋弧、
    AP 圓框（藍/琥珀/紅閃）、接管／退出頂帶、AEB 紅背景、四角胎壓膠囊（冇文字膠囊）。
    逐個情境 Hold 2.5 秒方便目視。"""
    global TPMS_CFG
    cases = [
        dict(gear=4, uiSpeed=40, doorStatusFL=1),
        dict(gear=4, uiSpeed=40, doorStatusFR=1, doorStatusRL=1),
        dict(gear=4, uiSpeed=40, doorStatusFrunk=1),
        dict(gear=4, uiSpeed=40, doorStatusTrunk=1),
        dict(gear=4, uiSpeed=40, blindSpotRearLeft=2, indicatorLeft=2),
        dict(gear=4, uiSpeed=40, autopilotState=3, autopilotHandsOnState=3),   # 扶手提醒（藍閃圈）
        dict(gear=4, uiSpeed=40, autopilotState=4, autopilotHandsOnState=5),   # 即退出提醒（琥珀）
        dict(gear=4, uiSpeed=40, autopilotState=8),                            # AP 即將退出
        dict(gear=4, uiSpeed=40, autopilotState=14),                           # 接管警告（紅）
        dict(gear=4, uiSpeed=40, autopilotState=9),                            # AP 暫停
        dict(gear=4, uiSpeed=40, laneDepartureWarning=3),
        dict(gear=4, uiSpeed=40, forwardCollisionWarning=2),
    ]
    for c in cases:
        end = time.monotonic() + 2.5
        while time.monotonic() < end:
            yield base(**c)
    # 胎壓警告格（舊版用 `tpmsTellTale=2`：位表有欄、固件**冇 vdfGet** ⇒ 板上係死格，
    #   枱架睇落「冇反應」會俾人當渲染壞）。固件口徑（Raw76Codec 胎壓段）：警告係
    #   **逐輪 mux 位** `tpmsSoftWarning`/`tpmsHardWarning`（任一置位 ⇒ 嗰輪警告框），
    #   soft↔hard 分級次序未定案 ⇒ 兩輪用唔同組合，判詞只准講「有冇警告框／邊一輪」。
    # ⚠ 照 _tpms_seq 口徑自己註冊 TPMS_CFG（main 每幀讀返）；跑完清返 None，
    #   唔好留低呢份 cfg 影響之後嘅場景。
    cfg = hs.default_tpms_cfg()
    cfg["pressure"] = [72, 8, 108, 108]        # FL 1.8 bar（低壓）／FR 0.2 bar（無氣級）
    cfg["hard"] = [1, 0, 0, 0]                 # FL 硬警報
    cfg["soft"] = [0, 1, 0, 0]                 # FR 軟警報
    TPMS_CFG = cfg
    end = time.monotonic() + 2.5
    while time.monotonic() < end:
        yield base(gear=1, uiSpeed=0)
    TPMS_CFG = None


def _charge_door_seq(sec=20.0):
    """§122 取證：充電中逐個開門 ⇒ 充電環**唔准**退回 canvas 弄污路徑。
    判詞：串口 [RGBOX] 推送計數要繼續 ~30 筆/s（舊行為：開門嗰刻退回
    canvas ⇒ 整屏重組 ~116 ms ⇒ 推送 Rate 塌到 ~2/s 且視覺「環跳 14°」）。
      0–4 s   冇門（基準直寫速率）
      4–8 s   FL 開（10點半方向）
      8–12 s  FL+FR 開（左右兩段遮蔽）
      12–16 s trunk 開（6 點鐘＝§106e [RGBTM] 探針窗口，fb_stale 要照樣 0）
      16–20 s 全收（遮蔽表清空，環還原全環直寫）
    """
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        el = time.monotonic() - t0
        kw = dict(gear=1, uiSpeed=0, chargeStatus=2, uSOE=62,
                  smoothBattCurrent=-300, chargeHoursRemaining=95)
        if 4.0 <= el < 8.0:
            kw["doorStatusFL"] = 1
        elif 8.0 <= el < 12.0:
            kw["doorStatusFL"] = kw["doorStatusFR"] = 1
        elif 12.0 <= el < 16.0:
            kw["doorStatusTrunk"] = 1
        yield base(**kw)


def _stress_seq():
    # ⚠ 欄名必須喺 raw76 位表內，否則 pack_frame 直接 KeyError：
    #   · 燈號用 lightingState／highBeamStatus（冇 isHeadlightOnUnused 呢欄）；
    #   · raw76 全 608 bit 冇泊車測距欄 ⇒ 要測 R 檔視覺請用 r_stress。
    #   `python3 tools/inject_scenarios.py --selfcheck` 會逐場景校欄名＋pack。
    hold = 1.5
    cases = [
        dict(gear=4, uiSpeed=88, autopilotState=3, accState=1, lightingState=4,
             blindSpotRearLeft=1, indicatorLeft=1, steeringAngle=steer(120),
             chargeStatus=0),
        dict(gear=2, uiSpeed=6, steeringAngle=steer(-240), driverBrakeApply=1),
        dict(gear=1, uiSpeed=0, chargeStatus=3, uSOE=41, chargeHoursRemaining=180,
             displayBrightness=127),
        dict(gear=3, uiSpeed=0, lightingState=0, highBeamStatus=1),
    ]
    for c in cases:
        end = time.monotonic() + hold
        while time.monotonic() < end:
            yield base(**c)


class _AccelClock:
    """`--selfcheck` 專用假時鐘：`monotonic()` 每次跳 0.5 秒 ⇒ 以牆鐘做窗口嘅
    generator（`while time.monotonic() < end`）每個案例只吐 4–5 個狀態就收，
    成 25 秒嘅場景幾毫秒跑完。**唔可以跳太急**：跳過 hold（2.0s）會令案例一個狀態
    都吐唔到 ⇒ 欄名校驗根本冇執行。
    只替換**本模組**嘅全域 `time`，唔動真時鐘。"""
    def __init__(self):
        self._t = 0.0
    def monotonic(self):
        self._t += 0.5
        return self._t
    def time(self):
        return 0
    def sleep(self, *_a, **_k):
        pass


def _assert_tpms_seen(cfg, seen, errs):
    """seen = loc -> (pressure, soft, hard)，必須來自**實際 pack 過**嘅幀——
    如果 mux 一直默默用 default_tpms_cfg，tpms_low／flat／high 會假綠。"""
    if not cfg:
        return
    for i, want in enumerate(cfg["pressure"]):
        got = seen.get(i)
        if got is None:
            errs.append(f"TPMS mux 從未報 wheel{i}")
            continue
        pressure, soft, hard = got
        if int(pressure) != int(want):
            errs.append(f"TPMS mux wheel{i} pressure={pressure}≠{want}")
        want_soft = 1 if cfg["soft"][i] else 0
        want_hard = 1 if cfg["hard"][i] else 0
        if int(soft) != want_soft:
            errs.append(f"TPMS mux wheel{i} soft={soft}≠{want_soft}")
        if int(hard) != want_hard:
            errs.append(f"TPMS mux wheel{i} hard={hard}≠{want_hard}")


def _envelope_gate():
    """工具 ↔ 韌體嘅**信封同位 byte 契約**檢查（回傳錯誤 list，空＝通過）。
    點解要有呢條：USB 漏一粒 byte ⇒ 下一幀解析 window 移位一格 ⇒ 成欄錯位
    （`speed=380` 就係注入嘅 uiRange 落入 uiSpeed）。第三粒同位 byte 0x5A 就係
    呢個失效形態嘅防護；源碼對註解漂移呢類 bug，機械檢查係唯一靠得住嘅出口。"""
    errs = []
    if bytes(hs.ENVELOPE) != bytes([0xA5, 0xA5, 0x5A]):
        errs.append(f"hud_simulator.ENVELOPE = {bytes(hs.ENVELOPE).hex().upper()}"
                    f"（§91④ 要 A5A55A）")
    src = Path(__file__).resolve().parent.parent / "src" / "TeslaSerial.cpp"
    try:
        text = src.read_text(encoding="utf-8", errors="replace")
    except OSError as e:
        errs.append(f"讀唔到 {src.name}：{e}")
        return errs
    marker = "void TeslaSerial::processStreamByte"
    if marker not in text:
        errs.append("搵唔到 processStreamByte（狀態機改名／刪咗 ⇒ 呢條閘要跟住改）")
        return errs
    body = text.split(marker, 1)[1].split("\n}", 1)[0]
    if "0x5A" not in body:
        errs.append("processStreamByte 冇 check 第三粒同位 byte 0x5A ⇒ 漏 byte 會令成幀"
                    "欄位移位一格（§5.8 機制回流，工具送 A5A55A 亦會變汚帧）")
    if "m_streamState = 3" not in body:
        errs.append("狀態機冇獨立「收 payload」態（§91④ 要 4 態：IDLE／A5／A5A5／收幀）")
    return errs


def _bg_demo_gate():
    """§168 雷達演示口徑閘（回傳錯誤 list，空＝通過）。
    點解要有呢條：`radar_demo` 係本檔第一條**主角唔係 raw76** 嘅劇本——粒子喺射頻順風車
    嗰邊，注入反而會餓死佢 ⇒ 劇本用 `{"_hold": N}`／`{"_cmd": ...}` 偽狀態講「呢格唔送幀」。
    偽狀態萬一同 `main()`／`selfcheck()` 嘅 pack 路徑無緣無故接錯線，失效形態係「板冇郁、
    簿記話跑完咗」＝最難睇嘅假綠。呢度一次過校四樣：
      ① 固件頭常數全部讀到（正則漂咗 ⇒ 判詞變錯數）；
      ② 偽狀態結構喺度（≥150 tick 靜默／`~BLE` dump／`~BLE=burst`／至少一格 D 檔注入）；
      ③ 幾何排序講得通（三帶半徑同分帶界必須 monotone 且落喺場環帶內）；
      ④ §170 want-on 第二格條件：注入格唔准留喺「讓路」嘅 chargeStatus 段，而靜默格
         （①⑤）構造上清唔到充電欄 ⇒ 讀固件派生嘅安全值集，唔准喺呢度抄 1..5。
    """
    errs = []
    try:
        c = _bg_consts_168()
    except Exception as e:
        return [f"讀固件常數失敗 {type(e).__name__}: {e}"]
    # ① 常數之間的偏序（呢啲先係「分帶」講得通嘅前提，唔係审美）
    if not (c["BG_RSSI_FLOOR"] < c["BG_RSSI_CEIL"]):
        errs.append(f"RSSI 端點排序唔啱 FLOOR={c['BG_RSSI_FLOOR']} CEIL={c['BG_RSSI_CEIL']}")
    if not (c["BG_R_DATA_MIN"] < c["BG_TIER_NEAR_R"] < c["BG_TIER_MID_R"]
            <= c["BG_R_DATA_MAX"] <= c["BG_R_OUT"]):
        errs.append(f"分帶界唔喺場環帶內／排序唔啱：{c['BG_R_DATA_MIN']}"
                    f"<{c['BG_TIER_NEAR_R']}<{c['BG_TIER_MID_R']}≤{c['BG_R_DATA_MAX']}"
                    f"≤{c['BG_R_OUT']} 唔成立")
    if not (c["BG_RAD_NEAR"] > c["BG_RAD_MID"] > c["BG_RAD_FAR"] >= c["BG_RAD_MIN"]):
        errs.append(f"三帶半徑唔係由大細落：{c['BG_RAD_NEAR']}/{c['BG_RAD_MID']}"
                    f"/{c['BG_RAD_FAR']}，下限 {c['BG_RAD_MIN']}")
    if c["BG_SWEEP_LEVELS"] < 2 or c["BG_SWEEP_STEP_R"] < 1:
        errs.append(f"掃描場構造上画唔出：LEVELS={c['BG_SWEEP_LEVELS']} "
                    f"STEP_R={c['BG_SWEEP_STEP_R']}")
    f1 = _bg_field_px(c)
    if not (600 <= f1 <= 3000):
        errs.append(f"場每幀單邊落筆 {f1} 唔喺 §168 實測包絡（600..3000）⇒ "
                    f"常數讀錯／場幾何改咗而本檔判詞未跟")
    # ② 偽狀態結構
    silent = 0
    cmds = []
    gears = set()
    charges = set()
    try:
        for st in SCENARIOS["radar_demo"]():
            if "_hold" in st:
                silent += int(st["_hold"])
                if st.get("_cmd"):
                    cmds.append(st["_cmd"].strip())
                continue
            g = st.get("gear")
            if g is not None:
                gears.add(int(g))
            charges.add(int(st.get("chargeStatus", 0)))
    except Exception as e:
        return errs + [f"radar_demo generator 異常 {type(e).__name__}: {e}"]
    if silent < 150:
        errs.append(f"靜默格只得 {silent} tick（<150＝15 s）⇒ 雷達根本冇時間食順風車料，"
                    f"呢條劇本會退化返做「注入餓死雷達」嗰個失效形態")
    if "~BLE" not in cmds:
        errs.append("冇 `~BLE` dump cmd ⇒ tier=／plots= 兩條取證線構造上收唔到")
    if "~BLE=burst" not in cmds:
        errs.append("冇 `~BLE=burst` cmd ⇒ 脈衝環同掃描場同台嗰條判詞冇劇本可跑")
    if 4 not in gears:
        errs.append("冇 D 檔注入格（PRND 索引 4）⇒ self-erase 退 P 主判詞收唔到")
    # ④ §170 want-on 第二格條件：值集委托 V2 嗰份現讀固件（照閘 ⑦／⑧ 口徑，唔喺呢度
    #    重寫正則＝抄手變三份就白做）。兩邊都校：注入格唔准留喺讓路段，而 V2 面板嗰粒
    #    「P 檔預設」要真係清得走（靜默格構造上清唔到，判詞先要講前置）。
    try:
        _bg_gear, bg_block, bg_safe = hv.bg_want_on_from_firmware()
        bad_cs = sorted(charges & bg_block)
        if bad_cs:
            errs.append(f"radar_demo 注入格留喺讓路段 chargeStatus={bad_cs} ⇒ 板上 p=0 "
                        f"會俾人誤診做「渲染壞」")
        if hv.BG_PRESET_FIELDS.get("chargeStatus") not in bg_safe:
            errs.append(f"V2「P 檔預設」嘅 chargeStatus="
                        f"{hv.BG_PRESET_FIELDS.get('chargeStatus')} 唔喺固件安全段 "
                        f"{sorted(bg_safe)} ⇒ 嗰粒掣嘅「活躍態」係假判詞")
    except Exception as e:
        errs.append(f"§170 want-on 線索讀唔到固件（{type(e).__name__}: {e}）⇒ 呢格冇判詞可用")
    return errs


CF170_ON_CALL_RE = re.compile(
    r"const int cf_on = \(car\.gear == '(.)' &&\s*(\w+)\(car\)\s*\)\s*\?\s*1\s*:\s*0")


def _cf_on_from_firmware():
    """現讀 `NaviUI.cpp` 嗰句場入場閘，回 (檔位字母, 判準函數名)。
    點解要讀：本劇本全部格都假設「P 檔＋充電語意先有場」。呢句一旦改檔位（例如 R 檔都要場）
    或改成第二個判準，劇本印出嘅「呢格應該 act=1」就係錯判詞；拋 ValueError 畀閘 ⑩ 點名，
    唔准默默當「P 就係啱」。判準名都要係 `charge_view_active`——同雷達讓路食**同一條**閘
    （兩邊各判一份就係「場上緊、雷達未讓路」同屏嗰個失效形態）。"""
    nav = (_HUD_FEATURES_H.parent / "NaviUI.cpp").read_text(encoding="utf-8", errors="replace")
    m = CF170_ON_CALL_RE.search(nav)
    if m is None:
        raise ValueError("讀唔到 ChargeEnergyField 入場閘（cf_on 嗰句改咗 ⇒ 本劇本檔位假設作廢）")
    if m.group(2) != "charge_view_active":
        raise ValueError(f"場入場判準唔係 charge_view_active 而係 {m.group(2)} ⇒ "
                         "同雷達讓路分咗兩份，讓路判詞構造上唔再成立")
    return m.group(1), m.group(2)


def _cf_demo_gate():
    """§170 充電場劇本口徑閘（回傳錯誤 list，空＝通過）。
    點解要有呢條：呢條劇本嘅判詞係「常數偏序＋固件派生嘅 want-on 值集＋counter 單調」砌出
    嚟嘅，正則一漂（常數改名／入場閘改檔位／chargeStatus 語意改口）就變成用家照住錯判詞
    目視收貨。呢度校五樣：
      ① 場幾何／時間常數全部讀到，且偏序講得通（環帶包住重生帶、
         尾長上下限齊、淡入淡出至少 1 s 先至俾 1 Hz 取證行見到過渡）；
      ② 場入場閘（檔位字母＋判準函數名）讀到，而且同雷達讓路食**同一條**判準；
      ③ 劇本真係有「讓路→接手」對照：注入格嘅 chargeStatus 必須全部落喺固件派生嘅
         讓路／安全兩段之一，且 `~BLE` dump 兩頭都落過（`p=0`／`p=1` 冇對照＝判詞唔成立）；
      ④ 功率段要跨過 AC／DC 代理線（兩邊都冇＝翻色判詞根本冇被量過），而停電格要真係 kw=0；
      ⑤ 逐格 counter 對得住設定点：kw>0 格必須嚴升、kw=0 格必須凍住、全場唔准倒退
         （§111 嗰條差分賬係本檔最贵嘅案底：ramp 冇郁 ⇒ 板永遠讀 0 而簿記照睇落跑完咗）。
    """
    errs = []
    try:
        c = _cf_consts_170()
        dc_kw = _hud_dc_proxy_kw()
    except Exception as e:
        return [f"讀 §170 固件常數失敗 {type(e).__name__}: {e}"]
    # ① 偏序（呢啲係「判詞講得通」嘅前提，唔係审美）
    if not (0 < c["CF_R_IN"] <= c["CF_R_SPAWN_MIN"] <= c["CF_R_SPAWN_MAX"] < c["CF_R_OUT"]):
        errs.append(f"場環帶／重生帶排序唔啱：{c['CF_R_IN']}≤{c['CF_R_SPAWN_MIN']}"
                    f"..{c['CF_R_SPAWN_MAX']}<{c['CF_R_OUT']} 唔成立")
    if not (c["CF_R_OUT"] <= c["CF_C"] and c["CF_C"] == c["CF_SCREEN"] // 2):
        errs.append(f"場帶越出圓內（R_OUT={c['CF_R_OUT']}／中心={c['CF_C']}／"
                    f"屏={c['CF_SCREEN']}）⇒ spawn r 加尾跡會喺邊緣被閘截死")
    if not (0 < c["CF_TAIL_BASE"] <= c["CF_TAIL_MAX"]):
        errs.append(f"尾長鉗位唔啱 BASE={c['CF_TAIL_BASE']} MAX={c['CF_TAIL_MAX']}")
    if c["CF_LEVELS"] < c["CF_FADE_STEP_PER_S"] or dc_kw <= 0:
        errs.append(f"淡入／退場 {c['CF_LEVELS']} 級 ÷ {c['CF_FADE_STEP_PER_S']} 級/s "
                    f"<1 s ⇒ 1 Hz 嘅 [CF] 行構造上見唔到過渡（判詞變賭）；或 DC 代理線 "
                    f"{dc_kw} kW 唔係正數")
    if c["CF_MAX_PARTICLES"] < 1 or c["CF_PUSH_MIN_MS"] < 1:
        errs.append(f"粒數／補推間讀到零值：n={c['CF_MAX_PARTICLES']} "
                    f"push={c['CF_PUSH_MIN_MS']}ms")
    # ② 入場閘同檔位
    cf_gear_letter = None
    try:
        cf_gear_letter, cf_pred = _cf_on_from_firmware()
        want_gear = hs.GEAR_RAW[cf_gear_letter]
    except Exception as e:
        return errs + [f"讀唔到場入場閘 {type(e).__name__}: {e} ⇒ 本劇本全部格冇基準"]
    if cf_pred != "charge_view_active":
        return errs + [f"場入場判準＝{cf_pred}，同雷達讓路嗰份（charge_view_active）唔係同一條"
                       "⇒「場上緊、雷達未讓路」兩條向心場同屏，本劇本嘅讓路判詞作廢"]
    # ③④⑤ 劇本結構
    try:
        cmds = []
        gears = set()
        states = []
        for st in SCENARIOS["charge_field_demo"]():
            if "_hold" in st:
                if st.get("_cmd"):
                    cmds.append(st["_cmd"].strip())
                continue
            states.append(st)
            gears.add(int(st.get("gear", 0)))
    except Exception as e:
        return errs + [f"charge_field_demo generator 異常 {type(e).__name__}: {e}"]
    if not states:
        return errs + ["charge_field_demo 冇吐出任何注入格"]
    if gears != {want_gear}:
        errs.append(f"劇本檔位必須全場一致（固件入場閘＝{cf_gear_letter}⇒raw {want_gear}），"
                    f"實食到 {sorted(gears)}")
    if cmds.count("~BLE") < 2:
        errs.append(f"`~BLE` dump 只得 {cmds.count('~BLE')} 粒 ⇒ 讓路（p=0）／接手（p=1）"
                    "兩頭冇對照，呢條劇本嘅主判詞構造上收唔到口")
    # dump 要落喺**有判詞嘅嗰一格**：`p=` 只喺 dump 行有（1 Hz 條 [BG] 冇呢粒欄），
    #     所以「未充電基準 p=1／入電中 p=0／退場後 p=1」三頭各自要咪都有一粒 dump 先至量到。
    #     舊閘只校「全場 ≥2 粒」⇒ 兩粒就算全部堆喺充電格，場都收唔到口而閘照綠（呢條
    #     正正係 §168 立檔嗰類：判詞寫住一粒睇唔到嘅欄，板上冇事、簿記話跑完咗）。
    dump_idx = set(CF170_DUMPS)
    if len(dump_idx) != len(CF170_DUMPS):
        errs.append(f"dump 簿記有重複格（{sorted(CF170_DUMPS)}）⇒ 一格食兩粒，判詞會誤讀")
    charging_idx = [i for i, p in enumerate(CF170_PHASES) if p[4] > 0.0]
    if charging_idx:
        first_c, last_c = charging_idx[0], charging_idx[-1]
        heads = (
            ("未充電基準 p=1", list(range(0, first_c)),
             "無基準 ⇒「讓路係入電造成」變咗推論唔係量出來"),
            ("入電中 p=0", list(range(first_c, last_c + 1)),
             "讓路主判詞收唔到口"),
            ("退場後 p=1", list(range(last_c + 1, len(CF170_PHASES))),
             "場擦清＋雷達接手冇同刻證據"),
        )
        for name, pool, why in heads:
            if not (set(pool) & dump_idx):
                errs.append(f"dump 冇落喺「{name}」嗰格（可用格 {pool}，實有 "
                            f"{sorted(dump_idx)}）⇒ {why}")
    # ⑤ counter 對得住設定点（逐格校，唔校「全場唔好倒退」嗰種：累加器只喺 kw>0 先郁，
    #    倒退喺本劇本構造上發唔生＝死閘）。會靜靜壞嘅係另外兩邊：
    #      · kw>0 格 ⇒ counter 必須**嚴升**（冇郁 ⇒ 板差分永遠讀 0，②③④ 條條判詞變賭）；
    #      · kw=0 格 ⇒ counter 必須**凍住**（照爬 ⇒ ⑤「ΔWh=0 ⇒ kw 即刻 0」嗰格根本冇注入到）；
    #      · 全場唔准倒退（固件見 ΔWh<0 即刻歸零拆錨，判詞會誤讀做「差分路徑壞咗」）。
    tr = list(CF170_TRACE)
    if len(tr) != len(states):
        errs.append(f"CF170_TRACE {len(tr)} 格 ⇄ 注入格 {len(states)} 格唔齊 ⇒ 簿記同劇本分咗家"
                    "（累加器改咗而閘未跟 ⇒ ⑤ 變假綠）")
    by_phase = {}
    for idx, kw, _cs, w in tr:
        by_phase.setdefault(idx, [kw, []])[1].append(w)
    for idx, (kw, ws) in sorted(by_phase.items()):
        if len(ws) < 2:
            errs.append(f"格 {idx} 只得 {len(ws)} 個注入格 ⇒ counter 有冇郁根本量唔到")
            continue
        if kw > 0 and ws[-1] <= ws[0]:
            errs.append(f"格 {idx}（設定点 {kw:.0f} kW）counter 全場冇郁 {ws[0]}→{ws[-1]}"
                        "⇒ 板差分構造上讀 0，呢格嘅 kw／dc／tail 判詞係賭唔係測")
        if kw == 0 and ws[-1] != ws[0]:
            errs.append(f"格 {idx}（kw=0，設定要係「counter 凍結」）卻由 {ws[0]} 爬到 "
                        f"{ws[-1]} ⇒ 呢格冇注入到 ΔWh=0 嗰條路徑")
    seq = [w for (_i, _k, _c, w) in tr]
    back = next((i for i in range(1, len(seq)) if seq[i] < seq[i - 1]), None)
    if back is not None:
        errs.append(f"kwhChargeTotal 喺第 {back} 格倒退 "
                    f"{seq[back - 1]}→{seq[back]} ⇒ 固件"
                    "見 ΔWh<0 即刻歸零拆錨，判詞會誤讀做「差分路徑壞咗」")
    # ③ chargeStatus 落喺固件派生嘅兩段之一
    try:
        _g, block, safe = hv.bg_want_on_from_firmware()
        seen_charging = seen_idle = 0
        for st in states:
            cs = int(st.get("chargeStatus", 0))
            if cs in block:
                seen_charging += 1
            elif cs in safe:
                seen_idle += 1
            else:
                errs.append(f"chargeStatus={cs} 唔喺固件派生嘅讓路／安全值集 ⇒ 判詞冇依據")
        if not (seen_charging and seen_idle):
            errs.append(f"劇本冇「入電（{seen_charging} 格）＋退場（{seen_idle} 格）」交替"
                        "⇒ 讓路／接手兩條都未被人量過")
    except Exception as e:
        errs.append(f"§170 want-on 值集讀唔到固件（{type(e).__name__}: {e}）⇒ ③ 冇判詞")
    # ④ 跨線：功率設定点必須兩邊都有（②③④ 低／高，⑤ 停電）
    kws = [p[4] for p in CF170_PHASES]
    lo = [k for k in kws if 0 < k < dc_kw]
    hi = [k for k in kws if k >= dc_kw]
    if not (lo and hi):
        errs.append(f"功率段冇跨過 AC／DC 代理線 {dc_kw} kW（低段 {lo}、高段 {hi}）"
                    "⇒ `dc=` 翻色判詞構造上冇被量過")
    if 0.0 not in kws:
        errs.append("冇 kw=0 格 ⇒ 「場照轉但流速返 base」嗰條分工判詞冇劇本可跑")
    if not any(p[2] == 5 for p in CF170_PHASES):
        errs.append("冇 chargeStatus=5 格 ⇒ 只能靠 EMA 半衰先至睇到 kw 落返線下，"
                    "劇本會為一格判詞多食 20 s 牆鐘（見 CF170_PHASES 嗰段註）")
    total_s = sum(p[1] for p in CF170_PHASES)
    if total_s < 60.0:
        errs.append(f"全場只得 {total_s:.0f} s ⇒ 唔夠 8 s 差分窗口 ×（EMA 收斂）＋"
                    f"{c['CF_LEVELS'] // c['CF_FADE_STEP_PER_S']} s 淡入淡出，判詞會食唔到穩態")
    return errs


# ----------------------------------------------------------------------------
# 取證行「欄名」對帳（§168 [BG] dump ／ §170 [CF] ／ §172 [AG]）
# ----------------------------------------------------------------------------
# 點解要有呢條：三條 demo 劇本嘅判詞直接唸出板上欄名（`tail=`／`px=`／`prows=`…），
#   而呢啲名全部手抄自固件條 printf。同一款漂移而家就發生緊：
#   `src/ChargeEnergyField.cpp`「取證判詞」段嘅註列低 `n=`／`drawn=`，但 NaviUI.cpp 條 `[CF]`
#   printf 從未吐過呢兩粒 ⇒ 「判詞寫住板上冇嘅欄」唔係假想。失效形態同 §168 立檔嗰條一樣：
#   板冇事、用家照住睇唔到嘅數目視收貨、簿記話跑完咗。
# 口徑紀律：下面嗰三份清單只講「判詞依賴邊幾粒欄」，唔抄格式（%d／欄序係固件自己嘅事），
#   所以唔係第二份真相；真正嘅欄名一律現讀 `src/*.cpp` 入面條 printf 派生。
CF170_LINE_KEYS = ("kw", "lvl", "act", "dc", "vr", "vt", "tail",
                   "rows", "pend", "px")
BG_EVIDENCE_KEYS = ("p", "tier", "ing", "alive", "plots", "rows",
                    "push", "pend", "pb", "prows")
AG172_LINE_KEYS = ("lon", "lat", "lvl", "act", "rl", "rr", "el", "er", "bank",
                   "pitch", "fam", "rows", "px")

# 判詞欄名抽取只食**同一粒反引號之內有標籤**嗰啲組（`[CF] lvl=0 act=0`）：
#   一行之內可以同時講 [CF] 同 [BG] 兩條取證行，逐行攞聯集就會把 `p=` 當 [CF] 欄
#   ⇒ 假紅（寫閘時喺呢三份判詞文本量過：逐行聯集 15 條假紅、逐組 0 條）。
#   組外嘅散文欄（`on=0` 嗰類講語意、唔係板上欄名）一律放過。
_EVID_DEMO_SCENARIOS = ("charge_field_demo", "radar_demo", "gyro_demo", "p_gear_demo")
# 每條 demo 嘅判詞食邊幾粒取證 tag（main() 收口簿記食：冇上線＝判詞冇板數）
#   ⚠ §179 `p_gear_demo` 刻意唔列 AG：呢條八格喺 default env 都要跑得到，而 `ag=` 喺
#     冇 HUD_AERO_GYRO 嗰邊構造上係 -1（唔適用）——列低必假紅。
DEMO_EVID_TAGS = {"charge_field_demo": ("CF", "BG"),
                  "radar_demo": ("BG",),
                  "gyro_demo": ("AG",),
                  "p_gear_demo": ("UI", "DISP", "SWITCH")}
_EVID_SRC_DIR = Path(__file__).resolve().parent.parent / "src"
_EVID_BACKTICK_RE = re.compile(r"`([^`]*)`")
_EVID_TAG_HEAD_RE = re.compile(r"^\s*\[([A-Za-z][A-Za-z0-9_]{1,15})\]")
_EVID_KEY_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")


def _fw_log_keys_by_tag():
    """現讀 `src/*.cpp` 全部 `Serial.printf("[TAG] …")`，回 tag → 欄名集合。
    格式字串抽取照用 V1 `CFG_PRINTF_RE`／`CFG_LIT_RE`（同一份正則，唔准本檔重寫），
    本檔只加「標籤頭 ＋ `k=` 拆欄」呢步。"""
    out = {}
    for path in sorted(_EVID_SRC_DIR.glob("*.cpp")):
        try:
            txt = path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        for m in hs.CFG_PRINTF_RE.finditer(txt):
            fmt = "".join(hs.CFG_LIT_RE.findall(m.group(1)))
            head = _EVID_TAG_HEAD_RE.match(fmt)
            if not head:
                continue
            keys = out.setdefault(head.group(1), set())
            for tok in fmt[head.end():].split():
                for part in tok.split("/"):
                    if "=" not in part:
                        continue
                    k = part.split("=", 1)[0]
                    if _EVID_KEY_RE.fullmatch(k):
                        keys.add(k)
    return out


def _evidence_keys_gate():
    """劇本判詞 ⇄ 固件取證行欄名閘（回傳錯誤 list，空＝通過）。校兩樣：
      ① 方向「固件有冇」：三份 required 清單逐粒要喺對應 tag 條 printf 搵到（改名／刪欄
         ⇒ 呢度先報，唔准等用家喺板上搵唔到先算）；
      ② 方向「判詞有冇抄錯」：真食緊嘅劇本印出嚟嗰啲 `[TAG] k=` 組，逐粒都要喺固件有；
         抽取格數有下限（正則一失效就係假綠，照 LED／AG 兩條閘口徑）。
    """
    errs = []
    try:
        fw = _fw_log_keys_by_tag()
    except Exception as e:
        return [f"讀固件 printf 失敗 {type(e).__name__}: {e}"]
    for tag, label, want in (("CF", "§170 [CF]", CF170_LINE_KEYS),
                             ("BG", "§168 [BG] dump", BG_EVIDENCE_KEYS),
                             ("AG", "§172 [AG]", AG172_LINE_KEYS)):
        got = fw.get(tag)
        if not got:
            errs.append(f"{label} 條 printf 喺 src/*.cpp 讀唔到（檔名／標籤改咗 ⇒ 判詞冇基準）")
            continue
        missing = [k for k in want if k not in got]
        if missing:
            errs.append(f"{label} 判詞食嘅欄固件唔吐 {missing} ⇒ 用家要搵嘅數構造上睇唔到"
                        f"（固件而家得 {sorted(got)}）")
    # ② 判詞文本面：跑一次全部 demo 劇本抽**實際印出俾用家睇嘅字**，唔准另抄一份判詞清單當真相。
    #   ⚠ 本閘自己換假時鐘（唔係靠 selfcheck 嗰邊已經換）：否則單獨 call 呢格會食成場
    #   104 s 牆鐘，而劇本「跑完與否」同判詞冇關係——照 `_AccelClock` 檔頭口徑。
    import io
    import contextlib
    checked = 0
    real_time = globals()["time"]
    globals()["time"] = _AccelClock()
    try:
        for name in _EVID_DEMO_SCENARIOS:
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                try:
                    for _ in SCENARIOS[name]():
                        pass
                except Exception as e:
                    errs.append(f"{name} generator 異常 {type(e).__name__}: {e} ⇒ 判詞文本面抽唔到嘢")
                    continue
            for line in buf.getvalue().splitlines():
                for grp in _EVID_BACKTICK_RE.findall(line):
                    head = _EVID_TAG_HEAD_RE.match(grp)
                    if not head or head.group(1) not in fw:
                        continue
                    pool = fw[head.group(1)]
                    for tok in re.split(r"[^\w=/]+", grp[head.end():]):
                        for part in tok.split("/"):
                            if "=" not in part:
                                continue
                            k = part.split("=", 1)[0]
                            if not _EVID_KEY_RE.fullmatch(k) or k in hs.FIELDS:
                                continue    # raw76 欄名（chargeStatus= 嗰類）唔係取證行欄
                            checked += 1
                            if k not in pool:
                                errs.append(f"{name} 判詞寫咗 `[{head.group(1)}] … {k}=`，"
                                            f"但固件嗰行冇呢粒欄")
    finally:
        globals()["time"] = real_time
    if checked < 6:
        errs.append(f"判詞欄名抽取只得 {checked} 格（<6）⇒ 反引號／標籤格式改咗，"
                    "呢條閘空轉＝假綠")
    return errs


def selfcheck():
    """離線全場景體檢：
      ① 欄名必須喺位表內（模拟器由 `Raw76Codec.cpp` 的 `X(...)` 行自動解析，
         抄錯名 ⇒ `pack_frame` 直接 KeyError）；
      ② 值必須 pack 得落成 76 byte；
      ③ 每個場景都要有狀態出（generator 空轉＝場景失效）；
      ④ 場景註冊嘅 TPMS_CFG 真係 mux 入幀（唔好再默默用 default cfg）；
      ⑤ 舵角**刻度**閘（0.1°/tic，防「±360 變 ±36」靜靜回流）；
      ⑥ 信封**同位 byte 契約**閘（工具 ENVELOPE × 源碼有冇 check 0x5A）；
      ⑦ LED 仲裁**特權值／次序**閘（本檔判詞 ⇄ `LedLink.cpp` `consider()` 逐格對帳）；
      ⑧ AeroGyro **鏡像常數**閘（`_ag_expect_q8`／`_ag_expect`／淡入退場時間所食嘅 AG_*
         全部委托 V2 嗰份 `ag_mirror_vs_firmware()` 對帳 `AeroGyro.h`／`.cpp`，唔喺呢度重寫正則）；
      ⑨ §168 雷達演示**偽狀態＋固件常數**閘（`_bg_demo_gate()`：正則讀 `BleGalaxyRadar.h`
         嘅三帶／掃描場常數全部食到，同 `radar_demo` 真係有靜默格＋`~BLE`／`~BLE=burst`
         ＋檔位切換格，再加 §170 want-on 第二格條件（充電讓路嘅 chargeStatus 值集由 V2
         現讀固件派生）——見落講明：呢條劇本嘅主角係「唔注入」，偽狀態接錯線就係假綠）；
      ⑩ §170 充電場劇本**常數偏序＋入場閘＋counter 單調**閘（`_cf_demo_gate()`：現讀
         `ChargeEnergyField.h`／`HudFeatures.h`／`NaviUI.cpp` 嗰句 `cf_on`，校 `charge_field_demo`
         真係有「讓路→接手」兩頭 `~BLE` 對照、功率段跨過 AC／DC 代理線、而 `kwhChargeTotal`
         逐格對得住設定点（kw>0 格嚴升／kw=0 格凍住／全場唔准倒退＝§111 差分賬最贵嘅案底））。
      ⑪ 取證行**欄名**閘（`_evidence_keys_gate()`：`[CF]`／`[BG]`／`[AG]` 三條 printf 現讀
         `src/*.cpp`，判詞所食嘅欄名——包括劇本實際印出嚟嗰啲 `[TAG] k=` 組——全部要喺固件
         搵到；固件改欄名／刪欄 ⇒ 用家會照住板上永遠唔存在嘅數目視，呢度先報）。
    用假時鐘跑完全部場景 ⇒ 秒級完成，可以掛喺 CI／每次改渲染前跑。
    """
    import check_raw76_alignment as align
    align_rc = align.main()
    real_time = time
    globals()["time"] = _AccelClock()
    failures = []
    # ⑤ 舵角**刻度**閘：raw76 `steeringAngle` 係 0.1°/tic ⇒ 韌體 `(raw−8192)/10`。
    #   呢條係防「10 倍縮尺」靜靜回流：若刻度錯，±360 掃描實際只得 ±36°，
    #   光毯彎度喺螢幕上睇唔到。
    for deg in (0, 36, 120, 240, 360, -36, -360):
        raw = steer(deg)
        gain = hs.FIELD_GAIN["steeringAngle"]
        got = int(raw) - hs.STEER_CENTER_RAW
        dec = (got + gain // 2) // gain if got >= 0 else -((-got + gain // 2) // gain)   # 同 codec 舵角段 `(raw−8192)` 後 `/10.0f`＋lroundf（行號會漂移，用算式做錨）
        if dec != deg:
            failures.append(f"steer({deg}) ⇒ raw {raw} ⇒ 解碼 {dec}°（唔一致）")
        if not (0 <= raw < (1 << hs.FIELDS["steeringAngle"][1])):
            failures.append(f"steer({deg}) = {raw} 超出 14-bit 欄範圍")
    # ⑥ 信封**同位 byte 契約**閘：工具送 A5 A5 5A，韌體就要 check 第三粒 0x5A。
    #   呢條唔係多餘：一旦韌體狀態機冇 check 第三粒，漏一粒 byte ⇒ 成幀移位一格
    #   （欄位竄入），而工具端根本察覺唔到。
    env_errs = _envelope_gate()
    if env_errs:
        failures.append(("信封契約", env_errs))
    # ⑦ LED 仲裁判詞閘：本檔 `led_arb` 逐格講「邊粒贏」，全部數都係固件 `consider()` 裏
    #   面 `100 − N` 嘅第二份抄手（同 §162 CS_* 嗰條紀律一樣：抄手冇閘 ⇒ 用家照錯嘅
    #   贏家目視）。檢查本身只食 V1 嗰份 `led_mirror_vs_firmware()`，唔喺呢度重寫。
    led_bad_n, led_bad, led_orphan = hs.led_mirror_vs_firmware()
    led_errs = []
    if led_bad:
        led_errs.append(f"特權值／次序／並列判據唔啱 {led_bad[:4]}")
    if led_bad_n < 60:
        led_errs.append(f"對帳覆蓋空轉 compared={led_bad_n}（正則失效／源碼改結構 ⇒ 假 OK）")
    if led_orphan:
        led_errs.append(f"鏡像／固件欄名互相唔齊 {led_orphan[:6]}")
    if led_errs:
        failures.append(("LED 仲裁鏡像", led_errs))
    # ⑧ AG 鏡像常數閘：本檔 `_ag_expect_q8` 嘅 128/15/±768 同 `_ag_expect` 嘅整套
    #   §172 形態預期（pitch／bank／fam／level）全部食 V2 嗰份鏡像 ⇒ 鏡像漂咗，
    #   [g149]/[gyro] 印出嘅「預期」就係錯判詞。
    #   檢查本身只委托 `ag_mirror_vs_firmware()`（同一條式唔准抄第三份正則，照閘 ⑦ 口徑）。
    #   ⚠ 覆蓋下限 35（§172 實算 compared=44；§159 餵方 6 格＋兜底兩粒閘上船 ⇒ 現算 52）：
    #     正則失效／檔頭改結構 ⇒ 共同欄跌穿就報，
    #     唔准等到低過下限先覺（旧 30 係星場年代嘅格子數，場換成姿態環後已過時）。
    ag_n, ag_bad, ag_orphan = hv.ag_mirror_vs_firmware()
    ag_errs = []
    if ag_bad:
        ag_errs.append(f"鏡像⇄固件常數唔啱 {ag_bad[:4]}")
    if ag_n < 35:
        ag_errs.append(f"對帳覆蓋空轉 compared={ag_n}（正則失效／檔頭改結構 ⇒ 假 OK）")
    if ag_orphan:
        ag_errs.append(f"鏡像有／固件冇嘅殭屍欄 {ag_orphan[:6]}")
    if ag_errs:
        failures.append(("AG 鏡像常數", ag_errs))
    # ⑨ 雷達演示口徑閘：`radar_demo` 嘅全部預期數字食 `_bg_consts_168()`（正則讀固件頭），
    #   而呢條劇本嘅主角係「**唔注入**」嘅 `_hold` 偽狀態 ⇒ 偽狀態萬一唔俾 main() 認得，
    #   板就成場乜都冇發生而簿記照睇落「跑完咗」。呢條閘一次過校三樣：常數讀到／
    #   偽狀態結構喺度（靜默格＋`~BLE` dump＋`~BLE=burst`＋檔位切換格）、幾何排序講得通。
    bg_errs = _bg_demo_gate()
    if bg_errs:
        failures.append(("雷達演示口徑", bg_errs))
    # ⑩ 充電場劇本口徑閘：`charge_field_demo` 嘅判詞食 `_cf_consts_170()`＋現讀嘅場入場閘
    #   （cf_on 嗰句）＋V2 派生嘅 want-on 值集；而佢係本檔第一條「主角同場有兩粒」
    #   （[CF] 場＋[BG] 讓路位）嘅劇本 ⇒ 常數一漂／入場閘改檔位／counter 砌錯，失效形態都係
    #   「板睇落正常、判詞講錯嘢」。呢條閘一次過校五樣：常數偏序／入場閘讀到／讓路→接手對照
    #   （`~BLE` 兩頭）／功率跨 AC／DC 代理線／kwhChargeTotal 單調非遞減。
    cf_errs = _cf_demo_gate()
    if cf_errs:
        failures.append(("充電場劇本口徑", cf_errs))
    # ⑪ 取證行欄名閘：demo 劇本嘅判詞直接唸板上欄名（`tail=`／`px=`／`prows=`），呢啲名
    #   全部手抄自固件 printf——`ChargeEnergyField.cpp:467` 嘅註就列低過兩粒 `[CF]` 從來唔吐
    #   嘅欄（`n=`／`drawn=`）⇒ 漂移係現案。呢條閘双向校：required 清單逐粒要喺固件搵到，
    #   而**實際印出嚟俾用家睇**嗰啲 `[TAG] k=` 組亦逐粒要喺固件有（抽取格數有下限，
    #   正則一失效就報「空轉＝假綠」，照 LED／AG 兩條閘口徑）。
    ev_errs = _evidence_keys_gate()
    if ev_errs:
        failures.append(("取證行欄名", ev_errs))
    total_states = 0
    total_silent = 0
    global TPMS_CFG
    try:
        for name in sorted(SCENARIOS):
            TPMS_CFG = None
            n, errs = 0, []
            n_silent = 0
            tpms_seen = {}
            try:
                for st in SCENARIOS[name]():
                    # §168 偽狀態（唔注入格／debug cmd）：呢兩類根本唔 pack，所以都冇
                    #   「欄名 ⇄ 位表」同 round-trip 可言——照 main() 同一條閘判，
                    #   唔准隤入下方欄名校驗（否則 `_hold` 會被報做「未知欄位」＝假紅）。
                    if "_hold" in st:
                        n_silent += int(st["_hold"])
                        continue
                    for k in st:
                        if k != "timeStamp" and k not in hs.FIELDS:
                            errs.append(f"未知欄位 {k!r}")
                    try:
                        tpms_cfg = TPMS_CFG or hs.default_tpms_cfg()
                        packed = hs.mux_tpms(st, tpms_cfg, n)
                        n += 1
                        tpms_seen[int(packed.get("TPMSLocation", -1))] = (
                            packed.get("tpmsPressure"),
                            packed.get("tpmsSoftWarning"),
                            packed.get("tpmsHardWarning"),
                        )
                        frame = hs.pack_frame(packed)
                        if len(frame) != 76:
                            errs.append(f"封包長度 {len(frame)}≠76")
                        # ② round-trip：注入嘅值要真係落到位表嗰段 bit。
                        #   校嘅係 **mux 之後**嘅 dict（TPMS 每幀被改寫，攞 mux 前
                        #   嗰份會假報錯）——呢度先係同真車「食到乀」嘅對帳點。
                        #   淨係校欄名唔夠：寫超量程（例：uiSpeed 300 喺 8-bit 欄）
                        #   會「默默截短」，場景以為注入咗、車機食到嘅係另一個數。
                        for k, v in packed.items():
                            if k == "timeStamp":
                                continue
                            bit, width, signed = hs.FIELDS[k]
                            mask = (1 << width) - 1
                            raw = hs.unpack_frame(frame, k)
                            got, want = raw & mask, int(v) & mask
                            if signed:
                                half = 1 << (width - 1)
                                if want & half: want -= (1 << width)
                                if got & half: got -= (1 << width)
                            if want != got:
                                errs.append(f"{k} round-trip 注入 {v}⇒食到 {raw}"
                                            f"（{width}-bit @ {bit}）")
                    except Exception as e:
                        errs.append(f"pack 失敗 {type(e).__name__}: {e}")
            except Exception as e:
                errs.append(f"generator 異常 {type(e).__name__}: {e}")
            _assert_tpms_seen(TPMS_CFG, tpms_seen, errs)
            total_states += n
            total_silent += n_silent
            if n == 0:
                errs.append("場景冇吐出任何狀態")
            if errs:
                failures.append((name, sorted(set(errs))))
    finally:
        globals()["time"] = real_time
        TPMS_CFG = None

    print(f"[selfcheck] scenarios={len(SCENARIOS)} states={total_states} "
          f"silent_ticks={total_silent} fields_known={len(hs.FIELDS)}")
    for name, errs in failures:
        print(f"  ✗ {name}: " + "; ".join(errs))
    if not failures:
        print("  ✓ 全部場景欄位／pack／TPMS mux 通過")
    return 1 if (failures or align_rc) else 0


def main():
    args = [a for a in sys.argv[1:]]
    if args and args[0] == "--selfcheck":
        sys.exit(selfcheck())
    if not args or args[0] in ("-h", "--list"):
        print("scenarios:", ", ".join(sorted(SCENARIOS)))
        print("usage: inject_scenarios.py <scenario> [port] | --selfcheck")
        print("       --selfcheck  連 tools/check_raw76_alignment.py 一齊跑")
        return
    name = args[0]
    port = args[1] if len(args) > 1 else PORT_DEFAULT
    if name not in SCENARIOS:
        print(f"unknown scenario {name!r}; see --list")
        sys.exit(2)
    # ⚠ LOOP 要喺開串口**之前**解析：舊次序下 `LOOP=abc` 會喺端口已開、reader 已起
    #     之後先抛 ValueError（traceback 穿線程）⇒ 錯誤口徑改做「未食串口即講明走人」。
    loop_raw = os.environ.get("LOOP", "1")
    try:
        loop = max(1, int(loop_raw))
    except ValueError:
        print(f"[inject] LOOP={loop_raw!r} 唔係整數 ⇒ 用 LOOP=<n>（n 係重複次數）")
        sys.exit(2)

    try:
        ser = serial.Serial(port, 115200, timeout=0.05)
    except serial.SerialException as e:
        print(f"[inject] 開唔到 {port}：{e}\n"
              f"         板未插／被 GUI 或燒錄佔住？先釋放個端口再跑。")
        sys.exit(3)
    # ⚠ RX 簿記改絕對計數：舊寫法把全部行留喺 list，但 rdiag 映像逐幀吐
    #   [FRAMESTAT]／[AG]／[BG] ＋ LOOP=n 長跑 ⇒ list 無上限累積（同上面
    #   64 KB buffer 嗰條「無上限累積」同一類問題）。收口只需要四粒數：
    #   總行數／[Tesla] 計數／最後一條 [Tesla]／有冇見過 Gear: ⇒ 唔使留全行。
    rx_seen = 0
    rx_tesla = 0
    rx_last_tesla = ""
    rx_saw_gear = False
    # §168／§170／§172／§179 demo 嘅判詞食 [CF]／[BG]／[AG]／[DISP] 行，而舊簿記只 tally [Tesla] ⇒
    #   「板一行取證都冇吐」（映像冇粒旗／取證面耳聾）同「跑完咗」喺收口一模一样。
    #   呢度落三粒數：邊粒 tag 有上線、各行幾多、最後一行實數（唔留全行＝照上面
    #   「無上限累積」嗰條口徑；板上 tag 40+，池住 32 粒已經食晒取證面嗰啲）。
    rx_tag_count = {}
    rx_tag_last = {}
    rx_tag_cap = 32
    # 讀線程死因：正常收工（finally 嗰邊 stop.set() 之後先 close）唔當故障。
    rx_reader_error = ""

    def reader():
        nonlocal rx_seen, rx_tesla, rx_last_tesla, rx_saw_gear, rx_reader_error
        buf = b""
        # ⚠ ser.read 要護住（同 V1 _read_loop 一口徑）：拔線瞬間 read 抛 SerialException，
        #   舊寫法成條線程靜死 ⇒ 板上嘢繼續吐但簿記停喺死前一刻，結尾 rx_seen=0 會被
        #   讀成「板冇講嘢」；而主迴圈仲喺 ser.write 嗰度照送。reader 收工，
        #   致命錯誤由主迴圈 write 嗰邊報（只准死一辺，判讀先對得住）。
        try:
            while not stop.is_set():
                chunk = ser.read(256)
                if not chunk:
                    continue
                buf += chunk
                if len(buf) > 65536:      # 同 V1 _read_loop 一口徑：無換行狂吐 byte 時護住記憶體
                    buf = buf[-1024:]
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    s = line.decode("utf-8", "replace").strip()
                    if s:
                        rx_seen += 1
                        tm = _EVID_TAG_HEAD_RE.match(s)
                        if tm and (tm.group(1) in rx_tag_count
                                   or len(rx_tag_count) < rx_tag_cap):
                            rx_tag_count[tm.group(1)] = \
                                rx_tag_count.get(tm.group(1), 0) + 1
                            rx_tag_last[tm.group(1)] = s
                        if s.startswith("[Tesla]"):
                            rx_tesla += 1
                            rx_last_tesla = s
                            if "Gear:" in s:
                                rx_saw_gear = True
                        print("  <", s)
        except Exception as e:
            # ⚠ 死因要留痕（照 V1 `reader_error` 同口徑）：write 路徑照得、read 路徑
            #   死咗（拔線瞬間 USB-CDC 常見）⇒ 主迴圈唔會抛，成簿記就凍喺死前一刻，
            #   結尾 `rx_seen=0` 會被讀做「板冇講嘢」呢條假紅。正常收工（finally 已
            #   stop.set() 先 close）唔當故障，唔准誤報。
            if not stop.is_set():
                rx_reader_error = repr(e)
            return

    stop = threading.Event()
    rt = threading.Thread(target=reader, daemon=True)
    rt.start()
    # §109 取證開關：`RESET=1` ⇒ 喺 reader 已經郁起之後**先**脈衝 RTS（EN），
    #   等於是「先掛住個耳、再㧬 reset」。用家個串口口徑（見 project memory
    #   bench-serial-rx-wedge）：单纯 open 端口**唔保證** reset，所以 boot 期
    #   print（`[CHGRING]`／`[TILES]`／`[UI] ...`）好多時掉咗——嗰啲係 USB-CDC
    #   未俾 host 接上時 TX buffer 溢出被丟（`setTxTimeoutMs(0)`），唔係冇執行。
    #   呢個開關令「只喺 init 印一次」嘅幾何行變成枱架可重現證據。
    if os.environ.get("RESET") == "1":
        # ⚠ 一定要先放低 DTR：pyserial open 時預設 DTR=RTS=True，若 DTR 有接落
        #   IO0（boot strap），RTS 脈衝會把芯片送進**燒錄模式**而唔係重啟 app ⇒
        #   boot 行一行都冇（實測踩過）。先 dtr=False 再脈衝 RTS（EN）先至真 reset。
        ser.dtr = False
        ser.rts = True
        time.sleep(0.2)
        ser.rts = False
        time.sleep(1.0)
        print("[inject] RESET=1 ⇒ 已脈衝 RTS（DTR 已放低），boot 行會入 log")

    # 枱架取證：LED 燈帶清除過期 NVS MAC 要「連續 4 次連線失敗」，每次俾 30 s 節流閘住
    #   ⇒ 單個 20 s 場景永遠唔夠一個週期。LOOP=n 把同一場景接連重跑 n 次（唔改場景本身）。
    gen = itertools.chain.from_iterable(SCENARIOS[name]() for _ in range(loop))
    tx = 0
    # ⚠ 呢度**唔准**把 tpms_cfg 提到迴圈之外：`TPMS_CFG` 係場景生成器喺迭代途中
    #   先至改寫嘅 module global（見各 seq 入面 `global TPMS_CFG`＋本檔 :694 註），
    #   起錨一次 ⇒ 場景換檔之後全部幀食舊 cfg（拆咗「每幀讀返」呢條約定）。
    t_next = time.monotonic()
    print(f"[inject] scenario={name} port={port} @10Hz")
    silent = 0
    try:
        while True:
            try:
                st = next(gen)
            except StopIteration:
                break
            # §168 偽狀態（`_hold`／`_cmd`）：**一幀 raw76 都唔准 pack**，因為雷達嘅料
            #   嚟自射頻順風車，而注入本身會令車況鏈 link 常駐 ⇒ 掃描窗永遠俾拒
            #   （`refuse` 爬、`alive=0`）⇒「粒冇出現」會睇落同「渲染壞咗」一模一樣。
            #   所以呢度只照 10 Hz 節拍瞓，等場自己跑；`_cmd` 先係唯一會寫落串口嘅嘢
            #   （`~BLE` dump／`~BLE=burst` 都係 debug 行，唔係車況幀）。
            if "_hold" in st:
                cmd = st.get("_cmd")
                if cmd:
                    ser.write((cmd.strip() + "\n").encode())
                    print(f"[inject] cmd→ {cmd.strip()}")
                for _ in range(int(st["_hold"])):
                    t_next += 0.1
                    dt = t_next - time.monotonic()
                    if dt > 0:
                        time.sleep(dt)
                    else:
                        t_next = time.monotonic()
                    silent += 1
                continue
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
    except serial.SerialException as e:
        # 拔線／端口死：舊寫法只 catch KeyboardInterrupt ⇒ SerialException 着地
        #   traceback 穿 main（finally 照行、端口照放，但用家見到嘅係堆疊唔係判詞）
        print(f"[inject] 串口斷咗：{e}（已送 tx={tx}，場景中止）")
    finally:
        stop.set()
        time.sleep(0.1)
        ser.close()
    print(f"[done] tx_frames={tx} silent_ticks={silent} rx_lines={rx_seen} "
          f"[Tesla] lines={rx_tesla}")
    if rx_reader_error:
        # 取證面中途死：上面嘅 rx_lines 係死前一刻嘅數，唔代表成場板冇講嘢
        print(f"  ⚠ 讀線程意外退出（{rx_reader_error}）⇒ rx_lines={rx_seen} 只計到死前，"
              f"唔准讀做「板冇講嘢」")
    # 取證面簿記：逐粒 tag 有冇上線＋最後一行實數。判詞食嘅 tag 一條都冇 ⇒ 呢場根本
    #   量唔到（映像冇粒旗／板未吐），唔准同「跑完咗、用家仲未睇」混做一樣。
    if rx_tag_count:
        print("  tags:", " ".join(f"{t}={rx_tag_count[t]}"
                                  for t in sorted(rx_tag_count)))
    for tg in DEMO_EVID_TAGS.get(name, ()):
        last = rx_tag_last.get(tg)
        if last:
            print(f"  last [{tg}]:", last)
        elif not rx_reader_error:
            print(f"  ⚠ 全場冇讀到 [{tg}] 行 ⇒ {name} 嗰格判詞冇板數"
                  f"（要 -charge-field／-blegalaxy／-gyro 嗰啲旗先至會吐）")
    if rx_last_tesla:
        print("  last:", rx_last_tesla)
        if not rx_saw_gear:
            print("  ⚠ 無 Gear: 欄 — diag 格式可能變咗，檢查 TeslaSerial print")


if __name__ == "__main__":
    main()
