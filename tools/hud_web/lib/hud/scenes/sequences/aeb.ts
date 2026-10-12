// AEB／FCW 場景 — 移植 tools/inject_scenarios.py aeb_warn／aeb（各 250 幀 ≈ 25 s）。
import { ZenggeEffect } from "../../zengge/encode";
import type { SceneDef } from "../types";

export const AEB_SCENES: SceneDef[] = [
  {
    id: "aeb_warn",
    name: "AEB 預警 FCW2",
    group: "aeb",
    desc: "fcw=2：屏幕背景常亮紅＋LED 播 FX_AEB（韌體 LED 閘食 1||2）",
    durationMs: 25000,
    seed: { gear: 4, uiSpeed: 45, forwardCollisionWarning: 2 },
    expectFx: [ZenggeEffect.AEB],
    timeline: () => {},
  },
  {
    id: "aeb",
    name: "AEB 急煞 FCW3",
    group: "aeb",
    // item 12：fcw=2 背景常亮紅／fcw=3 背景 300 ms 脈動紅（屏幕）。
    // ⚠ 韌體 LED 閘只食 fcwWarning==1||2（=3 唔喺條件內，疑韌體 bug）⇒ 呢條場景
    //   喺 LED 側**唔應該**出現 FX_AEB —— 故意唔落 expectFx，保留做負向對照。
    desc: "fcw=3＋driverBrake：屏幕背景 300 ms 脈動紅；⚠ LED 閘唔食 3 ⇒ 燈帶唔播（負向對照）",
    durationMs: 25000,
    seed: { gear: 4, uiSpeed: 35, forwardCollisionWarning: 3, driverBrakeApply: 1 },
    timeline: () => {},
  },
];
