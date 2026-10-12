// 場景物化 — 引擎同離線掃描（Agent B）共用，保證同一 t 產生同一車況。
import type { CarState, TpmsConfig } from "../types";
import { defaultTpmsConfig } from "../raw76/defaults";
import type { SceneDef } from "./types";
import { mergeDefaults } from "./presets";

/** t（ms，自場景起跑計）→ 完整車況＋TPMS。t 越界夾到 [0, durationMs]（純函式）。 */
export function materializeScene(
  scene: SceneDef,
  tMs: number,
  baseTpms?: TpmsConfig,
): { state: CarState; tpms: TpmsConfig } {
  const t = Math.max(0, Math.min(scene.durationMs, tMs));
  const state = mergeDefaults(scene.seed);
  const tpms: TpmsConfig = baseTpms
    ? { ...baseTpms, pressure: [...baseTpms.pressure], soft: [...baseTpms.soft], hard: [...baseTpms.hard] }
    : defaultTpmsConfig();
  if (scene.seedTpms) Object.assign(tpms, scene.seedTpms);
  scene.timeline(t, state, tpms);
  return { state, tpms };
}
