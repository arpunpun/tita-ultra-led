// Web Serial 封裝（Chrome／Edge 桌面限定；http://127.0.0.1 或 https 先有 secure context）。
//
// 本檔唯一紀律：**唔准留住個 port**。Python Tk 版嘅 #1 硬教訓 —— 收工／拔線之後 fd
// 冇放，之後接燒錄工具（esptool 等）一開就 Resource busy。所以三處都做釋放：
//   · 用戶撳「斷開」：engine 先停循環 → 呢度 cancel reader、release writer、port.close()
//   · 拔線：port 'disconnect' 同 navigator.serial 'disconnect' 兩條 event 都聽；
//     收到即刻自動清理（cancel／release／close 全部吞錯），再叫 onClosed 通知 engine
//   · reader loop 嘅 read() 喺拔線時會 reject（NetworkError）—— 一樣當斷開路徑
// close() 全程吞錯、重複呼叫安全：清理失敗唔可以擋住 release（寧願 close 白做，
// 都唔好留住條線）。
import type { HudDevice } from "./lines";

/** 韌體 USB 調試通道固定波特率（同出廠 debug 映像一致）。 */
export const SERIAL_BAUD = 115200;

// 本機補聲明（唔改 src/web-serial.d.ts）：Chrome 嘅 navigator.serial 'disconnect'
// event 帶 `port` 欄，靠佢分清係咪自己條線（可能同時插住幾支 USB 裝置）。
interface SerialDisconnectEvent extends Event {
  readonly port?: SerialPort;
}

interface SerialNavigator {
  readonly serial?: Serial;
}

function msg(e: unknown): string {
  return e instanceof Error ? e.message : String(e);
}

/** navigator.serial 存在性檢查：唔喺 Chrome 桌面開就用清晰中文報錯。 */
function serialApi(): Serial {
  if (typeof navigator === "undefined") {
    throw new Error("冇 navigator：呢個工具要喺瀏覽器（Chrome／Edge）先開得");
  }
  const api = (navigator as unknown as SerialNavigator).serial;
  if (!api) {
    throw new Error(
      "此瀏覽器唔支援 Web Serial（Chrome／Edge 桌面版，經 http://127.0.0.1 或 https 開；" +
        "file:// 同 Firefox／Safari 都唔得）",
    );
  }
  return api;
}

/**
 * 開串口（requestPort 一定要喺用家手勢裡面 call —— 撳掣嗰下）。
 * 失敗原樣往上拋（engine 收咗會轉做 store.conn.error）。
 */
export async function openSerialDevice(): Promise<SerialDevice> {
  const api = serialApi();
  let port: SerialPort;
  try {
    port = await api.requestPort();
  } catch (e) {
    throw new Error(`未揀到串口（對話盒取消咗？）：${msg(e)}`);
  }
  try {
    await port.open({ baudRate: SERIAL_BAUD });
  } catch (e) {
    // 最常見：另一分頁／程式（Tk 模擬器、arduino 監看器等）仲揸住個埠。
    throw new Error(`開串口失敗（可能被其他程式／分頁佔住未放）：${msg(e)}`);
  }
  return new SerialDevice(port);
}

export class SerialDevice implements HudDevice {
  private readonly port: SerialPort;
  private readonly navSerial: Serial | null;
  private readonly labelStr: string;

  private reader: ReadableStreamDefaultReader<Uint8Array> | null = null;
  private writer: WritableStreamDefaultWriter<Uint8Array> | null = null;
  /** 寫入串行鏈：raw76 幀同 '~' 命令共用同一串口，逐次寫入一定要排隊。 */
  private writeChain: Promise<void> = Promise.resolve();

  private dataCb: ((chunk: Uint8Array) => void) | null = null;
  private closedCb: ((reason: string) => void) | null = null;

  /** close() 一旦行過就唔再收嘢／唔再通知（idempotent 嘅閘）。 */
  private closed = false;
  /** onClosed 只准響一次（port 同 navigator 兩條 event 會前後腳到）。 */
  private notifiedClose = false;

  constructor(port: SerialPort) {
    this.port = port;
    this.navSerial = (navigator as unknown as SerialNavigator).serial ?? null;
    this.labelStr = describePort(port);
    // 兩條 disconnect 都要聽：port 級（線／裝置斷）同 navigator 級（機器層面斷）。
    this.port.addEventListener("disconnect", this.onPortDisconnect);
    this.navSerial?.addEventListener("disconnect", this.onNavigatorDisconnect);
    void this.startReader();
  }

  label(): string {
    return this.labelStr;
  }

  onData(cb: (chunk: Uint8Array) => void): void {
    this.dataCb = cb;
  }

  onClosed(cb: (reason: string) => void): void {
    this.closedCb = cb;
  }

  write(data: Uint8Array): Promise<void> {
    // 一條 write reject 唔可以拖死成條鏈：鏈尾收錯，錯誤交返俾本次 caller。
    const run = this.writeChain.then(() => this.writeNow(data));
    this.writeChain = run.catch(() => undefined);
    return run;
  }

  private async writeNow(data: Uint8Array): Promise<void> {
    if (!this.writer) {
      const writable = this.port.writable;
      if (!writable) throw new Error("串口 writable 已經冇咗（拔咗線？）");
      this.writer = writable.getWriter();
    }
    await this.writer.write(data);
  }

  private async startReader(): Promise<void> {
    const readable = this.port.readable;
    if (!readable) return;
    const reader = readable.getReader();
    this.reader = reader;
    try {
      for (;;) {
        const { value, done } = await reader.read();
        if (done) break;
        if (value && value.length > 0 && !this.closed) this.dataCb?.(value);
      }
    } catch {
      // 拔線時 read() 會 reject（NetworkError）：唔當致命錯 ——
      // 'disconnect' event 先係權威訊號，但 event 未到（或未派）時呢度補一手。
      if (!this.closed) void this.handleUnplug("拔線／串口 IO 中斷");
    } finally {
      try {
        reader.releaseLock();
      } catch {
        /* 已經 release（close() 做咗）—— 唔緊要 */
      }
    }
  }

  private onPortDisconnect = (): void => {
    void this.handleUnplug("拔線（port disconnect event）");
  };

  private onNavigatorDisconnect = (ev: Event): void => {
    const p = (ev as SerialDisconnectEvent).port;
    if (p && p !== this.port) return; // 斷嘅唔係我哋條線（幾支 USB 同時插）
    void this.handleUnplug("拔線（navigator.serial disconnect event）");
  };

  /** 裝置側斷開：先自我清理（保證放埠），再通知 engine。 */
  private async handleUnplug(reason: string): Promise<void> {
    if (this.closed) return;
    await this.close();
    if (!this.notifiedClose) {
      this.notifiedClose = true;
      this.closedCb?.(reason);
    }
  }

  /**
   * 清理：cancel reader → release writer → port.close()。
   * 次序唔可以換：close() 之前一定要解鎖 reader／writer（Web Serial 規格：
   * 仲 lock 住 close() 會 reject），所以全部先解、全部吞錯。
   */
  async close(): Promise<void> {
    if (this.closed) return;
    this.closed = true;
    try {
      this.port.removeEventListener("disconnect", this.onPortDisconnect);
      this.navSerial?.removeEventListener("disconnect", this.onNavigatorDisconnect);
    } catch {
      /* removeEventListener 唔會 throw；防禦性吞 */
    }
    try {
      await this.reader?.cancel();
    } catch {
      /* 拔線後 cancel 必 throw（stream 已 errored）—— 正常 */
    }
    this.reader = null;
    try {
      this.writer?.releaseLock();
    } catch {
      /* 仲有 write 喺飛就會 throw —— 吞（該 write promise 自己會 reject） */
    }
    this.writer = null;
    try {
      await this.port.close();
    } catch {
      /* 已經斷／已經關 —— 目標只係「唔好留住 fd」，做唔到都冇嘢可做 */
    }
  }
}

/** 由 port.getInfo() 砌顯示名：有 VID/PID 出十六進位，冇就 "serial"。 */
function describePort(port: SerialPort): string {
  try {
    const info = port.getInfo();
    const { usbVendorId: vid, usbProductId: pid } = info;
    if (typeof vid === "number" && typeof pid === "number") {
      const hex = (v: number) => `0x${v.toString(16).padStart(4, "0").toUpperCase()}`;
      return `USB ${hex(vid)}:${hex(pid)}`;
    }
  } catch {
    /* 舊版 Chrome 可能冇 getInfo —— 落預設名 */
  }
  return "serial";
}
