// 煞車場景 — 移植 tools/inject_scenarios.py brake（_brake_seq）。
import { ZenggeEffect } from "../../zengge/encode";
import type { SceneDef } from "../types";

export const BRAKE_SCENES: SceneDef[] = [
  {
    id: "brake",
    name: "急煞減速窗",
    group: "brake",
    // 恆速 80 → 每幀 −12 km/h（= 120 km/h/s）急減，7 幀歸零，之後 3 s 踩實（bl=3）。
    // Python 循環自然長度：7 幀減速（最後一幀 uiSpeed=0）＋30 幀 hold = 37 幀 ⇒ 3700 ms。
    // ⚠ 煞車紅環嘅「力度」係短窗車速斜率推估（protocol 只有 1-bit 旗標）⇒ 要粗亮紅環
    //   就一定要令車速跌（呢條就係餵 300 ms 減速窗 ≥8 km/h 嘅料）。
    desc: "80 km/h 每幀 −12 → 7 幀歸零＋3 s 踩實；餵 300 ms 減速窗（力度係斜率推估）",
    durationMs: 3700,
    seed: { gear: 4 },
    expectFx: [ZenggeEffect.HARD_BRAKE],
    timeline: (t, s) => {
      const i = Math.floor(t / 100);
      s.driverBrakeApply = 1;
      if (i < 7) {
        s.uiSpeed = Math.max(0, 80 - 12 * (i + 1)); // 68,56,44,32,20,8,0
        s.brakeLightStatus = 2;
      } else {
        s.uiSpeed = 0;
        s.brakeLightStatus = 3;
      }
    },
  },
];
