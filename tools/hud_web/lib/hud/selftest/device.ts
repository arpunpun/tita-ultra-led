// 裝置對帳掃描 — 逐粒 GUI preset 送一幀，等韌體 [Tesla] 回讀，同本地解碼逐欄核對。
// 呢條係唯一「需要真連線」嘅掃描：mock（虛擬韌體）同 serial（實機）都照跑 ——
// mock 一樣 echo [Tesla] 行，所以冇機都測到成條送→收→解→對 pipeline。
//
// ⚠ 次序：先記 sinceSeq **再** sendOnce —— mock 係同步 echo（sendOnce 未返已經
// pushLog），掉轉就漏咗本幀回讀、永遠等下一幀。
import { getEngine } from "../engine/instance";
import { applyRaw76, createPanelModel, type PanelModel } from "../raw76/apply";
import { muxTpms } from "../raw76/defaults";
import { packFrame } from "../raw76/pack";
import type { TeslaDiag } from "../raw76/tesla";
import { GUI_PRESETS, mergeDefaults } from "../scenes/presets";
import type { ScanReport, ScanRow } from "../types";

/**
 * 韌體 diag vs 本地解碼：逐欄對，回第一條唔同嘅證據；全對回 null。
 * 對帳欄集 = [Tesla] 行有嘅硬車況（速度／檔／續航／SOC／HOLD／車門／basis／
 * 轉向／盲區／燈階段）—— 呢批先係「送錯幀／欄位移位」最敏感嘅眼。
 */
export function reconcileDiag(diag: TeslaDiag, m: PanelModel): string | null {
  const pairs: Array<[string, string | number, string | number]> = [
    ["speed", diag.speed, m.speed],
    ["gear", diag.gear, m.gear],
    ["rangeKm", diag.rangeKm, m.remainRangeKm],
    ["soc", diag.soc, m.batterySoc],
    ["hold", diag.hold, m.isHold ? 1 : 0],
    ["doors", diag.doors, m.doorBits],
    ["basis", diag.basis, m.gearBasis],
    ["turnL", diag.turnL, m.isTurnLeft ? 1 : 0],
    ["turnR", diag.turnR, m.isTurnRight ? 1 : 0],
    ["bsmL", diag.bsmL, m.blindSpotLevelLeft],
    ["bsmR", diag.bsmR, m.blindSpotLevelRight],
    ["tlvlL", diag.tlvlL, m.turnLevelLeft],
    ["tlvlR", diag.tlvlR, m.turnLevelRight],
  ];
  for (const [name, fwVal, localVal] of pairs) {
    if (fwVal !== localVal) return `${name}：韌體 ${fwVal} ≠ 本地 ${localVal}`;
  }
  return null;
}

/**
 * 逐粒 GUI_PRESET：mergeDefaults → sendOnce（現場 TPMS 設定）→ waitTesla(1500ms)
 * → 本地照同一條路 pack→mux→applyRaw76（fresh prev）→ reconcileDiag。
 * 未連線直接回單行 fail 報告（mock 都要 connect 先有裝置對象）。
 */
export async function runDeviceReconcile(): Promise<ScanReport> {
  const { store } = await import("../store");
  const kind = "state" as const;
  const eng = getEngine();
  if (!eng || !eng.connected()) {
    const report: ScanReport = {
      kind,
      ranAtMs: Date.now(),
      rows: [{
        id: "conn", label: "裝置對帳", expect: "已連接（mock 或 serial 都得）", got: "未連接",
        pass: false, note: "未連接裝置（mock 或 serial 都要連先）——mock 裝置一樣會 echo [Tesla] 行。",
      }],
      pass: 0, fail: 1,
    };
    store.testPatch({ scan: report }); // 冇耗時工作，唔使鎖
    return report;
  }
  const st = store.getState();
  if (st.test.running) {
    return st.test.scan ?? {
      kind,
      ranAtMs: Date.now(),
      rows: [{
        id: "busy", label: "測試鎖", expect: "冇其他測試跑緊", got: "test.running=true",
        pass: false, note: "已有測試跑緊 ⇒ 唔重複啟動，等佢完再撳。",
      }],
      pass: 0, fail: 1,
    };
  }
  store.testPatch({ running: true, kind });
  try {
    const table = st.boot.tables?.table;
    if (!table) throw new Error("位表未載入（boot 未完成）");
    const rows: ScanRow[] = [];
    let done = 0;
    for (const preset of GUI_PRESETS) {
      const state = mergeDefaults(preset.state);
      const tpms = store.getState().inject.tpms; // 現場 TPMS 設定 —— 同引擎每幀 mux 嘅一致
      const since = store.getState().model.fwDiagSeq; // 先記再送（mock 同步 echo！）
      eng.sendOnce(state, tpms);
      const ev = await eng.waitTesla(since, 1500);
      if (!ev) {
        rows.push({
          id: preset.id, label: preset.name, expect: "韌體回讀 == 本地解碼（13 欄）",
          got: "等唔到 [Tesla] 回讀（1500ms 超時）", pass: false,
          note: `sinceSeq=${since}；mock／serial 都應該 echo —— 冇就係 RX 管線斷。`,
        });
      } else {
        const frame = packFrame(table, muxTpms(state, tpms, 0));
        const local = applyRaw76(table, frame, createPanelModel());
        const bad = reconcileDiag(ev.diag, local);
        rows.push({
          id: preset.id, label: preset.name, expect: "韌體回讀 == 本地解碼（13 欄）",
          got: bad ?? "全對", pass: bad === null, note: ev.raw,
        });
      }
      done++;
      store.testProgress(done, GUI_PRESETS.length, `對帳 ${preset.name}`);
      await new Promise((r) => setTimeout(r, 0)); // 讓 UI 透氣
    }
    const report: ScanReport = {
      kind,
      ranAtMs: Date.now(),
      rows,
      pass: rows.filter((r) => r.pass).length,
      fail: rows.filter((r) => !r.pass).length,
    };
    store.testPatch({ scan: report, running: false });
    return report;
  } catch (e) {
    store.testPatch({ running: false });
    throw e;
  }
}
