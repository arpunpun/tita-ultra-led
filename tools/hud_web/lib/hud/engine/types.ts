// 注入引擎契約 — Agent A 實現（engine/create.ts），B／D／E 依此編程。
//
// 引擎做咩：
//   · 10 Hz（可調）循環：取 store.inject.state → pack 76B → 信封 → 裝置寫出；
//     同時本地反解（applyRaw76）→ store.modelTick（＋LED 鏡像幀）
//   · auto_ts：每幀覆寫 timeStamp = 現在 Unix 秒（對齊 Python Sender.auto_ts）
//   · ramp：逐幀線性插值（Python Sender.set_ramp 移植；只在「線上值」生效，唔改 store 車況）
//   · 場景：每 tick 由 DEFAULTS⊕seed 重新 copy → scene.timeline(tMs) → 線上值
//   · RX：行分割 → 分 kind → store.pushLog；[Tesla] 行另 parse → store.setFwDiag
//   · 拔線／斷開：一律釋放（Web Serial port.close() / reader.cancel()）——
//     對齊 Python「唔留 fd，燒錄工具唔會食 Resource busy」紀律
import type { CarState, TpmsConfig } from "../types";
import type { TeslaDiag } from "../raw76/tesla";
import type { FieldTable } from "../fw/fields";
import type { SceneDef } from "../scenes/types";

export type ConnectMode = "serial" | "mock";

export interface TeslaDiagEvent {
  seq: number;        // 對應 store.log 序（掃描器等 ≥ sinceSeq 用）
  tMs: number;
  raw: string;
  diag: TeslaDiag;
}

export interface HudEngineApi {
  /** 連接裝置（serial：開 Web Serial 選擇器；mock：虛擬韌體回聲）。失敗丟出 Error（含原因）。 */
  connect(mode: ConnectMode): Promise<void>;
  /** 斷開並釋放：先停循環 → 關 reader → close()；重複呼叫安全。 */
  disconnect(): Promise<void>;
  connected(): boolean;

  /** '~' 命令（自動補 "\n"；唔帶 '~' 前綴都收，調用者自理）。 */
  sendCommand(text: string): void;

  setRate(hz: number): void;
  setAutoTs(on: boolean): void;

  /** 急煞等：本幀起對 field 做 durS 秒斜坡到 to（起點 = 當前線上值）。 */
  setRamp(field: string, to: number, durS: number): void;

  /** 套 GUI preset（scenes/presets.ts 語義）：整塊替換 store 車況＋tpms。 */
  applyPreset(id: string): void;
  /** 套 LED 效果 preset：整塊替換 ＋（有 ramp 定義就）setRamp。 */
  applyLedPreset(id: string): void;

  /** 場景驅動：即刻由 t=0 起跑；loop=true 到尾自動重播。 */
  setScene(id: string, loop: boolean): void;
  clearScene(): void;

  /** 掃描器用：即刻送一幀（唔等節奏），回傳送出後嘅 frameIndex。 */
  sendOnce(state: CarState, tpms: TpmsConfig): number;
  /** 等下一條 ≥ sinceSeq 嘅 [Tesla] 回讀（mock：即時；serial：真韌體；逾時 null）。 */
  waitTesla(sinceSeq: number, timeoutMs: number): Promise<TeslaDiagEvent | null>;

  /** 俾 UI 顯示嘅「線上值」快照（場景／斜坡生效中嘅）。 */
  wireState(): CarState;
}

export interface EngineDeps {
  /** 韌體位表（app 啟動時 loadFirmwareTables() 載入）。 */
  table: FieldTable;
  /** 場景查表（scenes/sequences 註冊表；由 app 外殼注入，避免 engine↔scenes 循環依賴）。 */
  findScene: (id: string) => SceneDef | undefined;
}
