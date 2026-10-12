// 掃描器（離線對帳）— 三條：LED 效果矩陣、場景全程 LED、全欄狀態往返。
//
// 架構同 checks.ts 一致：computeXxx(table[, onStep]) 係純核心（唔摸 store／React，
// /tmp 拎真位表直接照跑）；runXxx() 只做「測試鎖（test.running）＋進度呼吸＋報告落
// store.test.scan」。測試鎖係硬規矩：兩條測試同時跑會爭 seq／攪亂對帳。
import { loadFirmwareTables, type FieldTable } from "../fw/fields";
import { applyRaw76, createPanelModel } from "../raw76/apply";
import { defaultTpmsConfig, muxTpms, steer } from "../raw76/defaults";
import { packFrame, unpackFrame } from "../raw76/pack";
import { LED_EFFECT_PRESETS, mergeDefaults } from "../scenes/presets";
import { materializeScene } from "../scenes/runtime";
import { SEQUENCES } from "../scenes/sequences";
import { ZenggeEffect, ZENGGE_EFFECT_NAMES } from "../zengge/encode";
import { LedMappingEngine } from "../zengge/mapping";
import type { ScanReport, ScanRow } from "../types";
import type { TestStep } from "./checks";

/**
 * LED 矩陣期望值（per LED_EFFECT_PRESETS id）。null = 合格條件係「冇任何效果幀」。
 *
 * ⚠ BSM：bsm_left／bsm_right 兩粒 preset 落嘅係 **L2**（blindSpotRearLeft=2），而
 * LedLink.cpp `bsmStrongL = (盲區 && 同向燈) || level==2` ⇒ L2 一定升 STRONG；
 * L1（_l1 兩行）先係 WARN。spec 矩陣表寫「bsm_left→BSM_WARN」係 L1 語義擺錯喺
 * L2 preset 上面 —— 以韌體映射為準（矩陣表按 preset 實際 raw 值修正）。
 */
const MATRIX_EXPECT: Record<string, { fx: number[] | null; note?: string }> = {
  turn_left: { fx: [ZenggeEffect.TURN_LEFT] },
  turn_right: { fx: [ZenggeEffect.TURN_RIGHT] },
  hazard: { fx: [ZenggeEffect.HAZARD], note: "雙閃兼 both ⇒ TURN 兩條閘都熄，只剩 HAZARD" },
  bsm_left: { fx: [ZenggeEffect.BSM_STRONG], note: "preset 係 L2（level==2）⇒ STRONG；L1 版本喺 bsm_left_l1 行" },
  bsm_right: { fx: [ZenggeEffect.BSM_STRONG], note: "同上：L2 ⇒ STRONG" },
  bsm_left_l1: { fx: [ZenggeEffect.BSM_WARN], note: "L1 冇同向燈 ⇒ 唔夠料升 STRONG（spec 表嘅 WARN 講嘅係呢行）" },
  bsm_right_l1: { fx: [ZenggeEffect.BSM_WARN] },
  bsm_strong_l: { fx: [ZenggeEffect.BSM_STRONG], note: "L2＋同側打燈，兩條 STRONG 路都通" },
  welcome: { fx: null, note: "FX_WELCOME 韌體全 repo 冇觸發者（kPresets 有定義但冇信號路徑）⇒ 合格 = 冇效果幀" },
  charge_flow: { fx: [ZenggeEffect.CHARGE_FLOW] },
  aeb: { fx: [ZenggeEffect.AEB], note: "FCW=2 正中韌體閘 fcw==1||2" },
  door_open: { fx: [ZenggeEffect.DOOR_OPEN] },
  hard_brake: { fx: [ZenggeEffect.HARD_BRAKE], note: "照 Python ramp 等效：uiSpeed 每 tick −3（300 ms 窗跌 9 ≥ 門檻 8）" },
  ap_cruise: { fx: [ZenggeEffect.AP_CRUISE] },
  ap_weak: { fx: [ZenggeEffect.AP_WEAK], note: "apEngaged && apAttention（65）先過 AP_CRUISE（70）" },
  ap_exit: { fx: [ZenggeEffect.AP_EXIT] },
  off: { fx: null, note: "全熄：冇效果幀（displayOn 仲係 1 ⇒ 最多發 STOP 3B24，唔算效果）" },
};

function fxNames(fx: number[]): string {
  return fx.map((id) => ZENGGE_EFFECT_NAMES[id] ?? String(id)).join("、");
}

function buildReport(kind: ScanReport["kind"], rows: ScanRow[]): ScanReport {
  return {
    kind,
    ranAtMs: Date.now(),
    rows,
    pass: rows.filter((r) => r.pass).length,
    fail: rows.filter((r) => !r.pass).length,
  };
}

/** 場景／預設抽出 effect 幀（fx ＋首見 ms）。 */
function collectEffects(engine: LedMappingEngine, model: ReturnType<typeof applyRaw76>, tMs: number, seen: Map<number, number>): void {
  for (const tx of engine.tick(model, tMs)) {
    if (tx.kind === "effect" && tx.fx !== undefined && tx.fx !== ZenggeEffect.OFF && !seen.has(tx.fx)) {
      seen.set(tx.fx, tMs);
    }
  }
}

// ---------------------------------------------------------------- a) LED 矩陣

/**
 * 16 粒 LED 效果 preset 逐粒：新引擎、t = 1000+i*100 跑 30 tick（10 Hz），
 * 幀由 mergeDefaults(preset.state) → muxTpms → packFrame → applyRaw76 真實行過協議，
 * 唔係直接砌 PanelModel —— 咁先會捉到「preset state 寫錯欄」嘅嘢。
 * 30 tick 嘅用意：急煞靠減速窗（最少 3 個樣本），靜態值唔會觸發。
 */
export async function computeLedMatrixScan(table: FieldTable, onStep?: TestStep): Promise<ScanReport> {
  const rows: ScanRow[] = [];
  const total = LED_EFFECT_PRESETS.length;
  let done = 0;
  for (const preset of LED_EFFECT_PRESETS) {
    const spec = MATRIX_EXPECT[preset.id];
    if (!spec) {
      rows.push({
        id: preset.id, label: preset.label, expect: "有期望定義", got: "MATRIX_EXPECT 冇呢個 id",
        pass: false, note: "掃描器同 presets.ts 走音 ⇒ 補返映射先",
      });
      done++;
      await onStep?.(done, total, `矩陣 ${preset.id}`);
      continue;
    }
    const engine = new LedMappingEngine();
    const base = mergeDefaults(preset.state);
    let prev = createPanelModel();
    const seen = new Map<number, number>();
    for (let i = 0; i < 30; i++) {
      const t = 1000 + i * 100;
      // 急煞：靜態值冇歷史樣本 ⇒ 照 Python 文件化斜坡每 tick −3（模擬 Sender.set_ramp，
      // 跌到 to=20 為止）。乘 10 Hz ⇒ 100 ms 跌 3，300 ms 窗共 9 ≥ 8 門檻。
      const speed = preset.id === "hard_brake" ? Math.max(20, 80 - 3 * i) : (base.uiSpeed ?? 0);
      const st = { ...base, uiSpeed: speed };
      const frame = packFrame(table, muxTpms(st, defaultTpmsConfig(), i));
      prev = applyRaw76(table, frame, prev);
      collectEffects(engine, prev, t, seen);
    }
    const seenNames = [...seen.entries()].map(([fx, t]) => `${ZENGGE_EFFECT_NAMES[fx] ?? fx}@${t}ms`);
    const expectStr = spec.fx === null ? "（唔准有）" : fxNames(spec.fx);
    const gotStr = seen.size === 0 ? "無效果幀" : seenNames.join("、");
    const pass = spec.fx === null ? seen.size === 0 : spec.fx.every((fx) => seen.has(fx));
    const missing = spec.fx?.filter((fx) => !seen.has(fx)) ?? [];
    const failNote = pass ? spec.note : missing.length > 0 ? `未見：${fxNames(missing)}` : spec.note;
    rows.push({
      id: preset.id, label: preset.label, expect: expectStr, got: gotStr, pass,
      note: failNote,
    });
    done++;
    await onStep?.(done, total, `矩陣 ${preset.label}`);
  }
  return buildReport("led", rows);
}

// ---------------------------------------------------------------- b) 場景 LED

/**
 * 有 expectFx 嘅場景逐條：新引擎、每 100 ms 抽樣（0 → durationMs，含兩端），
 * materializeScene(t) → muxTpms（用場景自己嘅 TPMS）→ packFrame → applyRaw76 → tick。
 * 合格 = expectFx 全部喺全程出現過；行記實際 set ＋首見 ms（診邊段先出現）。
 * ⚠ 抽樣由 t=0 起：引擎 t=0 唔評估（節流），但 brake 型場景 t≤1000 就到 0 速 ——
 * 由 1000 起抽會 miss 咗先觸發嗰下。
 */
export async function computeSceneLedScan(table: FieldTable, onStep?: TestStep): Promise<ScanReport> {
  const scenes = SEQUENCES.filter((s) => (s.expectFx?.length ?? 0) > 0);
  const rows: ScanRow[] = [];
  let done = 0;
  for (const scene of scenes) {
    const engine = new LedMappingEngine();
    let prev = createPanelModel();
    const seen = new Map<number, number>();
    let samples = 0;
    for (let t = 0; t <= scene.durationMs; t += 100) {
      const { state, tpms } = materializeScene(scene, t);
      const frame = packFrame(table, muxTpms(state, tpms, Math.trunc(t / 100)));
      prev = applyRaw76(table, frame, prev);
      collectEffects(engine, prev, t, seen);
      samples++;
    }
    const want = scene.expectFx ?? [];
    const missing = want.filter((fx) => !seen.has(fx));
    const seenNames = [...seen.entries()].map(([fx, t]) => `${ZENGGE_EFFECT_NAMES[fx] ?? fx}@${t}ms`);
    rows.push({
      id: scene.id,
      label: scene.name,
      expect: fxNames(want),
      got: seen.size === 0 ? "全程冇效果幀" : seenNames.join("、"),
      pass: missing.length === 0,
      note: missing.length === 0
        ? `抽樣 ${samples} 點（0–${scene.durationMs}ms）`
        : `缺 ${fxNames(missing)}（場景：${scene.desc}）`,
    });
    done++;
    await onStep?.(done, scenes.length, `場景 ${scene.name}`);
  }
  return buildReport("scene", rows);
}

// ---------------------------------------------------------------- c) 全欄狀態

/**
 * 每欄：{0, max} 兩個極值行一次 pack → unpack → applyRaw76，要求往返一致兼唔准拋。
 * 「唔准拋」唔係形式：applyRaw76 內嵌十幾個除法／查表（milesToKm、powerBarPx…），
 * 極值最容易踩爆界 —— 拋咗就成個注入環死。
 * 另加舵角刻度行：GUI 以度為準 ⇒ −120° 要落 6992 raw、解返 −120（0.1°/tic、round-half-away）。
 */
export async function computeFieldScan(table: FieldTable, onStep?: TestStep): Promise<ScanReport> {
  const rows: ScanRow[] = [];
  const total = table.list.length + 1;
  let done = 0;
  for (const f of table.list) {
    const mask = f.width === 32 ? 0xffffffff : (1 << f.width) - 1;
    let pass = true;
    let bad = "";
    for (const v of [0, mask]) {
      try {
        const frame = packFrame(table, { [f.name]: v });
        const back = unpackFrame(table, frame, f.name);
        applyRaw76(table, frame, createPanelModel()); // 唔准拋（fresh prev：唔沾上一欄樣本）
        // ⚠ `v & mask` 喺 JS 係 signed 32-bit（0xffffffff ⇒ −1）⇒ >>>0 先同無號拆包同尺。
        if (back !== ((v & mask) >>> 0) && !bad) {
          pass = false;
          bad = `v=0x${v.toString(16)} 往返得 ${back}`;
        }
      } catch (e) {
        pass = false;
        if (!bad) bad = `v=0x${v.toString(16)} 拋：${e instanceof Error ? e.message : String(e)}`;
      }
    }
    rows.push({
      id: f.name,
      label: `${f.name}（${f.width}u@${f.bit}${f.signed ? "(s)" : ""}）`,
      expect: "0／max 往返一致＋apply 唔拋",
      got: pass ? "0／max 均一致、apply 冇拋" : bad,
      pass,
    });
    done++;
    await onStep?.(done, total, `狀態欄 ${f.name}`);
  }
  {
    const raw = steer(-120);
    const frame = packFrame(table, { steeringAngle: raw });
    const m = applyRaw76(table, frame, createPanelModel());
    const pass = raw === 6992 && m.steeringAngle01 === -1200 && m.steeringDeg === -120;
    rows.push({
      id: "steeringAngle.scale",
      label: "舵角刻度 −120° → 6992 raw → −120°",
      expect: "raw=6992、01=−1200、deg=−120",
      got: `raw=${raw}、01=${m.steeringAngle01}、deg=${m.steeringDeg}`,
      pass,
    });
    done++;
    await onStep?.(done, total, "舵角刻度");
  }
  return buildReport("state", rows);
}

// ---------------------------------------------------------------- store wrappers

function busyScan(kind: ScanReport["kind"]): ScanReport {
  return {
    kind,
    ranAtMs: Date.now(),
    rows: [{
      id: "busy", label: "測試鎖", expect: "冇其他測試跑緊", got: "test.running=true",
      pass: false, note: "已有測試跑緊 ⇒ 唔重複啟動，等佢完再撳。",
    }],
    pass: 0, fail: 1,
  };
}

/** 共用外殼：鎖 → 攞表（boot 有就用 boot 嗰份）→ 跑純核心（逐步呼吸）→ 落報告。 */
async function runGuarded(
  kind: ScanReport["kind"],
  compute: (table: FieldTable, onStep?: TestStep) => Promise<ScanReport>,
): Promise<ScanReport> {
  const { store } = await import("../store");
  const st = store.getState();
  if (st.test.running) return st.test.scan ?? busyScan(kind);
  store.testPatch({ running: true, kind });
  try {
    const table = st.boot.tables?.table ?? (await loadFirmwareTables()).table;
    const report = await compute(table, async (d, t, label) => {
      store.testProgress(d, t, label);
      await new Promise((r) => setTimeout(r, 0)); // 每行讓 UI 透氣
    });
    store.testPatch({ scan: report, running: false });
    return report;
  } catch (e) {
    store.testPatch({ running: false });
    throw e;
  }
}

/** a) LED 矩陣掃描（kind "led"）。 */
export function runLedMatrixScan(): Promise<ScanReport> {
  return runGuarded("led", computeLedMatrixScan);
}

/** b) 場景 LED 掃描（kind "scene"）。 */
export function runSceneLedScan(): Promise<ScanReport> {
  return runGuarded("scene", computeSceneLedScan);
}

/** c) 全欄狀態掃描（kind "state"）。 */
export function runFieldScan(): Promise<ScanReport> {
  return runGuarded("state", computeFieldScan);
}
