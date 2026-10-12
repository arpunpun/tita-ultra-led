// 場景序列註冊表 — 移植 tools/inject_scenarios.py 全部 SCENARIOS（35 條）。
// 每條都係 SceneDef：timeline 係 t 嘅純函式，可 seek／可重播（Python 係一次性生成器）。
// 檔名按主題分；r_stress 貼喺 carpet.ts（同屬光毯載荷），group 落 "stress"。
import type { SceneDef, SceneGroup } from "../types";
import { CARPET_SCENES } from "./carpet";
import { TURN_SCENES } from "./turn";
import { GEAR_SCENES } from "./gear";
import { SPEED_SCENES } from "./speed";
import { CHARGE_SCENES } from "./charge";
import { TPMS_SCENES } from "./tpms";
import { BSM_SCENES } from "./bsm";
import { AP_SCENES } from "./ap";
import { AEB_SCENES } from "./aeb";
import { LIGHT_SCENES } from "./lights";
import { BRAKE_SCENES } from "./brake";
import { ALERT_SCENES } from "./alert";
import { STRESS_SCENES } from "./stress";
import { HEADING_SCENES } from "./heading";

export const SEQUENCES: SceneDef[] = [
  ...CARPET_SCENES,
  ...TURN_SCENES,
  ...GEAR_SCENES,
  ...SPEED_SCENES,
  ...CHARGE_SCENES,
  ...TPMS_SCENES,
  ...BSM_SCENES,
  ...AP_SCENES,
  ...AEB_SCENES,
  ...LIGHT_SCENES,
  ...BRAKE_SCENES,
  ...ALERT_SCENES,
  ...STRESS_SCENES,
  ...HEADING_SCENES,
];

export function findScene(id: string): SceneDef | undefined {
  return SEQUENCES.find((s) => s.id === id);
}

/** 全部 group 嘅顯示次序（連未用嘅都落，UI 想列全體時有得用）。 */
export const ALL_SCENE_GROUPS: SceneGroup[] = [
  "carpet", "turn", "gear", "speed", "charge", "tpms",
  "bsm", "ap", "aeb", "lights", "brake", "alert", "stress", "heading",
];

const GROUP_NAMES: Record<SceneGroup, string> = {
  carpet: "光毯（FSD 彎度）",
  turn: "轉向弧",
  gear: "檔位／版面",
  speed: "車速／踏板",
  charge: "充電",
  tpms: "胎壓",
  bsm: "盲區 BSM",
  ap: "AP 提醒",
  aeb: "AEB／FCW",
  lights: "燈光／亮度",
  brake: "煞車",
  alert: "警報總檢",
  stress: "壓力重載",
  heading: "羅盤",
};

/** 場景卡分組用：只列 SEQUENCES 真有場景嘅 group（次序照 ALL_SCENE_GROUPS）。 */
export const SCENE_GROUPS: { id: SceneGroup; name: string }[] = ALL_SCENE_GROUPS
  .filter((g) => SEQUENCES.some((s) => s.group === g))
  .map((g) => ({ id: g, name: GROUP_NAMES[g] }));

export * from "./carpet";
export * from "./turn";
export * from "./gear";
export * from "./speed";
export * from "./charge";
export * from "./tpms";
export * from "./bsm";
export * from "./ap";
export * from "./aeb";
export * from "./lights";
export * from "./brake";
export * from "./alert";
export * from "./stress";
export * from "./heading";
