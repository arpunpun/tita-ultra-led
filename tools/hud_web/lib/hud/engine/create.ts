// 注入引擎實現（createHudEngine）—— 移植 tools/hud_simulator.py 嘅 Sender ＋ 掃描需求。
//
// 每 tick（默認 10 Hz）做嘅事，次序同 Python run() 一致：
//   ① 合成「線上車況」：場景（t 純函式重生成）> 斜坡（逐幀線性插值）> GUI 注入態；
//      autoTs 開 ⇒ 每幀覆寫 timeStamp = 現在 Unix 秒
//   ② muxTpms（第 N 幀報第 N%4 輪）→ packFrame → A5 A5 5A＋76B → 裝置寫出
//   ③ 本地反解**同一幀**（prevModel 跨 tick 帶，sticky 同韌體 s_car 一致）
//      → LED 鏡像 tick → store.modelTick（模型／幀／鏡像幀一齊俾 UI 對帳）
//   RX 行唔喺 tick 度做：裝置 onData → 行分拆 → 分類 → pushLog（[Tesla] 另 parse）
//
// 紀律（同 Python 硬教訓對齊）：
//   · 寫入失敗唔可以靜靜死：留 log＋conn.error＋放埠，等用家即刻見到
//   · 斷開／拔線一律先停循環再放裝置（次序反咗會喺 cancel reader 前再寫一幀）
//   · 場景／斜坡只影響線上值，**唔准寫 store.inject.state**（GUI 面板係用家財產）
import { store } from "../store";
import { ENVELOPE, FRAME_BYTES, type CarState, type TpmsConfig } from "../types";
import { defaultTpmsConfig, muxTpms } from "../raw76/defaults";
import { packFrame } from "../raw76/pack";
import { applyRaw76, createPanelModel, type PanelModel } from "../raw76/apply";
import { parseTeslaLine } from "../raw76/tesla";
import { LedMappingEngine, type LedTx } from "../zengge/mapping";
import { findGuiPreset, findLedPreset, mergeDefaults } from "../scenes/presets";
import { materializeScene } from "../scenes/runtime";
import type { SceneDef } from "../scenes/types";
import { LineSplitter, classifyLine, type HudDevice } from "../device/lines";
import { openSerialDevice } from "../device/serial";
import { createMockDevice } from "../device/mock";
import type { ConnectMode, EngineDeps, HudEngineApi, TeslaDiagEvent } from "./types";

/** 落後於節奏時最多連補幾幀，之後同鐘重新對齊（防背景分頁爆幾百幀）。 */
const MAX_CATCHUP = 5;

interface RampState {
  field: string;
  from: number;
  to: number;
  startedAtMs: number;
  durMs: number;
}

interface SceneSession {
  def: SceneDef;
  loop: boolean;
  startedAtMs: number;
}

interface TeslaWaiter {
  sinceSeq: number;
  finish: (ev: TeslaDiagEvent | null) => void;
}

/** 一 tick／一查詢用嘅線上值合成結果（純函式部分）。 */
interface ComposedWire {
  wire: CarState;
  tpms: TpmsConfig;
  /** 場景相對時間（ms；未 clamp）——null = 冇場景。 */
  sceneT: number | null;
  /** 場景總長（ms）——同 sceneT 一齊非 null。 */
  sceneDurationMs: number | null;
  /** 非 loop 場景已到尾（呢一幀照出尾態，跟住要清）——null = 未完成／冇場景。 */
  sceneDoneId: string | null;
  /** 斜坡喺呢一 tick 完成（完成幀 = 終值；跟住清）。 */
  rampDone: boolean;
}

function msg(e: unknown): string {
  return e instanceof Error ? e.message : String(e);
}

class HudEngine implements HudEngineApi {
  private readonly deps: EngineDeps;

  private device: HudDevice | null = null;
  private readonly splitter = new LineSplitter();
  private readonly led = new LedMappingEngine();

  /** 由實際送出嘅幀反解嘅黏性模型（同韌體 s_car 一樣，跨 tick／跨幀保留）。 */
  private prevModel: PanelModel = createPanelModel();
  /** 已送出幀數；同時係下一幀嘅 TPMS mux 輪次（第 0 幀 = FL）。 */
  private frameIndex = 0;
  /** 開機 LED 幀（3B 23）：連線後第一次 modelTick 夾埋出。 */
  private bootTx: LedTx | null = null;
  /** 最近一條 [Tesla] 回讀（waitTesla 即時命中＋事件酬載用）。 */
  private lastTesla: TeslaDiagEvent | null = null;

  private scene: SceneSession | null = null;
  private ramp: RampState | null = null;

  // —— 單調鐘排程（performance.now()；同 wall clock 無關）——
  private running = false;
  private loopTimer: ReturnType<typeof setTimeout> | null = null;
  private nextTickMs = 0;
  private catchUp = 0;

  private readonly waiters = new Set<TeslaWaiter>();
  private readonly encoder = new TextEncoder();

  constructor(deps: EngineDeps) {
    this.deps = deps;
  }

  // ---------------------------------------------------------------- 連線

  async connect(mode: ConnectMode): Promise<void> {
    await this.disconnect(); // 換裝置／重連前先徹底清（唔准兩條鏈搶同一 store）
    store.connPatch({ mode, status: "connecting", error: null, portLabel: "" });
    let dev: HudDevice;
    try {
      dev = mode === "serial" ? await openSerialDevice() : createMockDevice(this.deps.table);
    } catch (e) {
      // 唔吞：ConnectionBar 靠 throw 顯示原因（serial 佔埠／未揀埠等）
      store.connPatch({ status: "error", error: msg(e), mode: null });
      throw e instanceof Error ? e : new Error(msg(e));
    }

    this.device = dev;
    this.splitter.reset();
    this.prevModel = createPanelModel(); // 每個 session 由白紙起（同 Python 每次開 Sender 一樣）
    this.frameIndex = 0;
    this.lastTesla = null;
    this.led.reset();
    this.bootTx = this.led.beginTx(); // 鏡像韌體開機 3B 23 開燈
    dev.onData(this.handleChunk);
    dev.onClosed?.((reason) => this.handleDeviceClosed(reason));

    const label = dev.label();
    store.connPatch({ mode, status: "connected", portLabel: label, error: null });
    store.pushLog(
      "cmd",
      mode === "serial" ? `已連線串口 ${label}` : "已連上模擬裝置（虛擬韌體，離線可玩）",
      this.mono(),
    );
    this.startLoop();
  }

  async disconnect(): Promise<void> {
    this.stopLoop();
    const dev = this.device;
    const wasMode = store.getState().conn.mode;
    this.device = null;
    this.stopSceneIfAny();
    this.stopRampIfAny();
    this.finishWaiters(null);
    if (dev) {
      try {
        await dev.close(); // serial：cancel reader → release writer → port.close()
      } catch {
        /* 清理唔准 throw —— 目標係放埠，唔係報錯 */
      }
    }
    const conn = store.getState().conn;
    if (conn.mode !== null || conn.status !== "idle") {
      store.connPatch({ status: "idle", mode: null, portLabel: "", error: null });
    }
    if (wasMode !== null) {
      store.pushLog("cmd", wasMode === "serial" ? "已斷開（串口已釋放）" : "已斷開模擬裝置", this.mono());
    }
  }

  connected(): boolean {
    return this.device !== null;
  }

  // ---------------------------------------------------------------- 命令

  sendCommand(text: string): void {
    const t = text.trim();
    if (t.length === 0) return;
    const line = (t.startsWith("~") ? t : `~${t}`) + "\n"; // 命令收口靠 '\n'（韌體 cmdBuf 讀到換行先處理）
    const now = this.mono();
    if (!this.device) {
      store.pushLog("cmd", `未連線，命令食唔到：${t}`, now);
      return;
    }
    // 唔 await：命令同幀共用裝置寫隊列；寫炸係 hard failure，留痕等收工路徑報
    void this.device.write(this.encoder.encode(line)).catch((e) => {
      store.pushLog("cmd", `命令寫入失敗：${msg(e)}`, this.mono());
    });
    store.pushLog("cmd", `已送 ${line.trim()}`, now);
  }

  setRate(hz: number): void {
    // 週期由 pump／tick 每次重讀 store（max(1, hz)）⇒ 呢度淨係擺低數
    store.connPatch({ rateHz: hz });
  }

  setAutoTs(on: boolean): void {
    store.connPatch({ autoTs: on });
  }

  // ---------------------------------------------------------------- 斜坡

  setRamp(field: string, to: number, durS: number): void {
    const durMs = Math.max(50, durS * 1000); // Python：max(0.05, dur)
    const startedAtMs = this.mono();
    const from = Math.trunc(this.currentWireValue(field)); // 起點 = 觸發一刻嘅線上值快照
    this.ramp = { field, from, to: Math.trunc(to), startedAtMs, durMs };
    // UI 顯示用（engine 內部先係真值；store 呢格只係「有斜坡行緊」嘅燈）
    store.setRamp({ field, to: Math.trunc(to), durS: Math.max(0.05, durS), startedAtMs });
  }

  private currentWireValue(field: string): number {
    // 快照鏈：場景現算 > 斜坡現時插值 > GUI 注入態 —— 唔用「上一幀實送值」：
    // preset 一撳會即刻 replaceState（hard_brake：uiSpeed=80）再 setRamp，
    // Python 語義係由新推嘅 80 起坡（80→20）；攞舊幀值會變 0→20，效果完全唔同。
    const v = this.composeWire(this.mono()).wire[field];
    return typeof v === "number" ? v : 0;
  }

  private stopRampIfAny(): void {
    const active = this.ramp !== null || store.getState().inject.ramp !== null;
    this.ramp = null;
    if (active) store.setRamp(null);
  }

  // ---------------------------------------------------------------- preset

  applyPreset(id: string): void {
    const p = findGuiPreset(id);
    if (!p) throw new Error(`搵唔到 GUI preset：${id}`);
    // Python preset()：DEFAULTS ⊕ state 整塊替換（唔係喺現況上 patch）
    store.replaceState(mergeDefaults(p.state), { presetId: id });
    if (p.tpms) {
      // Python：有 tpms override 先用 DEFAULTS-ish tpms ⊕ override（partial 唔夠嘅欄補默認）
      const base = defaultTpmsConfig();
      store.setTpms({
        enabled: p.tpms.enabled ?? base.enabled,
        pressure: [...(p.tpms.pressure ?? base.pressure)],
        soft: [...(p.tpms.soft ?? base.soft)],
        hard: [...(p.tpms.hard ?? base.hard)],
      });
    }
    store.pushLog("cmd", `套用 preset：${p.name}（${p.id}）`, this.mono());
  }

  applyLedPreset(id: string): void {
    const p = findLedPreset(id);
    if (!p) throw new Error(`搵唔到 LED preset：${id}`);
    store.replaceState(mergeDefaults(p.state), { ledPresetId: id });
    store.pushLog("cmd", `套用 LED preset：${p.label}（${p.id}）`, this.mono());
    // 急煞類 ramp：未連線唔起（同 Python：未連接唔好 call set_ramp；連上後再撳先有）
    if (p.ramp && this.device) this.setRamp(p.ramp.field, p.ramp.to, p.ramp.durS);
  }

  // ---------------------------------------------------------------- 場景

  setScene(id: string, loop: boolean): void {
    const def = this.deps.findScene(id);
    if (!def) throw new Error(`搵唔到場景：${id}`);
    const startedAtMs = this.mono();
    this.scene = { def, loop, startedAtMs };
    store.setScene({ id, startedAtMs, loop }, def.durationMs);
  }

  clearScene(): void {
    if (this.scene === null) return; // 重複呼叫安全（UI 停場景掣可以盲撳）
    this.stopSceneIfAny();
  }

  /** 場景收尾留痕由 tick／UI 各自負責，呢度淨係清 session 同 store.scene。 */
  private stopSceneIfAny(): void {
    this.scene = null;
    store.setScene(null);
  }

  // ---------------------------------------------------------------- 即時／等待

  sendOnce(state: CarState, tpms: TpmsConfig): number {
    const dev = this.device;
    if (!dev) throw new Error("未連線：sendOnce 要有裝置先寫得");
    // 掃描器：即寫一幀（唔理節奏），唔碰線上狀態、唔碰 store.model，只記數
    const frame = packFrame(this.deps.table, muxTpms(state, tpms, this.frameIndex));
    const tx = new Uint8Array(ENVELOPE.length + FRAME_BYTES);
    tx.set(ENVELOPE, 0);
    tx.set(frame, ENVELOPE.length);
    void dev.write(tx).catch((e) => {
      store.pushLog("cmd", `掃描幀寫入失敗：${msg(e)}`, this.mono());
    });
    this.frameIndex += 1;
    store.countSent(tx.length);
    return this.frameIndex; // 送出後嘅 frameIndex（= 已送幀數）
  }

  waitTesla(sinceSeq: number, timeoutMs: number): Promise<TeslaDiagEvent | null> {
    return new Promise<TeslaDiagEvent | null>((resolve) => {
      let settled = false;
      let unsub: (() => void) | null = null;
      let timer: ReturnType<typeof setTimeout> | null = null;
      const waiter: TeslaWaiter = {
        sinceSeq,
        finish: (ev) => {
          if (settled) return;
          settled = true;
          if (unsub) unsub();
          if (timer !== null) clearTimeout(timer);
          this.waiters.delete(waiter);
          resolve(ev);
        },
      };
      // 已經有 ≥ sinceSeq 嘅回讀（掃描器「先讀水位再入場」就有呢種時序）⇒ 即刻返
      const ready = this.lastTesla;
      if (ready && ready.seq >= sinceSeq) {
        resolve(ready);
        return;
      }
      this.waiters.add(waiter);
      unsub = store.subscribe(() => {
        const ev = this.lastTesla;
        if (ev && ev.seq >= sinceSeq) waiter.finish(ev);
      });
      timer = setTimeout(() => waiter.finish(null), Math.max(0, timeoutMs));
    });
  }

  wireState(): CarState {
    return this.composeWire(this.mono()).wire;
  }

  // ---------------------------------------------------------------- 排程

  private mono(): number {
    // 單調鐘：log tMs／場景 t／斜坡插值全部用佢（秒級 wall clock 會跳，唔可以用）
    return performance.now();
  }

  private rateHz(): number {
    // 每次排程／每 tick 重讀（Python poll_stat 每 500 ms 都即讀；改 Hz 唔使重連）
    return Math.max(1, store.getState().conn.rateHz);
  }

  private startLoop(): void {
    this.running = true;
    this.catchUp = 0;
    this.nextTickMs = this.mono();
    this.pump();
  }

  private stopLoop(): void {
    this.running = false;
    if (this.loopTimer !== null) {
      clearTimeout(this.loopTimer);
      this.loopTimer = null;
    }
  }

  private readonly pumpBound = (): void => {
    this.loopTimer = null;
    this.pump();
  };

  private pump(): void {
    if (!this.running || !this.device) return;
    const now = this.mono();
    if (now < this.nextTickMs - 1) {
      // setTimeout 早觸發（防禦）：未到點唔出幀，再排
      this.scheduleNext(now);
      return;
    }
    void this.tick(now).finally(() => {
      if (!this.running) return;
      this.nextTickMs += 1000 / this.rateHz();
      this.scheduleNext(this.mono());
    });
  }

  private scheduleNext(now: number): void {
    const periodMs = 1000 / this.rateHz();
    if (now - this.nextTickMs > periodMs) {
      // 落後超過一個週期（背景分頁被節流到秒／分鐘級）：最多即時補 MAX_CATCHUP 幀，
      // 跟住直接對錶 —— 唔准一次爆幾百幀（Python run() 落後係直接 resync，呢度寬容幾幀）
      if (this.catchUp < MAX_CATCHUP) {
        this.catchUp += 1;
      } else {
        this.catchUp = 0;
        this.nextTickMs = now;
      }
      this.loopTimer = setTimeout(this.pumpBound, 0);
      return;
    }
    this.catchUp = 0;
    this.loopTimer = setTimeout(this.pumpBound, Math.max(0, this.nextTickMs - now));
  }

  // ---------------------------------------------------------------- 一 tick

  private async tick(nowMs: number): Promise<void> {
    const dev = this.device;
    if (!dev) return;

    const composed = this.composeWire(nowMs);
    // 場景進度每 tick 交 store（完成 tick 之後 setScene(null) 會即刻蓋過，冇矛盾）
    if (composed.sceneT !== null && composed.sceneDurationMs !== null) {
      store.sceneProgress(Math.min(composed.sceneT, composed.sceneDurationMs));
    }
    // 場景收尾：呢一幀照出尾態（runtime 已 clamp），跟住即清＋留痕；下一幀 fallback GUI 注入
    if (composed.sceneDoneId !== null) {
      this.stopSceneIfAny();
      store.pushLog("cmd", `場景完成：${composed.sceneDoneId}`, nowMs);
    }
    if (composed.rampDone) this.stopRampIfAny();

    let frame: Uint8Array;
    const tx = new Uint8Array(ENVELOPE.length + FRAME_BYTES);
    // TPMS mux 用「寫出前」嘅 frameIndex ⇒ 第 0 幀報 FL；pack 失敗一樣走失敗路徑
    const packIndex = this.frameIndex;
    try {
      frame = packFrame(this.deps.table, muxTpms(composed.wire, composed.tpms, packIndex));
      tx.set(ENVELOPE, 0);
      tx.set(frame, ENVELOPE.length);
      await dev.write(tx);
    } catch (e) {
      await this.failInject(e, nowMs);
      return;
    }
    this.frameIndex = packIndex + 1;
    store.countSent(tx.length); // 79 B＝3 信封＋76 幀（同 Python tx_frames 對帳）

    // 本地反解同一幀（sticky：prevModel 跨 tick 帶）+ LED 鏡像幀
    this.prevModel = applyRaw76(this.deps.table, frame, this.prevModel);
    const ledTx = this.led.tick(this.prevModel, nowMs, { ready: true, keepalive: true });
    const boot = this.bootTx;
    this.bootTx = null;
    if (boot) ledTx.unshift(boot);
    // model.frameIndex 用「打包時」索引：面板反解嘅同一幀，mux 輪／對帳先一致（差一會永遠報 mismatch）
    store.modelTick(this.prevModel, frame, packIndex, ledTx, this.led.snapshot());
  }

  /** 合成線上車況（純函式部分；tick 同 wireState() 共用，唔准兩份邏輯）。 */
  private composeWire(nowMs: number): ComposedWire {
    const inject = store.getState().inject;
    let tpms: TpmsConfig = inject.tpms;
    let wire: CarState;
    let sceneT: number | null = null;
    let sceneDurationMs: number | null = null;
    let sceneDoneId: string | null = null;
    let rampDone = false;

    let rampHit: number | null = null;
    if (this.ramp) {
      const p = (nowMs - this.ramp.startedAtMs) / this.ramp.durMs;
      if (p >= 1) {
        rampHit = this.ramp.to;
        rampDone = true;
      } else {
        rampHit = Math.trunc(this.ramp.from + (this.ramp.to - this.ramp.from) * Math.max(0, p));
      }
    }

    if (this.scene) {
      // 場景：t 由單調鐘現算（唔累加，免 setTimeout 抖動累積）；loop 就 t %= duration
      const sc = this.scene;
      const dur = sc.def.durationMs;
      const t = nowMs - sc.startedAtMs;
      const tEff = sc.loop && dur > 0 ? t % dur : t;
      const mat = materializeScene(sc.def, tEff, inject.tpms);
      wire = mat.state;
      tpms = mat.tpms; // 同一份 call 出嘅 tpms 用嚟 mux（seedTpms 要生效）
      sceneT = tEff;
      sceneDurationMs = dur;
      if (!sc.loop && t >= dur) sceneDoneId = sc.def.id;
    } else if (rampHit !== null && this.ramp) {
      // 斜坡淨係覆寫線上值一格；其餘跟 GUI 現況（注入態本身唔准改）
      wire = { ...inject.state, [this.ramp.field]: rampHit };
    } else {
      wire = inject.state;
    }

    if (store.getState().conn.autoTs) {
      wire = { ...wire, timeStamp: Math.floor(Date.now() / 1000) };
    }
    return { wire, tpms, sceneT, sceneDurationMs, sceneDoneId, rampDone };
  }

  // ---------------------------------------------------------------- RX

  private readonly handleChunk = (chunk: Uint8Array): void => {
    const tMs = this.mono();
    for (const text of this.splitter.push(chunk)) {
      const kind = classifyLine(text);
      const line = store.pushLog(kind, text, tMs);
      if (kind === "tesla") {
        const diag = parseTeslaLine(text);
        if (diag) {
          // 先記事件（waiters 嘅 store 訂閱會即刻讀 lastTesla），再入 store
          this.lastTesla = { seq: line.seq, tMs, raw: text, diag };
          store.setFwDiag(diag, text, line.seq);
        }
      }
    }
  };

  // ---------------------------------------------------------------- 收工路徑

  /** 裝置側斷開（拔線／IO 中斷）：serial.ts 已經自己放咗埠，呢度同步 store。 */
  private handleDeviceClosed(reason: string): void {
    if (this.device === null && this.loopTimer === null) return; // 已經由 disconnect／failInject 收咗
    this.stopLoop();
    this.device = null;
    this.stopSceneIfAny();
    this.stopRampIfAny();
    this.finishWaiters(null);
    const t = this.mono();
    store.pushLog("cmd", `串口拔線（cord unplugged）：${reason}；port 已釋放`, t);
    store.connPatch({ status: "error", mode: null, portLabel: "", error: "串口中斷（已釋放埠）" });
  }

  /** 寫入／pack 失敗：同 Python run() 一樣 —— 停循環、留痕、放埠，唔可以靜靜死。 */
  private async failInject(e: unknown, nowMs: number): Promise<void> {
    this.stopLoop();
    const dev = this.device;
    this.device = null;
    this.stopSceneIfAny();
    this.stopRampIfAny();
    this.finishWaiters(null);
    const m = msg(e);
    store.pushLog("cmd", `注入幀失敗：${m}（已停循環、放埠）`, nowMs);
    if (dev) {
      try {
        await dev.close();
      } catch {
        /* 收工路徑唔准 throw */
      }
    }
    store.connPatch({ status: "error", mode: null, portLabel: "", error: `注入中止：${m}` });
  }

  private finishWaiters(ev: TeslaDiagEvent | null): void {
    // 斷開時所有 pending 即刻返 null（掃描器唔應該呆等到 timeout）
    for (const w of [...this.waiters]) w.finish(ev);
  }
}

export function createHudEngine(deps: EngineDeps): HudEngineApi {
  return new HudEngine(deps);
}
