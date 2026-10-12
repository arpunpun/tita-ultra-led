// 檔位／圓幕版面場景 — 移植 tools/inject_scenarios.py gear_*／p_full／p_charge_full。
import { ZenggeEffect } from "../../zengge/encode";
import type { SceneDef } from "../types";

/** 200 幀 × 100 ms = 20 s（Python `iter([...]*200)` 嘅自然長度）。 */
const BURST_MS = 20000;

export const GEAR_SCENES: SceneDef[] = [
  {
    id: "gear_P",
    name: "P 檔定格",
    group: "gear",
    desc: "P 檔 0 km/h 定格 20 s",
    durationMs: BURST_MS,
    seed: { gear: 1, uiSpeed: 0 },
    timeline: () => {},
  },
  {
    id: "gear_N",
    name: "N 檔定格",
    group: "gear",
    desc: "N 檔 0 km/h 定格 20 s",
    durationMs: BURST_MS,
    seed: { gear: 3, uiSpeed: 0 },
    timeline: () => {},
  },
  {
    id: "gear_R_speed",
    name: "R 檔 9 km/h",
    group: "gear",
    desc: "R 檔帶速 9 km/h 定格 20 s",
    durationMs: BURST_MS,
    seed: { gear: 2, uiSpeed: 9 },
    timeline: () => {},
  },
  {
    id: "p_full",
    name: "P 檔全版面",
    group: "gear",
    // P 檔圓幕版面重疊回歸：P＋四輪胎壓＋時間／續航＋能量條一屏。SOC 95（uSOE 7-bit
    // 原值）、uiRange=380 ⇒ 解碼 612 km（uiRangeRaw × 1.609344）。
    // ⚠ 胎壓 raw 一定要用 100（2.500 bar ⇒ 36 PSI），唔准改 99：tpms_low 門檻係
    //   `car.tpms[i] < 2.5f` ⇒ 99 = 2.475 bar 會踩中無氣分級（膠囊轉紅呼吸），
    //   同「暗膠囊常態讀數」唔係同一版面，目視會誤判。
    desc: "P＋四輪 36 PSI（raw 100 = 2.5 bar）＋SOC 95（612 km）＋時間／能量條，連跑 20 s",
    durationMs: BURST_MS,
    seed: { gear: 1, uiSpeed: 0, uSOE: 95, uiRange: 380, displayOn: 1 },
    // Python `_p_layout_seq` 顯式註冊同一組 cfg（值同 default 一樣，照登記保對數）。
    seedTpms: { enabled: true, pressure: [100, 100, 100, 100], soft: [false, false, false, false], hard: [false, false, false, false] },
    timeline: () => {},
  },
  {
    id: "p_charge_full",
    name: "P 檔充電版面",
    group: "gear",
    // 同 p_full 但 chargeStatus=2 ⇒ 充電版面（大時鐘＋續航）；用嚟核對「充電時
    // 四角膠囊暫退」係咪真係生效（應該睇唔到任何膠囊）。
    desc: "P＋chg=2 充電版面：大時鐘＋續航、四角膠囊暫退（對照 p_full）",
    durationMs: BURST_MS,
    seed: { gear: 1, uiSpeed: 0, uSOE: 95, uiRange: 380, chargeStatus: 2, displayOn: 1 },
    seedTpms: { enabled: true, pressure: [100, 100, 100, 100], soft: [false, false, false, false], hard: [false, false, false, false] },
    expectFx: [ZenggeEffect.CHARGE_FLOW], // chg=2 ≥2 ⇒ isChargingNow（SOC 95 ⇒ 綠流水）
    timeline: () => {},
  },
];
