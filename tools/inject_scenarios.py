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
    return 8192 + int(round(float(deg) * 10.0))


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
    hsv=…`（有連燈帶先有呢行）。末檔留 3 s 全清 ⇒ 燈帶返回 idle。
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
# §149 G-Force 台階（CyberStarfield 唯一合法消費者；要 `pio run -e …-cs` 嘅映像先測到）
#   口徑照 `src/CyberStarfield.h:125`：raw76 `accelLongitudinal/accelLateral` 係 int8 tic，
#   固件 Q8 = raw·128/15 ⇒ **raw 30 ≡ 1.00 G（lon=256）**、`CS_G_CEIL_Q8 768` ≡ raw ±90（±3 G）。
#   ⇒ 每檔嘅預期 `[CS]` 數字（判詞靠數字唔靠眼）：
#     raw=0→lon=0｜+15→128｜+30→256｜+60→512｜+90→768｜+127→**768（鉗位，唔准 1083）**
#     −30→−256（另外觸發 `CS_BRAKE_HOLD_MS 500` 紅/琥珀保持窗）｜−127→−768
#     橫向同式：lat=raw·128/15。
#   ⚠ 前提全部係「構造上唔會錯」嘅閘，漏一條就係假「冇反應」：
#     · 檔位必須 **D**（`CyberStarfield.cpp:157 want_on = (gear=='D')`；P/N/R ⇒ level 归零、
#       `:180` 直接 return，兩粒 G slider 乜都唔會發生）；
#     · 入場要 ~2 s 淡入（`CS_FADE_STEP_PER_S 8`／`CS_LEVELS 16`）⇒ hold 2.5 s 先攞到穩態；
#     · default env 冇 `-DHUD_CYBERSTAR=1` ⇒ 粒場根本唔喺映像入面（度砌都唔會郁）。
#   尾檔 deliberately 落 P：測 §152 self-erase（`act=0` 之後面板唔准留殘影）。
#   ⚠ 尾檔 gear P **一定要連車速歸零**：固件仲裁「P＋車速>0 ⇒ 修正做 D」
#     （`TeslaSerial::ingestRaw76` 檔位段 `OVR-SPEED` 分支；行號會漂移，用分支名做錨，
#     GUI 顯示端同一句提示見 `hud_simulator.py` fw_view 嘅 gear 欄）——
#     本次第一次跑就中咗呢個坑：送 P＋40 km/h ⇒ 板仍然當 D，`lvl` 釘住 16 唔退場，
#     睇落似「self-erase 壞咗」，其實係場景構造錯。
# ============================================================================
def _cs_expect_q8(raw):
    """固件 Q8 預期值：raw·128/15 後照 CS_G_CEIL_Q8 鉗位（本檔檔頭口徑：+127 tic ⇒
    768，唔准印 1083）。⚠ 常數唔喺呢度抄第三份手：全部食 hud_simulator_v2 嗰份鏡像
    （CS_ACCEL_NUM_Q8／CS_ACCEL_DEN／CS_G_CEIL_Q8），鏡像⇄固件由 selfcheck 閘 ⑧
    `cs_mirror_vs_firmware()` 逐格對帳；cdiv 保 C 向零截斷（int 除同佢一致）。"""
    return hv.clampi(hv.cdiv(int(raw) * hv.CS_ACCEL_NUM_Q8, hv.CS_ACCEL_DEN),
                     -hv.CS_G_CEIL_Q8, hv.CS_G_CEIL_Q8)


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
              f"預期 lon={_cs_expect_q8(lon)}(固件鉗±768) lat={_cs_expect_q8(lat)}")
        st = base(gear=gear, uiSpeed=spd, steeringAngle=8192,
                  accelLongitudinal=lon, accelLateral=lat)
        # 淡出要 2 s（CS_LEVELS 16 ÷ CS_FADE_STEP_PER_S 8）⇒ 退場檔多畀 2 秒先攞到 lvl=0
        t_end = time.monotonic() + hold + (2.0 if gear == 1 else 0.0)
        while time.monotonic() < t_end:
            yield st


def _cs_expect_158(spd, lon=0, lat=0, frames=60, dt=100):
    """§158／§159 目測判詞嘅**預期值**：直接跑 tools/hud_simulator_v2.py 嘅 `CsGPMirror`
    （鏡像 ⇄ 固件常數由 selfcheck 閘 ⑧ 逐格對帳），呢度唔准再抄一份數字進文案。
    回 (sf px, ext 桶, |vy| px/s, shear px/px, hot, vy px/s 帶號)；sf 係「深度 1.0 時嘅
    丝長 px」，逐粒再乘 dq（0.5..2.5×）⇒ 面板睇落嘅長短係一個散布，唔係呢個單值。
    ⚠ §159 加咗 `vy`（帶號）：判詞②「粒子行 G 嘅反方向」唔係目測『郁緊』答到嘅嘢——
      落煞必須讀到 **vy<0＝向上掃**，舊版得 flow 一條大小，構造上分唔開「慢落嚟」定「反轉」。"""
    m = hv.CsGPMirror()
    m.level = hv.CS_LEVELS          # 跳過 2 s 淡入窗（本函數只答「穩定態」形態）
    for _ in range(frames):
        m.update(spd, "D", lon, lat, dt)
    return (m.len_px, m.len_px // hv.CS_LEN_EXT_STEP, round(m.flow, 1),
            round(m.shear_q8 / 256.0, 3), m.hot, round(m.vy, 1))


def _s158_starfield_demo_seq():
    """§158 平行剪切場**目測演示**（只枱架，判詞＝用家對屏講嘢；串口行只係旁證）。
    同 `g_force_steps` 嘅分別：嗰條係**訊號對帳台階**（逐檔验 lon=/lat=/sf= 數值），
    本條係**視覺行程**，逐格答一條「呢次改動到底分唔分得開」嘅賬。

    ⚠ 必須 -cs 映像（default env 冇 HUD_CYBERSTAR ⇒ 粒場唔編譯）。
    ⚠ 除 ①／②（v≤15 有光毯）外，全程 speed > 15 ⇒ `show_fsd` 閘門閉，屏上只剩
      星場，先至分得到「丝長／流速」係咪真係郁。

    §159 四條口徑分工（呢段先係本演示嘅判詞骨架，舊 §157 文案已連徑向模型一齊作廢）：
      · 車速 ＋ |縱 G| → **流速大小** |vy|（§172 起 100→406 px/s 嗰條照守，加敏之後加多一截）；
      · 縱 G **符號**  → **流速方向**（加速＝向下掃、落煞／回收＝成場**向上**掃＝用家判詞②
        「粒子應該係 G force 嘅反方向移動」；旧版只識「拖慢」，方向構造上永遠向同一邊）；
      · 合矢量 |G|     → **丝長** sf px（0 G ⇒ 圓點，唔准有速度加性底）。⚠ §159 起食嘅唔再
        係 |縱 G| 而係 max+min/4 ⇒ **純橫向都有丝**（判詞③「20–30 km/h 轉彎冇反應」就收喺度）；
      · 橫 G           → **剪切**（一粒 shear 食兩件事：丝條斜度 ＋ 成場 X 橫漂，同源唔准分開調）。
    ⇒ 舊版「一張放射圖案跟住消失點平移」嘅根源就係呢三條被速度混埋一齊；
      演示入面每一格只郁一條，用家先至答到「郁嘅係邊樣」。
    預期值一律由 `_cs_expect_158()` 現算現印（`[cs158]` 行），唔准喺文案抄死。

    ⚠ 未收口（要枱架目測，唔准當已證，三條全部有掣、唔准靠改幾何答）：
      · **色**：CS_HOT_MIN_Q8=16（§159 由 32 落低）⇒ 0.0625 G（≈+2 tic）就成場轉紅，而家
        食嘅係**合矢量** ⇒ 純橫向都會計數。②／③／⑦b 三格就係呢檔——
        用家覺得「城市慢加速都紅晒」 ⇒ 只准郁 CS_HOT_MIN_Q8（抬返上 ≈0.3 G）或
        CS_HOT_ON_POS_G=0（退回 §148「只有回收先紅」），唔准順手改丝長；
      · **流速刻度／方向**：CS_FLOW_K_Q8／CS_FLOW_G_SHIFT／CS_ACCEL_LON_SIGN ⇒ 判「快啲夠唔夠」
        同「落煞係咪真係向上」，②／⑥ 兩格係主判詞格；⚠ raw76 縱向符號（CS_ACCEL_LON_SIGN）
        未同實車對過 ⇒ 板上一旦見到「油門向下、煞車都向下」就係呢粒符號錯，唔准改物理式；
      · **剪切符號／斜率**：CS_LAT_SIGN（§159 出廠 −1）／CS_TILT_K（90→140）⇒ ⑦／⑦b 判
        「往邊邊倒、倒得夠唔夠、橫漂有冇跟手」，符號改唔到串口 ⇒ 一定要重燒先答得到。
    """
    def step(sec, spd, lon=0, lat=0, label=""):
        sf, ext, flow, shear, hot, vy = _cs_expect_158(spd, lon, lat)
        print(f"[cs158] {label}: gear=D v={spd} rl={lon:+4d} rr={lat:+4d}  "
              f"預期 lon={_cs_expect_q8(lon)}(固件鉗±768) lat={_cs_expect_q8(lat)}  "
              f"sf={sf}px ext={ext} |vy|={flow}px/s vy={vy:+.1f}px/s"
              f"({'↓向下' if vy >= 0 else '↑向上＝G 反方向'}) shear={shear:+.3f}px/px "
              f"色={'熱(紅雨)' if hot else '青'}")
        st = base(gear=4, uiSpeed=spd, steeringAngle=8192,
                  accelLongitudinal=lon, accelLateral=lat)
        t_end = time.monotonic() + sec
        while time.monotonic() < t_end:
            yield st

    # ① 淡入＋極慢爬行（v=8、G=0）⇒ 全場**圓點**慢慢向下飄（sf=0）
    #    呢格係「0 G 唔准拉丝」嘅基線：旧 §157 喺呢度已經拉丝 22 px，正正係用家
    #    「固定放射圖案」判詞嘅第一塊證據。§159 加敏之後呢條基線**冇動**：
    #    兩欄 G 全 0 ⇒ 合矢量照舊 0 ⇒ 圓點場（判據：呢格永遠唔准食熱表）。
    yield from step(4.0, 8, label="① 淡入 圓點基線 v=8 rl=0")
    # ② 城市 0→60 緩速（14 s，rl=+4 全程）：用家 2026-10-19 判詞「城市中 0–60 都會
    #    緩速～想見到更好嘅效果」嗰個工況本體。§159 嘅答案照唔係「丝越長」——
    #    sf 恆 7 px（+4 tic 食低段 CS_LEN_K1 60），**郁嘅係流速**（106.6→228.8 px/s，
    #    由車速爬＋|G| 恒正加成）；判詞＝用家睇到「越跑越快」而唔係「越拉越長」。
    t0 = time.monotonic()
    sf4, _e4, f_lo, _s4, hot4, _v4 = _cs_expect_158(0, 4)
    _sf4b, _e4b, f_hi, _s4b, _h4b, _v4b = _cs_expect_158(60, 4)
    print(f"[cs158] ② city 0→60 in 14 s (rl=+4 tic ≈0.13G)：sf 恆 {sf4} px"
          f"（+4 tic 食低段 CS_LEN_K1）｜flow {f_lo}→{f_hi} px/s 只由車速爬"
          f"{'｜色=熱' if hot4 else ''} ⇒ 呢段判「有冇越跑越快」，唔判丝長")
    while time.monotonic() - t0 < 14.0:
        spd = int(60 * (time.monotonic() - t0) / 14.0)
        yield base(gear=4, uiSpeed=min(60, spd), steeringAngle=8192,
                   accelLongitudinal=4, accelLateral=0)
    # ③ 城市 tip-in（紅綠燈一踩）：rl=+8＝0.27 G ⇒ sf 由 7 跳到 15 px（轉折點 CS_LEN_KNEE
    #    附近，低段斜率食到），呢档先係「右腳有反應」嘅主判詞段
    yield from step(4.0, 30, lon=8, label="③ 城市 tip-in v=30 rl=+8")
    # ④ 實車加速真值（Raw76Codec 一日樣本 ≈+25 tic＝0.83 G）⇒ sf 21 px
    yield from step(5.0, 40, lon=25, label="④ 實車全油門 tic +25")
    # ⑤ 用家參考圖嗰一檔：160 km/h @ +1.35 G（rl=+41）⇒ sf 27 px（近粒 67 px）
    #    ＋ flow 682 px/s ＋ 熱表 ⇒ 「紅雨」；呢格就係 §158 嘅目標圖本身
    yield from step(5.0, 160, lon=41, label="⑤ 參考圖档 v=160 rl=+41(1.35G)")
    # ⑥ 實車回收真值（≈−19 tic）⇒ sf 食合矢量 = 19 px、色熱、**成場向上掃**（vy<0）
    #    ⇒ 呢格先係 §159 判詞② 嘅主判詞格：同 ⑤「又長又快向下」相比，呢度「又長又**反**向」；
    #    ⚠ 如果板上睇落 ⑥ 仍然向下掃 ⇒ 唔係物理錯，係 raw76 縱向符號（CS_ACCEL_LON_SIGN）
    #      未對過 ⇒ 郁呢一粒，唔准改式。
    yield from step(5.0, 40, lon=-19, label="⑥ 實車回收 tic -19（判詞②）")
    # ⑦ 橫向真值（+17 tic）連縱向（+25）：斜度 −0.309 px/px＝17.1°、sf 22 px（合矢量）
    #    ⚠ 必須同正 rl 一齊送（sf=0 時全場圓點，剪切構造上睇唔到）
    yield from step(5.0, 40, lon=25, lat=17, label="⑦ 彎道剪切 v=40 rl=+25 rr=+17")
    # ⑦b 用家判詞③ 正檔：**25 km/h 淨橫向**（rl=0、rr=+4 tic ≈0.13 G，即日常轉彎嘅量級）。
    #     §158 喺呢度 sf=0（丝長食唔到橫向）＋門檻 0.125 G 先至「完全睇唔到任何效果」；
    #     §159 三條槓桿一齊落：sf 7 px（合矢量）＋ shear −18/256（斜度＋橫漂）＋ 熱表。
    #     ⇒ 呢格冇任何縱向輸入，屏上有冇嘢郁就係判詞③ 嘅答案，唔准用 ⑦ 代答（⑦ 有 rl）。
    yield from step(5.0, 25, lat=4, label="⑦b 城市彎道 v=25 rl=0 rr=+4(0.13G)（判詞③）")
    # ⑧ 退 P ⇒ self-erase（判词＝面板全黑：`lvl=0 rows=0 px=0`）
    print("[cs158] ⑧ exit -> P (self-erase)：預期 lvl→0 rows=0 px=0")
    st = base(gear=1, uiSpeed=0, steeringAngle=8192)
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
                       steeringAngle=8192, tempIdx=idx,
                       temperature=(TEMP_IN_RAW if idx == 0 else TEMP_OUT_RAW))
            i += 1
    print("[sweep] 完：格 ②（CONNECTING 冇綠框）唔喺呢度判 ⇒ "
          "`bash tools/bench_reset.sh` 重開一次用家目視")



# ============================================================================
# §168 星系雷達演示（圓粒三帶＋呼吸＋掃描扇＋脈衝）：本條劇本嘅主角係「**唔注入**」
#   ⚠ 呢條同全部 raw76 劇本都唔同：注入**會餓死**雷達。口徑見 §168 枱架第一輪實測
#     ——raw76 一到，車況鏈 link 常駐 ⇒ `requestObservedScanWindow` 永遠被拒
#     （`refuse` 一直爬）、射頻俾連線 scan 佔實 ⇒ 雷達食唔到順風車 ⇒ `alive=0`、
#     `tier=0/0/0`。嗰一格喺板上睇落同「渲染壞咗」一模一樣，但錯嘅係劇本，唔係板。
#     ⇒ 粒子格一律 `{"_hold": N}`（一幀都唔送，等車況鏈自己重連掃描餵料）；
#        只有**檔位切換格**先至真係注入（要板食到 D／P 先改到檔）。
#   ⚠ 必須 -blegalaxy／-bgalaxy-rdiag 映像（`HUD_BLEGALAXY=1`，否則成粒場唔編譯）；
#     ③／⑥ 兩格要 -cs（`HUD_CYBERSTAR=1`）先分得到「P 檔場清咗、D 檔星場接手」。
#   預期值一律由 `_bg_consts_168()` 喺**固件頭**現讀現算（同 `_cs_expect_q8` 食鏡像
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
          f"中心 {c['BG_SCREEN'] // 2}）；場每幀單邊落筆 ≈{field1}（擦＋畫＝{field1 * 2}）")

    # ① 主角格：P 檔＋**唔注入** ⇒ 順風車食料，睇圓粒三帶＋呼吸＋掃描扇同台
    yield phase(22, "① P 檔 ambient（唔注入，雷達靠車況鏈重連掃描餵料）",
                f"alive>0、vis>0、`tier=近/中/外` 三檔都有數（上一輪枱架實測 ≈1-2/10-11/8-10）；"
                f"掃描扇前緣最亮、背後 {c['BG_SWEEP_LEVELS']} 級遞暗；"
                f"逐粒大細喺 ±1 px 呼吸（相位＝幀時基＋節點 id 哈希 ⇒ 成屏唔准同步閃）；"
                f"串口旁證（上一輪實測）：plots≈8.5k、rows≈390、push/s≈20、"
                f"render p50≈40 ms")

    # ② 脈衝插隊 ×2（同場同台：證掃描線唔會啃走粒子、粒子永遠壓喺扇上）
    yield {"_cmd": "~BLE", "_hold": 2}
    yield {"_cmd": "~BLE=burst", "_hold": int(6 * TICK)}
    yield {"_cmd": "~BLE=burst", "_hold": int(7 * TICK)}
    sweep_s = ((c["BG_R_OUT"] - 1) - c["BG_R_DATA_MIN"]) / c["BG_BURST_SPEED_PX_S"]
    print(f"[bg168] ② 脈衝插隊 ×2（相隔 6 s，期間照唔注入；自動週期 "
          f"{c['BG_BURST_PERIOD_MS']} ms ⇒ 就算唔落 cmd 每 5 s 都照樣有一波）")
    print(f"[bg168]   預期：burst=1、r 由 {c['BG_R_DATA_MIN']}→{c['BG_R_OUT'] - 1} px"
          f"（{c['BG_BURST_SPEED_PX_S']} px/s ⇒ 成場掃一圈 ≈{sweep_s:.2f} s）、"
          f"掃到嘅粒閃白＋腫一格（激發窗 {c['BG_EXCITE_HOLD_MS']} ms，前緣 blip 共用）；"
          f"plots 峰 ≈10k、pb=0/1；扇色同粒子色零重疊 ⇒ 冇互相擦走")

    # ③ 退 P：self-erase 主判詞格（要真注入，板先至食到 D 檔）
    print("[bg168] ③ 切 D 檔（注入 raw76 gear=D）")
    print("[bg168]   預期：plots=0、pend=0、push/prows **凍住**（最後一筆包含待擦場像素）"
          "⇒ 面板冇一圈青痕、冇缺角圓盤；接手嘅係 D 檔星場（要 -cs 映像）")
    for _ in range(int(10 * TICK)):
        yield base(gear=4, uiSpeed=8, steeringAngle=8192)

    # ④ 對照格：P 檔但**連住車** ⇒ 雷達構造上食唔到料，場照轉
    print("[bg168] ④ 切返 P（繼續注入 ⇒ link 常駐，射頻俾連線 scan 佔實）")
    print(f"[bg168]   預期：alive=0、vis=0、`tier=0/0/0`（呢格係「冇料」唔係「渲染壞」，"
          f"判詞要同 ① 對住睇）；掃描場照轉：plots≈{field1 * 2}（擦＋畫兩遍）、"
          f"rows≈341-396、push/s≈20 ⇒ 呢格答「場每幀幾多成本、同粒子有冇関係」")
    for _ in range(int(12 * TICK)):
        yield base(gear=1, uiSpeed=0, steeringAngle=8192)

    # ⑤ 放返開：順風車重新餵到 ⇒ 證 ④ 嗰格空嘅係料唔係碼
    yield phase(18, "⑤ 停注入（返順風車，粒子返嚟）",
                "`ing=` 由呢一刻繼續爬、alive 重新>0、`tier=` 又有數"
                "⇒ ④ 嗰格嘅 0/0/0 就係「冇料」嘅實證，唔係渲染壞")
    yield {"_cmd": "~BLE", "_hold": 2}

    # ⑥ 收尾：再一次退 P 清場（用家最後一眼要係純黑幕＋無残影）
    print("[bg168] ⑥ 收尾：再切 D 檔清場（self-erase 第二證）")
    print("[bg168]   預期：同 ③——plots=0、push 凍住；面板得返 D 檔版面")
    for _ in range(int(8 * TICK)):
        yield base(gear=4, uiSpeed=8, steeringAngle=8192)
    r45 = _bg_r_at_dbm(c, -45)
    r65 = _bg_r_at_dbm(c, -65)
    print(f"[bg168] 完：未收口兩條要用家答——(a) 近場帶要把手機貼到板先至見到 "
          f"{c['BG_RAD_NEAR']} px 半徑嗰粒（枱架 ambient 全部弱訊號，中距帶先係主角）；"
          f"(b) 分帶界 {c['BG_TIER_NEAR_R']}/{c['BG_TIER_MID_R']} px（{dbm_n}/{dbm_m} dBm）"
          f"vs 參考圖 −45/−65 dBm（換算 {r45}/{r65} px）未拍板；收緊 ⇒ 枱架多數粒跌返外圍帶")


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
    # ---- §149 G-Force 台階（**必須 -cs 映像**：default env 冇 HUD_CYBERSTAR ⇒ 粒場唔編譯）
    #   判詞＝每檔 `[CS] lon=/lat=/lvl=/act=/rl=/rr=` 對帳 raw·128/15（±768 鉗位）
    "g_force_steps":   lambda: _s149_g_steps_seq(),
    # ---- §158 星場目測演示（**必須 -cs 映像**）：圓點基線→城市 0–60 流速→城市 tip-in→
    #   實車全油門→參考圖档(160km/h@1.35G)→實車回收→彎道剪切→退 P。判詞＝用家對屏講嘢；
    #   串口 `[CS] sf=/ext=/rows=/px=` 只係旁證（§158 起 sf= 就係**深度 1.0 嘅丝長 px**、
    #   ext= 係 sf/CS_LEN_EXT_STEP(12) 嘅取證桶；呢兩格由 `_cs_expect_158()` 現算印出）。
    "starfield_demo":  lambda: _s158_starfield_demo_seq(),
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
    # ---- LED 仲裁碰撞（AEB>硬煞>BSM>門>轉向>雙閃>AP>充電 逐格壓對家）
    "led_arb":         lambda: _led_arb_seq(),
    # ---- 亮度模式四段（§93）：預測 [DISP] 四條：200 → 75(dm=1) → 75(headlight=1) → 254
    "bright_mode":     lambda: _bright_mode_seq(),
    # ---- 位對位探針：`lightSwitch`(bit196,3) 同 `lightingState`(bit192,4) 相鄰，
    #   把兩欄拆開逐段送（腳本送咩，[DISP] 就要讀到咩）。
    "lights_probe":    lambda: _lights_probe_seq(),
    # ---- 檔位/字級
    "gear_P":          lambda: iter([base(gear=1, uiSpeed=0)] * 200),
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
    簿記話跑完咗」＝最難睇嘅假綠。呢度一次過校三樣：
      ① 固件頭常數全部讀到（正則漂咗 ⇒ 判詞變錯數）；
      ② 偽狀態結構喺度（≥150 tick 靜默／`~BLE` dump／`~BLE=burst`／至少一格 D 檔注入）；
      ③ 幾何排序講得通（三帶半徑同分帶界必須 monotone 且落喺場環帶內）。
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
      ⑧ CyberStarfield **鏡像常數**閘（`_cs_expect_q8`／淡入退場時間所食的 CS_* 全部
         委托 V2 嗰份 `cs_mirror_vs_firmware()` 對帳 `CyberStarfield.h`，唔喺呢度重寫正則）；
      ⑨ §168 雷達演示**偽狀態＋固件常數**閘（`_bg_demo_gate()`：正則讀 `BleGalaxyRadar.h`
         嘅三帶／掃描場常數全部食到，同 `radar_demo` 真係有靜默格＋`~BLE`／`~BLE=burst`
         ＋D 檔注入格——見落講明：呢條劇本嘅主角係「唔注入」，偽狀態接錯線就係假綠）。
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
        got = int(raw) - 8192
        dec = (got + 5) // 10 if got >= 0 else -((-got + 5) // 10)   # 同 codec 舵角段 `(raw−8192)` 後 `/10.0f`＋lroundf（行號會漂移，用算式做錨）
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
    # ⑧ CS 鏡像常數閘：本檔 `_cs_expect_q8` 嘅 128/15/±768 同 `_cs_expect_158` 嘅整套
    #   §158 形態預期（sf／flow／shear／hot）全部食 V2 嗰份鏡像 ⇒ 鏡像漂咗，
    #   [g149]/[cs158] 印出嘅「預期」就係錯判詞。
    #   檢查本身只委托 `cs_mirror_vs_firmware()`（同一條式唔准抄第三份正則，照閘 ⑦ 口徑）。
    #   ⚠ 覆蓋下限 30（§158 實算 compared=37）：正則失效／檔頭改結構 ⇒ 共同欄跌穿就報，
    #     唔准等到低至 24 先覺（旧下限係徑向模型嗰陣嘅格子數）。
    cs_n, cs_bad, cs_orphan = hv.cs_mirror_vs_firmware()
    cs_errs = []
    if cs_bad:
        cs_errs.append(f"鏡像⇄固件常數唔啱 {cs_bad[:4]}")
    if cs_n < 30:
        cs_errs.append(f"對帳覆蓋空轉 compared={cs_n}（正則失效／檔頭改結構 ⇒ 假 OK）")
    if cs_orphan:
        cs_errs.append(f"鏡像有／固件冇嘅殭屍欄 {cs_orphan[:6]}")
    if cs_errs:
        failures.append(("CS 鏡像常數", cs_errs))
    # ⑨ 雷達演示口徑閘：`radar_demo` 嘅全部預期數字食 `_bg_consts_168()`（正則讀固件頭），
    #   而呢條劇本嘅主角係「**唔注入**」嘅 `_hold` 偽狀態 ⇒ 偽狀態萬一唔俾 main() 認得，
    #   板就成場乜都冇發生而簿記照睇落「跑完咗」。呢條閘一次過校三樣：常數讀到／
    #   偽狀態結構喺度（靜默格＋`~BLE` dump＋`~BLE=burst`＋檔位切換格）、幾何排序講得通。
    bg_errs = _bg_demo_gate()
    if bg_errs:
        failures.append(("雷達演示口徑", bg_errs))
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
    #   [FRAMESTAT]／[CS]／[BG] ＋ LOOP=n 長跑 ⇒ list 無上限累積（同上面
    #   64 KB buffer 嗰條「無上限累積」同一類問題）。收口只需要四粒數：
    #   總行數／[Tesla] 計數／最後一條 [Tesla]／有冇見過 Gear: ⇒ 唔使留全行。
    rx_seen = 0
    rx_tesla = 0
    rx_last_tesla = ""
    rx_saw_gear = False

    def reader():
        nonlocal rx_seen, rx_tesla, rx_last_tesla, rx_saw_gear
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
                        if s.startswith("[Tesla]"):
                            rx_tesla += 1
                            rx_last_tesla = s
                            if "Gear:" in s:
                                rx_saw_gear = True
                        print("  <", s)
        except Exception:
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
    if rx_last_tesla:
        print("  last:", rx_last_tesla)
        if not rx_saw_gear:
            print("  ⚠ 無 Gear: 欄 — diag 格式可能變咗，檢查 TeslaSerial print")


if __name__ == "__main__":
    main()
