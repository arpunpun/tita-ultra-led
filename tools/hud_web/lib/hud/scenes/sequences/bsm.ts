// 盲區（BSM）分級場景 — 移植 tools/inject_scenarios.py bsm_levels（_bsm_seq）。
import type { CarState } from "../../types";
import { ZenggeEffect } from "../../zengge/encode";
import type { SceneDef } from "../types";

// 逐段 Hold 2.5 s。屏幕側分級色：L1（blindSpot*=1）= 橙 255,165,0（§117⑥；弧 12px＋橙漸變帶）；
// L2／「打燈＋盲區」／L3(≥2 歸 L2) = 亮紅 255,30,56。
// ⚠ case 4 嘅 indicatorLeft=1 唔算「亮相位」（codec 只當 2 係亮相）⇒「打燈＋盲區」要
//   用 case 5（右側 level 2＋indicatorRight=2）先至睇到同硬件同相位嘅閃紅。
const BSM_CASES: Partial<CarState>[] = [
  { blindSpotRearLeft: 1 },
  { blindSpotRearLeft: 2 },
  { blindSpotRearLeft: 3 }, // ≥2 歸 L2（屏幕紅）
  { blindSpotRearLeft: 2, indicatorLeft: 1 },
  { blindSpotRearRight: 2, indicatorRight: 2 },
  { blindSpotRearRight: 1 },
];

export const BSM_SCENES: SceneDef[] = [
  {
    id: "bsm_levels",
    name: "BSM 分級逐段",
    group: "bsm",
    desc: "L1 黃→L2→L3(歸 L2)紅→打燈+盲區→右 L2 紅→右 L1；每段 2.5 s（屏幕黃/紅分層）",
    durationMs: BSM_CASES.length * 2500,
    seed: { gear: 4, uiSpeed: 50 },
    // L1（無打燈）⇒ LED FX_BSM_WARN（橙）；level==2 或「盲區＋同向燈」⇒ FX_BSM_STRONG（紅）。
    expectFx: [ZenggeEffect.BSM_WARN, ZenggeEffect.BSM_STRONG],
    timeline: (t, s) => {
      const idx = Math.min(BSM_CASES.length - 1, Math.floor(t / 2500));
      const c = BSM_CASES[idx];
      s.blindSpotRearLeft = c.blindSpotRearLeft ?? 0;
      s.blindSpotRearRight = c.blindSpotRearRight ?? 0;
      s.indicatorLeft = c.indicatorLeft ?? 0;
      s.indicatorRight = c.indicatorRight ?? 0;
    },
  },
];
