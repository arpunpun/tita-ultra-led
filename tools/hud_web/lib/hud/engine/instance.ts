// 引擎單例門面 — 組件用 `getEngine()`（未 boot 完 = null），外殼開機時 `setEngine()`。
// 分開一個檔嘅原因：create.ts（Agent A）唔牽涉單例；組件（C/D/E）唔牽涉建立流程，
// 兩邊都唔會互相 import 出環。
import type { HudEngineApi } from "./types";

let current: HudEngineApi | null = null;

export function setEngine(engine: HudEngineApi | null): void {
  current = engine;
}

export function getEngine(): HudEngineApi | null {
  return current;
}

/** 要 engine 但唔想各處跑 null 檢查（boot 未完成就掣都唔該撳得入）。 */
export function requireEngine(): HudEngineApi {
  if (!current) throw new Error("engine 未初始化（boot 未完成？）");
  return current;
}
