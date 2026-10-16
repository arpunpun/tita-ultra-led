// 疊加層：AP 頂帶／AEB／交通燈圓／腳踏功率層／TPMS 膠囊／哨兵閃。
// 逐行照抄 src/NaviUI.cpp（行號以而家源碼為準；§116 落完之後本檔全部重新核對）：
//  AP 頂帶 L4816-4851／AEB L4853-4884／交通燈圓 L3295-3443／
//  腳踏功率層 L3228-3294／TPMS 膠囊 L3884-3973／哨兵閃 L3444-3493。
// 模組內次序 = 韌體 z-order（render.ts 註解 §0）：aeb → pedal → traffic_light →
//  ap_warning_box →（rim／drive 層喺 render.ts 先後呼叫）→ TPMS → … → lv_layer_top（哨兵閃）。
// ⚠ §128 起：閃爍相位**唔再**由 s.now 牆鐘推算，一律經 geom.ts 嘅 blinkHoldStep
//   （最小保持狀態機，逐行照抄 NaviUI.cpp BlinkHold）——舊口徑喺韌體慢幀下會漏暗拍，
//   sim 每 16 ms 一幀永遠重現唔到 ⇒ 雙端要食同一份語義先對得住帳。
import { CX, CY, R_PANEL, SCREEN, hexColor, roundRectPath, blinkHoldStep, newBlinkHold } from "./geom";
import { fsdOpa } from "./fsd";
import type { PanelModel } from "../raw76/apply";
import type { SimCtx } from "./viewctx";

// ---- LVGL opa → 0..255（lv_style.h LV_OPA_* 定點值，唔係百分比字面量）----
const OPA_10 = 25;
const OPA_20 = 51;
const OPA_30 = 76;
const OPA_40 = 102;
const OPA_50 = 128;
const OPA_60 = 153;
const OPA_80 = 204;
const OPA_90 = 229;

// ---- §130：開機假訊號自檢已從韌體刪除（調試版都唔跑）⇒ sim 冇 `IN_SELF_TEST` 概念，
//      所有指示一律跟真實車況。

// ============================================================================
// §128 最小保持閃爍狀態機：`blinkHoldStep`／`newBlinkHold` 已抽去 geom.ts
// （本檔同 drive.ts 共用；逐行對照 src/NaviUI.cpp 嘅 BlinkHold／blink_hold_step，
//   動機同解釋見 geom.ts 嗰段）。本檔使用點：AEB 300／AP 頂帶 250／TPMS 500／
//   交通燈雙閃 300／哨兵 150。
// ============================================================================

// ============================================================================
// 1) AEB 前撞紅背景（NaviUI.cpp L4595-4626；建立 L2002-2018）
// ============================================================================
const AEB_COL_TOP = 0xff1e38; // NaviUI.cpp L2007 bg_color（漸變頂）
const AEB_COL_BOT = 0x180004; // NaviUI.cpp L2008 bg_grad_color（漸變底）

// §128：300 ms 脈動經狀態機（同 NaviUI.cpp s_aeb_hold／s_aeb_state）
const sAebHold = newBlinkHold();
let sAebState = 0xff;   // 0xFF＝未寫過（首幀一定行「分級跨越」分支）

function renderAeb(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const now = s.now;
  // 分級（L4607-4608）：fcw>=3→3、>=2→2、其餘 0（0/1 唔顯示，1 係「偵測到但風險未成立」）
  const st = s.model.fcwWarning >= 3 ? 3 : s.model.fcwWarning >= 2 ? 2 : 0;
  let opa = OPA_40;
  if (st !== sAebState) {
    sAebState = st;
    sAebHold.wasActive = false;   // 分級跨越：脈動重錨 ⇒ 本幀恆 OPA_40（同源碼嗰下寫入）
  } else if (st === 3) {
    // 同 NaviUI.cpp：st3 觸發 300 ms 脈衝，phase0=OPA_90／phase1=OPA_40
    opa = blinkHoldStep(sAebHold, true, 300, now) ? OPA_90 : OPA_40;
  }
  if (st === 0) return;
  // 層：466×466 圓、垂直漸變 紅頂 → 暗紅底（L2002-2015；opa 乘喺顏色上）
  const g = ctx.createLinearGradient(0, 0, 0, SCREEN);
  g.addColorStop(0, hexColor(AEB_COL_TOP));
  g.addColorStop(1, hexColor(AEB_COL_BOT));
  ctx.save();
  ctx.globalAlpha = opa / 255;
  ctx.fillStyle = g;
  ctx.beginPath();
  ctx.arc(CX, CY, R_PANEL, 0, Math.PI * 2);
  ctx.fill();
  ctx.restore();
}

// ============================================================================
// 2) 腳踏功率層：輸出／回收 ⇒ 下半屏漸變（NaviUI.cpp §115② 連續高度段；建立 L2020-2035）
// ============================================================================
// §109② 用家「漸變太亮」⇒ 端色 ×0.72（L996-997；spec §3.20 寫嘅舊端色已過時，以源碼為準）
const PW_COL_OUTPUT = 0xb86b07; // NaviUI.cpp PW_COL_OUTPUT（255,149,10 ×0.72 → 184,107,7）
const PW_COL_REGEN = 0x049756;  // NaviUI.cpp PW_COL_REGEN（6,210,120 ×0.72 → 4,151,86）
// §115②：8 級階梯（pw_h[]={0,40,66,...}）已刪 ⇒ 連續高度 h=|kW|/full×233，
//   鉗 [40,233]＋2px 偶數對齊＋EMA α=0.45／60 ms 節流（照抄源碼，唔准憑感覺調）
const PW_MIN_H = 40;            // 40px 最低可見門檻（圓幕底緣弦長窄）
const PW_MAX_H_EVEN = 232;      // 233 係奇數：連續模式封頂取 232（偶數格）
const PW_EMA_ALPHA = 0.45;      // NaviUI.cpp s_pw_h_ema 更新係數
const PW_WRITE_MIN_MS = 60;     // 加壓／回收寫入節流；歸零即時

// —— 跨幀狀態（韌體 static 等價物）——
let s_pwEma = 0.0;       // NaviUI.cpp s_pw_h_ema
let s_pwSent = 0xffff;   // s_pw_h_sent（0xffff＝未寫過；0＝隱藏）
let s_pwApplyMs = 0;     // s_pw_apply_ms

function renderPedal(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  // §115② 段：is_regen / mag / target_h（門檻 |kW|≥1、淨 D 檔）
  const isRegen = s.model.powerKw < 0.0;
  const mag = isRegen ? -s.model.powerKw : s.model.powerKw;
  let targetH = 0;
  if (s.model.gear === "D" && mag >= 1.0) {
    const full = isRegen ? 81.0 : 135.0; // 兩端滿刻度（Raw76Codec 實測 81/135 kW）
    let h = (mag * 233.0) / full;
    if (h < 40.0) h = 40.0;
    if (h > 233.0) h = 233.0;
    targetH = Math.floor(h + 0.5) & ~1; // 2px 偶數對齊
  }
  // 節流：加壓最多 60 ms 一拍；歸零即時放行（同 NaviUI 語義）
  // §128 幀預算閘：韌體 `gov_block_geo`（HUD_FRAME_GOVERNOR）**預設 0 ⇒ 恒放行**，
  //  而且「歸零永遠放行」係源碼硬規則 ⇒ sim 鏡像預設產線行為，唔需要第二份閘門狀態。
  const throttled = targetH !== 0 && s_pwSent !== 0xffff && s.now - s_pwApplyMs < PW_WRITE_MIN_MS;
  if (!(targetH === 0 && s_pwSent === 0) && !throttled) {
    if (targetH === 0) s_pwEma = 0.0;
    else if (s_pwEma < 40.0) s_pwEma = targetH; // 新會話首拍直接落 target
    else s_pwEma += (targetH - s_pwEma) * PW_EMA_ALPHA;
    let h = 0;
    if (targetH !== 0) {
      h = Math.floor(s_pwEma + 0.5) & ~1;
      if (h < PW_MIN_H) h = PW_MIN_H;
      if (h > PW_MAX_H_EVEN) h = PW_MAX_H_EVEN;
    }
    if (h !== s_pwSent) {
      s_pwSent = h;
      s_pwApplyMs = s.now;
    }
  }
  if (s_pwSent === 0 || s_pwSent === 0xffff) return; // HIDDEN（鬆腳／停穩即收）
  const hd = s_pwSent; // 已寫屏高度
  // 466 寬、BOTTOM_MID(0,0)、bg 頂黑 → grad 底端色（VER）、OPA_COVER
  const g = ctx.createLinearGradient(0, SCREEN - hd, 0, SCREEN);
  g.addColorStop(0, "#000000"); // bg_color 頂（屏中心方向）
  g.addColorStop(1, hexColor(isRegen ? PW_COL_REGEN : PW_COL_OUTPUT));
  ctx.fillStyle = g;
  ctx.fillRect(0, SCREEN - hd, SCREEN, hd);
}

// ============================================================================
// 3) 交通燈號誌背景圓（NaviUI.cpp L3191-3338；建立 L2037-2046）
// ============================================================================
const TL_GROW_PX_PER_S = 150.0; // NaviUI.cpp L3210 §94⑧ 平滑跟隨限速（100→419px 約 2.1 s）
const TL_SIZE_MIN = 100;        // L3243：距離 ≥100 m 時嘅最小直徑
const TL_SIZE_MAX = 419;        // L3239：90% 屏（車速 0 或距離 ≤0 直接最大）
const TL_WRITE_MIN_MS = 60;     // L3316：set_size 最短間隔（韌體寫入節流；照抄令大小更新節奏一致）
const TL_FLASH_PERIOD_MS = 600; // §118：一下閃爍 = 300ms 亮 + 300ms 暗（凍結窗口 = 雙閃全程）
const TL_FLASH_ON_MS = TL_FLASH_PERIOD_MS / 2;  // §128：翻相間隔（亮／暗各半）= 300 ms

// —— 跨幀狀態（韌體 static 等價物；規矩：模組頂層變數，唔加 SimState 欄位）——
let s_tlLastState = 0;      // NaviUI.cpp s_tl_last_state
let s_tlFlashCount = 0;     // s_tl_flash_count
let s_tlFlashStartMs = 0;   // s_tl_flash_start_ms（§128 起只做 8× 窗口兜底散會）
// §128：雙閃改「最小保持＋真上屏亮拍數」口徑（同 NaviUI.cpp s_tl_flash_run／s_tl_hold／s_tl_prev_on）
let sTlFlashRun = false;
const sTlHold = newBlinkHold();
let sTlPrevOn = false;
let s_tlSizeCur = 0.0;      // s_tl_size_cur（0 = 未跟隨，下次直接對齊）
let s_tlPrevMs = 0;         // s_tl_prev_ms
let s_tlLastSize = 0;       // s_tl_last_size（60 ms 閘用）
let s_tlSizeApplyMs = 0;    // s_tl_size_apply_ms

function renderTrafficLight(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;
  const now = s.now;
  // tl_valid（L3197-3199）：D 檔＋車速 ≤25＋距離 <254（254/255=SNA）＋燈號 1/2
  const tlValid =
    m.gear === "D" && m.speed <= 25 && m.trafficLightDistance < 254 &&
    m.trafficLightState >= 1 && m.trafficLightState <= 2;

  // 紅→綠轉換觸發閃爍（L3216-3219）：閃 2 次（黃一下＋綠一下）
  if (tlValid && m.trafficLightState === 2 && s_tlLastState === 1) {
    s_tlFlashCount = 2;
    s_tlFlashStartMs = now;
    sTlFlashRun = true;
    sTlHold.wasActive = false;   // 新會話 ⇒ 第一拍必亮（重錨定）
    sTlPrevOn = false;
  }
  s_tlLastState = tlValid ? m.trafficLightState : 0; // L3220

  if (!tlValid) {
    // 隱藏＋復位跟隨器（L3222-3230）：下次出現直接對齊目標
    s_tlLastSize = 0;
    s_tlFlashCount = 0;
    sTlFlashRun = false;         // §128：入場／出場一律收返凍結窗口
    sTlHold.wasActive = false;
    sTlPrevOn = false;
    s_tlSizeCur = 0.0;
    s_tlPrevMs = 0;
    return;
  }

  // 目標直徑（L3237-3248）：0m→419、100m+→100、其間線性 100+319k
  let targetSize: number;
  if (m.speed === 0) targetSize = TL_SIZE_MAX;
  else if (m.trafficLightDistance <= 0) targetSize = TL_SIZE_MAX;
  else if (m.trafficLightDistance >= 100) targetSize = TL_SIZE_MIN;
  else {
    const k = (100.0 - m.trafficLightDistance) / 100.0;
    targetSize = Math.floor(100.0 + 319.0 * k); // uint16 cast（截斷）
  }

  // §118 閃爍凍結（NaviUI.cpp）：紅→綠 1200 ms 閃爍窗口內唔步進尺寸跟隨器，
  //  否則「幾何縮細逐幀＋opa 閃」疊埋一齊 ⇒ 成個圈睇落唔係同時閃。
  // §127 Exp-C：光毯窗口（fsdOpa()>0）同凍——交通燈圓係 466×466 全幅物件，
  //  set_size ⇒ 整屏失效；同光毯重疊期間每步尺寸都係一次全屏重繪。凍尺寸唔凍色，
  //  鬆手後跟隨器（s_tlSizeCur 保留）自然續接。
  // §128：窗口判詞由「wall-clock 1200 ms」改「雙閃仲有拍未上屏」（sTlFlashRun），
  //  同 NaviUI.cpp `tl_flash_active = s_tl_flash_run` 一致。
  const tlFlashActive = sTlFlashRun;
  // ⚠ render.ts 次序係 underlay(:70) → fsd(:72)，呢度食到嘅 fsdOpa() 慢一幀（≤16 ms）。
  //  光毯淡入淡出每步 ±85 opa／60 ms，一幀誤差對「凍尺寸」判詞冇影響；唔為呢個改 z 序。
  const tlSizeFrozen = tlFlashActive || fsdOpa() > 0;

  // §94⑧ 平滑跟隨（L3257-3272）：dt 上限 400（之後當 16 ms），步進鉗 ≤150 px/s×dt
  const tlDt = s_tlPrevMs && now - s_tlPrevMs < 400 ? now - s_tlPrevMs : 16;
  s_tlPrevMs = now;
  if (s_tlSizeCur <= 0.0) {
    s_tlSizeCur = targetSize; // 進場／換檔：即刻對齊
  } else if (!tlSizeFrozen) {
    const maxStep = TL_GROW_PX_PER_S * (tlDt / 1000.0);
    let d = targetSize - s_tlSizeCur;
    if (d > maxStep) d = maxStep;
    if (d < -maxStep) d = -maxStep;
    s_tlSizeCur += d;
    if ((d > 0.0 && s_tlSizeCur > targetSize) || (d < 0.0 && s_tlSizeCur < targetSize))
      s_tlSizeCur = targetSize; // L3269-3271 兜底整數誤差
  }
  let shownSize = Math.floor(s_tlSizeCur + 0.5); // L3273
  shownSize = Math.min(TL_SIZE_MAX, Math.max(TL_SIZE_MIN, shownSize)); // L3274-3275

  // 60 ms 寫入閘（L3316-3319）：韌體只喺「值變＋夠鐘」先 set_size ⇒ 模擬畫面大小同步節拍
  // §128 幀預算閘：`gov_lowprio_due()` 預設（HUD_FRAME_GOVERNOR=0）恒放行 ⇒ sim 鏡像預設產線。
  if (shownSize !== s_tlLastSize && now - s_tlSizeApplyMs >= TL_WRITE_MIN_MS) {
    s_tlLastSize = shownSize;
    s_tlSizeApplyMs = now;
  }

  // 閃爍（§128 最小保持）：紅→綠後閃黃一下＋綠一下，每下 300 ms 亮 + 300 ms 暗。
  //  收口以**真上屏嘅亮拍數**計（count 只喺亮拍落地時遞減）⇒ 慢幀下第二下（綠）
  //  唔會再被 wall-clock 窗口提前過期跳過；兜底 8× 半週期未收工強制散會，
  //  唔容許凍結窗口拖成無限（同 NaviUI.cpp）。
  if (sTlFlashRun && now - s_tlFlashStartMs > TL_FLASH_PERIOD_MS * 8) {
    s_tlFlashCount = 0;
    sTlFlashRun = false;
    sTlHold.wasActive = false;
    sTlPrevOn = false;
  }
  let flashVisible = true;
  let flashIsYellow = false;
  if (s_tlFlashCount > 0) {
    flashVisible = blinkHoldStep(sTlHold, true, TL_FLASH_ON_MS, now);
    if (flashVisible && !sTlPrevOn) s_tlFlashCount--;  // 呢一下真係上咗屏
    flashIsYellow = s_tlFlashCount >= 1;               // 未閃第二下 ⇒ 而家係黃
    sTlPrevOn = flashVisible;
    if (s_tlFlashCount === 0 && !flashVisible) {
      sTlFlashRun = false;    // 第二下嘅暗拍完 ⇒ 收工
      sTlHold.wasActive = false;
      sTlPrevOn = false;
    }
  } else {
    sTlHold.wasActive = false;   // 非閃爍態：下次入場重錨定
    sTlPrevOn = false;
  }

  // 色＋opa（L3296-3311）
  let col: number;
  let opa: number;
  if (m.trafficLightState === 1) {
    col = 0xff1e1e; // L3301 紅燈（鮮豔紅）
    opa = flashVisible ? OPA_60 : OPA_20; // L3302
  } else if (flashIsYellow) {
    col = 0xffdc00; // L3305 閃爍第 1 下：黃
    opa = flashVisible ? OPA_90 : OPA_30; // L3306
  } else {
    col = 0x16b83a; // L3309 綠燈（§121 用家「暗少少」⇒ TL_COL_GREEN (22,184,58)＝原 0x1eff50 ×0.72）
    opa = flashVisible ? OPA_90 : OPA_30; // L3310
  }

  // 圓形背景（L2038-2045：radius CIRCLE、置中 (233,233)），直徑＝s_tlLastSize
  ctx.save();
  ctx.globalAlpha = opa / 255;
  ctx.fillStyle = hexColor(col);
  ctx.beginPath();
  ctx.arc(CX, CY, s_tlLastSize / 2, 0, Math.PI * 2);
  ctx.fill();
  ctx.restore();
}

// ============================================================================
// 4) AP 頂帶（NaviUI.cpp update AP band 段＋navi_set_ap_band §115②＋建立段）
// ============================================================================
// §115②：10 條 14px 等高子帶（AP_BAND_FADE 遞淡 alpha）已刪 ⇒
//   單一 466×140 漸變盒：頂 col、底 col×16/255（尾段開度刻度 AP_BAND_FADE[9]=16
//   照留），整盒背景開度 = base（LV_DITHER_ORDERED 喺韌體打散階梯；canvas
//   漸變本身連續，唔使模擬 dither）。
const AP_BOX_W = 466;     // 頂帶闊
const AP_BOX_H = 140;     // 頂帶高
const AP_FADE_END = 16;   // 底段色 = col × 16/255（舊 AP_BAND_FADE 尾段刻度）

// §128：接管級 250 ms 脈動經狀態機（同 NaviUI.cpp s_apband_hold）
const sApBandHold = newBlinkHold();

/** AP 頂帶分級：0＝收帶／1＝即退出（琥珀常亮）／2＝接管（紅＋脈動）。
 *  判據源頭＝NaviUI.cpp `navi_set_ap_band` 段；§S5 歌名膠囊（L5310-5311）同 §S6 簡報
 *  單行（L5234-5235）都要食「帶喺屏 ⇒ 提示贏」呢個事實 ⇒ 判詞收埋喺呢度，唔准喺
 *  brief.ts／media.ts 各砌一份（紅線 8）。 */
function apBandLevel(m: PanelModel): 0 | 1 | 2 {
  // apMainState 係衍生欄 = apAttention ? 3 : 0（Raw76Codec.cpp）
  // `: number` 係故意嘅：韌體欄位係 uint8，日後衍生值可能係 6/7，唔畀 TS 窄化咗個比較
  const apMainState: number = m.apAttention ? 3 : 0;
  const apQuitSoon = m.apHandsOnCode >= 5 || m.apStateCode === 8 || apMainState === 6;
  const apTakeOver = m.apStateCode === 14 || apMainState === 7;
  if (!(apTakeOver || apQuitSoon) || m.gear !== "D") return 0; // band_on：接管／即退出＋D 檔
  return apTakeOver ? 2 : 1;
}

/** `s_ap_warning_box` 有冇喺屏（= 未 HIDDEN）。 */
export function apBandOn(m: PanelModel): boolean {
  return apBandLevel(m) !== 0;
}

function renderApBand(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;
  const level = apBandLevel(m);
  if (level === 0) {
    sApBandHold.wasActive = false;   // 收帶：下次開帶重錨定，第一拍必亮
    return;
  }
  const apTakeOver = level === 2;
  const col = level === 1 ? 0xff9500 : 0xff1e38; // 1=琥珀(255,149,0)／0=紅(255,30,56)
  // base：接管級 250 ms 脈動 OPA_90↔OPA_40；琥珀檔常亮 OPA_50
  let base: number;
  if (apTakeOver) {
    base = blinkHoldStep(sApBandHold, true, 250, s.now) ? OPA_90 : OPA_40;
  } else {
    sApBandHold.wasActive = false;   // 琥珀檔唔食脈動 ⇒ 交返下一輪重新錨定
    base = OPA_50;
  }

  // 單一漸變盒：globalAlpha=base/255 ⇒ 逐像素 = mix(背後, 漸變色, base)，
  // 同 navi_set_ap_band＋LV_DITHER_ORDERED 喺黑底上嘅結果一致
  const r = (col >> 16) & 0xff, gg = (col >> 8) & 0xff, b = col & 0xff;
  const loCss = `rgb(${Math.floor((r * AP_FADE_END) / 255)},${Math.floor((gg * AP_FADE_END) / 255)},${Math.floor((b * AP_FADE_END) / 255)})`;
  ctx.save();
  ctx.globalAlpha = base / 255;
  const g = ctx.createLinearGradient(0, 0, 0, AP_BOX_H);
  g.addColorStop(0, hexColor(col)); // bg_color 頂
  g.addColorStop(1, loCss);         // bg_grad_color 底＝col×16/255
  ctx.fillStyle = g;
  ctx.fillRect(0, 0, AP_BOX_W, AP_BOX_H);
  ctx.restore();

  // 方向盤圖標（L2077-2116）：盒 36×36 @TOP_MID(0,20) ⇒ 中心 (233,38)；色恆紅 (255,30,56)
  // （navi_set_ap_band 只改子帶色，圖標色唔變——琥珀帶期間佢都係紅）
  const WX = 233;
  const WY = 38;
  const RED = hexColor(0xff1e38);
  // 外環：30×30 圓、border 4px（墨跡 r 11..15 ⇒ canvas 中心線 r=13）
  ctx.save();
  ctx.strokeStyle = RED;
  ctx.lineWidth = 4;
  ctx.beginPath();
  ctx.arc(WX, WY, 13, 0, Math.PI * 2);
  ctx.stroke();
  // 軸心：12×12 實心圓
  ctx.fillStyle = RED;
  ctx.beginPath();
  ctx.arc(WX, WY, 6, 0, Math.PI * 2);
  ctx.fill();
  // 三條幅：10×3 @CENTER(−8,0)／10×3 @(+8,0)／3×10 @(0,+8)（盒內 CENTER 對齊換算）
  ctx.fillRect(WX - 8 - 5, Math.round(WY - 1.5), 10, 3);
  ctx.fillRect(WX + 8 - 5, Math.round(WY - 1.5), 10, 3);
  ctx.fillRect(Math.round(WX - 1.5), WY + 8 - 5, 3, 10);
  ctx.restore();
}

// ============================================================================
// 5) TPMS 四角膠囊（NaviUI.cpp L3884-3973；建立 L2304-2340）
// ============================================================================
const TPMS_CAP_W = 82; // NaviUI.cpp L2309
const TPMS_CAP_H = 28; // L2309
const TPMS_CAP_R = 14; // L2311 radius
const TPMS_PAD_COL = 4; // L2320 flex pad_column
const TPMS_DX = [-115, 115, -115, 115];   // L2304 corner_dx（FL FR RL RR）
const TPMS_DY = [-138, -138, 125, 125];   // L2305 corner_dy（前輪上移／後輪下移）
const TPMS_NAME = ["FL", "FR", "RL", "RR"]; // L2306 corner_name
const TPMS_CODE_COL = 0x8a93a0; // L2327/L2338 輪位＋"PSI" 暗字 (0x8A,0x93,0xA0)

// §116⑥ 入 D 檔邊沿計時（L3926-3927 statics；模組頂層 = 韌體 static）
let tpmsGearLast = "";        // s_tpms_gear_last（初值 '\0' ⇒ 首幀就計到「非 D→D」）
let tpmsDEnterMs = 0;         // s_tpms_d_enter_ms
// §128：四角共用一個最小保持狀態機（同 NaviUI.cpp s_tpms_hold；每次翻相仍然只有一波寫入）
const sTpmsHold = newBlinkHold();

/** 某一角胎壓膠囊今幀有冇上屏＝NaviUI.cpp L5074-5077 嗰條 `navi_show(cap)` 閘。
 *  ⚠ §S3 G 值球閘門直接食呢個判詞（韌體嗰邊係 `lv_obj_has_flag(s_tpms_cap[2], HIDDEN)`）：
 *   判據只有一份，唔准喺 gmeter.ts 砌第二條「好似胎壓」嘅條件（紅線 8）。
 *  ⚠ 本函式**零狀態寫入**（得讀 selfCheck）⇒ 邊個先叫都一樣；檔位邊沿計時仍然
 *   只由 `renderTpms` 每幀推一次（推雨次會令 5 s 窗口計錯）。 */
export function tpmsCapShown(i: number, m: PanelModel, now: number): boolean {
  const gearOk = m.gear === "D"; // L3921
  const selfCheck = gearOk && tpmsDEnterMs !== 0 && (now - tpmsDEnterMs) < 5000; // L3932-3934
  const low = m.tpmsReceived[i] && (m.tpms[i] < 2.5 || m.tpmsWarning[i]); // L3896-3899
  const high = m.tpmsReceived[i] && m.tpms[i] > 3.2; // L3899
  const v = m.tpms[i];
  const valid = m.tpmsReceived[i] && v > 0.0 && v <= 5.0; // L3938-3939
  return valid && gearOk && (selfCheck || low || high); // L3969-3971
}

function renderTpms(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;
  const now = s.now;
  const blinkPhase = blinkHoldStep(sTpmsHold, true, 500, now) ? 0 : 1; // 四輪共用呼吸相位
  // 檔位閘（L3921 只限 D 檔）已收喺 `tpmsCapShown()`，呢度唔准再判一次。
  // §116⑥ 用家指令：非 D→D 邊沿重起計時，入檔頭 5000 ms 四粒全顯（有實測值先上屏），
  //  窗口過咗回復「只報異常」；喺 D 檔長期行駛唔會循環重放（L3928-3934）。
  if (m.gear !== tpmsGearLast) {
    tpmsGearLast = m.gear;
    if (m.gear === "D") tpmsDEnterMs = now;
  }
  const f = s.fonts;

  for (let i = 0; i < 4; i++) {
    // low/high 判據（L3896-3899；Bar 原值比較，PSI 只係顯示換算）
    const low = m.tpmsReceived[i] && (m.tpms[i] < 2.5 || m.tpmsWarning[i]);
    const high = m.tpmsReceived[i] && m.tpms[i] > 3.2;
    // valid（L3938-3939）：收過實測值＋0 < v ≤ 5（絕唔顯示 0／佔位值）
    const v = m.tpms[i];
    const valid = m.tpmsReceived[i] && v > 0.0 && v <= 5.0;
    if (!tpmsCapShown(i, m, now)) continue; // L3969-3971（判詞抽喺上面，兩端共食）

    const psi = valid ? Math.floor(v * 14.503774 + 0.5) : -1; // L3940：PSI = Bar×14.503774 四捨五入
    const valTxt = valid ? `${psi}` : "--"; // L3944-3945
    const band = valid ? (low ? 1 : high ? 2 : 0) : -1; // L3948：0 正常／1 過低／2 過高

    // 樣式（L3951-3955）
    const bg = band === 1 ? 0x780810 : 0x0c0e12;
    const bd = band === 1 ? 0xff1e38 : band === 2 ? 0xff9500 : 0x3a404a;
    const num = band === 2 ? 0xffbe5a : 0xffffff;
    // bg opa（L3961-3965）：band1 呼吸（相位0=215／相位1=70）；其餘恆 180
    const blink = band === 1 ? blinkPhase : -1;
    const opa = blink === 0 ? 215 : blink === 1 ? 70 : 180;

    // 膠囊盒：CENTER 對齊 + (dx,dy)（L2321）⇒ 中心 (233+dx, 233+dy)
    const x = CX + TPMS_DX[i] - TPMS_CAP_W / 2;
    const y = CY + TPMS_DY[i] - TPMS_CAP_H / 2;
    ctx.save();
    roundRectPath(ctx, x, y, TPMS_CAP_W, TPMS_CAP_H, TPMS_CAP_R);
    ctx.fillStyle = `rgba(${(bg >> 16) & 0xff},${(bg >> 8) & 0xff},${bg & 0xff},${opa / 255})`;
    ctx.fill();
    ctx.lineWidth = 1; // L2283 border_width 1
    ctx.strokeStyle = hexColor(bd);
    ctx.stroke();
    ctx.restore();

    // 三段文字（L2293-2309）：[輪位 ms12][PSI 值 ms18]["PSI" ms12]
    //  flex row＋CENTER＋pad_column 4（L2286-2288）：總寬置中（pad_hor 7 抵消後即盒寬置中）
    const w1 = f.ms12.width(TPMS_NAME[i]);
    const w2 = f.ms18.width(valTxt);
    const w3 = f.ms12.width("PSI");
    const total = w1 + TPMS_PAD_COL + w2 + TPMS_PAD_COL + w3;
    let px = x + Math.floor((TPMS_CAP_W - total) / 2);
    // 交叉軸 CENTER：每個 label 各自垂直置中（盒高 28、pad_ver 0）
    const yCode = y + Math.floor((TPMS_CAP_H - f.ms12.lineHeight) / 2);
    const yVal = y + Math.floor((TPMS_CAP_H - f.ms18.lineHeight) / 2);
    f.ms12.draw(ctx, TPMS_NAME[i], px, yCode, { color: hexColor(TPMS_CODE_COL) });
    px += w1 + TPMS_PAD_COL;
    f.ms18.draw(ctx, valTxt, px, yVal, { color: hexColor(num) });
    px += w2 + TPMS_PAD_COL;
    f.ms12.draw(ctx, "PSI", px, yCode, { color: hexColor(TPMS_CODE_COL) });
  }
}

// ============================================================================
// 6) §95 哨兵閃：全屏紅閃 3 下（NaviUI.cpp L3340-3373；建立 L2417-2425）
// ============================================================================
const SENTRY_ON_MS = 160; // NaviUI.cpp L3345
const SENTRY_OFF_MS = 140; // L3345
const SENTRY_CYCLE_MS = SENTRY_ON_MS + SENTRY_OFF_MS; // 300
// §128：翻相間隔＝半週期對稱 150 ms（狀態機只容得對稱值，160/140 收斂成 150/150）；
//  全程由「暗拍累計 3 下」判定 ⇒ ≥900 ms、按實際成幀計（舊版 wall-clock 喺慢幀下閃唔夠三下）。
const SENTRY_TOGGLE_MS = SENTRY_CYCLE_MS / 2;
const SENTRY_BLINKS = 3;
const SENTRY_COL = 0xff1e38; // L2422 紅 (255,30,56)

// —— 跨幀狀態（韌體 static／volatile 等價物）——
// ⚠ 觸發來源同韌體一致：凈係 ~SENT 手動 request（NaviUI.h L222-233 明文
//   sentryModeState 冇接線到閃動；spec §3.21）⇒ PanelModel.sentryModeState 唔用。
let s_sentryFlashReq = false; // NaviUI.cpp s_sentry_flash_req
let s_sentryFlashT0 = 0;      // s_sentry_flash_t0（0 = 冇進行中嘅閃動）
const sSentryHold = newBlinkHold();   // §128：s_sentry_hold
let sSentryOffs = 0;                  // s_sentry_offs（已上屏嘅暗拍下數）
let sSentryLastOn = false;            // s_sentry_last_on（false＝本輪未寫過亮拍）

/** naviui_sentry_flash_request()（NaviUI.cpp L2756-2758）——畀測試台將來觸發用。 */
export function sentryFlashRequest(): void {
  s_sentryFlashReq = true;
}

function renderSentry(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const now = s.now;
  // 旗標落地：置旗嗰下對齊 s.now 起計（t0 只做「有冇進行中」旗標，計時交返狀態機）
  if (s_sentryFlashReq) {
    s_sentryFlashReq = false;
    s_sentryFlashT0 = now;
  }
  if (!s_sentryFlashT0) return;
  const on = blinkHoldStep(sSentryHold, true, SENTRY_TOGGLE_MS, now);
  if (sSentryOffs >= SENTRY_BLINKS) {   // 三下暗拍都睇到 ⇒ 收場（同源碼）
    s_sentryFlashT0 = 0;
    sSentryOffs = 0;
    sSentryLastOn = false;
    sSentryHold.wasActive = false;
    return;                              // 隱藏
  }
  if (on !== sSentryLastOn) {
    sSentryLastOn = on;
    if (!on) sSentryOffs++;
  }
  const opa = on ? OPA_80 : OPA_10; // 亮 80／暗 10
  // s_sentry_flash：466 圓、lv_layer_top 最頂層（L2417-2425）
  ctx.save();
  ctx.globalAlpha = opa / 255;
  ctx.fillStyle = hexColor(SENTRY_COL);
  ctx.beginPath();
  ctx.arc(CX, CY, R_PANEL, 0, Math.PI * 2);
  ctx.fill();
  ctx.restore();
}

// ============================================================================
// 一幀合成：分兩截俾 render.ts 插喺韌體 z-order 對應位（建立次序＝z-order，render.ts 註解 §0）
// ============================================================================
/** 底層疊加（bg 之上、rim 之下）：aeb → pedal → traffic_light → ap_warning_box。 */
export function renderOverlayUnderlay(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  renderAeb(ctx, s);          // s_aeb_layer（最底，緊貼背景，L4651「層永遠喺最底」）
  renderPedal(ctx, s);        // s_pedal_layer
  renderTrafficLight(ctx, s); // s_traffic_light_circle
  renderApBand(ctx, s);       // s_ap_warning_box
}

/** 頂層疊加（drive 內容之上、lv_layer_top 檔位徽章之下）：TPMS → 哨兵閃。 */
export function renderOverlayTop(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  renderTpms(ctx, s);         // TPMS 四角膠囊（drive 層之上）
  renderSentry(ctx, s);       // lv_layer_top：最頂
}
