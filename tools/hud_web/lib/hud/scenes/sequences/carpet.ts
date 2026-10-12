// 光毯（FSD carpet）＋倒車重載 — 移植 tools/inject_scenarios.py 嘅 carpet_*／r_stress。
// timeline 係 t 嘅純函式（10 Hz 每格 100 ms，t 由場景起跑計）；引擎每 tick 由
// DEFAULTS⊕seed 重新 copy ⇒ 唔准靠上一格殘值（累加類一律寫成 t 嘅式）。
// 舵角一律經 steer(deg)（0.1°/tic、中心 8192）：手寫「8192+度數」會靜靜變 10 倍縮尺
// （韌體解碼係 (raw−8192)/10），±360° 掃描實際會行得 ±36°，光毯彎度喺圓屏上睇唔出。
import { steer } from "../../raw76/defaults";
import { ZenggeEffect } from "../../zengge/encode";
import type { SceneDef } from "../types";

/**
 * 有界噪音（±1°）：Python 用 `Random(0x8192)` 累積遊走（off = clamp(off+d, −1, 1)），
 * 係 accumulator ⇒ seek 唔到。改用「格號 hash → {−1,0,1}」：仍然 |off| ≤ 1、
 * 相鄰兩格峰對峰 ≤ 2°（Python 版 clamp 亦保證 |off| ≤ 1，兩者界一樣），
 * 「3° 死區 ⇒ 零重繪」嘅驗證語義不變。
 */
function noiseOff(i: number): number {
  let x = (Math.imul(i, 0x9e3779b1) + 0x8192) >>> 0;
  x ^= x >>> 15;
  x = Math.imul(x, 0x85ebca6b) >>> 0;
  x ^= x >>> 13;
  return (x % 3) - 1;
}

export const CARPET_SCENES: SceneDef[] = [
  {
    id: "carpet_sweep_d",
    name: "D 檔 ±360° 掃舵",
    group: "carpet",
    // Python: sweep_state(12, gear=4, speed=8) — 12 s 三角波 −360°→+360°→−360°（120°/s）。
    // ⚠ speed=8 必須 ≤15：D 檔 show_fsd 閘門係 `speed <= 15`（NaviUI.cpp），
    //   高速下光毯根本唔上屏（預設 45 就會驗到一個空）。
    desc: "舵角 −360°→+360° 12 s 三角波（120°/s）；speed 8 過 ≤15 閘 ⇒ 光毯上屏，睇流暢度",
    durationMs: 12000,
    seed: { gear: 4, uiSpeed: 8 },
    timeline: (t, s) => {
      const ph = t / 6000; // 0..2（1 = 掉頭點）
      const ang = ph < 1 ? -360 + 720 * ph : 360 - 720 * (ph - 1);
      s.steeringAngle = steer(ang);
    },
  },
  {
    id: "carpet_sweep_r",
    name: "R 檔 ±360° 掃舵",
    group: "carpet",
    // 同 D 檔掃法，但 R 檔 show_fsd 冇速度閘 ⇒ 光毯常駐；speed=6。
    desc: "R 檔 ±360° 12 s 三角波；R 檔無速度閘 ⇒ 光毯常駐",
    durationMs: 12000,
    seed: { gear: 2, uiSpeed: 6 },
    timeline: (t, s) => {
      const ph = t / 6000;
      const ang = ph < 1 ? -360 + 720 * ph : 360 - 720 * (ph - 1);
      s.steeringAngle = steer(ang);
    },
  },
  {
    id: "carpet_noise_r",
    name: "R 檔 ±1° 噪音閘",
    group: "carpet",
    // 死區噪音閘對測之一：R 檔恆速 4 km/h，舵角喺中心附近只擺 ±1°。
    // 固件舵角死區 3°（NaviUI.cpp FSD_ANGLE_DEADBAND_DEG）⇒ 12 s（120 幀）光毯
    // 重繪次數必須係 0 —— 校對方法係串口 [FSD86] cb=… 行，唔係目視。
    // ⚠ 幅度揀 ±1° 而唔係 ±2°：死區比嘅係相鄰兩幀峰對峰，±2° 最壞一幀跳 4° 已跨閘。
    desc: "舵角 ±1° 有界抖動：相鄰峰對峰 ≤2° < 3° 死區 ⇒ 12 s 光毯應零重繪（[FSD86] cb 對帳）",
    durationMs: 12000,
    seed: { gear: 2, uiSpeed: 4 },
    timeline: (t, s) => {
      s.steeringAngle = steer(noiseOff(Math.floor(t / 100)));
    },
  },
  {
    id: "carpet_slowturn_d",
    name: "D 檔慢扭跟舵",
    group: "carpet",
    // 噪音閘對測之二（counter-test）：D 檔 speed=8（過 ≤15 閘，光毯真係喺屏），
    // 舵角每幀 +1° 單調扭到 +120° 再扭返入（三角波，10 Hz ⇒ 上行 12 s＋下行 12 s）。
    // 每幀 delta 只有 1°（< 3° 死區），但韌體係同「插值/上次重繪角」比較 ⇒ 偏差逐幀
    // 累積，跨過 3° 就必須重繪 —— 慢扭實際轉向要照跟；若零重繪即死區實裝吞咗累積誤差。
    desc: "每幀 +1° 三角波 0→120→0：delta <3° 但累積偏差要跨死區 ⇒ 慢扭必須跟舵",
    durationMs: 24000,
    seed: { gear: 4, uiSpeed: 8 },
    timeline: (t, s) => {
      const ph = Math.floor(t / 100) % 240; // 0..120 上，120..240 落
      const ang = ph <= 120 ? ph : 240 - ph;
      s.steeringAngle = steer(ang);
    },
  },
  {
    id: "r_stress",
    name: "倒車重載（hang 對測）",
    group: "stress",
    // 重現倒車嘅真實載荷組合（倒車 hang 機對測場景）：
    //   · R 檔 ⇒ 光毯常駐（show_fsd 對 R 唔設車速上限）
    //   · 車速 0..8 km/h 逐幀跳（i%9）⇒ 主速數（uni_270）近乎每幀都變
    //   · 舵角慢掃 ±120°（20 s）＋ ±3° 逐幀抖動 ⇒ 相鄰幀峰對峰 6°，跨過 3° 噪音閘
    //   · 大燈著（且同側 BSM＋打燈每 4 幀）⇒ 再加紅漸變帶 invalidate
    // ⚠ 掃得太快（120°/s）對節拍嚟講等於每 3 拍先跨一度，測唔出「慢扭＋抖動」先係最惡。
    desc: "R 檔 0..8 km/h 逐幀跳＋慢掃 ±120°＋±3° 抖動＋大燈＋同側 BSM/打燈 ⇒ 光毯最惡載荷",
    durationMs: 20000,
    seed: { gear: 2, lightingState: 4 },
    expectFx: [ZenggeEffect.BSM_STRONG], // i%4==0 格：blindSpot L1＋同側打燈 ⇒ (盲區&&同向燈) 升 STRONG
    timeline: (t, s) => {
      const i = Math.floor(t / 100) + 1; // Python 每輪先 i += 1 再 yield
      const baseAng = -120 + 0.012 * t;  // 120 × (2·ph − 1)，ph = t/20 s
      const jitter = i % 2 ? 3 : -3;
      s.uiSpeed = i % 9; // 0..8 逐幀變（倒車實測就係咁跳）
      s.steeringAngle = steer(baseAng + jitter);
      s.blindSpotRearLeft = i % 4 === 0 ? 1 : 0;
      s.indicatorLeft = i % 4 === 0 ? 1 : 0;
    },
  },
];
