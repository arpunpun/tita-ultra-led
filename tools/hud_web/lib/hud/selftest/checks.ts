// Self-check（離線體檢）— 對齊 tools/inject_scenarios.py --selfcheck ＋ §91④ 信封閘，
// 另加 Zengge 編碼向量（由 Python hud_simulator 實跑得出嘅 ground truth，byte-exact 對帳）。
//
// 架構：computeSelftest() 係純核心（只食 FirmwareTables＋TeslaSerial.cpp 文本，唔摸
// store／React）⇒ /tmp 可以照跑；runSelftest() 只補「進度呼吸＋報告落 store」。
import {
  envelopeContractErrors, loadFirmwareTables, fetchTeslaSerialCpp, structuralErrors,
  type FirmwareTables,
} from "../fw/fields";
import { packFrame, unpackFrame } from "../raw76/pack";
import {
  chargeLedColor,
  zenggeEncodeColor, zenggeEncodeEffectPreset, zenggeEncodePowerOff,
  zenggeEncodePowerOn, zenggeEncodeStaticHsv,
} from "../zengge/encode";
import type { SelfTestCase, SelfTestReport } from "../types";

/** 進度回報：可選（/tmp 純測試唔傳）；wrapper 傳一個會呼吸（setTimeout 0）嘅實現。 */
export type TestStep = (done: number, total: number, label: string) => void | Promise<void>;

// —— ④ Zengge 效果預設向量：`zenggeEncodeEffectPreset(0, fx, 60)` 嘅期望幀 ——
// 全部 lowercase hex（seq=0、soc=60；fx6 CHARGE_FLOW 用 soc=60 ⇒ 綠 0x3c）。
const FX_VECTORS: ReadonlyArray<readonly [number, string]> = [
  [0, "00008000000d0e0a3ba1000000000000000000320e"],
  [1, "00008000000d0e0a3ba13c64640000000000003212"],
  [2, "00008000000d0e0a3ba13c64640000000000003212"],
  [3, "00008000000d0e0a3ba10f646400000000000032e5"],
  [4, "00008000000d0e0a3ba100646400000000000032d6"],
  [5, "00008000000d0e0a3ba1956464000000000000326b"],
  [6, "00008000000d0e0a3ba13c64640000000000003212"],
  [7, "00008000000d0e0a3ba107646400000000000032dd"],
  [8, "00008000000d0e0a3ba11e646400000000000032f4"],
  [9, "00008000000d0e0a3ba100646400000000000032d6"],
  [10, "00008000000d0e0a3ba11e646400000000000032f4"],
  [11, "00008000000d0e0a3ba1956464000000000000326b"],
  [12, "00008000000d0e0a3ba10f646400000000000032e5"],
  [13, "00008000000d0e0a3ba100646400000000000032d6"],
  [14, "00008000000d0e0a3ba1956464000000000000326b"],
  [15, "00008000000d0e0a3ba10000640000000000003272"],
  [16, "00008000000d0e0a3ba1956464000000000000326b"],
];

function hexLower(frame: Uint8Array): string {
  return Array.from(frame, (b) => b.toString(16).padStart(2, "0")).join("");
}

function firstDiff(a: string, b: string): number {
  const n = Math.min(a.length, b.length);
  for (let i = 0; i < n; i++) if (a[i] !== b[i]) return i;
  return a.length === b.length ? -1 : n;
}

/** 充電色／開熄燈／靜態 HSV 向量（seq 按 ground truth：1、3、4、5）。 */
function miscVectors(): Array<{ label: string; expected: string; frame: Uint8Array }> {
  const out: Array<{ label: string; expected: string; frame: Uint8Array }> = [];
  const c8 = chargeLedColor(8);
  out.push({
    label: "chargeColor(8)=紅", expected: "00018000000d0e0a3ba100646400000000000032d6",
    frame: zenggeEncodeColor(1, c8[0], c8[1], c8[2], 0x32),
  });
  const c20 = chargeLedColor(20);
  out.push({
    label: "chargeColor(20)=黃", expected: "00018000000d0e0a3ba11e646400000000000032f4",
    frame: zenggeEncodeColor(1, c20[0], c20[1], c20[2], 0x32),
  });
  const c80 = chargeLedColor(80);
  out.push({
    label: "chargeColor(80)=綠", expected: "00018000000d0e0a3ba13c64640000000000003212",
    frame: zenggeEncodeColor(1, c80[0], c80[1], c80[2], 0x32),
  });
  out.push({
    label: "開燈 3B 23（seq 3）", expected: "00038000000d0e0a3b230000000000000032000090",
    frame: zenggeEncodePowerOn(3, 0x32),
  });
  out.push({
    label: "熄燈 3B 24（seq 4）", expected: "00048000000d0e0a3b24000000000000000000005f",
    frame: zenggeEncodePowerOff(4),
  });
  out.push({
    label: "靜態 HSV(0x3c,100,100)（seq 5）", expected: "00058000000d0e0a3ba13c64640000000000003212",
    frame: zenggeEncodeStaticHsv(5, 0x3c, 100, 100, 0x32),
  });
  return out;
}

/**
 * 純核心體檢：a 位表對齊、b 信封契約、c pack/unpack 全欄往返、d Zengge 向量、e 位表錨點。
 * 唔摸 store —— UI wrappers（runSelftest）負責進度同報告落地。
 */
export async function computeSelftest(
  tables: FirmwareTables,
  teslaSerialCpp: string,
  onStep?: TestStep,
): Promise<SelfTestReport> {
  const cases: SelfTestCase[] = [];
  const fields = tables.table.list;
  const misc = miscVectors();
  const totalSteps = 2 + fields.length + FX_VECTORS.length + misc.length + 1;
  let done = 0;
  const step = async (label: string) => {
    done++;
    await onStep?.(done, totalSteps, label);
  };

  // ① 位表對齊：boot 已逐行對過 C↔JSON（structuralErrors＋compareFieldTables），
  //    呢度只覆核 errors 係唔係空——空 = 全閘通過。
  {
    const errs = tables.errors;
    cases.push({
      id: "align.tables",
      name: "位表對齊（C↔JSON）",
      group: "align",
      pass: errs.length === 0,
      detail: errs.length === 0
        ? `128 欄／608 bit 全對；錨點 timeStamp@32、TPMSLocation@384 命中（C=${tables.cppRows.length} 行、JSON=${tables.jsonRows.length} 行）`
        : `boot 位表閘報 ${errs.length} 條：${errs.slice(0, 3).join("；")}${errs.length > 3 ? " …" : ""}`,
    });
    await step("位表對齊");
  }

  // ② 信封同位 byte 契約：工具送 A5A5 5A，韌體 processStreamByte 就要 check 第三粒
  //    0x5A——冇 check 嘅話，USB 漏一粒 byte 就成幀欄位移位一格（speed=380 假象來源）。
  {
    const errs = envelopeContractErrors(teslaSerialCpp);
    cases.push({
      id: "align.envelope",
      name: "信封同位 byte 契約（A5A55A）",
      group: "align",
      pass: errs.length === 0,
      detail: errs.length === 0
        ? "processStreamByte 有 4 態狀態機（IDLE／A5／A5A5／收幀）兼 check 0x5A"
        : errs.join("；"),
    });
    await step("信封契約");
  }

  // ③ pack/unpack 全欄往返：每欄試 {0, 1, max(2^w−1，32-bit 掩碼), 0b1010…}；
  //    bool 欄（1 bit）另驗 pack 收 true/false 變 1/0。寫超量程會「默默截短」，
  //    所以校嘅係掩碼後嘅 bit 值——同 Python selfcheck 同一把尺。
  {
    let vectors = 0;
    const offenders: string[] = [];
    let badFields = 0;
    for (const f of fields) {
      const mask = f.width === 32 ? 0xffffffff : (1 << f.width) - 1;
      let fieldOk = true;
      const note = (s: string) => { fieldOk = false; if (offenders.length < 40) offenders.push(s); };
      for (const v of [0, 1, mask, 0xaaaaaaaa & mask]) {
        vectors++;
        try {
          const frame = packFrame(tables.table, { [f.name]: v });
          const back = unpackFrame(tables.table, frame, f.name);
          // ⚠ `v & mask` 喺 JS 係 signed 32-bit：width=32 時 0xffffffff & 0xffffffff = −1
          // ⇒ 要 >>>0 轉無號先同 unpack 嘅無號值同尺（否則 32-bit 欄全報假紅）。
          if (back !== ((v & mask) >>> 0)) note(`${f.name}=${v}（${f.width}u@${f.bit}）⇒ ${back}`);
        } catch (e) {
          note(`${f.name}=${v} pack 抛：${e instanceof Error ? e.message : String(e)}`);
        }
      }
      if (f.width === 1) {
        for (const b of [true, false]) {
          vectors++;
          try {
            const back = unpackFrame(tables.table, packFrame(tables.table, { [f.name]: b }), f.name);
            if (back !== (b ? 1 : 0)) note(`${f.name}=${b} ⇒ ${back}`);
          } catch (e) {
            note(`${f.name}=${b} 抛：${e instanceof Error ? e.message : String(e)}`);
          }
        }
      }
      if (!fieldOk) badFields++;
      await step(`往返 ${f.name}`);
    }
    cases.push({
      id: "pack.roundtrip",
      name: "pack／unpack 全欄往返",
      group: "pack",
      pass: badFields === 0,
      detail: badFields === 0
        ? `${fields.length} 欄 × 4 值向量（0／1／max／0b1010…）共 ${vectors} 校驗 bit 往返逐欄一致；bool 欄 true/false ⇒ 0/1`
        : `${badFields} 欄唔對（共 ${vectors} 向量）：${offenders.slice(0, 5).join("；")}${offenders.length > 5 ? ` …（另有 ${offenders.length - 5} 條）` : ""}`,
    });
  }

  // ④ Zengge 編碼向量：同 Python hud_simulator 實跑出嘅 ground truth byte-exact 對帳。
  //    唔對就先報「首個唔同嘅 hex 位（＝byte 位）」——邊一欄（hue／sat／val／ck）漂移即見。
  {
    const vectors: Array<{ label: string; expected: string; frame: Uint8Array }> = [
      ...FX_VECTORS.map(([fx, expected]) => ({
        label: `fx${fx}`, expected, frame: zenggeEncodeEffectPreset(0, fx, 60),
      })),
      ...misc,
    ];
    let ok = 0;
    const bad: string[] = [];
    for (const v of vectors) {
      const got = hexLower(v.frame);
      if (got === v.expected) ok++;
      else {
        const i = firstDiff(got, v.expected);
        bad.push(
          `${v.label} 首個唔同喺 hex[${i}]（byte ${i >> 1}）：期望 ${v.expected.slice(i, i + 2) || "(尾)"} 得 ${got.slice(i, i + 2) || "(尾)"}`,
        );
      }
      await step(`Zengge ${v.label}`);
    }
    cases.push({
      id: "zengge.vectors",
      name: "Zengge 編碼向量（Python 對帳）",
      group: "zengge",
      pass: bad.length === 0,
      detail: bad.length === 0
        ? `${ok}／${vectors.length} 向量 byte-exact：17 效果預設＋3 充電色＋開/熄燈＋靜態 HSV（seq／soc 位全中）`
        : `${bad.length}／${vectors.length} 唔對：${bad.slice(0, 4).join("；")}`,
    });
  }

  // ⑤ 位表錨點＋連續性：128 欄／608 bit 明文再 assert（唔靠 boot 一句「errors 空」），
  //    連續性用 structuralErrors 同一把尺重跑（bit 無縫、欄名無重複、錨點命中）。
  {
    const errs: string[] = [];
    const bits = fields.reduce((a, f) => a + f.width, 0);
    if (fields.length !== 128) errs.push(`欄數 ${fields.length}≠128`);
    if (bits !== 608) errs.push(`總位寬 ${bits}≠608（76×8）`);
    errs.push(...structuralErrors(fields, "位表").slice(0, 3));
    const ts = tables.table.byName.get("timeStamp");
    const tpl = tables.table.byName.get("TPMSLocation");
    if (!ts || ts.bit !== 32 || ts.width !== 32) errs.push(`timeStamp 唔喺 32@32u`);
    if (!tpl || tpl.bit !== 384 || tpl.width !== 2) errs.push(`TPMSLocation 唔喺 384@2u`);
    cases.push({
      id: "align.anchor",
      name: "位表錨點＋連續性",
      group: "align",
      pass: errs.length === 0,
      detail: errs.length === 0
        ? `128 欄／608 bit 逐欄連續（bit 無縫）；錨點 timeStamp@32(32u)、TPMSLocation@384(2u) 命中`
        : errs.slice(0, 4).join("；"),
    });
    await step("錨點閘");
  }

  return {
    ranAtMs: Date.now(),
    cases,
    pass: cases.filter((c) => c.pass).length,
    fail: cases.filter((c) => !c.pass).length,
  };
}

/**
 * UI 入口：鎖 test.running（唔准兩份測試並行）、報進度、報告落 store.test.selftest。
 * 已經跑緊就回現有報告（冇就回一個「測試鎖」案例），唔會 throw 到 UI。
 */
export async function runSelftest(): Promise<SelfTestReport> {
  const { store } = await import("../store");
  const st = store.getState();
  if (st.test.running) {
    return st.test.selftest ?? {
      ranAtMs: Date.now(),
      cases: [{
        id: "busy", name: "測試鎖", group: "scene", pass: false,
        detail: "已有測試跑緊（test.running）⇒ 唔重複啟動，等佢完再撳。",
      }],
      pass: 0, fail: 1,
    };
  }
  store.testPatch({ running: true, kind: "selftest" });
  try {
    store.testProgress(0, 1, "載入位表…");
    // boot 已完成就用 boot 嗰份（同畫面同一批表）；未就自己載（fallback）。
    const tables = st.boot.tables ?? (await loadFirmwareTables());
    let cpp = "";
    try {
      cpp = await fetchTeslaSerialCpp();
    } catch {
      cpp = ""; // 讀唔到 ⇒ 信封案例會 fail 並顯示「搵唔到 processStreamByte」等線索
    }
    const report = await computeSelftest(tables, cpp, async (d, t, label) => {
      store.testProgress(d, t, label);
      await new Promise((r) => setTimeout(r, 0)); // 讓 UI 每一格透氣
    });
    store.testPatch({ selftest: report, running: false });
    return report;
  } catch (e) {
    store.testPatch({ running: false });
    throw e;
  }
}
