// RX 位元組 → 行 分拆器 ＋ 行首前綴分類（移植 tools/hud_simulator.py Sender._read_loop）。
//
// 點解要自己緩衝：Web Serial 嘅 readable 係**任意切塊**（一 read 可能半行、可能幾行），
// 韌體 log 又係以 '\n' 分行嘅文字 ⇒ 分拆器一定要跨 chunk 記住條尾，唔可以逐 chunk 當行。
// 反過來 mock 回聲都行同一條路（byte 入、見 '\n' 先出），引擎邏輯兩邊共用。
//
// buffer 上限 64 KiB（Python 一樣嘅護欄）：若果有個 source 冇換行狂吐 byte
// （燒錄模式污染 USB、波特率唔對嘅雜訊），記憶體唔可以無限升；超咗**留尾 1024 B**
// —— 留尾先唔會錯過下一行嘅開頭。⚠ 代價同 Python 一樣：爆 buffer 嗰下中間嘅
// 完整行會連埋一齊丟（少見：正常 log 每行都有 '\n'）。
import type { LogKind } from "../types";

/**
 * 裝置介面 — serial.ts／mock.ts 都實作呢個形，engine 只認呢度。
 * 讀寫完全分開：write 一次一 whole buffer（信封幀或 '~' 命令），
 * 收嘢一律經 onData 回呼（chunk 係任意切塊，唔係行）。
 */
export interface HudDevice {
  /** UI 顯示用（串口 VID:PID 或者「mock」）。 */
  label(): string;
  /** 寫出。失敗要 reject（engine 靠呢個偵測拔線／驅動炸）。 */
  write(data: Uint8Array): Promise<void>;
  /** 註冊 RX 回呼。重複呼叫 = 換 callback（每連線只綁一次）。 */
  onData(cb: (chunk: Uint8Array) => void): void;
  /** 釋放（idempotent；清理階段唔准 throw —— 同 Python finally: ser.close() 紀律）。 */
  close(): Promise<void>;
  /**
   * 可選：裝置側自己發現斷開（拔線／IO 錯誤）嘅通知。
   * mock 冇「拔線」呢個概念，所以係可選；engine 收到就同步 conn 狀態＋清 pending。
   */
  onClosed?(cb: (reason: string) => void): void;
}

/** 緩衝護欄（byte）。 */
export const RX_BUF_CAP = 64 * 1024;
/** 爆 buffer 之後保留嘅尾巴 —— 保住下一行嘅開頭。 */
export const RX_BUF_TAIL = 1024;

export class LineSplitter {
  private pending: number[] = [];
  private decoder = new TextDecoder("utf-8");

  /**
   * 餵一段位元組，回傳今次湊齊嘅完整行（已 trim；空行唔出）。
   * ⚠ 只喺收到新 chunk 時檢查上限（同 Python：append 後、split 前）——
   * 一個 chunk 入面雖然有幾行，但 chunk 本身罕有 >64 KiB，邏輯單純先唔會計錯數。
   */
  push(chunk: Uint8Array): string[] {
    for (const b of chunk) this.pending.push(b);
    if (this.pending.length > RX_BUF_CAP) {
      this.pending = this.pending.slice(this.pending.length - RX_BUF_TAIL);
    }
    const out: string[] = [];
    for (;;) {
      const nl = this.pending.indexOf(0x0a);
      if (nl < 0) break;
      const bytes = Uint8Array.from(this.pending.slice(0, nl));
      this.pending = this.pending.slice(nl + 1);
      const text = this.decoder.decode(bytes).replace(/\r+$/, "").trim();
      if (text.length > 0) out.push(text);
    }
    return out;
  }

  /** 換裝置時清半行殘留（半截舊行唔可以癡去新裝置第一行）。 */
  reset(): void {
    this.pending = [];
  }
}

// 行首前綴 → LogKind。順序唔緊要（前綴互斥），但保持同 firmware 日誌家族一致：
// [Tesla] 診斷／[LED] 燈帶 BLE／[RAW76] 1 Hz 取證／[BLEDBG] 連線診斷／
// [FSD86] 光毯重繪／[DISP] 亮度模式／[UI] 版面 log。
// ⚠ "[TeslaSerial] ..." 唔算 tesla（"Tesla" 後面係 "S" 唔係 "]"）⇒ 正確落 other。
const KINDS: ReadonlyArray<readonly [string, LogKind]> = [
  ["[Tesla]", "tesla"],
  ["[LED]", "led"],
  ["[RAW76]", "raw76"],
  ["[BLEDBG]", "bledbg"],
  ["[FSD86]", "fsd"],
  ["[DISP]", "disp"],
  ["[UI]", "ui"],
];

export function classifyLine(text: string): LogKind {
  const t = text.trimStart();
  for (const [prefix, kind] of KINDS) {
    if (t.startsWith(prefix)) return kind;
  }
  return "other";
}
