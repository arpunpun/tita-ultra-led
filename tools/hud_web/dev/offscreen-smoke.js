// §S 離線冒煙（offscreen smoke）——喺**冇人手撳**嘅情況下證明三件新元素真係畫得出嚟，
//   並且把「邊格有墨／墨落喺邊」變做可重跑嘅數字，唔係「我睇過冇問題」。
//
// 點解要呢檔：本機 in-app browser 嘅 viewport 係 0×0，click 呢類操作根本唔可信；
//   而紅線要求「改咗畫面就要喺瀏覽器度用過先算交貨」。所以行 `import()` ＋
//   `OffscreenCanvas`：同 `DisplayTab.tsx` 食同一班模組、同一份 glyph bitmap
//   （`/firmware/*.c` 由 vite `firmwareAssets` 實時供），只係唔經 React 渲染圈。
//
// 跑法（兩條都得）：
//   1) `npx vite`（127.0.0.1:5173），開 http://127.0.0.1:5173/dev/offscreen-smoke.js
//      再喺 console 打 `await __smoke()`；
//   2) 自動化：`evaluate_script` 入面 `await import("/dev/offscreen-smoke.js")`
//      之之後 `return await globalThis.__smoke()`。
//   ⚠ 重跑請先 reload 張 page：本檔可以清空自己嘅判詞陣列，但 `media.ts`／`brief.ts`
//     嗰邊嘅跨幀狀態（`pillOn`／`vinylOn`／`briefCardOn`）係模組級，唔會因重新 import
//     本檔而歸零 ⇒ 第二輪開始時，時鐘由 1000 重新行，過期旗標可能帶住上一輪嘅數。
//
// ⚠ 判詞口徑：本檔**唔鏡像幾何**——期望盒全部直接寫死喺度（對數來源係
//   `src/NaviUI.h` 嘅行號，逐條註明），所以佢係「對答案」唔係「抄題目」。
//   實機冇呢個工具：枱架畫到＋行號對得上 ⇒ 只能證明版面／閘邏輯，唔證明真機時序。
import { setGlyphScale, loadLvFont } from "/lib/hud/sim/lvfont.ts";
import { SIM_CANVAS_K, renderDisplay } from "/lib/hud/sim/render.ts";
import { gmeterStep, renderGmeter, gmeterOn } from "/lib/hud/sim/gmeter.ts";
import { mediaStep, renderMediaPill, renderVinyl, mediaPillVisible, vinylVisible } from "/lib/hud/sim/media.ts";
import { briefStep, renderBriefCard, briefCardOnFlag } from "/lib/hud/sim/brief.ts";
import { emptyNaviFeed } from "/lib/hud/navi/feed.ts";
import { store } from "/lib/hud/store.ts";

const SCREEN = 466;

// 期望盒（全部由 NaviUI.h 常數算出，算式同固件一致：CENTER ⇒ floor((466−w)/2)+dx）
const BOX = {
  disc: [165, 167, 300, 302],       // VINYL_BOX_SIZE 136 @CENTER(0,+2)  L195/L198
  title: [133, 305, 332, 323],      // VINYL_TEXT_W 200 @CENTER(0,+82)，cjk_16 行高 19  L205
  artist: [133, 326, 332, 340],     // 同上 @CENTER(0,+101)，cjk_12 行高 15  L206
  pill: [178, 356, 347, 377],       // MEDIA_PILL_W 170 H 22 @BOTTOM_MID(+30,−88)  L184-187
  card: [93, 199, 372, 270],        // BRIEF_CARD_W 280 H 72 @CENTER(0,+2)  L229-231
  gbox: [96, 316, 167, 387],        // GM_BOX_SIZE 72 @CENTER(−101,+119)  L137-139
  carStrip: [85, 120, 164, 345],    // 車身底圖 295×225 嘅「黑膠覆蓋唔到」左側帶 ⇒ 專用作車圖有冇熄
};

function ctx2d() {
  const cv = new OffscreenCanvas(SCREEN * SIM_CANVAS_K, SCREEN * SIM_CANVAS_K);
  const c = cv.getContext("2d");
  c.setTransform(SIM_CANVAS_K, 0, 0, SIM_CANVAS_K, 0, 0);
  return { cv, c };
}

/** 量一個盒入面嘅非黑像素數＋墨嘅 bounding box（相對全屏座標）。 */
function ink(cv, [x0, y0, x1, y1]) {
  const img = cv.getContext("2d").getImageData(
    x0 * SIM_CANVAS_K, y0 * SIM_CANVAS_K,
    (x1 - x0 + 1) * SIM_CANVAS_K, (y1 - y0 + 1) * SIM_CANVAS_K);
  let n = 0, minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
  const d = img.data;
  for (let y = 0; y < img.height; y++) {
    for (let x = 0; x < img.width; x++) {
      const i = (y * img.width + x) * 4;
      if (d[i] + d[i + 1] + d[i + 2] > 24) {
        n++;
        const gx = x0 + Math.floor(x / SIM_CANVAS_K), gy = y0 + Math.floor(y / SIM_CANVAS_K);
        if (gx < minX) minX = gx; if (gx > maxX) maxX = gx;
        if (gy < minY) minY = gy; if (gy > maxY) maxY = gy;
      }
    }
  }
  return { n, bbox: n ? [minX, minY, maxX, maxY] : null };
}

async function assets() {
  const urls = {
    uni80: "/firmware/lv_font_uni_80.c", uni105: "/firmware/lv_font_uni_105.c",
    uni226: "/firmware/lv_font_uni_226.c", uni270: "/firmware/lv_font_uni_270.c",
    uni280: "/firmware/lv_font_uni_280.c", uni297: "/firmware/lv_font_uni_297.c",
    ms12: "/firmware/lv_font_montserrat_12.c", ms16: "/firmware/lv_font_montserrat_16.c",
    ms18: "/firmware/lv_font_montserrat_18.c", ms22: "/firmware/lv_font_montserrat_22.c",
    ms24: "/firmware/lv_font_montserrat_24.c", ms28: "/firmware/lv_font_montserrat_28.c",
    ms48: "/firmware/lv_font_montserrat_48.c",
    cjk16: "/firmware/lv_font_cjk_16.c", cjk12: "/firmware/lv_font_cjk_12.c",
  };
  const keys = Object.keys(urls);
  const fonts = {};
  for (const k of keys) fonts[k] = await loadLvFont(urls[k], k);
  const { loadSprite } = await import("/lib/hud/sim/sprites.ts");
  const sprites = {
    neonCar: await loadSprite("/firmware/lv_bg_neon_car.c", false).catch(() => null),
    lightning64: await loadSprite("/firmware/lv_icon_lightning_64.c", true).catch(() => null),
    fanIc: await loadSprite("/firmware/lv_ic_fan.c", false).catch(() => null),
    sunIc: await loadSprite("/firmware/lv_ic_sun.c", false).catch(() => null),
  };
  return { fonts, sprites };
}

let clock = 1000;
function baseModel(a) {
  const m = structuredClone(store.getState().model.model);
  m.gear = "P"; m.speed = 0; m.speedRaw = 0; m.hasEverLinked = true;
  return m;
}

/** 逐幀推（固件同款：update 段順序 brief → media → gmeter 由 renderDisplay 内部管）。 */
function runFrames(a, model, navi, frames, stepMs = 16) {
  const st = { hasEverLinked: true };
  let last = null;
  for (let i = 0; i < frames; i++) {
    clock += stepMs;
    const s = { model, now: clock, connected: true, navi: navi(clock, model), fonts: a.fonts, sprites: a.sprites, state: st };
    last = { cv: ctx2d(), s };
    last.cv.c.clearRect(0, 0, SCREEN, SCREEN);
    renderDisplay(last.cv.c, last.s);
  }
  return last;
}

const results = [];
function check(name, got, want, detail) {
  results.push({ name, pass: got === want, got, want, detail: detail ?? "" });
}

/** 單元素隔離渲染：推 `frames` 幀 update 段，然後只將**一粒元素**畫落一塊乾淨 canvas。
 *   ⚠ 點解「冇墨」嘅判詞一定要隔離：P／D 滿版本身喺同一個盒範圍内有嘢（車身底圖、
 *   pedal 漸層、圓幕環帶），拿全 scene 嘅 box 去斷言 `ink === 0` 結構上永遠唔會成立，
 *   測到嘅係「背景有冇墨」唔係「呢粒元素有冇收乾淨」。
 *   實證：本檔舊版「過 5 s⇒膠囊冇墨」量到 14,672 ——同「膠囊有墨」嗰格**逐位相同**，
 *   即係話嗰 14,672 粒全部唔係膠囊貢獻嘅。呢個係量法錯，唔係模擬器／固件錯。
 *   （update 段順序 brief → media → gmeter 同 `renderDisplay` 內部一致。） */
function isolate(a, model, naviFn, frames, draw, stepMs = 16) {
  const st = { hasEverLinked: true };
  let s = null;
  for (let i = 0; i < frames; i++) {
    clock += stepMs;
    s = { model, now: clock, connected: true, navi: naviFn(clock, model), fonts: a.fonts, sprites: a.sprites, state: st };
    briefStep(s);
    mediaStep(s);
    gmeterStep(s);
  }
  const one = ctx2d();
  one.c.clearRect(0, 0, SCREEN, SCREEN);
  draw(one.c, s);
  return one;
}

/** 隔離 canvas 嘅「有墨／冇墨」判詞（盒用元素自己嘅外框，唔再靠背景對比）。 */
function isolatedInk(a, model, naviFn, frames, draw, stepMs = 16) {
  return ink(isolate(a, model, naviFn, frames, draw, stepMs).cv, [0, 0, 465, 465]);
}

/** 數「喺所有許可盒之外」嘅墨（外洩嘅定義就係呢個，唔係「bbox 睇落好大」）。
 *  隔離 canvas 先至用得上：背景全黑 ⇒ 呢度 == 0 先係有意義嘅判詞。
 *  ⚠ 呢條判詞唔係擺設：首跑就抓到兩處**真實**嘅枱架／固件偏差 ⇒ `brief.ts` 卡、
 *   `media.ts` 膠囊嘅 1 px border 直接 stroke 喺整數座標上，canvas 嘅筆畫係**以路徑為中心**
 *   ⇒ 向外溢出半格（實測 bbox 92,198..373,271 同 177,355..348,378）。LVGL v8 嘅 border
 *   畫喺物件輪廓**入面**，板上冇呢一圈。已照 `drive.ts:445` 現成嘅規矩攏路徑內縮 0.5，
 *   兩格外洩歸零。⚠ 本檔同時係「版面對帳」同「枱架有冇偷偷畫多咗」嘅取證面。 */
function outside(cv, boxes) {
  let n = 0, minX = 1e9, maxX = -1e9, minY = 1e9, maxY = -1e9;
  const img = cv.getContext("2d").getImageData(0, 0, cv.width, cv.height);
  const d = img.data, W = img.width;
  for (let y = 0; y < cv.height; y++) {
    for (let x = 0; x < cv.width; x++) {
      const i = (y * W + x) * 4;
      if (d[i] + d[i + 1] + d[i + 2] <= 24) continue;
      const gx = Math.floor(x / SIM_CANVAS_K), gy = Math.floor(y / SIM_CANVAS_K);
      if (boxes.some(([x0, y0, x1, y1]) => gx >= x0 && gx <= x1 && gy >= y0 && gy <= y1)) continue;
      n++;
      if (gx < minX) minX = gx; if (gx > maxX) maxX = gx;
      if (gy < minY) minY = gy; if (gy > maxY) maxY = gy;
    }
  }
  return { n, bbox: n ? [minX, minY, maxX, maxY] : null };
}

globalThis.__smoke = async () => {
  results.length = 0;   // 同一頁可重跑：唔准將上一輪嘅判詞累加落去（會假性變多）
  setGlyphScale(SIM_CANVAS_K);
  const a = await assets();

  // —— 1) P 檔冇媒體：車身底圖應該喺度（黑膠未上位嘅基準線）——
  clock = 1000;
  let r = runFrames(a, baseModel(a), () => emptyNaviFeed(), 3);
  const car0 = ink(r.cv.cv, BOX.carStrip);
  check("1 P冇媒體⇒車圖有墨", car0.n > 0, true, `ink=${car0.n} bbox=${car0.bbox}`);

  // —— 2) P 檔＋播歌：黑膠上位、車圖讓位（拍板④）——
  //   ⚠ 歌名／歌手一律揀**喺字集之內**嘅詞（`tools/cjk_chars.txt` 實測），唔准用「林俊傑」
  //   呢類歌手名做正控制：嗰啲字根本唔喺 1317 粒之中，枱架畫出嚟係 LVGL placeholder 空心框
  //   （見 `lvfont.ts:365-375`），量到嘅墨唔係字形。缺字行為另有專格（2b）專門證。
  //   ⚠ 用 factory 而唔係 `(t, artist)`：`runFrames`／`isolate` 叫 navi 嗰手係傳
  //   `(clock, model)`，第二格會俾 model 頂晒（首版就係咁令歌手行變成 object ⇒ 整行唔畫，
  //   睺落似「模擬器缺字」其實係判詞寫錯）。
  const songFeed = (artist = "五月天") => (t) => {
    const f = emptyNaviFeed();
    f.media = { title: "初雪", artist, durationSec: 210, elapsedSec: 90, status: 0, truncated: false, seq: 7, updateMs: t - 500 };
    return f;
  };
  const songNavi = songFeed();
  r = runFrames(a, baseModel(a), songNavi, 4);
  const disc = ink(r.cv.cv, BOX.disc), title = ink(r.cv.cv, BOX.title), car1 = ink(r.cv.cv, BOX.carStrip);
  const vIso = isolate(a, baseModel(a), songNavi, 3, renderVinyl);
  const discIso = ink(vIso.cv, BOX.disc), artistIso = ink(vIso.cv, BOX.artist);
  const leak = outside(vIso.cv, [BOX.disc, BOX.title, BOX.artist]);
  check("2 P＋歌⇒盤有墨（隔離正控制）", discIso.n > 300, true, `ink=${discIso.n} bbox=${discIso.bbox}`);
  check("2 P＋歌⇒盤有墨", disc.n > 300, true, `ink=${disc.n} bbox=${disc.bbox} vinylVisible=${vinylVisible()}`);
  check("2 歌名有墨（cjk16 真係落字）", title.n > 0, true, `ink=${title.n} bbox=${title.bbox}`);
  check("2 歌手行有墨（cjk12）", artistIso.n > 0, true, `ink=${artistIso.n} bbox=${artistIso.bbox}`);
  check("2 P＋歌⇒車圖熄咗", car1.n === 0, true, `ink=${car1.n}（基準 ${car0.n}）`);
  check("2 黑膠全組件冇一粒墨出到三個盒之外", leak.n === 0, true,
    `外洩 ink=${leak.n} bbox=${leak.bbox}（盒：盤${BOX.disc} 歌${BOX.title} 手${BOX.artist}）`);

  // —— 2b) 缺字（紅線 4 的 fallback 面）：歌字唔喺字集 ⇒ 唔准整行消失 ——
  //   ⚠ 一定要換 seq：黑膠行內換字靠 `mseq !== vinylSeqDone` 邊沿（`media.ts:129-132`），
  //   同號重送 ⇒ 文案根本冇改過，量到嘅係上一格嘅「五月天」。
  const missFeed = (t) => {
    const f = emptyNaviFeed();
    f.media = { title: "初雪", artist: "林俊傑", durationSec: 210, elapsedSec: 90, status: 0, truncated: false, seq: 8, updateMs: t - 500 };
    return f;
  };
  const missIso = isolate(a, baseModel(a), missFeed, 3, renderVinyl);
  const missArtist = ink(missIso.cv, BOX.artist);
  check("2b 三字全部唔喺字集 ⇒ 仍有墨（空心框，唔係空白）", missArtist.n > 0, true,
    `ink=${missArtist.n} bbox=${missArtist.bbox}（框尺寸無真相：` +
    `lv_font_get_glyph_dsc_fmt_txt 對 gid==0 直接 return false，dsc 未初始化）`);

  // —— 3) P 檔＋簡報：卡蓋過盤（優先序 簡報 > 黑膠）——
  const briefNavi = (t) => {
    const f = emptyNaviFeed();
    f.media = { title: "初雪", artist: "五月天", durationSec: 210, elapsedSec: 90, status: 0, truncated: false, seq: 7, updateMs: t - 500 };
    f.brief = { weather: "26°C 多雲", schedule: "15:30 專案會議", weatherHit: true, scheduleHit: true, seq: 3, updateMs: t - 1000 };
    return f;
  };
  r = runFrames(a, baseModel(a), briefNavi, 4);
  const card = ink(r.cv.cv, BOX.card), disc3 = ink(r.cv.cv, BOX.disc);
  // 隔離正控制：同一份 feed 喺乾淨 canvas 只畫卡 ⇒ 證明「卡有墨」係卡自己嘅墨，
  //   而且盒範圍同固件常數逐位對得上（無卡時同一格 ink 應該係 0，見 4）。
  const cardIsoCv = isolate(a, baseModel(a), briefNavi, 4, renderBriefCard);
  const cardIso = ink(cardIsoCv.cv, [0, 0, 465, 465]), cardLeak = outside(cardIsoCv.cv, [BOX.card]);
  check("3 簡報卡有墨（隔離正控制）", cardIso.n > 200, true, `ink=${cardIso.n} bbox=${cardIso.bbox} 盒=${BOX.card}`);
  check("3 簡報卡有墨（全 scene）", card.n > 200, true, `ink=${card.n} bbox=${card.bbox} on=${briefCardOnFlag()}`);
  check("3 卡期間黑膠讓位", disc3.n < disc.n, true, `盤區 ink=${disc3.n}（無卡時 ${disc.n}）`);
  check("3 卡冇一粒墨出到自己盒之外", cardLeak.n === 0, true, `外洩 ink=${cardLeak.n} bbox=${cardLeak.bbox}`);

  // —— 4) 12 s 窗過期 ⇒ 卡全收起（唔留殘影；判詞喺隔離 canvas）——
  const staleBrief = (t) => {
    const f = emptyNaviFeed();
    f.brief = { weather: "26°C 多雲", schedule: "15:30 專案會議", weatherHit: true, scheduleHit: true, seq: 3, updateMs: t - 13000 };
    return f;
  };
  r = runFrames(a, baseModel(a), staleBrief, 3);
  const cardOff = isolatedInk(a, baseModel(a), staleBrief, 3, renderBriefCard);
  check("4 12s 後卡冇墨（隔離）", cardOff.n === 0, true, `ink=${cardOff.n} on=${briefCardOnFlag()}`);
  check("4 過期旗標本身都收咗", briefCardOnFlag() === false, true, `briefCardOn=${briefCardOnFlag()}`);

  // —— 5) D 檔膠囊：5 s 內有字，過 5 s 全收起（拍板④「D/N 膠囊 5 s」）——
  const dModel = (g) => { const m = baseModel(a); m.gear = g; m.speed = 60; m.speedRaw = 60; return m; };
  const pillNavi = (t, age) => {
    const f = emptyNaviFeed();
    f.media = { title: "初雪", artist: "林俊傑", durationSec: 210, elapsedSec: 90, status: 0, truncated: false, seq: 9, updateMs: t - age };
    return f;
  };
  r = runFrames(a, dModel("D"), (t) => pillNavi(t, 1000), 4);
  const pill = ink(r.cv.cv, BOX.pill);
  const pillIsoCv = isolate(a, dModel("D"), (t) => pillNavi(t, 0), 3, renderMediaPill);
  const pillIso = ink(pillIsoCv.cv, [0, 0, 465, 465]), pillLeak = outside(pillIsoCv.cv, [BOX.pill]);
  check("5 D＋歌⇒膠囊有墨（全 scene）", pill.n > 0, true, `ink=${pill.n} bbox=${pill.bbox} vis=${mediaPillVisible()}`);
  check("5 膠囊有墨（隔離正控制）", pillIso.n > 0, true, `ink=${pillIso.n} bbox=${pillIso.bbox}`);
  check("5 膠囊冇一粒墨出到自己盒之外（同 G 球零重疊嘅前提）", pillLeak.n === 0, true,
    `外洩 ink=${pillLeak.n} bbox=${pillLeak.bbox} 盒=${BOX.pill}`);
  clock += 6000;   // 唔重新送號：5 s 窗要靠自己走表過期，唔准靠新幀推走
  const pillGone = isolatedInk(a, dModel("D"), (t) => pillNavi(t, 6000), 3, renderMediaPill);
  check("5 過 5 s⇒膠囊冇墨（隔離）", pillGone.n === 0, true,
    `ink=${pillGone.n}（有字時 ${pillIso.n}）`);

  // —— 6) G 值球：D＋時速 >25＋舵角 ⇒ 球入閘且有墨；P 檔 ⇒ 唔入閘 ——
  const steer = (deg) => { const m = dModel("D"); m.steeringDeg = deg; m.steeringAngle01 = deg * 10; return m; };
  r = runFrames(a, steer(103), (t) => {
    const f = emptyNaviFeed();
    f.media = { title: "", artist: "", durationSec: -1, elapsedSec: -1, status: 0, truncated: false, seq: 0, updateMs: t - 9000 };
    return f;
  }, 8, 40);
  const g = ink(r.cv.cv, BOX.gbox);
  const gIso = isolate(a, steer(103), () => emptyNaviFeed(), 8, renderGmeter, 40);
  const gInk = ink(gIso.cv, BOX.gbox), gLeak = outside(gIso.cv, [BOX.gbox]);
  check("6 D＋60＋舵 103⇒G 球有墨", g.n > 0 && gmeterOn(), true, `ink=${g.n} bbox=${g.bbox} on=${gmeterOn()}`);
  check("6 G 球有墨（隔離正控制）", gInk.n > 0 && gInk.bbox !== null, true, `ink=${gInk.n} bbox=${gInk.bbox}`);
  check("6 G 球冇一粒墨出到自己盒之外", gLeak.n === 0, true, `外洩 ink=${gLeak.n} bbox=${gLeak.bbox} 盒=${BOX.gbox}`);
  r = runFrames(a, baseModel(a), () => emptyNaviFeed(), 4);
  check("6 P 檔⇒G 球唔入閘", gmeterOn() === false, true, `on=${gmeterOn()}`);
  r = runFrames(a, (() => { const m = dModel("D"); m.speed = 20; m.speedRaw = 20; return m; })(), () => emptyNaviFeed(), 4);
  check("6 時速 20⇒G 球唔入閘", gmeterOn() === false, true, `on=${gmeterOn()}`);

  // —— 7) 逐元素隔離：膠囊盒同 G 球盒喺同一幀都係「有嘢」時，兩塊墨唔准撞 ——
  {
    const m = steer(103);
    const t0 = clock;
    const f = emptyNaviFeed();
    f.media = { title: "初雪", artist: "林俊傑", durationSec: 210, elapsedSec: 90, status: 0, truncated: false, seq: 11, updateMs: t0 - 1000 };
    const st = { hasEverLinked: true };
    const s = { model: m, now: t0, connected: true, navi: f, fonts: a.fonts, sprites: a.sprites, state: st };
    briefStep(s); mediaStep(s); gmeterStep(s);
    const one = ctx2d(); renderMediaPill(one.c, s);
    const two = ctx2d(); renderGmeter(two.c, s);
    const pInk = ink(one.cv, [0, 0, 465, 465]), gInk = ink(two.cv, [0, 0, 465, 465]);
    const disjoint = pInk.bbox && gInk.bbox && (pInk.bbox[0] > gInk.bbox[2] || gInk.bbox[0] > pInk.bbox[2]
      || pInk.bbox[1] > gInk.bbox[3] || gInk.bbox[3] < gInk.bbox[1]);
    check("7 膠囊墨跡同 G 球墨跡零重疊", disjoint === true, true,
      `pill=${pInk.bbox} g=${gInk.bbox}`);
  }

  const bad = results.filter((x) => !x.pass);
  const text = results.map((x) => `${x.pass ? "✓" : "✗"} ${x.name}  got=${x.got} want=${x.want}  ${x.detail}`).join("\n");
  return { total: results.length, failed: bad.length, rows: results, text };
};
