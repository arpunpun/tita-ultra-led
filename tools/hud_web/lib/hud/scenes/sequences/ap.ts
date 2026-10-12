// AP（自動輔助駕駛）提醒分級 — 移植 tools/inject_scenarios.py ap_*（各 250 幀 ≈ 25 s）。
// 官方 DAS 兩條列舉分級：
//   扶手提醒（藍 500 ms 閃圈）＝ handsOn 3 REQD_VISUAL／4 CHIME_1
//   即退出提醒（琥珀 400 ms 閃圈＋琥珀頂帶）＝ handsOn 5 CHIME_2／6 REQD_SLOWING 或 autopilotState 8
//   接管級（紅 250 ms 閃圈＋紅頂帶脈動）＝ autopilotState 14 FAULT
//   ACC 巡航（灰常亮圈）＝ autopilotState 2
// ⚠ LED 側閘門（ledLinkMapSignals）：apEngaged = state 3..5、apAttention = handsOn 3..5；
//   AP_EXIT 只認 state 8｜9；state 2 唔係 engaged ⇒ 永遠唔播 FX_AP_CRUISE（舊值 2 係坑）。
import { ZenggeEffect } from "../../zengge/encode";
import type { SceneDef } from "../types";

export const AP_SCENES: SceneDef[] = [
  {
    id: "ap_attention",
    name: "AP 扶手提醒",
    group: "ap",
    desc: "AP 3＋handsOn 4（REQD_VISUAL/CHIME_1）：藍 500 ms 閃圈；LED 側 FX_AP_WEAK",
    durationMs: 25000,
    seed: { gear: 4, uiSpeed: 60, autopilotState: 3, autopilotHandsOnState: 4, accState: 1 },
    expectFx: [ZenggeEffect.AP_WEAK], // apEngaged && apAttention（65 優先過 AP_CRUISE 70）
    timeline: () => {},
  },
  {
    id: "ap_quit",
    name: "AP 即退出",
    group: "ap",
    desc: "AP 4＋handsOn 5（CHIME_2/REQD_SLOWING）：琥珀 400 ms 閃圈＋頂帶；LED 側仍 AP_WEAK",
    durationMs: 25000,
    seed: { gear: 4, uiSpeed: 60, autopilotState: 4, autopilotHandsOnState: 5 },
    expectFx: [ZenggeEffect.AP_WEAK], // ⚠ state≠8/9 ⇒ LED 唔會升 AP_EXIT（屏幕側先係「即退出」）
    timeline: () => {},
  },
  {
    id: "ap_aborting",
    name: "AP ABORTING",
    group: "ap",
    desc: "AP 8＋handsOn 2：autopilotState 8 ABORTING ⇒ LED 側 FX_AP_EXIT",
    durationMs: 25000,
    seed: { gear: 4, uiSpeed: 60, autopilotState: 8, autopilotHandsOnState: 2 },
    expectFx: [ZenggeEffect.AP_EXIT],
    timeline: () => {},
  },
  {
    id: "ap_fault",
    name: "AP FAULT 接管",
    group: "ap",
    desc: "AP 14 FAULT：紅 250 ms 閃圈＋紅頂帶脈動（⚠ LED 側無效果 — 韌體閘只有 8/9）",
    durationMs: 25000,
    seed: { gear: 4, uiSpeed: 60, autopilotState: 14 },
    // 唔落 expectFx：14 唔喺 LED 閘（8/9）亦唔係 engaged ⇒ 映射只得 STOP 路徑。
    timeline: () => {},
  },
  {
    id: "ap_acc",
    name: "ACC 巡航",
    group: "ap",
    desc: "AP 2＋accState=1：屏幕灰常亮圈；⚠ AP 2 唔係 engaged ⇒ LED 永不播 AP_CRUISE",
    durationMs: 20000,
    seed: { gear: 4, uiSpeed: 70, autopilotState: 2, accState: 1 },
    // 唔落 expectFx：呢條正正係「state 2 陷阱」嘅反證場景（LED 唔應該有效果）。
    timeline: () => {},
  },
];
