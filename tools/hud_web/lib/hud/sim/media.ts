// §S5 媒體面（功能一：AMS 黑膠／播歌狀態欄）— 逐行照抄 src/NaviUI.cpp：
//   建立 L3260-3350／draw cb `vinyl_draw_cb` L730-792／`vinyl_put_text` L1535／
//   update 段 L5319-5444；常數 NaviUI.h §S5 L184-206。
//
// ⚠ 膠囊（170×22）係 §S5 同 §S6 **共用**嘅一粒物件：字可以由歌名寫入，亦可以由
//   簡報單行寫入（優先序 簡報 > 膠囊，寫死喺 NaviUI.h §S6）。所以本模組要喺
//   `briefStep()` **之後**先 call（同韌體 update 段次序一致），並經 brief.ts 攞旗標。
import { CX, CY, roundRectPath, strokeArc } from "./geom";
import { apBandOn } from "./overlay";
import { briefCardOnFlag, briefLineOnFlag, briefPillText } from "./brief";
import type { LvFont } from "./lvfont";
import type { SimCtx } from "./viewctx";

const MEDIA_PILL_W = 170; // NaviUI.h L184
const MEDIA_PILL_H = 22; // L185
const MEDIA_PILL_DX = 30; // L186
const MEDIA_PILL_DY = -88; // L187
const MEDIA_PILL_TEXT_W = 154; // L188（170 − 兩側 pad 8）
const MEDIA_PILL_HOLD_MS = 5000; // L189 拍板④：5 s 後全收起

const VINYL_BOX_SIZE = 136; // L192
const VINYL_DY = 2; // L198 @CENTER：盤心 (233,235)
const VINYL_DISC_C = Math.floor(VINYL_BOX_SIZE / 2); // L197（68：碟心＝弧心＝針心，三處同一個點）
const VINYL_ARC_SIZE = 130; // L199
const VINYL_ARC_W = 6; // L200
const VINYL_ROT_DEG = 270; // L201 0% = 12 點鐘
const VINYL_NEEDLE_R = 62; // L202 唱針軌道半徑（弧筆畫中心線）
const VINYL_DOT_SIZE = 8; // L203
const VINYL_TEXT_W = 200; // L204
const VINYL_TITLE_DY = 82; // L205
const VINYL_ARTIST_DY = 101; // L206

const OPA_20 = 51; // lv_style.h LV_OPA_20
const OPA_40 = 102;
const OPA_60 = 153;
const OPA_70 = 178;

// LVGL 盒座標：CENTER ⇒ floor((466−w)/2)+dx；BOTTOM_MID ⇒ y = 466−h+dy
const PILL_X = Math.floor((CX * 2 - MEDIA_PILL_W) / 2) + MEDIA_PILL_DX;
const PILL_Y = CY * 2 - MEDIA_PILL_H + MEDIA_PILL_DY; // 356（盒 y356..377，車速墨底 334 ⇒ 零重疊）
const DISC_X = Math.floor((CX * 2 - VINYL_BOX_SIZE) / 2);
const DISC_Y = Math.floor((CY * 2 - VINYL_BOX_SIZE) / 2) + VINYL_DY;
const TITLE_Y = Math.floor((CY * 2 - 19) / 2) + VINYL_TITLE_DY; // label 高 19（cjk_16 行高）
const ARTIST_Y = Math.floor((CY * 2 - 15) / 2) + VINYL_ARTIST_DY; // label 高 15（cjk_12 行高）

// —— 跨幀狀態（韌體 file-static／update 段 static 等價物）——
let pillOn = false; // s_media_pill_on（NaviUI.cpp L1519）
let pillText = ""; // s_media_pill_lbl 內容（導讀：邊個最後寫就顯示邊個）
let pillSeqLast = 0; // s_pill_seq_last
let pillGearLast = ""; // s_pill_gear_last（'\0' ⇒ 首幀就計到檔位邊沿）
let pillOffMs = 0; // s_pill_off_ms

let vinylOn = false; // s_vinyl_on
let vinylSeqDone = 0; // s_vinyl_seq_done
let vinylProgDone = -1; // s_vinyl_prog_done
let vinylPaused = false; // s_vinyl_paused
let vinylTitle = ""; // s_vinyl_title 內容
let vinylArtist = ""; // s_vinyl_artist 內容（'' ⇒ HIDDEN）
let vinylAngle = 0; // 弧 INDICATOR 掃角（0..360）
let vinylDotPx = VINYL_DISC_C - VINYL_DOT_SIZE / 2; // 針本地 x（起手 0%＝12 點鐘）
let vinylDotPy = VINYL_DISC_C - VINYL_NEEDLE_R - VINYL_DOT_SIZE / 2;

/** 膠囊有冇喺屏（歌名或簡報單行，兩者共用同一粒盒）。 */
export function mediaPillVisible(): boolean {
  return pillOn || briefLineOnFlag();
}
/** P 檔黑膠有冇上盤＝「車身剪影要唔要讓位」（NaviUI.cpp `bg_car_on` 段讀呢個值）。 */
export function vinylVisible(): boolean {
  return vinylOn;
}

/** `lv_label` LONG_DOT 近似（lv_label.c L1105-1133）：度到留低 3 粒「.」嘅位為止。
 *  ⚠ 唔准改用「…」：montserrat/CJK 兩庫嗰粒 U+2026 未必有，板上畫出嚟係空心方。 */
function longDot(font: LvFont, text: string, maxW: number): string {
  if (font.width(text) <= maxW) return text;
  const dots = font.width(".") * 3;
  const chars = Array.from(text);
  if (chars.length <= 3) return text; // LV_LABEL_DOT_NUM 守門：唔准成行變點
  let n = chars.length;
  while (n > 0 && font.width(chars.slice(0, n).join("")) + dots > maxW) n--;
  return chars.slice(0, n).join("") + "...";
}

/** update 段 L5331-5444（只算狀態；畫交 `renderMediaPill`／`renderVinyl`）。 */
export function mediaStep(s: SimCtx): void {
  const m = s.model;
  const now = s.now;
  const md = s.navi.media;
  const mseq = md.seq;
  const hasMedia = mseq !== 0 && md.title.length > 0;
  const apBand = apBandOn(m); // AP 頂帶活躍 ⇒ 提示贏（§106 同一條規）
  const pillGear = m.gear === "D" || m.gear === "N";
  const gearEdge = m.gear !== pillGearLast;
  if (gearEdge) pillGearLast = m.gear;

  // §S6 借帶：簡報喺屏期間每幀都把併行文字寫落同一粒 label（L5301）。
  if (briefLineOnFlag()) pillText = briefPillText();

  // ---- D／N 一行歌名膠囊：變號先露面，5 s 全收起（拍板④；L5347-5371）----
  if (pillGear && hasMedia && !apBand && !briefLineOnFlag() && (mseq !== pillSeqLast || gearEdge)) {
    pillSeqLast = mseq;
    pillText = md.title;
    pillOn = true;
    pillOffMs = now + MEDIA_PILL_HOLD_MS;
  } else if (mseq !== pillSeqLast) {
    // 變咗號但唔准露面（泊緊車切歌／AP 活躍／簡報借位／冇曲）⇒ 照記號數。
    //   冇呢一行會造出「返到車道先彈出半舊嘅歌」：舊內容唔應該有露面權。
    pillSeqLast = mseq;
  }
  const pillExpired = pillOffMs !== 0 && now - pillOffMs >= 0;
  if (pillOn && (!pillGear || !hasMedia || apBand || briefLineOnFlag() || pillExpired)) {
    pillOn = false;
    pillOffMs = 0;
  }

  // ---- P 檔黑膠：有曲就上盤（L5373-5443）----
  const vinylWant = m.gear === "P" && hasMedia && !briefCardOnFlag();
  if (vinylWant !== vinylOn) {
    vinylOn = vinylWant;
    if (vinylWant) {
      vinylPutText(md.title, md.artist);
      vinylSeqDone = mseq;
      vinylProgDone = -1; // 入場強制重寫一次弧＋針（唔准帶住上程歌嘅進度）
      vinylPaused = false;
    }
  }
  if (vinylOn) {
    // ②泊車切歌：盤冇收過 ⇒ 靠 seq 邊沿換字（NaviUI.cpp `vinyl_put_text` 頭註）
    if (mseq !== vinylSeqDone) {
      vinylSeqDone = mseq;
      vinylPutText(md.title, md.artist);
    }
    // 進度千分比：duration 冇資料（−1）或 elapsed 未到 ⇒ key −1 ⇒ 0%，唔准猜。
    let key = -1;
    if (md.durationSec > 0 && md.elapsedSec >= 0) {
      let frac = Math.floor((md.elapsedSec * 1000) / md.durationSec);
      if (frac > 1000) frac = 1000;
      if (frac < 0) frac = 0;
      key = frac;
    }
    if (key !== vinylProgDone) {
      vinylProgDone = key;
      vinylAngle = key < 0 ? 0 : Math.floor((key * 360) / 1000);
      const rad = ((VINYL_ROT_DEG + vinylAngle) * Math.PI) / 180;
      vinylDotPx = VINYL_DISC_C + Math.round(Math.cos(rad) * VINYL_NEEDLE_R) - VINYL_DOT_SIZE / 2;
      vinylDotPy = VINYL_DISC_C + Math.round(Math.sin(rad) * VINYL_NEEDLE_R) - VINYL_DOT_SIZE / 2;
    }
    vinylPaused = md.status === 2; // 暫停＝變暗（用 status 判，唔靠「有冇新 Progress」猜）
  }
}

function vinylPutText(title: string, artist: string): void {
  vinylTitle = title;
  vinylArtist = artist; // '' ⇒ brief_put_line 語義：空字串＋HIDDEN
}

/** 膠囊底＋一行（建立 L3265-3286；字級 `lv_font_cjk_16`）。 */
export function renderMediaPill(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  if (!mediaPillVisible()) return;
  ctx.save();
  roundRectPath(ctx, PILL_X, PILL_Y, MEDIA_PILL_W, MEDIA_PILL_H, MEDIA_PILL_H / 2);
  ctx.fillStyle = `rgba(12,14,18,${OPA_70 / 255})`;
  ctx.fill();
  // border 1px：LVGL v8 畫喺物件輪廓**入面** ⇒ 路徑內縮 0.5（同 drive.ts L445 一條規）；
  //   留喺整數座標會向外溢出 1 px，等於膠囊實際比 NaviUI.h L184-187 嘅盒闊一格。
  roundRectPath(ctx, PILL_X + 0.5, PILL_Y + 0.5, MEDIA_PILL_W - 1, MEDIA_PILL_H - 1, (MEDIA_PILL_H - 1) / 2);
  ctx.lineWidth = 1;
  ctx.strokeStyle = `rgba(58,64,74,${OPA_70 / 255})`;
  ctx.stroke();
  ctx.restore();

  // label：154×20 @ 盒本地 (8,1)，LONG_DOT ＋ TEXT_ALIGN_CENTER
  const lx = PILL_X + Math.floor((MEDIA_PILL_W - MEDIA_PILL_TEXT_W) / 2);
  const ly = PILL_Y + 1;
  const f = s.fonts.cjk16;
  const shown = longDot(f, pillText, MEDIA_PILL_TEXT_W);
  f.draw(ctx, shown, lx, ly, { align: "center", containerW: MEDIA_PILL_TEXT_W, color: "#ffffff" });
}

/** 盤盒（draw cb L730-792）＋進度弧＋唱針＋兩行字（建立 L3288-3350）。 */
export function renderVinyl(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  if (!vinylOn) return;
  const cx = DISC_X + VINYL_DISC_C; // vinyl_draw_cb：a.x1 + width/2
  const cy = DISC_Y + VINYL_DISC_C;

  // 1. 碟面（AMOLED 嘅黑＝唔發光 ⇒ 低亮度深灰，靠反差睇到邊，唔再畫亮邊）
  ctx.beginPath();
  ctx.arc(cx, cy, VINYL_BOX_SIZE / 2, 0, Math.PI * 2);
  ctx.fillStyle = "#0a0b0e"; // lv_color_make(10,11,14)
  ctx.fill();

  // 2. 溝紋：三條同圓心暗環（直徑 116/96/76，border 1 ⇒ 墨跡外緣即直徑）
  ctx.strokeStyle = "#1e2128"; // (30,33,40)
  ctx.lineWidth = 1;
  for (const dia of [116, 96, 76]) {
    ctx.beginPath();
    ctx.arc(cx, cy, dia / 2 - 0.5, 0, Math.PI * 2);
    ctx.stroke();
  }

  // 3. 圓標 r=26：§121 純黃（同 BSM 琥珀分清），**唔放字**（52 px 放唔到歌名）
  ctx.beginPath();
  ctx.arc(cx, cy, 26, 0, Math.PI * 2);
  ctx.fillStyle = `rgba(255,220,0,${OPA_20 / 255})`;
  ctx.fill();
  ctx.strokeStyle = `rgba(255,220,0,${OPA_60 / 255})`;
  ctx.lineWidth = 1;
  ctx.beginPath();
  ctx.arc(cx, cy, 25.5, 0, Math.PI * 2);
  ctx.stroke();

  // 4. 中心孔
  ctx.beginPath();
  ctx.arc(cx, cy, 3, 0, Math.PI * 2);
  ctx.fillStyle = "#000000";
  ctx.fill();

  // 5. 進度弧：lv_arc 130 置中 ⇒ 心 (DISC+68)、墨跡外緣 r=65、帶 [59,65]（rotation 270）
  strokeArc(ctx, cx, cy, VINYL_ARC_SIZE / 2, VINYL_ARC_W, VINYL_ROT_DEG, VINYL_ROT_DEG + 360, "#1c2028");
  if (vinylAngle > 0) {
    ctx.save();
    ctx.lineCap = "round"; // arc_rounded(INDICATOR, true)
    strokeArc(
      ctx, cx, cy, VINYL_ARC_SIZE / 2, VINYL_ARC_W,
      VINYL_ROT_DEG, VINYL_ROT_DEG + vinylAngle,
      vinylPaused ? `rgba(77,208,225,${OPA_40 / 255})` : "#4dd0e1",
    );
    ctx.restore();
  }

  // 6. 唱針點（盒本地座標 + 盒左上）
  ctx.beginPath();
  ctx.arc(DISC_X + vinylDotPx + VINYL_DOT_SIZE / 2, DISC_Y + vinylDotPy + VINYL_DOT_SIZE / 2, VINYL_DOT_SIZE / 2, 0, Math.PI * 2);
  ctx.fillStyle = vinylPaused ? `rgba(77,208,225,${OPA_40 / 255})` : "#4dd0e1";
  ctx.fill();

  // 7. 兩行：歌名 cjk_16 白／歌手 cjk_12 灰，各 200 px LONG_DOT 上限
  const tx = Math.floor((CX * 2 - VINYL_TEXT_W) / 2);
  const ft = s.fonts.cjk16;
  ft.draw(ctx, longDot(ft, vinylTitle, VINYL_TEXT_W), tx, TITLE_Y, {
    align: "center",
    containerW: VINYL_TEXT_W,
    color: "#ffffff",
  });
  if (vinylArtist.length > 0) {
    const fa = s.fonts.cjk12;
    fa.draw(ctx, longDot(fa, vinylArtist, VINYL_TEXT_W), tx, ARTIST_Y, {
      align: "center",
      containerW: VINYL_TEXT_W,
      color: "#b0bac6", // (176,186,198)
    });
  }
}
