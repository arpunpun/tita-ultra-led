// 充電版面場景 — 移植 tools/inject_scenarios.py charge_restyle／gear_P_charge。
import { ZenggeEffect } from "../../zengge/encode";
import type { SceneDef } from "../types";

export const CHARGE_SCENES: SceneDef[] = [
  {
    id: "charge_restyle",
    name: "充電版面三態",
    group: "charge",
    // 一條場景行晒充電版面三個狀態，逐項核：
    //   0–4 s   chg=1（插咗槍、未入電）⇒ 環軌跡＋進度照 SOC，但流水全淡、閃電唔見
    //           （actively_charging 要 false，否則未入電都話緊「入緊電」）
    //   4–18 s  chg=2 ＋ SOC 3→100（每秒 +8）⇒ 閃電出現、6 粒沿環追逐、進度環由
    //           12 點鐘順時針填（LVGL 8 角度映射 0°=3 點 ⇒ 起點旋轉 270°）
    //   18–24 s chg=4 ＋ SOC=100 ⇒ chargeComplete ⇒ CHARGE COMPLETE，流水＋閃電一齊企住
    // 取證判詞：§101②入電段 SOC>25 之後數字要 500 ms 一拍白／暗灰跳，SOC ≤25
    // （紅／琥珀兩檔）唔准閃；COMPLETE 段亦企住唔閃。
    // flush 增量 ≈ 5/s（流水 4/s＋SOC 1/s）係設計成本（HUD_FULL_REFRESH 全幀 434 KB）。
    // ⚠ lightingState 恆 0 ⇒ 早上模式（[DISP] bright=216 night=0 ls=0 dp=1 br=80）。
    desc: "0–4 s 未入電（chg=1）→4–18 s 入電 SOC 3→100（+8/s）→18–24 s COMPLETE（chg=4）",
    durationMs: 24000,
    seed: { gear: 1, uiSpeed: 0, uiRange: 380, chargeHoursRemaining: 95, displayOn: 1 },
    seedTpms: { enabled: true, pressure: [100, 100, 100, 100], soft: [false, false, false, false], hard: [false, false, false, false] },
    expectFx: [ZenggeEffect.CHARGE_FLOW], // 4–18 s chg=2 ⇒ isChargingNow（LED 側 FX_CHARGE_FLOW）
    timeline: (t, s) => {
      if (t < 4000) {
        s.uSOE = 3;
        s.chargeStatus = 1; // 未入電
      } else if (t < 18000) {
        s.uSOE = Math.min(100, 3 + Math.trunc(t / 1000 - 4) * 8); // 每秒 +8
        s.chargeStatus = 2;
      } else {
        s.uSOE = 100;
        s.chargeStatus = 4; // COMPLETE
      }
    },
  },
  {
    id: "gear_P_charge",
    name: "P 檔充電中",
    group: "charge",
    desc: "P＋chg=2＋SOC 62＋−300 A 充電電流＋剩 95 min，定格 20 s",
    durationMs: 20000,
    seed: {
      gear: 1, uiSpeed: 0, chargeStatus: 2, uSOE: 62,
      smoothBattCurrent: -300, chargeHoursRemaining: 95,
    },
    expectFx: [ZenggeEffect.CHARGE_FLOW],
    timeline: () => {},
  },
];
