// 共用基礎型別 — raw76 注入台全集共用，唔准各處自建同義型。

/** raw76 欄值：欄名 → raw 整數（bool 欄一律 0/1）。timeStamp 為 Unix 秒。 */
export type CarState = Record<string, number>;

export interface TpmsConfig {
  enabled: boolean;
  /** 每輪 raw（×0.025 bar），序 FL/FR/RL/RR == 協議 location 0..3 */
  pressure: number[];
  soft: boolean[];
  hard: boolean[];
}

export type LogKind =
  | "tesla"  // [Tesla] diag（fixture：Speed/Gear/HOLD/…）
  | "led"    // [LED] 燈帶 BLE client log
  | "raw76"  // [RAW76] 1 Hz 取證行
  | "bledbg" // [BLEDBG] 連線診斷
  | "fsd"    // [FSD86] 光毯重繪計數
  | "disp"   // [DISP] 亮度模式
  | "ui"     // [UI] 版面 log
  | "cmd"    // 本工具發出（'~' 命令／連接事件）
  | "other";

export interface LogLine {
  /** 全場遞增序號（增量拉取用） */
  seq: number;
  tMs: number;
  /** HH:MM:SS.SSS 本地時刻 */
  wall: string;
  kind: LogKind;
  text: string;
}

export const FRAME_BYTES = 76;

/** USB 調試通道信封：A5 A5 5A ＋ 76B payload（同 TeslaSerial::processStreamByte 契約）。 */
export const ENVELOPE = Uint8Array.from([0xa5, 0xa5, 0x5a]);

export const clamp = (v: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, v));

// ---------------------------------------------------------------- 測試台型別

export interface SelfTestCase {
  id: string;
  name: string;
  group: "align" | "pack" | "apply" | "tesla" | "zengge" | "scene" | "led";
  pass: boolean;
  detail: string;    // 證據一句（數字／期望 vs 實際），唔准「應該冇問題」
}

export interface SelfTestReport {
  ranAtMs: number;
  cases: SelfTestCase[];
  pass: number;
  fail: number;
}

/** 掃描行：一個狀態／場景 × 期望 vs 實際。 */
export interface ScanRow {
  id: string;
  label: string;
  expect: string;
  got: string;
  pass: boolean;
  note?: string;
}

export interface ScanReport {
  kind: "led" | "state" | "scene";
  ranAtMs: number;
  rows: ScanRow[];
  pass: number;
  fail: number;
}

