// §S6 車主簡報（功能三：上車自動報天氣／行程）— 逐行照抄 src/NaviUI.cpp：
//   卡建立 L3352-3396／update 段 L5241-5317／`brief_put_line` L797-805；
//   常數 NaviUI.h §S6 L229-236。
//
// ⚠ 本模組**唔畫膠囊**：D／N 單行借嘅係 §S5 嗰粒 `s_media_pill`（同帶唔准有兩行字），
//   所以呢度只輸出旗標＋併行文字（`briefLineOnFlag()`／`briefPillText()`），實際顯隱與
//   寫字交返 media.ts，順序同韌體 update 段一致（§S6 先、§S5 後 ⇒ 優先序 簡報 > 膠囊）。
import { CX, CY, roundRectPath } from "./geom";
import { apBandOn } from "./overlay";
import type { SimCtx } from "./viewctx";

const BRIEF_CARD_W = 280; // NaviUI.h L229
const BRIEF_CARD_H = 72; // L230
const BRIEF_CARD_DY = 2; // L231 @CENTER y 偏移
const BRIEF_TEXT_W = 256; // L232（280 − 兩側 12）
const BRIEF_LINE1_Y = 10; // L233 卡內本地 y（天氣行）
const BRIEF_LINE2_Y = 36; // L234 卡內本地 y（行程行）
const BRIEF_HOLD_MS = 12000; // L235
const BRIEF_JOIN = " · "; // L236

// 盒 @CENTER(0,2) ⇒ LVGL 整數除法：x=floor((466−280)/2)=93、y=floor((466−72)/2)+2=199
const CARD_X = Math.floor((CX * 2 - BRIEF_CARD_W) / 2);
const CARD_Y = Math.floor((CY * 2 - BRIEF_CARD_H) / 2) + BRIEF_CARD_DY;

// —— 跨幀狀態（韌體 file-static 等價物）——
let briefCardOn = false; // s_brief_card_on（NaviUI.cpp L1549）
let briefLineOn = false; // s_brief_line_on（NaviUI.cpp L1550）
let briefSeqLast = 0; // s_brief_seq_last（update 段 static）
let pillText = ""; // 借 §S5 膠囊嗰行而家寫緊嘅字（line_want 期間每幀重算＝同 navi_label_set_text 讀回比較等價）
let line1 = ""; // s_brief_line1 內容
let line2 = ""; // s_brief_line2 內容
let line1On = false; // brief_put_line 嘅 has 旗標（冇內容 ⇒ HIDDEN，唔准留空字串佔失效面積）
let line2On = false;

export function briefCardOnFlag(): boolean {
  return briefCardOn;
}
/** 簡報而家借用緊 §S5 膠囊帶 ⇒ media.ts 嗰邊只准記號數、唔准露面（NaviUI.cpp L5359-5362）。 */
export function briefLineOnFlag(): boolean {
  return briefLineOn;
}
export function briefPillText(): string {
  return pillText;
}

/** update 段 L5251-5307（只算狀態，畫交 `renderBriefCard`）。 */
export function briefStep(s: SimCtx): void {
  const m = s.model;
  const now = s.now;
  const br = s.navi.brief;
  const bseq = br.seq;
  const bms = br.updateMs;

  const hasBrief = bseq !== 0 && (br.weatherHit || br.scheduleHit);
  const briefNew = bseq !== briefSeqLast;
  if (briefNew) briefSeqLast = bseq;

  // 冇「檔位邊沿」旗標：可見性由**視窗＋當前檔位**每次重算 ⇒ P→D 換檔時卡自動退、
  //   單行自動入，唔使第三份狀態（L5261-5262）。
  const alive = hasBrief && now - (bms + BRIEF_HOLD_MS) < 0;
  const briefApOn = apBandOn(m); // AP 頂帶活躍 ⇒ 安全提示贏（同 §S5 一條規）
  const cardWant = alive && m.gear === "P";
  const lineWant = alive && !briefApOn && (m.gear === "D" || m.gear === "N");

  // ---- P 檔 280×72 圓心卡（L5271-5285）----
  if (cardWant !== briefCardOn) {
    briefCardOn = cardWant;
    if (cardWant) {
      briefPutLines(br.weatherHit ? br.weather : "", br.scheduleHit ? br.schedule : "");
    }
  } else if (cardWant) {
    // 卡喺度、內容又換咗（新報或得返一行）⇒ 只改字，座標一律唔郁。
    briefPutLines(br.weatherHit ? br.weather : "", br.scheduleHit ? br.schedule : "");
  }

  // ---- D／N 借膠囊同一格單行（L5287-5307）----
  if (lineWant) {
    // 「天氣 · 行程」併一行，闊度上限係膠囊內文字 154 px：超出去由 LONG_DOT 截
    //   （截法喺 media.ts，同歌名共用；唔准縮字級、唔准自砌第二條帶）。
    if (br.weatherHit && br.scheduleHit) pillText = br.weather + BRIEF_JOIN + br.schedule;
    else if (br.weatherHit) pillText = br.weather;
    else pillText = br.schedule;
  }
  briefLineOn = lineWant;
}

function briefPutLines(l1: string, l2: string): void {
  line1 = l1;
  line2 = l2;
  line1On = l1.length > 0;
  line2On = l2.length > 0;
}

/** 卡＋兩行（建立段 L3352-3396 樣式；行高 19＝`lv_font_cjk_16`）。 */
export function renderBriefCard(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  if (!briefCardOn) return;
  const f = s.fonts.cjk16;

  // 盒：radius 12、bg (10,12,16) OPA_80、border 1 (58,64,74) OPA_70
  ctx.save();
  roundRectPath(ctx, CARD_X, CARD_Y, BRIEF_CARD_W, BRIEF_CARD_H, 12);
  ctx.fillStyle = "rgba(10,12,16,0.8)";
  ctx.fill();
  // border 1px：LVGL v8 畫喺物件輪廓**入面** ⇒ 路徑內縮 0.5（lw=1 蓋 [x, x+1]），
  //   同 drive.ts L445 一條規。直接照整數座標 stroke 會溢出 1 px，板上無呢一圈。
  roundRectPath(ctx, CARD_X + 0.5, CARD_Y + 0.5, BRIEF_CARD_W - 1, BRIEF_CARD_H - 1, 11.5);
  ctx.lineWidth = 1;
  ctx.strokeStyle = "rgba(58,64,74,0.698)";
  ctx.stroke();
  ctx.restore();

  // 兩行固定槽（BRIEF_LINE1_Y／LINE2_Y）：得返一行時另一行 HIDDEN，位置唔靠「得邊行」改座標
  const tx = CARD_X + Math.floor((BRIEF_CARD_W - BRIEF_TEXT_W) / 2);
  if (line1On) {
    f.draw(ctx, line1, tx, CARD_Y + BRIEF_LINE1_Y, {
      align: "center",
      containerW: BRIEF_TEXT_W,
      color: "#ffffff",
    });
  }
  if (line2On) {
    f.draw(ctx, line2, tx, CARD_Y + BRIEF_LINE2_Y, {
      align: "center",
      containerW: BRIEF_TEXT_W,
      color: "#b0bac6", // lv_color_make(176,186,198)
    });
  }
}
