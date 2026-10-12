// 場景／預設型別 — 取代 Python 兩套機制：
//   · GUI preset（hud_simulator.py preset()：DEFAULTS ＋ updates，一鍵擺好一組車況）
//   · inject_scenarios.py 生成器（10 Hz 逐幀 yield state）
//
// 網頁版嘅改進：場景 = **t 嘅純函式** timeline(tMs)（唔係生成器）⇒ 可任意 seek、
// 可重播、可做「全狀態掃描」時逐步對帳。引擎每 tick 由 seed 重新 copy 再交 timeline，
// 所以場景唔可以靠上一幀嘅殘留值（累加類要寫成 t 嘅式子）。
import type { CarState, TpmsConfig } from "../types";

export type SceneGroup =
  | "carpet" | "turn" | "gear" | "speed" | "charge" | "tpms"
  | "bsm" | "ap" | "aeb" | "lights" | "brake" | "alert" | "stress" | "heading";

export interface SceneDef {
  id: string;
  name: string;          // 顯示名（中文短句）
  group: SceneGroup;
  desc: string;          // 一句：呢個場景驗咩（顯示喺場景卡）
  durationMs: number;    // timeline 總長；引擎可按 loop 重播
  /** 場景 seed：timeline 每 tick 由 DEFAULTS ⊕ seed 起跑（對齊 Python 生成器開頭 dict(DEFAULTS)）。 */
  seed?: Partial<CarState>;
  /** seed 期 TPMS（冇 ⇒ default_tpms_cfg()）。 */
  seedTpms?: Partial<TpmsConfig>;
  /** LED 可驗證場景：全程必須出現嘅 ZenggeEffect id（場景掃描嘅期望值）。 */
  expectFx?: number[];
  /** t 嘅純函式：絕對值寫入，唔准讀上一幀。 */
  timeline: (tMs: number, s: CarState, tpms: TpmsConfig) => void;
}

export interface PresetDef {
  id: string;
  name: string;
  desc: string;
  /** DEFAULTS ⊕ state（Python preset() 語義：整塊替換，唔係喺現況上 patch）。 */
  state: Partial<CarState>;
  /** 有 ⇒ DEFAULTS-ish tpms ⊕ 此 partial；冇 ⇒ 保留現行 TPMS 設定（Python 語義）。 */
  tpms?: Partial<TpmsConfig>;
}

/** LED 效果觸發 preset（hud_simulator.py LED_EFFECT_PRESETS）。 */
export interface LedEffectPresetDef {
  id: string;
  label: string;
  note?: string;         // 警語（例如 welcome：韌體冇觸發者）
  state: Partial<CarState>;
  /** 額外斜坡（急煞專用：FX_HARD_BRAKE 食 300 ms 減速窗，靜態值唔會觸發）。 */
  ramp?: { field: string; to: number; durS: number };
}

export interface SceneRuntime {
  id: string;
  startedAtMs: number;
  loop: boolean;
}
