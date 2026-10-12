// HudStore — 全域外部 store（唔用框架庫）：引擎寫、React 讀。
//
// 用法：
//   · 組件：`const sent = useHud((s) => s.conn.sentFrames);`（selector 回傳穩定值）
//   · 引擎／動作：`store.editField("uiSpeed", 40)`、`store.pushLog("cmd", "~D")`
//
// 設計紀律：
//   · 每次 set 產生**新頂層 state 物件**（React useSyncExternalStore 靠 identity）；
//     slices 只喺真係改動時換新（`editField` 唔會碰 conn／log slice ⇒ 鏡頭唔跳）。
//   · 高頻欄（model／frame／ledTx／scene.tMs）每 tick 換新，正常。
//   · 日誌環上限 2000 行；`log.total` 單調遞增（同 Python Sender.led_total 用途：
//     增量拉取／「有幾多新行」）。
import { useRef, useSyncExternalStore } from "react";
import type { CarState, LogKind, LogLine, ScanReport, SelfTestReport, TpmsConfig } from "./types";
import { defaultState, defaultTpmsConfig } from "./raw76/defaults";
import { createPanelModel, type PanelModel } from "./raw76/apply";
import type { TeslaDiag } from "./raw76/tesla";
import type { LedStanding, LedTx } from "./zengge/mapping";
import type { SceneRuntime } from "./scenes/types";
import type { FirmwareTables } from "./fw/fields";

export const LOG_CAP = 2000;

export interface ConnSlice {
  mode: "mock" | "serial" | null;
  status: "idle" | "connecting" | "connected" | "error";
  portLabel: string;
  error: string | null;
  rateHz: number;
  autoTs: boolean;
  sentFrames: number;
  txBytes: number;
  rxLines: number;
}

export interface InjectSlice {
  /** 現行車況（128 欄 raw 值；控件編輯對象）。場景／斜坡唔會寫入呢度（同 Python GUI 一致：
   *  車況面板顯示用戶設定，線上實送嘅嘢睇「模型」slice）。 */
  state: CarState;
  tpms: TpmsConfig;
  presetId: string | null;
  ledPresetId: string | null;
  /** 活性斜坡顯示（engine 執行；null = 冇）。 */
  ramp: { field: string; to: number; durS: number; startedAtMs: number } | null;
}

export interface SceneSlice {
  running: SceneRuntime | null;
  durationMs: number;
  tMs: number;
}

export interface ModelSlice {
  /** 由「實際送出嘅幀」反解（本地同韌體同一份位表 ⇒ 可對帳）。 */
  model: PanelModel;
  frame: Uint8Array;
  frameIndex: number;
  /** 本 tick 鏡像幀（韌體應送嘅 LED 幀）。 */
  ledTx: LedTx[];
  /** LED 映射現行持續狀態——穩定態冇新幀時，UI 靠呢個顯示（唔會誤報「無效果」）。 */
  ledStanding: LedStanding | null;
  /** RX 收到嘅最近一條 [Tesla] 行（韌體實際回讀）。 */
  fwDiag: TeslaDiag | null;
  fwDiagRaw: string;
  /** 對應日誌 seq（掃描器等下一條用）。 */
  fwDiagSeq: number;
}

export interface LogSlice {
  lines: LogLine[];
  total: number;
}

export interface TestSlice {
  running: boolean;
  kind: string;
  progress: { done: number; total: number; label: string };
  selftest: SelfTestReport | null;
  scan: ScanReport | null;
}

export interface BootSlice {
  ready: boolean;
  error: string | null;
  tables: FirmwareTables | null;
}

export interface HudState {
  boot: BootSlice;
  conn: ConnSlice;
  inject: InjectSlice;
  scene: SceneSlice;
  model: ModelSlice;
  log: LogSlice;
  test: TestSlice;
}

function initialState(): HudState {
  return {
    boot: { ready: false, error: null, tables: null },
    conn: {
      mode: null, status: "idle", portLabel: "", error: null,
      rateHz: 10, autoTs: true, sentFrames: 0, txBytes: 0, rxLines: 0,
    },
    inject: {
      state: defaultState(),
      tpms: defaultTpmsConfig(),
      presetId: null, ledPresetId: null, ramp: null,
    },
    scene: { running: null, durationMs: 0, tMs: 0 },
    model: {
      model: createPanelModel(), frame: new Uint8Array(76), frameIndex: 0,
      ledTx: [], ledStanding: null, fwDiag: null, fwDiagRaw: "", fwDiagSeq: -1,
    },
    log: { lines: [], total: 0 },
    test: { running: false, kind: "", progress: { done: 0, total: 0, label: "" }, selftest: null, scan: null },
  };
}

export class HudStore {
  private state: HudState = initialState();
  private listeners = new Set<() => void>();

  getState = (): HudState => this.state;

  subscribe = (cb: () => void): (() => void) => {
    this.listeners.add(cb);
    return () => this.listeners.delete(cb);
  };

  private set(patch: Partial<HudState>): void {
    this.state = { ...this.state, ...patch };
    for (const cb of this.listeners) cb();
  }

  // ---- boot ----
  setBoot(boot: Partial<BootSlice>): void {
    this.set({ boot: { ...this.state.boot, ...boot } });
  }

  // ---- conn ----
  connPatch(p: Partial<ConnSlice>): void {
    this.set({ conn: { ...this.state.conn, ...p } });
  }

  countSent(bytes: number): void {
    const c = this.state.conn;
    this.connPatch({ sentFrames: c.sentFrames + 1, txBytes: c.txBytes + bytes });
  }

  // ---- inject ----
  /** 控件改一欄（清 preset 標記——唔再係任何預設態）。 */
  editField(name: string, value: number): void {
    const inj = this.state.inject;
    this.set({ inject: { ...inj, state: { ...inj.state, [name]: value }, presetId: null, ledPresetId: null } });
  }

  editFields(patch: Record<string, number>): void {
    const inj = this.state.inject;
    this.set({ inject: { ...inj, state: { ...inj.state, ...patch }, presetId: null, ledPresetId: null } });
  }

  /** 整塊替換車況（preset／zero／載入）。 */
  replaceState(state: CarState, meta: { presetId?: string | null; ledPresetId?: string | null } = {}): void {
    const inj = this.state.inject;
    this.set({
      inject: {
        ...inj, state,
        presetId: meta.presetId ?? null,
        ledPresetId: meta.ledPresetId ?? null,
      },
    });
  }

  setTpms(cfg: TpmsConfig): void {
    this.set({ inject: { ...this.state.inject, tpms: cfg } });
  }

  setRamp(ramp: InjectSlice["ramp"]): void {
    this.set({ inject: { ...this.state.inject, ramp } });
  }

  // ---- scene ----
  setScene(running: SceneRuntime | null, durationMs = 0): void {
    this.set({ scene: { running, durationMs, tMs: 0 } });
  }

  sceneProgress(tMs: number): void {
    this.set({ scene: { ...this.state.scene, tMs } });
  }

  // ---- model ----
  modelTick(model: PanelModel, frame: Uint8Array, frameIndex: number, ledTx: LedTx[], ledStanding: LedStanding | null): void {
    this.set({ model: { ...this.state.model, model, frame, frameIndex, ledTx, ledStanding } });
  }

  setFwDiag(diag: TeslaDiag, raw: string, seq: number): void {
    this.set({ model: { ...this.state.model, fwDiag: diag, fwDiagRaw: raw, fwDiagSeq: seq } });
  }

  // ---- log ----
  /** tMs：本工具單調時鐘（ms）；wall = HH:MM:SS.SSS（本地）。 */
  pushLog(kind: LogKind, text: string, tMs: number): LogLine {
    const wall = formatWall();
    const line: LogLine = { seq: this.state.log.total, tMs, wall, kind, text };
    let lines = this.state.log.lines.concat(line);
    if (lines.length > LOG_CAP) lines = lines.slice(lines.length - LOG_CAP);
    this.set({ log: { lines, total: this.state.log.total + 1 } });
    if (kind !== "cmd") {
      const c = this.state.conn;
      this.connPatch({ rxLines: c.rxLines + 1 });
    }
    return line;
  }

  clearLogs(): void {
    this.set({ log: { lines: [], total: this.state.log.total } });
  }

  // ---- test ----
  testPatch(p: Partial<TestSlice>): void {
    this.set({ test: { ...this.state.test, ...p } });
  }

  testProgress(done: number, total: number, label: string): void {
    this.set({ test: { ...this.state.test, progress: { done, total, label } } });
  }
}

function formatWall(): string {
  const d = new Date();
  const p2 = (n: number) => String(n).padStart(2, "0");
  const p3 = (n: number) => String(n).padStart(3, "0");
  return `${p2(d.getHours())}:${p2(d.getMinutes())}:${p2(d.getSeconds())}.${p3(d.getMilliseconds())}`;
}

export const store = new HudStore();

/**
 * Selector hook。回傳 store 內既有引用或 primitive 就唔使 `isEqual`；
 * selector 自建物件（例如 `s => ({ a, b })`）就傳 `shallowEqual`——否則每次都係新對象。
 * 內部用 ref 快取：同一 state 物件、舊值 `isEqual` 新值 ⇒ 沿用舊引用（唔會無限 re-render）。
 */
export function useHud<T>(selector: (s: HudState) => T, isEqual: (a: T, b: T) => boolean = Object.is): T {
  const state = useSyncExternalStore(store.subscribe, store.getState);
  const ref = useRef<{ s: HudState; v: T } | null>(null);
  if (ref.current === null || ref.current.s !== state) {
    const v = selector(state);
    if (ref.current !== null && isEqual(ref.current.v, v)) {
      ref.current = { s: state, v: ref.current.v };
    } else {
      ref.current = { s: state, v };
    }
  }
  return ref.current.v;
}

export function shallowEqual<T extends Record<string, unknown>>(a: T, b: T): boolean {
  if (Object.is(a, b)) return true;
  if (!a || !b) return false;
  const ka = Object.keys(a);
  if (ka.length !== Object.keys(b).length) return false;
  return ka.every((k) => Object.is(a[k], b[k]));
}
