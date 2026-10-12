// 固件位表載入＋對齊閘。
//
// 唯一真相 = src/Raw76Codec.cpp 嘅 RAW76_FIELDS(X) X 宏（同 tools/vdf_fields.json 互校）。
// 前端一律經 loadFirmwareTables() 拎表，唔准手抄任何 bit 位；dev 由 vite middleware
// 實時讀源碼（改位表即刷新），build 凍結入 dist/firmware/。
// 閘位對齊 tools/check_raw76_alignment.py：128 欄、608 bit、連續、錨點、C↔JSON 逐行等。

export interface FieldDef {
  name: string;
  bit: number;
  width: number;
  signed: boolean;
}

export interface FieldTable {
  list: FieldDef[];
  byName: Map<string, FieldDef>;
}

const X_RE = /X\((\w+),\s*(\d+),\s*(\d+),\s*(true|false)\)/g;

export function parseCppFieldTable(cpp: string): FieldDef[] {
  const start = cpp.indexOf("#define RAW76_FIELDS(X)");
  if (start < 0) throw new Error("Raw76Codec.cpp 搵唔到 RAW76_FIELDS 區塊（改名／搬位？）");
  const structIdx = cpp.indexOf("struct VdfField", start);
  const block = cpp.slice(start, structIdx > start ? structIdx : undefined);
  const rows: FieldDef[] = [];
  for (const m of block.matchAll(X_RE)) {
    rows.push({ name: m[1], bit: Number(m[2]), width: Number(m[3]), signed: m[4] === "true" });
  }
  if (!rows.length) throw new Error("RAW76_FIELDS 區塊解析出 0 欄");
  return rows;
}

export function parseVdfJson(text: string): FieldDef[] {
  const data: unknown = JSON.parse(text);
  if (!Array.isArray(data)) throw new Error("vdf_fields.json 頂層必須係 array");
  return data.map((row, i) => {
    const r = row as Record<string, unknown>;
    const name = String(r.name);
    const bit = Number(r.bit);
    const width = Number(r.width);
    if (!name || !Number.isFinite(bit) || !Number.isFinite(width)) {
      throw new Error(`vdf_fields.json[${i}] 欄位格式錯`);
    }
    return { name, bit, width, signed: Boolean(r.signed) };
  });
}

/** 同 check_raw76_alignment.py 一致嘅錨點（名, bit, width）。 */
export const FIELD_ANCHORS: ReadonlyArray<readonly [string, number, number]> = [
  ["timeStamp", 32, 32],
  ["uiSpeed", 128, 9],
  ["forwardCollisionWarning", 224, 2],
  ["TPMSLocation", 384, 2],
  ["tpmsPressure", 386, 8],
  ["odometer", 576, 32],
];

export function structuralErrors(rows: FieldDef[], label: string): string[] {
  const errs: string[] = [];
  if (rows.length !== 128) errs.push(`${label}: 欄數 ${rows.length}≠128`);
  let cursor = 0;
  const seen = new Set<string>();
  for (const row of rows) {
    if (seen.has(row.name)) errs.push(`${label}: 欄名重複 ${row.name}`);
    seen.add(row.name);
    if (row.width < 1 || row.width > 32) errs.push(`${label}: ${row.name} width=${row.width} 唔喺 1..32`);
    if (row.bit !== cursor) errs.push(`${label}: ${row.name} bit=${row.bit} 期望連續 ${cursor}`);
    cursor = row.bit + row.width;
  }
  if (cursor !== 608) errs.push(`${label}: 總位寬 ${cursor}≠608（76×8）`);
  const byName = new Map(rows.map((r) => [r.name, r]));
  for (const [name, bit, width] of FIELD_ANCHORS) {
    const got = byName.get(name);
    if (!got) errs.push(`${label}: 缺錨點 ${name}`);
    else if (got.bit !== bit || got.width !== width)
      errs.push(`${label}: 錨點 ${name} ${got.width}u@${got.bit} ≠ ${width}u@${bit}`);
  }
  return errs;
}

export function compareFieldTables(
  a: FieldDef[], aLabel: string, b: FieldDef[], bLabel: string,
): string[] {
  const errs: string[] = [];
  const n = Math.max(a.length, b.length);
  for (let i = 0; i < n; i++) {
    if (i >= a.length || i >= b.length) {
      errs.push(`${aLabel}↔${bLabel} 長度唔齊 idx=${i}`);
      break;
    }
    const x = a[i], y = b[i];
    if (x.name !== y.name || x.bit !== y.bit || x.width !== y.width || x.signed !== y.signed) {
      errs.push(
        `${aLabel}↔${bLabel}[${i}] ${aLabel}=${x.name}/${x.width}u@${x.bit}${x.signed ? "(s)" : ""} ` +
        `≠ ${bLabel}=${y.name}/${y.width}u@${y.bit}${y.signed ? "(s)" : ""}`,
      );
    }
  }
  return errs;
}

export interface FirmwareTables {
  table: FieldTable;
  cppRows: FieldDef[];
  jsonRows: FieldDef[];
  /** 空 array = 全閘通過 */
  errors: string[];
}

export function makeFieldTable(list: FieldDef[]): FieldTable {
  return { list, byName: new Map(list.map((f) => [f.name, f])) };
}

async function fetchText(url: string): Promise<string> {
  const res = await fetch(url);
  if (!res.ok) throw new Error(`讀唔到 ${url}（HTTP ${res.status}）`);
  return res.text();
}

export async function loadFirmwareTables(): Promise<FirmwareTables> {
  const base = import.meta.env.BASE_URL.endsWith("/") ? import.meta.env.BASE_URL : import.meta.env.BASE_URL + "/";
  const [cpp, json] = await Promise.all([
    fetchText(`${base}firmware/Raw76Codec.cpp`),
    fetchText(`${base}firmware/vdf_fields.json`),
  ]);
  const cppRows = parseCppFieldTable(cpp);
  const jsonRows = parseVdfJson(json);
  const errors = [
    ...structuralErrors(cppRows, "C"),
    ...structuralErrors(jsonRows, "JSON"),
    ...compareFieldTables(cppRows, "C", jsonRows, "JSON"),
  ];
  return { table: makeFieldTable(cppRows), cppRows, jsonRows, errors };
}

/** 信封同位 byte 契約閘：工具送 A5 A5 5A，韌體 processStreamByte 就要 check 第三粒 0x5A。 */
export function envelopeContractErrors(teslaSerialCpp: string): string[] {
  const errs: string[] = [];
  const marker = "void TeslaSerial::processStreamByte";
  const idx = teslaSerialCpp.indexOf(marker);
  if (idx < 0) return ["TeslaSerial.cpp 搵唔到 processStreamByte（狀態機改名／刪咗 ⇒ 呢條閘要跟住改）"];
  const body = teslaSerialCpp.slice(idx, teslaSerialCpp.indexOf("\n}", idx) + 2);
  if (!body.includes("0x5A")) errs.push("processStreamByte 冇 check 第三粒同位 byte 0x5A ⇒ 漏 byte 會令成幀欄位移位一格");
  if (!body.includes("m_streamState = 3")) errs.push("狀態機冇獨立「收 payload」態（§91④ 要 4 態：IDLE／A5／A5A5／收幀）");
  return errs;
}

export async function fetchTeslaSerialCpp(): Promise<string> {
  const base = import.meta.env.BASE_URL.endsWith("/") ? import.meta.env.BASE_URL : import.meta.env.BASE_URL + "/";
  return fetchText(`${base}firmware/TeslaSerial.cpp`);
}
