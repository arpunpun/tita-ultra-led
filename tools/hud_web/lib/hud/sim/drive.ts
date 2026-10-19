// 驅動主視圖：D 檔車速滾輪＋航向三角（NaviUI.cpp L4591-4715＋L4599-4605＋L563-656）／
//  R 檔深紅底＋車速＋km/h（L4539-4589＋背景 L3048-3060）／N 檔灰底＋"N"（L4717-4733）／
//  檔位徽章（L4736-4816＋建立 L2762-2774）／車內外溫度膠囊（L3537-3601＋解碼 Raw76Codec.cpp L504-515）／
//  背景 tint 階梯量化＋premul（L3036-3179）。
// 家規：所有幾何／色值／字串照抄源碼（每處標行號），唔准憑感覺估；動畫相位一律由 s.now 直接
//  推算（韌體 lv_tick_get 口徑；NaviRoll.cpp L82-88「一次補足實際步距」精神），唔准逐幀累加。
// 跨幀狀態一律用模組頂層變數（韌體 static 等價物，唔加 SimState 欄位）。
import { CX, CY, SCREEN, hexColor, roundRectPath, rgba, blinkHoldStep, newBlinkHold } from "./geom";
import { fsdOpa } from "./fsd"; // §116⑤：D 檔單位錨要食「光毯唔喺屏」閘
import type { Sprite } from "./sprites";
import type { SimCtx } from "./viewctx";

// ---- LV_OPA（vendored lvgl src/misc/lv_color.h L41-55）----
const OPA_60 = 153; // LV_OPA_60（R 檔紅底基礎透明度，L3060）
const OPA_70 = 178; // LV_OPA_70（N 檔灰底，L3098）
const OPA_80 = 204; // LV_OPA_80（檔位徽章 bg，L4759/4764/4769/4774）
const OPA_COVER = 255; // LV_OPA_COVER

const WHITE = "#ffffff"; // lv_color_white()（s_speed_label 建立色 L2464／s_r_dist_label L2733／N 檔 L4732）

/** premul_bg（NaviUI.cpp L3133-3135）：s_bg_layer 底下係純黑（setup 設 lv_color_black，L1991）
 *  ⇒ 「半透明底色」視覺上等價「顏色乘上 alpha 嘅不透明色」，canvas 直接出 premultiplied 實色。
 *  uint16 乘法後 uint8 截斷（L3134 整數除法）。 */
function premulCss(r: number, g: number, b: number, opa: number): string {
  const pm = (c: number): number => Math.floor((c * opa) / 255);
  return hexColor((pm(r) << 16) | (pm(g) << 8) | pm(b));
}

/** R 檔深紅底（type 4；公式 L3053-3060 → 階梯量化 L3128-3130 → premul 套用 L3162-3169）。
 *  ⚠ radarValid 韌體冇任何寫入點 ⇒ 恆 false（docs §6）⇒ d 固定 2.5、k=0 ⇒ (r,g,b,opa)=(80,0,0,153)。
 *  邊框慢閃 §115③ 起由倒車車速 ≥6 km/h 觸發（喺 renderReverse 畫，d 恆 2.5 ⇒ period≈1426 ms）。 */
function reverseBgCss(): string {
  const d = 2.5; // radarValid ? radarDistanceM : 2.5（L3053）
  const k = (2.5 - d) / 2.3; // clamp 0.2..2.5 後 (2.5−d)/2.3（L3054-3056）
  const curR = 80 + Math.floor(150 * k); // (uint8_t)(150.0f×k) 截斷（L3058）
  const curB = Math.floor(12 * k); // (uint8_t)(12.0f×k)（L3059）
  const curOpa = OPA_60 + Math.floor((OPA_COVER - OPA_60) * k); // L3060
  return premulCss(curR & ~0x1f, 0, curB & ~0x07, curOpa & ~0x1f); // L3128-3130 量化
}

/** N 檔灰底（type 1；L3096-3098 → 套用 L3170-3173）：premul(65,70,80, LV_OPA_70)。 */
function neutralBgCss(): string {
  return premulCss(65, 70, 80, OPA_70 & ~0x1f); // opa 照樣過 L3130 量化：178 & ~0x1F = 160
}

// ================= NaviRoll 滾輪（NaviRoll.h L30-78／NaviRoll.cpp L36-95 逐行移植） =================
// 速度表參數：s_speed_roll.init(200, 24, 1)（NaviUI.cpp L4630-4632）
const ROLL_MAX = 200; // m_max：超過視為離群值直接跳
const ROLL_DELAY_MS = 24; // m_delay_ms：每步間隔
const ROLL_STEP = 1; // m_step：每步前進量

// 韌體 static 等價物（NaviRoll 成員 + NaviUI.cpp L4613-4614）
let rollShown = 0; // m_shown
let rollTarget = 0; // m_target
let rollLastMs = 0; // m_last_ms
let rollResync = true; // m_resync（初值 true：開機第一幀直接對齊，唔由 0 滾上來，NaviRoll.h L74-77）
let wasHold = false; // s_was_hold（L4614）
let lastGearInSpeedBox = ""; // s_last_gear_in_speed_box（L4613；'\0' 初值）

/** jumpTo（NaviRoll.cpp L52-57）：立即跳到目標（唔滾動）＋下一次 update 直接對齊。 */
function rollJumpTo(v: number): void {
  rollShown = v;
  rollTarget = v;
  rollResync = true; // 已對齊，除非呼叫端明確要求，否則不再多滾
}

/** update（NaviRoll.cpp L59-95）：固定步進＋固定時距，冇 easing。
 *  steps 由 (now−last)/delay 直接推算、m_last_ms 用 +=（防漂拍，L82-88）⇒ 節拍獨立於
 *  渲染幀率（韌體 1.4 Hz 都追得切），web 用 s.now 推算同樣零 stepping。 */
function rollUpdate(target: number, now: number): number {
  // 離群值守衛（L61-69）：target<0 || >max ⇒ 直接對齊＋下一次都直接對齊（唔毒化狀態機）
  if (target < 0 || target > ROLL_MAX) {
    rollShown = target;
    rollTarget = target;
    rollLastMs = now;
    rollResync = true;
    return rollShown;
  }
  // 對齊幀（L71-78）：首次呼叫／resync() 之後／離群值之後
  if (rollResync) {
    rollResync = false;
    rollTarget = target;
    rollLastMs = now;
    rollShown = target;
    return rollShown;
  }
  rollTarget = target;
  if (rollShown === rollTarget) return rollShown; // 已收斂，乜都唔做（L83-84）
  if (now - rollLastMs < ROLL_DELAY_MS) return rollShown; // 節流：未到時距不推進（L86-87）
  const gap = Math.abs(rollShown - rollTarget);
  let steps = Math.floor((now - rollLastMs) / ROLL_DELAY_MS); // 一次補足實際過咗嘅步距（L89）
  if (steps > gap) steps = gap; // 唔得越過目標
  rollLastMs += steps * ROLL_DELAY_MS; // += 唔係 =：唔會漂拍（L90）
  const next = rollShown < rollTarget ? rollShown + ROLL_STEP * steps : rollShown - ROLL_STEP * steps;
  rollShown = rollShown < rollTarget ? Math.min(next, rollTarget) : Math.max(next, rollTarget);
  return rollShown;
}

// ================= 車內外溫度（car 欄位本身係解碼層 sticky ⇒ 模組頂層狀態等價） =================
// Raw76Codec.cpp L504-515：tempIdx 多工；raw∈{0,2047}=11-bit SNA ⇒ 保留舊值；
//  tempIdx==0 車內 raw/10−40 °C、==1 車外 raw/2−40 °C。一經 valid 韌體冇位清零（sticky）。
// ⚠ PanelModel 冇 inside/outside 欄（apply.ts L302 註明「由 UI 直接由 (tempIdx, temperatureRaw)
//  現算」）⇒ 韌體 car.insideTempC/outsideTempC（TeslaSerial.h L250-253）喺呢度重做。
let tempInC: number | null = null; // car.insideTempC + insideTempValid（null = 從未 valid）
let tempOutC: number | null = null; // car.outsideTempC + outsideTempValid

/** lroundf：四捨五入遠離零（同 C <math.h> lroundf；NaviUI.cpp L3548-3549 之後 (int8_t) 截斷）。
 *  實際溫度範圍（−40..+85）遠離 int8 溢位，唔模擬 overflow wrap。 */
function lroundf(v: number): number {
  return v >= 0 ? Math.round(v) : -Math.round(-v);
}

/** §114 溫度膠囊（NaviUI.cpp make_temp_pill L2362-2396＋更新段 L3537-3601）：
 *  藍=車內（風扇）喺左、橙=車外（太陽）喺右；72×26，數字恆白（§145 取消 §112 色帶）。
 *  §116④c/④d 用家確認口徑（取代 §114「P＋充電即收」閘）：
 *   · P 檔**常駐**（泊車同充電中都顯示）⇒ 槽位落 y312..337（CENTER 偏移 +92）；
 *     韌體嗰邊順帶修咗 §114 bug（舊閘只喺充電中收 ⇒ P 未充電時膠囊壓住時鐘 44..77）。
 *   · R 檔 → **一律隱藏**（用家 2026-10-18「R 檔時取消溫度顯示」，同 D 同一口徑）；
 *     N 檔留頂槽 y60..85（CENTER 偏移 −160）；**D 檔一律隱藏**（§117④）。
 *  顯示閘：其中一邊 valid 先畫（L3554）。 */
export function renderTempTopband(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;
  // —— 解碼層（Raw76Codec.cpp）——
  if (m.temperatureRaw !== 0 && m.temperatureRaw !== 2047) {
    if (m.tempIdx === 0) tempInC = m.temperatureRaw / 10 - 40;
    else if (m.tempIdx === 1) tempOutC = m.temperatureRaw / 2 - 40;
  }
  // —— UI 層 ——
  const tin = tempInC === null ? null : lroundf(tempInC); // INT8_MIN 閘口徑
  const tout = tempOutC === null ? null : lroundf(tempOutC);
  const outOk = tout !== null;
  const inOk = tin !== null;
  const usePSlot = m.gear === "P";                                    // L3551
  // §117④（取代 §116④d AP 帶閘）：**D 檔一律隱藏**溫度膠囊（用家實車：行車中無意義）；
  //  2026-10-18 用家「R 檔時取消溫度顯示」⇒ R 同 D 同一口徑一齊收；N 留頂槽、P 常駐唔變。
  if ((!outOk && !inOk) || m.gear === "D" || m.gear === "R") return;  // L3552 want_hidden
  // §145（用家「取消温度變色顯示logic」）：數字恆白，唔再有 >25紅/<18冰藍 色帶；
  //   膠囊底色（藍=車內、橙=車外）係唯一色語意——鏡像固件 make_temp_pill 建立時
  //   set_style_text_color(white) 之後永遠唔改。
  const TXT_WHITE = "#ffffff";
  const PW = 88, PH = 26; // TEMP_PILL_W/H（§125 加長 72→88；NaviUI.h）
  const PWOFF = 48;       // TEMP_PILL_X_OFF（§125：∓40→∓48，保持中縫 8 px）
  const yOff = usePSlot ? 92 : -160; // TEMP_PILL_Y_P(92) / TEMP_PILL_Y_TOP(-160)（NaviUI.h L107-108）
  const pill = (
    cx: number, bg1: string, bg2: string, bd: string,
    icon: Sprite | null, txt: string, color: string,
  ) => {
    const x = cx - PW / 2, y = CY + yOff - PH / 2;
    const g = ctx.createLinearGradient(x, 0, x + PW, 0);
    g.addColorStop(0, bg1); g.addColorStop(1, bg2);
    roundRectPath(ctx, x, y, PW, PH, PH / 2);
    ctx.fillStyle = g;
    ctx.fill();
    ctx.lineWidth = 2;
    ctx.strokeStyle = bd;
    ctx.stroke();
    if (icon) ctx.drawImage(icon.cv, x + 5, y + (PH - icon.h) / 2); // LEFT_MID +5
    const tw = s.fonts.ms16.width(txt);
    s.fonts.ms16.draw(ctx, txt, x + PW - 6 - tw, y + (PH - s.fonts.ms16.lineHeight) / 2, {
      color, // RIGHT_MID −6（LVGL label 盒頂 = 行頂）
    });
  };
  if (inOk)
    pill(CX - PWOFF, "#2a6ea6", "#0e2e45", "#8cc6f0", s.sprites.fanIc, `${tin}\u00b0C`, TXT_WHITE);
  if (outOk)
    pill(CX + PWOFF, "#4a2a08", "#b96a16", "#f0b267", s.sprites.sunIc, `${tout}\u00b0C`, TXT_WHITE);
}

/** 航向三角（D 檔專屬）：跟 heading 移去螢幕邊緣（D 段 navi_show L4600＋
 *  heading_update_position L636-656），繪製 draw cb（L565-620）。
 *  heading：0=北（上）、90=西（左）、180=南、270=東（右）——§117⑦ 實車證 raw76 係
 *  **逆時針**口徑，渲染層角度取負（= 水平鏡像，y 唔郁；L591-594／L650）。
 *  ⚠ z-order 近似：韌體呢個盒喺 lv_layer_top（L2483-2490），蓋住包括 rim 弧在內嘅一切；
 *  web render.ts 冇分層、renderDrive 係第一個 call ⇒ 同 rim 弧重疊時會俾 rims 蓋住（已知近似）。 */
function renderHeadingTriangle(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const heading = s.model.vehicleHeading; // car.vehicleHeading（羅盤度數，逆時針）
  const angle = -(heading * 3.14159265) / 180; // L592／L649（§117⑦ 取負）
  // 盒 40×40、中心貼邊 r=213（L644-647）：cx = 233 + 213·sin、cy = 233 − 213·cos（L650-651）
  const cx = CX + 213 * Math.sin(angle);
  const cy = CY - 213 * Math.cos(angle);
  // 三角：tri_h=20（尖端離中心 10px）、tri_base=16（底角離中心 8px）、底角在 ±120°
  // （2.0944 rad = 2π/3，L603/L607）；(lv_coord_t) 截斷轉 int（L611-618）
  const tipX = (cx + 10 * Math.sin(angle)) | 0; // L600
  const tipY = (cy - 10 * Math.cos(angle)) | 0; // L601
  const aL = angle - 2.0944; // L603
  const aR = angle + 2.0944; // L607
  const leftX = (cx + 8 * Math.sin(aL)) | 0; // L604
  const leftY = (cy - 8 * Math.cos(aL)) | 0; // L605
  const rightX = (cx + 8 * Math.sin(aR)) | 0; // L608
  const rightY = (cy - 8 * Math.cos(aR)) | 0; // L609
  ctx.beginPath();
  ctx.moveTo(tipX, tipY);
  ctx.lineTo(leftX, leftY);
  ctx.lineTo(rightX, rightY);
  ctx.closePath();
  ctx.fillStyle = "#ffdc00"; // §136 tri_dsc.bg_color (255,220,0) 純黃（同 §121 交通燈閃黃同一份 RGB）（L595）
  ctx.fill(); // lv_draw_polygon 3 點（L611-619）；border_width=0 ⇒ 冇白邊（L578）
}

/** D 檔主視圖（NaviUI.cpp L4591-4715）：背景 type 0 TRANSP（L3114-3118＋套用 L3174-3178，加減速唔食全屏色）
 *  ⇒ 唔畫底色；巨型時速滾輪大字（L4607-4683）＋溫度膠囊＋航向三角。 */
export function renderDrive(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;
  const now = s.now;
  const f = s.fonts;

  // ---- 巨型時速（L4607-4683）----
  const gearJustSwitched = lastGearInSpeedBox !== "D"; // L4613-4616（本分支只跑 gear=='D'）
  lastGearInSpeedBox = "D";
  if (m.isHold) {
    // HOLD 分支（L4621-4634）：顯示字串唔係數字 ⇒ 每次 resync（L4623），
    // 否則回到數字時會由上一筆時速滾過來（L4608-4611）
    wasHold = true;
    rollResync = true; // s_speed_roll.resync()
    // §144①（用家「取消 HOLD H 的顯示」）：§137 嗰條「速 0 ⇒ 0 呢個位換做 uni_280 巨型 H」
    //  已整體退場。HOLD 一律 uni_105 "HOLD" 白 @CENTER(0,−5)，同速數係唔係 0 無關
    //  （固件鏡像 NaviUI.cpp §144①）；非 HOLD 嘅 0 照食下方數字路徑，從來冇受呢條分支影響。
    f.uni105.draw(ctx, "HOLD", 0, CY - 5 - f.uni105.lineHeight / 2, {
      color: WHITE,
      align: "center",
      containerW: SCREEN,
    });
  } else {
    // 介面唔顯示 MPH ⇒ effective_speed = car.speed 原始值，恆 km/h（L4628-4629）
    const eff = m.speed;
    if (wasHold || gearJustSwitched) {
      wasHold = false;
      rollJumpTo(eff); // L4634-4636
    } else if (Math.abs(eff - rollShown) > 6) {
      rollJumpTo(eff); // 差 >6 直跳（L4637-4640：24ms/步滾動會令速度表落後實速數秒）
    } else {
      rollUpdate(eff, now); // ±6 以內先滾（平滑區間，L4641-4642）
    }
    // label "%d"（L4644-4645）；字體分級（L4674-4676）、負字距（L4677-4681）、對齊（L4682）：
    // 三位數 uni_270 + ls −10（"100" 字盒 ≈472px，2×(−10) ⇒ <466 圓內）、兩位 uni_280 + ls 0
    const threeDigit = rollShown >= 100;
    const font = threeDigit ? f.uni270 : f.uni280;
    const ls = threeDigit ? -10 : 0;
    const xOfs = threeDigit ? -12 : 0; // 三位數向左 12px 補負字距（視覺置中）
    font.draw(ctx, `${rollShown}`, xOfs, CY - 7 - font.lineHeight / 2, {
      color: WHITE,
      letterSpace: ls,
      align: "center",
      containerW: SCREEN,
    });
    // §116⑤ 靜態暗灰「km/h」單位錨（建立 L2473-2478；收放 L4685-4691）：
    //  字串恆定 ⇒ 同車速逐幀變化無關；光毯上屏（s_fsd_opa≠0）或 HOLD 時收起。
    if (fsdOpa() === 0) {
      f.ms18.draw(ctx, "km/h", 0, CY + 112 - f.ms18.lineHeight / 2, {
        color: "#68707c", // lv_color_make(0x68,0x70,0x7C)（L2475）
        align: "center",
        containerW: SCREEN,
      });
    }
  }
  // tile 快速路徑（L4694-4715）係韌體繪製優化（s_speed_img 預渲染 strip）：影像用嘅係
  //  同一組 glyph bitmap ⇒ 模擬器直接行 label 路徑（lvfont 逐位元繪字）像素等價，
  //  唔另設 tile 狀態（want_tile 條件 s_tiles_ready/s_fsd_opa 只係韌體內部開關）。

  renderTempTopband(ctx, s); // 行車元素：韌體 D/R/N 檔都顯示溫度
  renderHeadingTriangle(ctx, s); // 羅盤方位冰藍三角（§116②；D 檔專屬，R/N 分支唔畫）
}

/** 非 P 檔背景層（韌體 s_bg_layer type，最底）：R 深紅底／N 灰底；D 檔 type 0 TRANSP 唔畫。
 *  render.ts 第一個 call；疊加層（AEB／腳踏／燈號圓）同 rim／內容都喺佢上面。 */
export function renderGearBg(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  if (s.model.gear === "R") {
    ctx.fillStyle = reverseBgCss();
    ctx.fillRect(0, 0, SCREEN, SCREEN);
  } else if (s.model.gear === "N") {
    ctx.fillStyle = neutralBgCss();
    ctx.fillRect(0, 0, SCREEN, SCREEN);
  }
}

// §115④ 角標遲滯跟蹤（模組頂層 = 韌體「物件 HIDDEN flag」等價物：非 R 幀一律歸 false，
//  因為 P/D/N 分支每幀隱藏緊呢兩粒 label）。
let cornerLOn = false;
let cornerROn = false;
// §128：R 邊框急閃嘅最小保持狀態機（NaviUI.cpp s_border_hold 等價物；要跨 speed<6 一路睇到，
//  所以同角標遲滯一樣擺模組頂層）。
const sBorderHold = newBlinkHold();
export function noteNonReverseGear(): void {
  cornerLOn = false;
  cornerROn = false;
}

/** R 檔（NaviUI.cpp L4539-4589）：深紅全屏底（s_bg_layer type 4，L3048-3060；底色喺
 *  renderGearBg 畫）＋車速大字（直出 "%d" 唔滾動，L4546-4562）＋"km/h"（L4551-4563）＋溫度頂帶。
 *  §115③ 邊框慢閃＋§115④ 角標 ◀▶ 已活化（見下面兩段）。 */
export function renderReverse(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;
  const f = s.fonts;

  // ---- §115③ R 邊框慢閃（NaviUI.cpp：border_moving = speed ≥ 6 ⇒ 觸發）----
  //  radarValid 恆 false ⇒ d 恆 2.5 ⇒ period = 120 + ((2.5−0.2)/1.8)^1.3×950 ≈ 1426 ms，
  //  50% duty；on=w4/OPA_COVER、off=w2/LV_OPA_20(51)、色 #FF1E38（建立 L2145-2146、翻色 L3082-3086）。
  //  LVGL v8 border 畫喺物件輪廓內側 ⇒ arc 半徑 233−lw/2。
  //  §128：翻相改最小保持狀態機（同 NaviUI.cpp s_border_hold）——翻相間隔＝period/2，
  //  唔再食 `s.now % period` 牆鐘相位；speed<6（源碼隐藏路徑）⇒ wasActive=false 重錨。
  if (m.speed >= 6) {
    const d = 2.5;
    let period = 120 + Math.floor(Math.pow(Math.max(0, (d - 0.2) / 1.8), 1.3) * 950);
    if (period < 240) period = 240;
    const on = blinkHoldStep(sBorderHold, true, Math.floor(period / 2), s.now);
    ctx.save();
    ctx.strokeStyle = hexColor(0xff1e38);
    ctx.lineWidth = on ? 4 : 2;
    ctx.globalAlpha = on ? 1 : 51 / 255;
    ctx.beginPath();
    ctx.arc(CX, CY, 233 - ctx.lineWidth / 2, 0, Math.PI * 2);
    ctx.stroke();
    ctx.restore();
  } else {
    sBorderHold.wasActive = false;
  }

  // ---- §115④ 角標（舵角觸發＋遲滯）----
  //  韌體：|θ|>90° 入、75° 出；θ>0 ⇒ 光毯朝 +x ⇒ 右指（同 updateFsdGeometry 一致）。
  //  韌體 cur 讀物件 HIDDEN flag（R 以外 P/D/N 每幀隱藏）⇒ 模擬器由 noteNonReverseGear()
  //  喺非 R 幀歸 false，語義相同。
  //  §140 口徑對齊：本段舊註寫「montserrat_22 ◀/▶ ＋以等價實心三角近似」——真相係
  //  U+25C0/25B6 從來唔喺 ms22 覆蓋範圍（檔頭 `-r 0x20-0x7F,0xB0,0x2022`＋FA5 符號表），
  //  LVGL `LV_USE_FONT_PLACEHOLDER` 對缺字畫 1px 空心方 ⇒ 用家 R 檔所見「左右兩個方型」。
  //  韌體現改自繪實心三角（NaviUI.cpp `r_corner_arrow_draw_cb`），本段由「近似」升做
  //  「同一份幾何」：盒 21×23（LEFT_MID 25 ⇒ x 25..45；RIGHT_MID −25 ⇒ LVGL 右緣 466−1−25=440
  //  ⇒ x 420..440，舊註 441 差 1 px 一齊收）、尖端朝外距盒緣 3 px、底邊 y 233±11、
  //  琥珀 (255,149,0) 不變。
  const ang = Math.trunc(m.steeringDeg);
  cornerLOn = cornerLOn ? ang <= -75 : ang < -90;
  cornerROn = cornerROn ? ang >= 75 : ang > 90;
  if (cornerLOn || cornerROn) {
    ctx.save();
    ctx.fillStyle = hexColor(0xff9500);
    if (cornerLOn) {
      ctx.beginPath();
      ctx.moveTo(25 + 3, 233);          // tip（左）
      ctx.lineTo(25 + 20, 233 - 11);
      ctx.lineTo(25 + 20, 233 + 11);
      ctx.closePath();
      ctx.fill();
    }
    if (cornerROn) {
      ctx.beginPath();
      ctx.moveTo(440 - 3, 233);         // tip（右）
      ctx.lineTo(420, 233 - 11);
      ctx.lineTo(420, 233 + 11);
      ctx.closePath();
      ctx.fill();
    }
    ctx.restore();
  }

  // ---- 車速大字（L4546-4562）：2 位數 uni_280、3 位數 uni_270 + ls −10 ----
  const threeDigit = m.speed >= 100; // L4555
  const font = threeDigit ? f.uni270 : f.uni280; // L4556
  const ls = threeDigit ? -10 : 0; // L4558-4560
  font.draw(ctx, `${m.speed}`, threeDigit ? -12 : 0, CY - 7 - font.lineHeight / 2, {
    color: WHITE,
    letterSpace: ls,
    align: "center",
    containerW: SCREEN,
  });
  // ---- "km/h"（L4551/L4563；建立 L2737-2744）：ms_18 ls2、(200,210,220) @CENTER(0,112) ----
  f.ms18.draw(ctx, "km/h", 0, CY + 112 - f.ms18.lineHeight / 2, {
    color: "#c8d2dc",
    letterSpace: 2,
    align: "center",
    containerW: SCREEN,
  });
  // 底部「REV | n km/h」速度膠囊已整條刪除（L4565-4568）⇒ 唔畫；源碼冇倒車鏡頭/距離數字

  renderTempTopband(ctx, s); // 行車元素：R 檔 firmware 一樣顯示溫度
}

/** N 檔（NaviUI.cpp L4717-4733）：灰底（type 1，L3096-3098；底色喺 renderGearBg 畫）
 *  ＋uni_270 "N" 白 @CENTER(0,−7)＋溫度頂帶。
 *  speed_tiles_release（L4718）喺模擬器冇對應物（tile 路徑冇實現）⇒ 天然成立。 */
export function renderNeutral(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const f = s.fonts;

  // 顯示 "N" 唔係數字 ⇒ 下次回到數字直接對齊，唔從舊時速滾過來（L4727-4728）
  rollResync = true; // s_speed_roll.resync()
  // uni_270 "N" 白 @CENTER(0,−7)（L4730-4733；AP 膠囊期間亦唔再縮級）
  f.uni270.draw(ctx, "N", 0, CY - 7 - f.uni270.lineHeight / 2, {
    color: WHITE,
    align: "center",
    containerW: SCREEN,
  });

  renderTempTopband(ctx, s);
}

// ---- 檔位徽章彈出計時（NaviUI.cpp L4788-4789 statics；模組頂層 = 韌體 static）----
let lastGear = ""; // s_last_gear（初值 '\0' ⇒ 首次出現必彈）
let gearAnimT0 = 0; // s_gear_anim_ts（切檔瞬間嘅 s.now）

// 色表（L4757-4777；bg opa 一律 LV_OPA_80=204：L4759/4764/4769/4774）
const GEAR_STYLE = {
  R: { bg: 0x320a0f, border: 0xff1e38, text: 0xff6478 }, // L4757-4761
  N: { bg: 0x281905, border: 0xff9500, text: 0xffb432 }, // L4762-4766
  P: { bg: 0x0a193c, border: 0x0070ff, text: 0x40a0ff }, // L4767-4771（P 實際被 L4745-4750 隱藏）
  D: { bg: 0x052814, border: 0x00b85c, text: 0x00e676 }, // L4772-4777（2026-10-19 用家「D 檔外框深色一點」：綠框 00e676→00b85c，文字照舊）
} as const;

/** 底部單一檔位徽章（NaviUI.cpp L4736-4816＋建立 L2762-2767；lv_layer_top ⇒ render.ts 最後 call）。
 *  P 隱藏；D/R/N 共用 48×44 盒 @BOTTOM_MID；切檔 150ms zoom 彈出（256→320→256）。
 *  相位推算：只喺切檔嗰刻記低 t0，之後每幀用 (now−t0) 算（線性兩段，照 L4794-4804），唔逐幀累加。
 *  §117⑤（回退 §116③）：外框**常駐**——恒 bg_opa=80／border 1／@BOTTOM_MID(0,−43)
 *  （盒頂 379、中心 401；2026-10-19 用家「向下 1px」由 −44 落去 −43），
 *  冇「2 秒退底＋落 (0,−14)」。 */
export function renderGearBadge(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;
  const now = s.now;
  // P3 計時（L4790-4793）：gear 變化嗰刻先更新 t0（P 檔計時照走，只係隱藏）
  if (m.gear !== lastGear) {
    lastGear = m.gear;
    gearAnimT0 = now;
  }
  const gearBadgeHide = m.gear === "P"; // L4745：P 檔唔顯示檔位徽章
  if (gearBadgeHide) return; // L4746-4750

  // zoom 相位（L4795-4804）：0-75ms 256→320、75-150ms 320→256、≥150ms 復位 256（=1.0x）；
  // 150-160ms 嗰段係「動畫結束恢復正常」，效果等同 256
  const el = now - gearAnimT0;
  const zoom =
    el < 75 ? 256 + ((320 - 256) * el) / 75 : el < 150 ? 320 - ((320 - 256) * (el - 75)) / 75 : 256;

  const style = GEAR_STYLE[m.gear];
  // 盒 48×44、radius 12、border 1px（建立 L2762-2767）；BOTTOM_MID(0,−43) ⇒ (209,379)、中心 (233,401)
  //  （2026-10-19 用家「向下 1px」：−44→−43 ⇒ 中心 400→401，zoom 樞紐跟住落 1px；
  //    R／N／D 共用同一盒 ⇒ 三檔一齊落，用家 2026-10-19 確認唔做 per-gear）
  const cy = 401;
  ctx.save();
  ctx.translate(233, cy); // LVGL transform_zoom 繞物件中心縮放
  ctx.scale(zoom / 256, zoom / 256);
  // bg：opa LV_OPA_80（盒後面可能有其他顯示層 ⇒ 真 alpha 混合，唔可以當純黑底）
  {
    roundRectPath(ctx, -24, -22, 48, 44, 12);
    ctx.fillStyle = rgba(style.bg, OPA_80 / 255);
    ctx.fill();
    // border 1px：LVGL v8 border 畫喺物件輪廓**入面** ⇒ 路徑內縮 0.5（lw=1 蓋 [x, x+1]）
    roundRectPath(ctx, -23.5, -21.5, 47, 43, 11.5);
    ctx.strokeStyle = hexColor(style.border);
    ctx.lineWidth = 1;
    ctx.stroke();
  }
  // 單字檔位（gear_buf = {car.gear, '\0'}，L4755-4756）：montserrat_22（建立 L2769-2774），
  // lv_obj_center ⇒ 行頂 = 盒頂 + (44 − lineHeight)/2
  s.fonts.ms22.draw(ctx, m.gear, -24, (44 - s.fonts.ms22.lineHeight) / 2 - 22, {
    color: hexColor(style.text),
    align: "center",
    containerW: 48,
  });
  ctx.restore();
}
