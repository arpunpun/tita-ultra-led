// 虛擬韌體（mock 裝置）—— 冇硬件都用得嘅完整調試通道。
//
// 忠實照抄 src/TeslaSerial.cpp 嘅行為，等離線所見 = 插住板時所見：
//   · processStreamByte 4 態信封機（0 IDLE／1 見 A5／2 見 A5A5／3 收 76B，第三粒核 0x5A）
//   · '~' 命令列（'\n' 或 '\r' 結尾，buf 24 字上限，爆咗丟）
//   · ingestRaw76 → raw76ApplyTo（= applyRaw76，sticky）→ emitTeslaDiagLine 節流
//   · 1 Hz [RAW76] 取證行：格式字串由 ingestRaw76 原樣搬，欄序一個字都冇改
//     （⚠ 連 "P=%u/%u kWraw" 呢段怪字都照抄 —— 對帳工具當佢係欄位契約一部分）
//
// 兩處刻意唔抄（寫低原因，唔係漏）：
//   ① 唔抄 100 ms 位元組間逾時：engine 一次 write 就一幀／一命令，唔會寫半截；
//      Node／瀏覽器又冇 millis() 回捲問題，加 timer 淨係多個出錯面。
//   ② 唔抄 timeStamp 倒退守門：本工具默認 auto_ts 令時間戳單調；倒退只喺
//      發射端重啟先出現，離線 mock 冇呢個場景。
//   ⚠ '~' 只有喺「唔喺信封中間」先認（firmware 其實命令 handler 先行，但本通道
//     命令唔會塞喺幀中間；呢個寫法保證 payload 入面嘅 0x7E byte 唔會被當命令）。
//
// 1 Hz [RAW76] 取樣時機選擇：跟番韌體嘅閘 —— 「距上次印 ≥1000 ms 就喺呢一幀即刻印」，
// 即「每個 1 s 邊界之後嘅第一幀」順帶印。唔另開 timer：mock 冇自己嘅心跳，
// 開 timer 反而會喺冇幀嘅時候印舊數據，同韌體（一切都係 ingestRaw76 帶出）唔一致。
import type { FieldTable } from "../fw/fields";
import { applyRaw76, createPanelModel, type PanelModel } from "../raw76/apply";
import { unpackFrame, unpackSigned } from "../raw76/pack";
import { formatTeslaLine } from "../raw76/tesla";
import { FRAME_BYTES } from "../types";
import type { HudDevice } from "./lines";

const CMD_MAX = 23; // '~' ＋ 22 字（firmware s_cmdBuf[24] 嘅等價）

export class MockDevice implements HudDevice {
  private readonly table: FieldTable;

  // —— 信封狀態機（對應 m_streamState／m_streamLen／m_streamBuf）——
  private streamState = 0;
  private streamLen = 0;
  private readonly frameBuf = new Uint8Array(FRAME_BYTES);

  // —— '~' 命令累積（cmdBuf 含開頭 '~'）——
  private inCmd = false;
  private cmdBuf = "";

  // —— sticky 解碼模型：跨幀保留（= 韌體 s_car），同 applyRaw76 嘅 sticky 語義夾埋 ——
  private model: PanelModel = createPanelModel();

  // —— [Tesla] diag 節流狀態（對應 emitTeslaDiagLine 嘅 s_last_*）——
  private lastDiagMs = 0;
  private lastSpeed = -1;
  private lastGear = "";
  private lastHold = false;
  private lastDoors = 0xff;
  private lastBsm = 0xff;
  private lastTurn = 0xff;

  // —— 1 Hz [RAW76] 閘（= s_lastLogMs）——
  private lastRawLogMs = 0;

  private dataCb: ((chunk: Uint8Array) => void) | null = null;
  private closed = false;
  private readonly encoder = new TextEncoder();

  constructor(table: FieldTable) {
    this.table = table;
  }

  label(): string {
    return "mock";
  }

  onData(cb: (chunk: Uint8Array) => void): void {
    this.dataCb = cb;
  }

  write(data: Uint8Array): Promise<void> {
    if (this.closed) return Promise.resolve(); // 已收工：同「冇插線」一樣靜靜食咗
    for (const b of data) this.feed(b);
    return Promise.resolve();
  }

  async close(): Promise<void> {
    this.closed = true; // idempotent；mock 冇 fd 要還，但介面契約一致
  }

  // ---------------------------------------------------------------- 路由

  private feed(b: number): void {
    if (this.inCmd) {
      if (b === 0x0a || b === 0x0d) {
        this.inCmd = false;
        const cmd = this.cmdBuf;
        this.cmdBuf = "";
        this.handleCommand(cmd);
      } else if (this.cmdBuf.length < CMD_MAX) {
        this.cmdBuf += String.fromCharCode(b);
      } else {
        // 爆 24 字上限：同韌體一樣整條丟，之後嘅 byte 返去行信封機
        this.inCmd = false;
        this.cmdBuf = "";
        this.emit("[TeslaSerial] cmd: too long, discarded");
      }
      return;
    }
    if (this.streamState === 0 && b === 0x7e) {
      this.inCmd = true;
      this.cmdBuf = "~";
      return;
    }
    switch (this.streamState) {
      case 0:
        if (b === 0xa5) this.streamState = 1;
        return;
      case 1:
        // A5 A5 ⇒ 等第三粒；A5 之後唔係 A5 就返 IDLE
        this.streamState = b === 0xa5 ? 2 : 0;
        this.streamLen = 0;
        return;
      case 2:
        if (b === 0x5a) {
          this.streamState = 3;
          this.streamLen = 0;
        } else {
          // 第三粒唔係 0x5A ⇒ 呢粒可以再當新頭（A5 A5 A5 5A 都要食到）
          this.streamState = b === 0xa5 ? 2 : 0;
        }
        return;
      case 3:
        this.frameBuf[this.streamLen++] = b;
        if (this.streamLen === FRAME_BYTES) {
          this.streamLen = 0;
          this.streamState = 0;
          this.onFrame(this.frameBuf);
        }
        return;
      default:
        this.streamState = 0;
    }
  }

  // ---------------------------------------------------------------- 命令

  private handleCommand(raw: string): void {
    // 即時回一條「收到」痕跡（工具側 cmd 檢視用）；下面再出各命令嘅模擬回覆
    this.emit(`[UI] (mock) 收到命令：${raw}`);
    const name = raw.replace(/^~/, "").trim().toUpperCase();
    if (name === "R" || name === "RECONNECT") {
      this.emit("[TeslaSerial] (mock) reconnect requested（模擬：冇真 BLE 可連）");
    } else if (name === "D" || name === "DIAG") {
      // 對齊 teslaHandleCommandChar ~D：print [BLEDBG] (on-demand) 診斷
      this.emit("[BLEDBG] (mock) state=LINKED rssi=-52");
    } else if (name === "L" || name === "LOG") {
      this.emit("[TeslaSerial] (mock) flight log 匯出略過（mock 冇 flash 分區）");
    } else if (name === "C" || name === "CLEARLOG") {
      this.emit("[TeslaSerial] (mock) ~C：mock 冇 flash 分區，冇嘢可清");
    } else if (name === "F" || name === "F=GO" || name === "FORMAT" || name === "FORMAT=GO") {
      // 抹分區不可逆 —— mock 一律唔落刀（真實韌體亦只認 ~F=GO 先真做）
      this.emit("[TeslaSerial] (mock) 忽略 ~F（抹 log 分區不可逆，mock 唔會執行）");
    } else if (name === "SEAM" || name.startsWith("SEAM=")) {
      this.emit("[TeslaSerial] (mock) ~SEAM 已收到（mock 冇光學探針）");
    } else if (name.startsWith("RG=")) {
      this.emit("[TeslaSerial] (mock) ~RG 已收到（mock 冇 ring push 可切）");
    } else if (name === "SENT") {
      this.emit("[TeslaSerial] (mock) ~SENT → 哨兵閃動 3 下已請求（僅測試視覺）");
    } else if (name === "BYE") {
      this.emit("[TeslaSerial] (mock) ~BYE → 告別圖 5 秒預覽（唔改熄屏判定）");
    } else {
      this.emit(
        `[TeslaSerial] cmd: unknown '~${name.slice(0, 16)}' ` +
          "(known: ~R, ~D, ~L, ~C, ~F[=GO], ~SEAM[=<秒>|=OFF], ~RG=<0|1>, ~SENT, ~BYE)",
      );
    }
  }

  // ---------------------------------------------------------------- 收幀

  private onFrame(frame: Uint8Array): void {
    const now = performance.now();
    // sticky：上一幀冇覆寫嘅欄保留（同韌體 s_car 一樣，幀係 delta 語義）
    this.model = applyRaw76(this.table, frame, this.model);

    // [Tesla] diag —— 節流照 emitTeslaDiagLine：六個狀態鍵任一變 ⇒ 即印；
    // 冇變都要 ≥100 ms 先再印（純速度抖動唔算狀態鍵……速度係鍵，會即印）。
    const doors = this.model.doorBits;
    const bsmKey = ((this.model.blindSpotLevelLeft & 3) << 4) | (this.model.blindSpotLevelRight & 3);
    const turnKey = ((this.model.turnLevelLeft & 3) << 4) | (this.model.turnLevelRight & 3);
    const changed =
      this.model.speed !== this.lastSpeed ||
      this.model.gear !== this.lastGear ||
      this.model.isHold !== this.lastHold ||
      doors !== this.lastDoors ||
      bsmKey !== this.lastBsm ||
      turnKey !== this.lastTurn;
    if (changed || now - this.lastDiagMs >= 100) {
      this.lastDiagMs = now;
      this.lastSpeed = this.model.speed;
      this.lastGear = this.model.gear;
      this.lastHold = this.model.isHold;
      this.lastDoors = doors;
      this.lastBsm = bsmKey;
      this.lastTurn = turnKey;
      this.emit(formatTeslaLine(this.model));
    }

    // 1 Hz [RAW76]：閘喺幀到達時檢查（見檔頭「取樣時機」注釋）；順序同韌體：
    // diag 行先、取證行後。
    if (now - this.lastRawLogMs >= 1000) {
      this.lastRawLogMs = now;
      this.emit(this.raw76Line(frame));
    }
  }

  /** 格式字串由 TeslaSerial.cpp ingestRaw76 嘅 flightLogPrintf 原樣搬（欄序唔准郁）。 */
  private raw76Line(frame: Uint8Array): string {
    const u = (name: string): number => unpackFrame(this.table, frame, name);
    const s = (name: string): number => unpackSigned(this.table, frame, name);
    const doors =
      (u("doorStatusFL") & 1) |
      ((u("doorStatusFR") & 1) << 1) |
      ((u("doorStatusRL") & 1) << 2) |
      ((u("doorStatusRR") & 1) << 3) |
      ((u("doorStatusFrunk") & 1) << 4) |
      ((u("doorStatusTrunk") & 1) << 5);
    const dr = doors.toString(16).toUpperCase().padStart(2, "0");
    return (
      `[RAW76] ts=${u("timeStamp")} gear=${u("gear")} spd=${u("uiSpeed")} ` +
      `u=${u("distanceUnits")} hold=${u("vehicleHoldTelltaleOn")} ` +
      `P=${u("frontPower")}/${u("rearPower")} kWraw ` +
      `V=${u("battVoltage")} I=${s("smoothBattCurrent")} soc=${u("uSOE")} rng=${u("uiRange")} ` +
      `ap=${u("autopilotState")} ho=${u("autopilotHandsOnState")} chg=${u("chargeStatus")} ` +
      `hz=${u("hazardLightRequest")} L=${u("indicatorLeft")} R=${u("indicatorRight")} ` +
      `bL=${u("blindSpotRearLeft")} bR=${u("blindSpotRearRight")} dr=${dr} ` +
      `light=${u("lightingState")}/${u("lightSwitch")}/${u("highBeamStatus")} ` +
      `dp=${u("displayOn")} br=${u("displayBrightness")} steer=${u("steeringAngle") - 8192} ` +
      `tmp=${u("tempIdx")}/${u("temperature")} sentry=${u("sentryModeState")}`
    );
  }

  // ---------------------------------------------------------------- 出字

  /** 出「一行文字」＝真裝置嘅 byte chunk（補 '\n'）；engine 嘅行分拆器照食。 */
  private emit(text: string): void {
    if (this.closed || !this.dataCb) return;
    this.dataCb(this.encoder.encode(text + "\n"));
  }
}

/** 建立虛擬韌體裝置（engine.connect("mock") 用）。 */
export function createMockDevice(table: FieldTable): MockDevice {
  return new MockDevice(table);
}
