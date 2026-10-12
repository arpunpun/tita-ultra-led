// 警報視覺總檢 — 移植 tools/inject_scenarios.py alert_checks（_alert_seq，13 案 × 2.5 s）。
import type { CarState } from "../../types";
import { ZenggeEffect } from "../../zengge/encode";
import type { SceneDef } from "../types";

// 呢啲情境屏幕**應該只剩**非文字視覺：6 區車門紅弧、BSM 紅漸變帶＋弧、AP 圓框（藍/琥珀/紅閃）、
// 接管／退出頂帶、AEB 紅背景、四角胎壓膠囊 —— 冇任何文字警告膠囊（item 1 回歸）。
const ALERT_CASES: Partial<CarState>[] = [
  { doorStatusFL: 1 },
  { doorStatusFR: 1, doorStatusRL: 1 },
  { doorStatusFrunk: 1 },
  { doorStatusTrunk: 1 },
  { blindSpotRearLeft: 2, indicatorLeft: 2 },
  { autopilotState: 3, autopilotHandsOnState: 3 },  // 扶手提醒（藍閃圈）
  { autopilotState: 4, autopilotHandsOnState: 5 },  // 即退出提醒（琥珀）
  { autopilotState: 8 },                            // AP 即將退出
  { autopilotState: 14 },                           // 接管警告（紅）
  { autopilotState: 9 },                            // AP 暫停
  { laneDepartureWarning: 3 },
  { forwardCollisionWarning: 2 },
  { gear: 1, uiSpeed: 0, tpmsTellTale: 2 },
];

export const ALERT_SCENES: SceneDef[] = [
  {
    id: "alert_checks",
    name: "警報總檢 13 案",
    group: "alert",
    desc: "門(4)／BSM+打燈／AP 三級／LN 3／FCW 2／胎壓 telltale 逐案 2.5 s；屏幕只應見非文字視覺",
    durationMs: ALERT_CASES.length * 2500,
    seed: { gear: 4, uiSpeed: 40 },
    // LED 側實際會出現：門 ⇒ DOOR_OPEN；盲區 L2＋同側燈 ⇒ BSM_STRONG；AP 3/4＋handsOn 3/5
    // ⇒ AP_WEAK；state 8/9 ⇒ AP_EXIT；fcw=2 ⇒ AEB。⚠ state 14／laneDep／tpms telltale
    // 唔喺 LED 映射（負向對照，唔落期望）。
    expectFx: [
      ZenggeEffect.DOOR_OPEN,
      ZenggeEffect.BSM_STRONG,
      ZenggeEffect.AP_WEAK,
      ZenggeEffect.AP_EXIT,
      ZenggeEffect.AEB,
    ],
    timeline: (t, s) => {
      const idx = Math.min(ALERT_CASES.length - 1, Math.floor(t / 2500));
      const c = ALERT_CASES[idx];
      s.gear = c.gear ?? 4;
      s.uiSpeed = c.uiSpeed ?? 40;
      for (const [k, v] of Object.entries(c)) {
        if (k !== "gear" && k !== "uiSpeed") s[k] = v as number;
      }
    },
  },
];
