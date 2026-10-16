// ANCS/AMS 信箱（功能一／三嘅數據源）— 同固件 `naviAmsLast()`／`naviAncsBrief()` 逐位對帳。
//
// 定位（唔准歪）：呢度只係「枱架注入 ＋ 快照型別」，唔係第二條 BLE 鏈。
//   板上真正嘅寫入者係 Core 0 嘅 NimBLE 回調（src/NaviANCS.cpp），渲染端只讀；
//   web 模擬器冇 BLE ⇒ 用同一個**行格式**注入，令「本工具打出嘅字」同「板食到嘅字」
//   可以由同一條解析規則推出，判詞先至可以對帳（紅線 8）。
// 契約真相源（調數前先讀返）：
//   · `~MEDIA=` 分段：src/NaviANCS.cpp `naviAmsInjectTest`（手逐 `|`、保留空段；
//     `strtok_r` 會吞連續分隔符 ⇒ 「有歌名冇歌手」會讀錯位，本檔用同樣嘅逐 `|` 寫法）
//   · `~HUDB=` 前綴＋分段：src/NaviText.h `naviHudBriefPrefixSkip`／`naviBriefSplitBody`
//     ／`naviBriefTakeSegment`（trim 半形/全形空白、UTF-8 邊界截斷）
//   · 欄位容量：NaviMedia title[96]/artist[64]、NaviBrief weather[96]/schedule[96]
//     ⇒ 字串上限係 cap−1 = 95/63 **byte**（唔係字數），中文每字 3 byte
//   · 命令行上限：`s_cmdBuf[96]`（TeslaSerial.cpp）⇒ 整條線 >95 B 板上成條丟掉
export interface NaviMedia {
  /** 歌名（UTF-8，截到字元邊界）；'' ⇒ 板上無曲（快照存在但無內容） */
  title: string;
  artist: string;
  /** -1 = 冇資料（唔准猜） */
  durationSec: number;
  elapsedSec: number;
  /** 0 未知 / 1 播放 / 2 暫停 / 3 停止 */
  status: number;
  /** 任何一條字串被截斷（同固件 `truncated`：照顯示短版） */
  truncated: boolean;
  /** 內容變更計數（固件 `naviAmsSeq()`；0 = 從未收過） */
  seq: number;
  /** 本工具單調 ms（固件 `naviAmsUpdateMs()`；0 = 從未） */
  updateMs: number;
}

export interface NaviBrief {
  weather: string;
  schedule: string;
  weatherHit: boolean;
  scheduleHit: boolean;
  /** 固件 `naviAncsBriefSeq()`：0 = 從未 */
  seq: number;
  /** 固件 `naviAncsBriefUpdateMs()`：12 s 視窗由呢個起算，UI 只讀 */
  updateMs: number;
}

export interface NaviFeed {
  media: NaviMedia;
  brief: NaviBrief;
}

export function emptyNaviMedia(): NaviMedia {
  return { title: "", artist: "", durationSec: -1, elapsedSec: -1, status: 0, truncated: false, seq: 0, updateMs: 0 };
}

export function emptyNaviBrief(): NaviBrief {
  return { weather: "", schedule: "", weatherHit: false, scheduleHit: false, seq: 0, updateMs: 0 };
}

export function emptyNaviFeed(): NaviFeed {
  return { media: emptyNaviMedia(), brief: emptyNaviBrief() };
}

// ---------------------------------------------------------------- UTF-8 工具
// 固件嗰邊計嘅係 byte ⇒ 呢度一律先轉 UTF-8 再比較 cap（中文 3 byte/字）。
const encoder = new TextEncoder();
function utf8len(s: string): number {
  return encoder.encode(s).length;
}

/** 固件 `naviUtf8Floor`：截到 capByte 之前最後一個完整字元邊界。 */
function utf8Floor(s: string, capByte: number): { text: string; cut: boolean } {
  if (utf8len(s) <= capByte) return { text: s, cut: false };
  let bytes = 0;
  let take = 0;
  for (const ch of s) {
    const w = utf8len(ch);
    if (bytes + w > capByte) break;
    bytes += w;
    take += ch.length;
  }
  return { text: s.slice(0, take), cut: true };
}

/** `amsFieldNum`（NaviANCS.cpp）：空段／冇前導數字 ⇒ fallback；過長（>11 字）亦 fallback。 */
function fieldNum(f: string, fallback: number): number {
  if (f.length === 0 || utf8len(f) > 11) return fallback;
  const m = /^([-+]?\d+)/.exec(f);
  return m ? Number(m[1]) : fallback;
}

/** 逐 `|` 切欄、**保留空段**（同固件：`strtok_r` 嗰種吞分隔符嘅寫法會讀錯位）。 */
function splitPipes(line: string, maxFields: number): string[] {
  const out: string[] = [];
  let start = 0;
  for (;;) {
    const i = line.indexOf("|", start);
    if (i < 0) {
      if (out.length < maxFields) out.push(line.slice(start));
      break;
    }
    if (out.length < maxFields) out.push(line.slice(start, i));
    start = i + 1;
  }
  while (out.length < maxFields) out.push("");
  return out;
}

// ---------------------------------------------------------------- 注入解析
/** `naviHudBriefPrefixSkip`：回傳前綴長度（半形 `[HUD]`／全形 `【HUD】` 都係 5 個 char），
 *  0 ⇒ 唔屬簡報路。判詞要分「冇前綴」同「有前綴但冇內容」兩條完全不同的板上路徑 ⇒ 獨立 exported。 */
export function briefPrefixLen(text: string): number {
  const head = text.replace(/^[ \r\n]+/, "");
  return head.startsWith("[HUD]") || head.startsWith("【HUD】") ? 5 : 0;
}

/**
 * 命令名偏移（同固件 `TeslaSerial.cpp` 逐位對帳：`~MEDIA=` 連 `~` 係 **7** byte ⇒ `:428`
 * 嗰句「偏移係 +7 唔係 +6」；`~HUDB=` 6 byte ⇒ `:420` 嗰句 `strncmp(name,"HUDB=",5)`）。
 * ⚠ `parseMediaLine`／`parseBriefLine` 食嘅係**剝走命令名之後嘅 payload**（=板上交落
 *   `NaviANCS` 嗰一刻嘅字串）。成條線原封不動丟入去會造出「歌名＝`~MEDIA=初雪`」呢種
 *   枱架先有、板上冇嘅假象 ⇒ 剝前綴呢一步屬邊界工作，放喺呢度做唯一一份。
 */
export const MEDIA_CMD_PREFIX = "~MEDIA=";
export const BRIEF_CMD_PREFIX = "~HUDB=";
export function stripCmdPrefix(line: string, prefix: string): string {
  return line.startsWith(prefix) ? line.slice(prefix.length) : line;
}

/**
 * `<歌名>|<歌手>|<時長秒>|<狀態 0..3>[|<已播秒>]`（五欄一律 `|`；唔包 `~MEDIA=`）。
 * 回傳 null ⇒ 同固件一樣「冇歌名就整條丟掉，唔准造空白快照」（NaviANCS.cpp:746）。
 */
export function parseMediaLine(line: string, now: number, prev: NaviMedia): NaviMedia | null {
  const f = splitPipes(line, 5);
  if (f[0].length === 0) return null;
  const t = utf8Floor(f[0], 95);
  const a = utf8Floor(f[1], 63);
  const changed =
    prev.title !== t.text || prev.artist !== a.text ||
    prev.durationSec !== (f[2] ? fieldNum(f[2], -1) : -1) ||
    prev.status !== (f[3] ? fieldNum(f[3], 1) : 1) ||
    prev.elapsedSec !== (f[4] ? fieldNum(f[4], -1) : -1);
  return {
    title: t.text,
    artist: a.text,
    durationSec: f[2] ? fieldNum(f[2], -1) : -1,
    elapsedSec: f[4] ? fieldNum(f[4], -1) : -1,
    status: f[3] ? fieldNum(f[3], 1) : 1,
    truncated: t.cut || a.cut,
    // 冇變更 ⇒ 唔升 seq（固件 `amsMarkChanged` 同樣只在內容變時 +1；
    //   否則重複按同一個按鈕會令膠囊每次重新彈出 5 s）
    seq: changed ? prev.seq + 1 : prev.seq,
    updateMs: changed ? now : prev.updateMs,
  };
}

/**
 * `~HUDB=<[HUD] 天氣 | 行程>`（前綴半形 `[HUD]` 或全形 `【HUD】`，可留頭尾空白）。
 * 回傳 null 有兩種，語義唔同：①冇前綴 ⇒ 唔屬簡報路（`naviParseHudBrief` false）；
 * ②有前綴但兩段皆空 ⇒ 照判「得前綴冇內容」（板上會畫空卡），但 `naviApplyBrief`
 *   嗰邊要求 `weatherHit || scheduleHit` 先寫信箱 ⇒ 兩者皆冇 ⇒ 唔覆蓋舊報。
 */
export function parseBriefLine(text: string, now: number, prev: NaviBrief): NaviBrief | null {
  const skip = briefPrefixLen(text);
  if (skip === 0) return null;
  const body = text.replace(/^[ \r\n]+/, "").slice(skip);

  // 首個分隔符：`|`(1) / 換行(1) / `｜`(全形，固件按 3 byte 比對；JS 一律 1 char)
  let sep = body.length;
  for (let i = 0; i < body.length; i++) {
    const c = body[i];
    if (c === "|" || c === "\n" || c === "｜") { sep = i; break; }
  }
  const trim = (s: string): string =>
    s.replace(/^[ \r\n\u3000]+/, "").replace(/[ \r\n\u3000]+$/, "");
  const w = utf8Floor(trim(body.slice(0, sep)), 95);
  const rest = body.slice(sep + 1);
  const sc = sep + 1 < body.length ? utf8Floor(trim(rest), 95) : { text: "", cut: false };

  const weatherHit = w.text.length > 0;
  const scheduleHit = sc.text.length > 0;
  if (!weatherHit && !scheduleHit) return prev.seq === 0 ? null : prev; // naviApplyBrief：兩段皆空 ⇒ 唔寫 mailbox
  const changed = prev.weatherHit !== weatherHit || prev.weather !== w.text ||
                  prev.scheduleHit !== scheduleHit || prev.schedule !== sc.text;
  return {
    weather: w.text,
    schedule: sc.text,
    weatherHit,
    scheduleHit,
    seq: changed ? prev.seq + 1 : prev.seq,
    updateMs: changed ? now : prev.updateMs,
  };
}

/** 高德導航文字注入（`~NAVA=`）：本檔只承載原文，解析交 NaviText 對帳腳本。 */
export function amapLineText(line: string): string {
  return line;
}
