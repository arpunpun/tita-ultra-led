#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
§85 tools/inject_scenarios.py — 腳本化場景注入（唔使開 GUI 逐個拖 slider）。

用法：
    python3 tools/inject_scenarios.py <scenario> [port] [seconds]
    scenario ∈ 見 SCENARIOS（跑完列全部）

每个場景以 10 Hz 推送 A5A55A＋76B raw76 幀（timeStamp  realtime 遞增，過韌體單調閘），
並印回讀到嘅 `[Tesla] ...`  diag 行，供實機目視＋串口對帳兩用。
底層 pack/mux 一律复用 hud_simulator（位表由 Raw76Codec.cpp 自動解析，唔抄寫）。
⚠ §91④：信封第三粒同位 byte `0x5A` 由這輪先真正落地（舊韌體只認兩粒 A5 ⇒ 漏一粒
  byte 就成幀欄位移位一格，即 §5.8「欄位竄入」根因）。工具＋映像要同一批：
  `--selfcheck` 嘅 ⑥ 信封閘會點名源碼／ENVELOPE 有冇漂移。
"""
import sys, time, threading, random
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


# ============================================================================
# ★ §86⑤（2026-10-09 取證）：raw76 嘅 `steeringAngle` 欄係 **0.1°/tic**，中心 8192
#   （src/Raw76Codec.cpp:43 `X(steeringAngle,137,14,false)` ＋ :195 `raw−8192`
#     ＋ :367 再 `/10` 才变成度）。所以：
#       raw 8192±360  ⇒  韌體睇到嘅係 **±36°**，唔係 ±360°！
#   本檔（同 GUI）過去所有「±360 lock-to-lock 掃描」其實只得 10% 行程，而
#   `updateFsdGeometry` 嘅 clamp／K 分母係 ±360°（§82e-2 實車取證）⇒ 光毯彎度
#   `K = (36/360)×55° = 5.5°`，喺圓屏上幾乎睇唔出弧度 —— 呢個先係用家講
#   「光毯在 python 都只係可以做到 ±360，試吾到車上的效果」嘅**真正原因**，
#   唔係渲染能力問題。故一律改經 `steer(deg)`，唔准再手寫 `8192 + 度數`。
# ============================================================================
def steer(deg):
    """角度（度，正=右）→ raw76 `steeringAngle` 欄值（0.1°/tic、中心 8192）。"""
    return 8192 + int(round(float(deg) * 10.0))


def sweep_state(sec=12, gear=4, speed=8):
    """回傳 generator：舵角 -360→+360 平滑往返（每幀 +12°，10Hz ⇒ 120°/s）。
    speed 預設 8（唔係 45）：D 檔 show_fsd 閘門 `speed <= 15`，預設若係 45，
    漏傳 speed 嘅 D 檔呼叫又會靜測緊空氣（見 SCENARIOS §86⑤ BUG FIX 註）。"""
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
    """§86（用家回報「倒車時會 hang 機」）：重現倒車嘅**真實載荷組合**——
      · R 檔 ⇒ 光毯常駐（show_fsd 閘門对 R 唔設車速上限）
      · 車速喺 0..8 km/h 逐幀跳 ⇒ 主速數（§85② 升咗 uni_270）近乎每幀都變
      · 舵角慢掃 ±120°＋±3° 抖動 ⇒ 相鄰幀峰對峰 6°，跨過 §86① 嘅 3° 噪音閘
      ⇒ 光毯每拍都重算幾何（呢條就係「最惡載荷」：實車慢扭＋抖動）
      · 大燈著＋同側 BSM ⇒ 再加紅漸變帶 invalidate
    舊 carpet_sweep_r 掃 120°/s 太快、對節拍嚟講等於「每 3 拍先跨一度」，反而測唔出
    實車「慢扭＋抖動」先係最惡嘅載荷 ⇒ 呢條先係 hang 嘅重現場景。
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
    """§86⑤ 噪音閘對測之一：R 檔＋恆速 4 km/h，舵角喺中心（0°）附近只擺 ±1°。
    抖動係**有界隨機行**（每幀位移 ≤1°、幅度 ≤1° ⇒ 相鄰幀峰對峰 ≤2°），近似
    實車方向盤嘅高頻微抖。固件舵角死區 §86① 由 1° 收到 3° 之後，呢 12 秒
    （10Hz ≈ 120 幀）光毯重繪次數必須係 **0** —— 校對方法係串口 `[FSD86] cb=…`
    行，唔係目視。
    ⚠ 幅度揀 ±1° 而唔係 ±2° 嘅理由：死區比嘅係**相鄰兩幀嘅峰對峰**，±2° 有界行
      最壞可以一幀跳 4°（−2→+2），已經跨過 3° 閘 ⇒ 條測試會自我打face。
    ⚠ 實車如果<[FSD86] cb> 唔趨零，即實測抖動峰對峰 >3° ⇒ 收語義唔係「調大死區」
      就算，要睇住「死區大過實際轉彎速率／拍數」嘅取捨（見 §86① 註）。
    """
    rnd = random.Random(0x8192)
    t0 = time.monotonic()
    off = 0
    while time.monotonic() - t0 < sec:
        off = max(-1, min(1, off + rnd.choice((-1, 0, 1))))
        yield base(gear=2, uiSpeed=4, steeringAngle=steer(off))


def _carpet_slowturn_d_seq(sec=24.0):
    """§86⑤ 噪音閘對測之二（counter-test）：D 檔 speed=8（過 `<= 15` 閘門，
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


def _p_layout_seq(sec=20.0, charge=False):
    """§87（2026-10-09，用家實拍 P 檔「UI 好多重疊」）：把**嗰一屏**做成一個指令可
    重放嘅回歸場景，唔使開 GUI 逐個拖 slider。

    對齊實拍：gear=P、SOC 95（uSOE 7-bit 原值）、uiRange=380 ⇒ 解碼 612 km
    （`uiRangeRaw × 1.609344`，見 Raw76Codec.cpp:323）、四輪 36 PSI。
    ⚠ 胎壓 raw 一定要用 **100**（2.500 bar ⇒ 36 PSI），唔准改 99：`tpms_low` 門檻係
      `car.tpms[i] < 2.5f`（NaviUI.cpp:2690），99 ⇒ 2.475 bar 會踩中「無氣」分級 ⇒
      膠囊轉紅 500ms 呼吸，同張相嗰個「暗膠囊常態讀數」唔係同一版面，目視會誤判。

    點解要再加一條（而唔係直接用舊 `gear_P`）：`gear_P` 其實**已經**係張相嗰一屏
    ——`hs.DEFAULTS` 本身 uSOE=95、uiRange=380（⇒ 612 km）、`default_tpms_cfg()`
    pressure=100（=2.5 bar ⇒ 36 PSI），同實拍逐項對得上。但佢係
    `iter([...]*200)` 嘅固定 200 幀 burst（推完就收，實車目視要幾輪先睇得完一個版面），
    而且冇「正常 P」同「充電 P」**連續對照**嘅用法；§87 一併改咗兩個版面，所以要兩條
    可連續回放 20 s 嘅場景。`charge=True` 就係充電版面（§82d 大時鐘＋48px 續航），
    用嚟核對 §87⑧ 登记嘅「充電時四角膠囊暫退」係咪真係生效（應該睇唔到任何膠囊）。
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
    """§89（用家「左右轉向燈都係未貼邊」）：把左右綠弧／黑框嘅**亮滅相位**照實車
    raw76 語義打出具備驗嘅場景。`indicator*==2` 先係亮階段（src/Raw76Codec.cpp:332），
    1↔2 交替即原廠 ~1.43 Hz 閃爍 ⇒ 10Hz 注入以「每 7 幀一循環、其中 4 幀為 2」重現。
    排程：左 4 s → 右 4 s → 雙閃(hazardLightRequest=1) 4 s → 熄 4 s，成 16 s。
    判詞（目視，交用家）：綠芯／黑框外緣要**直接吃到圓幕邊**，左右兩側唔該企喺
    正前方望落去都要齊平；若外緣出現「_flat_切角＋一條暗縫」即屏幕可视半徑實細於
    233 ⇒ 要收 `TURN_ARC_RADIUS`（見 src/NaviUI.h:16–41 §89 語義推导）。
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


def _pedal_ramp_seq(sec=22.0):
    """§90（用家：「胎壓只在 D 檔顯示，前輪向上10px／後輪向下10px」「加速踏板改為下半屏
    漸變綠色」）：一條場景同時驗三件事——D 檔四角膠囊新版面 ＋ 踏板漸變全行程。

      · gear=D、speed=40 ⇒ 光毯唔喺屏（D 檔 `speed<=15` 閘門），畫面得返「車速＋四角
        膠囊＋能耗條＋踏板漸變」，先至睇得清膠囊搬咗 10px 之後同能耗條（361..377）
        嗰 11 行重疊到底嚴唔嚴重（README §5.10／§5.13 嘅拍板材料）。
      · 四輪胎壓一律 raw=100（0.025 bar ⇒ 2.5… 見下 ⚠）⇒ 四顆全部「有效讀數」態。
      · accelPedalPos 0→255（8 s 線性）→滿開 hold 2 s→线性放回 0（6 s）→idle
        ⇒ 下半屏綠漸變應該跟住「由屏中心向下慢慢著綠、放腳即退黑」，而且 5 級量化
        唔應該睇到逐格跳（AMOLED 上屬剛可分辨）。
    ⚠ 呢條場景**唔使**注入 `driverBrakeApply`：§83 煞車紅環食嘅係短窗速度差分
      （src/NaviUI.cpp:2608 註），raw 嗰個 1-bit 旗標由頭冇接渲染 ⇒ 掵佢等於冇掵。
    ⚠ pressure raw=100 ⇒ 100×0.025 = **2.5 bar**，正好企喺 `tpms_low[i] = tpms[i] < 2.5f`
      嘅**邊緣之外**（2.5 唔細過 2.5 ⇒ 唔入紅底呼吸態）。想測紅色警示请用 `tpms_low`。
    """
    global TPMS_CFG
    cfg = hs.default_tpms_cfg()
    cfg["pressure"] = [100, 100, 100, 100]
    TPMS_CFG = cfg
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        el = time.monotonic() - t0
        if el < 8.0:                                  # 踩落：0→255
            pedal = int(255 * el / 8.0)
        elif el < 10.0:                               # 滿開 hold
            pedal = 255
        elif el < 16.0:                               # 放腳：6 s 线性退到 0
            pedal = int(255 * (1.0 - (el - 10.0) / 6.0))
        else:                                         # idle（應該完全返黑）
            pedal = 0
        yield base(gear=4, uiSpeed=40, accelPedalPos=pedal)


def _charge_restyle_seq(sec=24.0):
    """§91②（2026-10-10 用家：「P檔充電框加粗～改為上方為0% 框加入充電流水線的動畫
    效果，中間加入閃電符號 時間顯示縮少。充電量百分比縮少」）：一條場景行晒充電版面
    三個狀態，等目視有得逐項核：

      0–4 s   chargeStatus=1（插咗槍、未入電）⇒ 環軌跡＋進度照 SOC，但**流水全淡、
              閃電唔見**（`actively_charging` 要 false，否則未入電都話緊「入緊電」）
      4–18 s  chargeStatus=2 ＋ SOC 3→100（每秒 +8）⇒ 閃電出現、6 粒沿環追逐、
              進度環由 **12 點鐘順時針**填（§91② 修咗個舊旋轉：+90 其實係 6 點鐘）
      18–24 s chargeStatus=4 ＋ SOC=100 ⇒ `chargeComplete` ⇒ 狀態字 CHARGE COMPLETE，
              流水＋閃電**一齊企住**

    取證判詞：
      · `[UI] gear=P ... mode=` 照落檔；無 Guru/rst/brownout。
      · flush 增量 ≈ **5/s**（流水 4/s ＋ SOC 1/s）——呢個係設計上嘅成本，唔係回歸：
        HUD_FULL_REFRESH=1 ⇒ 每次失效就係一筆 434 KB，§85③ 舊三粒點都係 4/s。
      · 呢段 `lightingState` 恆 0 ⇒ §91① 行「早上」模式，`[DISP]` 應該得返一條
        `bright=216 night=0 ls=0 dp=1 br=80`（車機預設 br=80 ⇒ 80×2+56=216，
        托底 200 冇觸發；夜晚先至會見到 `night=1 bright=75`）。
    """
    global TPMS_CFG
    cfg = hs.default_tpms_cfg()
    cfg["pressure"] = [100, 100, 100, 100]      # 同 §87 p_full 一樣：四輪有效讀數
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


def _bright_mode_seq(sec=24.0):
    """§91①（2026-10-10 用家：「因早上屏幕的亮度不夠～按車燈開關分模式（早/晚）
    早上屏幕跟車機亮度外加亮，晚上保持現狀」）：三個亮度模式接連出現，而 `[DISP]`
    只喺**狀態轉換嗰下**印一條 ⇒ log 直接對數，唔使靠目視猜：

      0–8 s   早上（燈熄）＋車機 br=30 ⇒ 30×2+56=116 ⇒ **托底 200**，`night=0`
      8–16 s  晚上（lightingState=4 近光）＋br=30 ⇒ 60 ⇒ **夜間托底 75**，`night=1`
     16–24 s  早上（燈熄）＋br=100 ⇒ 256 ⇒ **上限 254**，`night=0`

    預測：`bright=200` → `bright=75` → `bright=254`，三條，每條一次。
    ⚠ 用 `lightingState`（燈號）而唔係 `lightSwitch=1`（開關位）做「晚上」，係要順便
      證「只靠燈號一条路就夠」；實車如果佢成日擺 AUTO 而夜間都係 AUTO ⇒ mode 判據
      照樣靠 `isHeadlightOn` 命中，`ls=` 就係喺度睇真值嘅欄（唔使再估）。
    ⚠ 用 D 檔＋speed 40：§66 四條熄屏證據全部要「P 檔＋速 0」或斷流，行車中永不熄屏
      ⇒ 呢條場景唔會因為亮度測試而意外熄屏（缺陷 #2 紅線）。
    """
    t0 = time.monotonic()
    while time.monotonic() - t0 < sec:
        el = time.monotonic() - t0
        if el < 8.0:
            yield base(gear=4, uiSpeed=40, lightingState=0, displayBrightness=30,
                       displayOn=1)
        elif el < 16.0:
            yield base(gear=4, uiSpeed=40, lightingState=4, displayBrightness=30,
                       displayOn=1)
        else:
            yield base(gear=4, uiSpeed=40, lightingState=0, displayBrightness=100,
                       displayOn=1)


def _lights_probe_seq(sec=20.0):
    """§91① 位對位探針（台架實測到「pedal_ramp 尾段 `[DISP] ls=1`，但腳本由頭到尾
    都冇送過 `lightSwitch`」⇒ 要分清係**相鄰欄滲位**定係**韌體 stale 路徑自己改值**）：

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


SCENARIOS = {
    # ---- 光毯流暢度（item 4）：±360 平滑掃，120°/s，視覺应無一格一格
    #   ★ §86⑤ BUG FIX（唔好「改返 45」）：舊值 speed=45 —— D 檔 show_fsd 閘門係
    #     `speed <= 15`（src/NaviUI.cpp），45 km/h 下光毯由頭到尾都冇喺螢幕上，
    #     呢條「D 檔測試」一直默默驗證咗個空（正正係用家投訴「光毯在 python 都只係
    #     可以做到 ±360，試吾到車上的效果」嘅根因之一）。speed=8 先至真係睇到
    #     lock-to-lock 掃；R 檔無速度閘，carpet_sweep_r 維持原樣。
    "carpet_sweep_d":  lambda: sweep_state(12, gear=4, speed=8),
    "carpet_sweep_r":  lambda: sweep_state(12, gear=2, speed=6),
    # ---- §86⑤ 死區噪音閘對測（fw 舵角死區 1°→3°）：
    #   carpet_noise_r ⇒ ±2° 抖動必須零重繪（睇串口 `[FSD86] cb=…` 行核對）
    #   carpet_slowturn_d ⇒ 每幀 1° 慢扭仍要跟住舵（delta 對插值角累積跨過 3°）
    "carpet_noise_r":    lambda: _carpet_noise_r_seq(),
    "carpet_slowturn_d": lambda: _carpet_slowturn_d_seq(),
    # ---- 倒車載荷重現（§86：用家「倒車會 hang 機」）
    "r_stress":        lambda: _r_stress_seq(),
    # ---- §89 轉向弧貼邊（左右＋雙閃，16 s 一轮）
    "turn_flush":      lambda: _turn_flush_seq(),
    # ---- §90 踏板下半屏漸變＋D 檔四角胎壓新版面（22 s：踩 8／hold 2／放 6／idle 6）
    "pedal_ramp":      lambda: _pedal_ramp_seq(),
    # ---- §91② 充電版面新版面三態（未入電→入電 SOC 3→100→COMPLETE），24 s
    "charge_restyle":  lambda: _charge_restyle_seq(),
    # ---- §91① 早上／晚上／早上高亮度三段，預測 [DISP] 三條：200 → 75 → 254
    "bright_mode":     lambda: _bright_mode_seq(),
    # ---- §91① 位對位探針：`lightSwitch`(bit196,3) 同 `lightingState`(bit192,4) 相鄰，
    #   台架實測到過「燈號 SNA 時 [DISP] 印出 ls=1」⇒ 要分清係**滲位**定係**真值**，
    #   呢條場景把兩欄拆開逐段送（腳本送咩，[DISP] 就要讀到咩）。
    "lights_probe":    lambda: _lights_probe_seq(),
    # ---- 檔位/字級（item 2/3）
    "gear_P":          lambda: iter([base(gear=1, uiSpeed=0)] * 200),
    "gear_P_charge":   lambda: iter([base(gear=1, uiSpeed=0, chargeStatus=2,
                                          uSOE=62, smoothBattCurrent=-300,
                                          chargeHoursRemaining=95)] * 200),
    # ---- §87 圓幕版面重疊回歸（用家實拍嗰一屏：P＋四輪胎壓＋時間／續航＋能量條）
    "p_full":          lambda: _p_layout_seq(),
    "p_charge_full":   lambda: _p_layout_seq(charge=True),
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
    # ★ §86 selfcheck 抓到呢度有兩條**根本不喺位表**嘅欄名（`pack_frame` 先至 KeyError，
    #   成條 stress 場景一幀都冇注入過 ⇒ 之前「stress 跑過」嘅結論係錯）：
    #     · isHeadlightOnUnused → 改 lightingState／highBeamStatus（§82 正牌載體）
    #     · radarDistanceM      → 改 driverBrakeApply；raw76 全 608 bit 冇泊車測距欄
    #                                （§84 已取證），場景唔准假裝有 ⇒ 要測 R 檔視覺請用 r_stress。
    #   `python3 tools/inject_scenarios.py --selfcheck` 而家會逐場景校欄名＋pack，
    #   呢類「寫咗但从未生效」嘅測試以后過唔到關。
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
    都吐唔到 ⇒ 欄名校驗根本冇執行（§86 selfcheck 第一版就踩咗呢個坑）。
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
    """seen = loc -> (pressure, soft, hard)，必須來自**實際 pack 過**嘅幀。
    舊版永遠 mux `default_tpms_cfg()` ⇒ tpms_low／flat／high 假綠
    （場景寫咗警報輪，體檢仍 pack 四輪 2.5 bar）。"""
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
    """§91④ 工具 ↔ 韌體嘅**信封同位 byte 契約**檢查（回傳錯誤 list，空＝通過）。
    點解要有呢條：`TeslaSerial.cpp` 檔頭同 `TeslaSerial.h:484` 一直寫「0xA5 0xA5 0x5A
    信封」，但狀態機由 §80 起冇 check 第三粒 ⇒ 工具端只好寫「唔好再 prepend 0x5A」
    （§83），而「冇第三粒同位 byte」正正係 §5.8「欄位竄入」嘅機制：USB 漏一粒 byte
    ⇒ 下一幀解析 window 移位一格 ⇒ 成欄錯位（`speed=380` 就係注入嘅 uiRange 落入
    uiSpeed）。源碼對註解漂移，呢種 bug 機械檢查係唯一靠得住嘅出口。"""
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


def selfcheck():
    """§86 離線全場景體檢（item 13 嘅正路做法）：
      ① 欄名必須喺位表內（模拟器由 `Raw76Codec.cpp` 的 `X(...)` 行自動解析，
         抄錯名／用舊 TS$ 欄名 ⇒ `pack_frame` 直接 KeyError）；
      ② 值必須 pack 得落成 76 byte；
      ③ 每個場景都要有狀態出（generator 空轉＝場景失效）；
      ④ 場景註冊嘅 TPMS_CFG 真係 mux 入幀（唔好再默默用 default cfg）；
      ⑤ §86⑤ 舵角**刻度**閘（0.1°/tic，防「±360 變 ±36」靜靜回流）；
      ⑥ §91④ 信封**同位 byte 契約**閘（工具 ENVELOPE × 源碼有冇 check 0x5A）。
    用假時鐘跑完全部場景 ⇒ 秒級完成，可以掛喺 CI／每次改渲染前跑。
    """
    import check_raw76_alignment as align
    align_rc = align.main()
    real_time = time
    globals()["time"] = _AccelClock()
    failures = []
    # ⑤ §86⑤ 舵角**刻度**閘：raw76 `steeringAngle` 係 0.1°/tic ⇒ 韌體 `(raw−8192)/10`。
    #   呢條係防「10 倍縮尺」靜靜回流嘅唯一機械證據：過去成班「±360 lock-to-lock
    #   掃描」其實只得 ±36°（`updateFsdGeometry` 分母係 ±360° ⇒ 彎度 5.5°，螢幕上
    #   睇唔到），而用家嘅投訴正正就係「python 試唔到車上效果」。
    for deg in (0, 36, 120, 240, 360, -36, -360):
        raw = steer(deg)
        got = int(raw) - 8192
        dec = (got + 5) // 10 if got >= 0 else -((-got + 5) // 10)   # 同 Raw76Codec.cpp:367
        if dec != deg:
            failures.append(f"steer({deg}) ⇒ raw {raw} ⇒ 解碼 {dec}°（唔一致）")
        if not (0 <= raw < (1 << hs.FIELDS["steeringAngle"][1])):
            failures.append(f"steer({deg}) = {raw} 超出 14-bit 欄範圍")
    # ⑥ §91④ 信封**同位 byte 契約**閘：工具送 A5 A5 5A，韌體就要 check 第三粒 0x5A。
    #   呢條唔係多餘：`TeslaSerial.cpp` 檔頭／`TeslaSerial.h` 註解一直寫「0xA5 0xA5 0x5A」，
    #   但狀態機由 §80 起根本冇 check ⇒ §83 只好喺工具端寫「唔好再 prepend 0x5A」，
    #   而「冇第三粒同位 byte」正係 §5.8「欄位竄入」嘅機制（漏一粒 byte ⇒ 成幀移位一格）。
    #   源碼對註解漂移呢類 bug 係唯一機械證據（同 §86④「量測面自己壞咗」同一課）。
    env_errs = _envelope_gate()
    if env_errs:
        failures.append(("信封契約", env_errs))
    total_states = 0
    global TPMS_CFG
    try:
        for name in sorted(SCENARIOS):
            TPMS_CFG = None
            n, errs = 0, []
            tpms_seen = {}
            try:
                for st in SCENARIOS[name]():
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
            if n == 0:
                errs.append("場景冇吐出任何狀態")
            if errs:
                failures.append((name, sorted(set(errs))))
    finally:
        globals()["time"] = real_time
        TPMS_CFG = None

    print(f"[selfcheck] scenarios={len(SCENARIOS)} states={total_states} "
          f"fields_known={len(hs.FIELDS)}")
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
