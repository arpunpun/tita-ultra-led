// 全指示燈壓力場景 — 移植 tools/inject_scenarios.py stress（_stress_seq，4 案 × 1.5 s）。
import type { CarState } from "../../types";
import { steer } from "../../raw76/defaults";
import { ZenggeEffect } from "../../zengge/encode";
import type { SceneDef } from "../types";

// ⚠ 欄名必須喺 raw76 位表內，否則 packFrame 直接抛（唔准靜靜漏欄）：
//   · 燈號用 lightingState／highBeamStatus（冇 isHeadlightOnUnused 呢欄）；
//   · raw76 全 608 bit 冇泊車測距欄 ⇒ 要測 R 檔視覺請用 r_stress。
const STRESS_CASES: Partial<CarState>[] = [
  {
    gear: 4, uiSpeed: 88, autopilotState: 3, accState: 1, lightingState: 4,
    blindSpotRearLeft: 1, indicatorLeft: 1, steeringAngle: steer(120), chargeStatus: 0,
  },
  { gear: 2, uiSpeed: 6, steeringAngle: steer(-240), driverBrakeApply: 1 },
  { gear: 1, uiSpeed: 0, chargeStatus: 3, uSOE: 41, chargeHoursRemaining: 180, displayBrightness: 127 },
  { gear: 3, uiSpeed: 0, lightingState: 0, highBeamStatus: 1 },
];

export const STRESS_SCENES: SceneDef[] = [
  {
    id: "stress",
    name: "全指示燈壓力",
    group: "stress",
    desc: "4 案 6 s：AP＋盲區＋舵 120°／R 檔煞車 −240°／充電 41% br127／N 檔遠光 — 逐案 pack 實證",
    durationMs: STRESS_CASES.length * 1500,
    // LED 側：案 1 盲區 L1＋同側打燈 ⇒ BSM_STRONG（45 贏 AP_CRUISE 70 同 TURN）；案 3
    // chg=3 ⇒ CHARGE_FLOW（SOC 41 ⇒ 綠）。案 1→2 速度 88→6 落一格會撞出 HARD_BRAKE
    // （300 ms 窗 ≥8）—— 呢個係車速真跌，屬正確行為，唔落期望但允許出現。
    expectFx: [ZenggeEffect.BSM_STRONG, ZenggeEffect.CHARGE_FLOW],
    timeline: (t, s) => {
      const idx = Math.min(STRESS_CASES.length - 1, Math.floor(t / 1500));
      const c = STRESS_CASES[idx];
      for (const [k, v] of Object.entries(c)) s[k] = v as number;
    },
  },
];
