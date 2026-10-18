// 外環警示弧層（s_rim_layer，z 序 spec §0／NaviUI.cpp L2265-2270）＋車門弧（init 最尾，
//  NaviUI.cpp L2801-2802「放喺 init 最尾 ⇒ Z-order 最高」）。
// 行號對應 src/NaviUI.cpp 現狀源碼；畫法順序（底→頂）：
//   大燈弧 → 煞車環 → 煞車燈底弧 → AP 環 → BSM 左弧 → BSM 右弧 → BSM 左帶 → BSM 右帶
//   → 轉向左弧 → 轉向右弧 → 車門 6 區（黑底 16px 先、紅芯 11px 後）。
// 動畫相位一律由 s.now 推算（韌體 (now/period)%2 口徑），唔准逐幀累加。
import { CX, CY, hexColor, rgba, strokeArc } from "./geom";
import type { SimCtx } from "./viewctx";

// ---- 通用幾何：ARC_BAND_CX/CY/R（NaviUI.cpp L1816-1818）----
// create_arc_helper（L1920-1945）全部係 r=233 外環帶，墨跡帶 = [233−w, 233]，
// 外緣直接吃住圓幕邊；rounded = 0（L1885）⇒ strokeArc lineCap="butt" 一致。
const RIM_R = 233;

// ---- 大燈弧（幾何 L2156；顯示邏輯 L3602-3624）----
const LIGHT_A0 = 225;          // 上方 90°（LVGL 0°=3 點、順時針；225=10:30 位、315=1:30 位）
const LIGHT_A1 = 315;
const LIGHT_W = 3;             // L2156「3px 同色」
const LIGHT_LO = 0xc7c7cc;     // L3612 近光 (0xC7,0xC7,0xCC)
const LIGHT_HI = 0x0a84ff;     // L3611 遠光 (0x0A,0x84,0xFF)
// 顯示條件：pack = (hi?4:0)|(lo?2:0)|(fog?1:0)，pack & 6（L3605-3609）⇒ 只開霧燈唔顯示。

// ---- 煞車環（建立 L2160-2167；分級邏輯 L3627-3668）----
const BRAKE_COL = 0xff3b30;    // L2164 border 色 (255,59,48)
const BRAKE_SAMPLE_MS = 300;   // L3650 每 300ms 取樣一次減速度
const BRAKE_HI_KPHPS = 8.0;    // L3654 急煞門檻
const BRAKE_MID_KPHPS = 3.0;   // L3655 中門檻
const BRAKE_K_W = [6, 10, 14];     // L3659 k_w：細/中/粗（§加粗：原 [3,6,9]，跟固件 NaviUI.cpp k_w 同口徑）
const BRAKE_K_OPA = [110, 190, 255]; // L3660 k_opa：淡/中/亮
const BRAKE_INIT_W = 6;        // L2165 建立寬度（首 300ms 未寫 band 前嘅樣式；§加粗後仍等於 k_w[0]）

// ---- 煞車燈底弧（幾何 L2173；邏輯 L3670-3680）----
const BLIGHT_A0 = 45;          // 底部 90°（45=4:30 位、135=7:30 位）
const BLIGHT_A1 = 135;
const BLIGHT_W = 3;            // L2173「3px 紅弧」

// ---- AP 狀態環（建立 L2185-2198；分級 L3769-3791）----
// 建立 L2185-2198：`lv_arc_create` ＋ 458 盒（L2186）⇒ 中心 (233,233)、外緣 r=229。
// §116①：盒 464→458 ⇒ 外緣 232→**229**，最寬 w=14 時墨跡帶 [215,229]，
//   把 230..233 讓畀大燈弧（RIM_R 233／w3 ⇒ 帶 [230,233]）＝結構性唔再互遮。
const AP_R = 229;
const AP_A0 = 135;             // L2187 lv_arc_set_angles(135, 405)
const AP_A1 = 405;
const AP_RED = 0xff1e38;       // L3773 接管 (255,30,56)
const AP_AMBER = 0xff9500;     // L3774 即退出 (255,149,0)
const AP_BLUE = 0x00a8ff;      // L3775/L3777 (0x00,0xA8,0xFF)
const AP_GRAY = 0x4f4f4f;      // L3776 ACC 灰 (0x4F,0x4F,0x4F)
const AP_W_TAKEOVER = 14;      // L3773
const AP_W_QUIT = 12;          // L3774
const AP_W_ATTENTION = 12;     // L3775
const AP_W_ACC = 7;            // L3776
const AP_W_DEFAULT = 8;        // L2189 建立預設寬度
const AP_FLASH_TAKEOVER = 250; // L3773
const AP_FLASH_QUIT = 400;     // L3774
const AP_FLASH_ATTENTION = 500;// L3775

// ---- BSM 盲區（弧幾何 L2203-2205；側帶 L2207-2221＋L1242-1274；分級 L3794-3848）----
const BSM_L_A0 = 115, BSM_L_A1 = 245;   // §124 加長（方向燈 145..215 遮擋 ⇒ 每端 +15°）
const BSM_R_A0 = 295, BSM_R_A1 = 425;   // §124 加長；end>360 由 LVGL wrap（舊 310..410 已實證）
const BSM_W_L1 = 12;           // L3815/L3819 lvl==1 用 12px
const BSM_W_L2 = 32;           // 建立寬度（最寬檔）；lvl>=2 / hazard 用 32px
const BSM_ORANGE = 0xffa500;   // L3826/L3839 L1 橙 (255,165,0)（§117⑥ 撤 §100 鮮黃）
const BSM_RED = 0xff1e38;      // L3826/L3839 hazard 或 L2 紅 (255,30,56)
const BSM_BAND_W = 72;         // L2211 側帶盒 72×280
const BSM_BAND_H = 280;        // L2211
const BSM_BAND_Y = 93;         // L2217 LV_ALIGN_TOP_* 偏移 y=93
const BSM_BAND_X_L = 0;        // L2217 TOP_LEFT ⇒ x=0
const BSM_BAND_X_R = 394;      // L2217 TOP_RIGHT ⇒ x=466−72=394
const BSM_BANDS = 6;           // L1252 draw cb 內 BANDS=6
// 帶值（L3830-3833／L3843-3846）：hazard ⇒ isTurn*亮滅相位（255/80）；純盲區 ⇒ L2:205／L1:120。

// ---- 轉向弧（繪製 cb L1749-1786；盒 L2224-2245；邏輯 L3850-3881；常量 NaviUI.h L22-34）----
const TURN_W = 13;             // NaviUI.h L29 TURN_ARC_FG_WIDTH（墨跡帶 220..233）
const TURN_R = 233;            // NaviUI.h L30 TURN_ARC_FG_RADIUS
const TURN_L_A0 = 145, TURN_L_A1 = 215;  // L1765 左弧
const TURN_R_A0 = 325, TURN_R_A1 = 395;  // L1783 右弧
const TURN_GREEN = 0x00ff66;   // L3873 (0x00,0xFF,0x66)
const TURN_AMBER = 0xff9500;   // L3874 (255,149,0)

// ---- 車門 6 區（建立 L2803-2820；觸發 L3735-3747）----
// 每區：黑底 16px（L2803 等 bg）先畫、紅芯 11px (255,30,56)（L2804 等）後畫；rOuter=233。
const DOOR_RED = 0xff1e38;     // (255,30,56)
const DOOR_BG_W = 16;
const DOOR_FG_W = 11;
const DOOR_ZONES = [
  // [a0, a1, PanelModel 欄位]（角度照 L2803-2820 逐字）
  [250, 290, "doorFrunk"],
  [190, 240, "doorFL"],
  [300, 350, "doorFR"],
  [120, 170, "doorRL"],
  [10, 60, "doorRR"],
  [70, 110, "doorTrunk"],
] as const;

// ================= 模組頂層 statics（＝韌體 static；SimState 唔加欄位） =================
// 煞車環力度採樣（NaviUI.cpp L3632-3635 一字不改鏡像；係狀態採樣機，唔係動畫累加器）
let sBrakeShown = false;
let sBrakeHistTs = 0;
let sBrakeHistSpeed = 0;
let sBrakeBand = 0xff;         // 0=淡細 1=中 2=粗亮；0xFF=未寫（L3635）
// 轉向琥珀窗口（§144② 用家「方向燈第一次閃會係橙色」）：唔再食 wall-clock，改食**閃爍邊沿**
// ——新會話（推桿／雙閃）起，到第一次「亮→滅」完成為止恒琥珀，第二拍先轉綠
// （固件鏡像 NaviUI.cpp §144②；舊 `TURN_AMBER_MS 400` 量嘅係「推桿後 400 ms」而唔係「第一閃」，
//  推桿先落暗階段嗰陣第一閃整粒變綠）。
let sTurnLPrev = false;      // 會話邊沿
let sTurnRPrev = false;
let sTurnLLitPrev = false;   // 亮拍邊沿（食 isTurn*，同可見性同一個數）
let sTurnRLitPrev = false;
let sTurnLAmber = true;      // true＝第一次完整閃未完成 ⇒ 琥珀
let sTurnRAmber = true;
// §127 Exp-B AP 環閃爍最小保持狀態機（NaviUI.cpp 同口徑）：唔再用 now/period 相位推算。
let sApBlinkPeriod = 0;     // s_ap_bl_period：上次生效嘅閃爍週期
let sApToggleMs = 0;        // s_ap_toggle_ms：上次【實際】翻相嘅牆鐘（以真幀時間重錨）
let sApPhaseOn = true;      // s_ap_phase_on
let sApWasBlink = false;    // s_ap_was_blink：邊沿偵測（進場／換週期即重錨）

/** 外環警示弧層一幀。呼叫時機：非 P 檔、renderDrive 之後（render.ts）。 */
export function renderRims(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;
  const now = s.now;

  // ============ ④ AP 狀態環（判據 L3488-3492＋分級 L3769-3791）— §116① 移到最底層畫 ====
  //  韌體 rim 層 z 序（NaviUI.cpp rim[] 陣列順序＝由底到頂）：
  //  border_flash → arc_ap → light_arc → brake_ring → brake_light_arc → BSM → 轉向。
  //  AP 環內縮 r=229 後同大燈弧 [230,233] 零重疊；同煞車環（§加粗 w14 ⇒ [219,233]）重疊
  //  219..229 由煞車贏（優先級 AEB>brake>…>AP，用家 LED 規格同款）。
  {
    // apMainState 衍生口徑（spec §6：apMainState = apAttention ? 3 : 0）。
    // PanelModel 冇 apMainState 欄 ⇒ 用 m.apAttention 重建（apply.ts apAttention＝handsOn 3..5）。
    const apMainState: number = m.apAttention ? 3 : 0; // 顯式 number，等 6/7 比較唔被 literal 收窄誤殺
    const apAttentionNeed =
      (m.apHandsOnCode >= 3 && m.apHandsOnCode <= 4) || (apMainState >= 3 && apMainState <= 5); // L3488-3489
    const apQuitSoon =
      m.apHandsOnCode >= 5 || m.apStateCode === 8 || apMainState === 6;                        // L3490-3491
    const apTakeOver = m.apStateCode === 14 || apMainState === 7;                              // L3492
    let col = AP_BLUE;
    let flashPeriod = 0;                           // 0＝唔閃（常亮）L3771
    let w = AP_W_DEFAULT;
    if (apTakeOver) { col = AP_RED; flashPeriod = AP_FLASH_TAKEOVER; w = AP_W_TAKEOVER; }      // L3773
    else if (apQuitSoon) { col = AP_AMBER; flashPeriod = AP_FLASH_QUIT; w = AP_W_QUIT; }       // L3774
    else if (apAttentionNeed) { col = AP_BLUE; flashPeriod = AP_FLASH_ATTENTION; w = AP_W_ATTENTION; } // L3775
    else if (m.apSteeringState === 1) { col = AP_GRAY; w = AP_W_ACC; }                         // L3776
    let ringOn =                                                                               // L3784-3786
      (m.apDisplayGate || m.apSteeringState === 1 || apQuitSoon || apTakeOver) && m.gear === "D";
    if (ringOn && flashPeriod !== 0) {
      // §127 Exp-B：改「最小保持狀態機」（鏡像韌體 statics）。舊口徑
      //   Math.floor(now/flashPeriod)%2 係相位推算：模擬格週期 ≈2×半週期時會整拍漏閃、
      //   對齊唔住閃爍節奏 ⇒ 改做「實際翻轉時刻＋最小保持」。翻轉頻率結構上 ≤ 舊版。
      if (!sApWasBlink || flashPeriod !== sApBlinkPeriod) {
        sApPhaseOn = true;              // 進入閃爍／換档位：重新錨定，第一拍必亮
        sApToggleMs = now;
        sApBlinkPeriod = flashPeriod;
      } else if (now - sApToggleMs >= flashPeriod) {
        sApPhaseOn = !sApPhaseOn;       // 夠鐘先翻轉，翻轉時刻錨喺真實格時
        sApToggleMs = now;
      }
      ringOn = sApPhaseOn;
      sApWasBlink = true;
    } else {
      sApWasBlink = false;              // 離開閃爍（常亮檔／熄環）：下次進入重新錨定
    }
    if (ringOn) strokeArc(ctx, CX, CY, AP_R, w, AP_A0, AP_A1, hexColor(col));
  }

  // ============ ① 大燈弧（NaviUI.cpp L3602-3624） ============
  {
    const pack = (m.isHighBeam ? 4 : 0) | (m.isLowBeam ? 2 : 0) | (m.isFogLight ? 1 : 0);
    if (pack & 6) {
      const hi = (pack & 4) !== 0;                 // L3610
      strokeArc(ctx, CX, CY, RIM_R, LIGHT_W, LIGHT_A0, LIGHT_A1,
        hexColor(hi ? LIGHT_HI : LIGHT_LO));
    }
  }

  // ============ ② 煞車環（L3627-3668）＋③ 煞車燈底弧（L3670-3680） ============
  {
    const want = m.driverBrake;                    // L3636
    if (want !== sBrakeShown) {                    // L3637 邊沿先落地
      sBrakeShown = want;
      if (want) {
        sBrakeHistTs = now;                        // L3640
        sBrakeHistSpeed = m.speed;                 // L3641
        sBrakeBand = 0xff;                         // L3642
      }
    }
    if (want) {
      const dt = now - sBrakeHistTs;               // L3649
      if (dt >= BRAKE_SAMPLE_MS) {                 // L3650
        const drop = sBrakeHistSpeed - m.speed;    // L3651
        const kphps = (drop * 1000) / (dt || 1);   // L3652
        const band = kphps >= BRAKE_HI_KPHPS ? 2   // L3654
          : kphps >= BRAKE_MID_KPHPS ? 1           // L3655
          : 0;                                     // L3656
        if (band !== sBrakeBand) sBrakeBand = band; // L3657-3658 落檔先寫（write-only-on-change 只影響寫入，視覺由 band 直接推）
        sBrakeHistTs = now;                        // L3664
        sBrakeHistSpeed = m.speed;                 // L3665
      }
      // 環樣式：0xFF（未落過檔）⇒ 建立預設 w6/opa COVER（L2165）；否則 k_w/k_opa（L3659-3662）
      const w = sBrakeBand === 0xff ? BRAKE_INIT_W : BRAKE_K_W[sBrakeBand];
      const opa = sBrakeBand === 0xff ? 255 : BRAKE_K_OPA[sBrakeBand];
      // 全圓 466 border（L2160-2167：RADIUS_CIRCLE 466 盒、border 色 L2164）
      strokeArc(ctx, CX, CY, RIM_R, w, 0, 360, rgba(BRAKE_COL, opa / 255));
    }
    // 底弧常駐物件，切換靠 opa（L3670-3680）：brakeLightOn ⇒ COVER 否則 TRANSP
    if (m.brakeLightOn) {
      strokeArc(ctx, CX, CY, RIM_R, BLIGHT_W, BLIGHT_A0, BLIGHT_A1, hexColor(BRAKE_COL));
    }
  }

  // ============ ⑤ BSM 盲區弧＋側帶（L3794-3848） ============
  {
    const turnActiveL = m.turnLevelLeft !== 0;     // L3797
    const turnActiveR = m.turnLevelRight !== 0;    // L3798
    const hazardL = turnActiveL && m.blindSpotLeft;   // L3799
    const hazardR = turnActiveR && m.blindSpotRight;  // L3800
    // L3809-3810：lvl = blindSpot ? min(level,2) : 0（3=SNA clamp 落 2）
    const lvlL = m.blindSpotLeft ? (m.blindSpotLevelLeft <= 2 ? m.blindSpotLevelLeft : 2) : 0;
    const lvlR = m.blindSpotRight ? (m.blindSpotLevelRight <= 2 ? m.blindSpotLevelRight : 2) : 0;

    // 左弧（L3825-3833）
    const colL = (hazardL || lvlL >= 2) ? BSM_RED : BSM_ORANGE;   // L3826
    const visL = hazardL ? m.isTurnLeft : m.blindSpotLeft;        // L3829 hazard 跟硬件閃爍相位
    if (visL) {
      strokeArc(ctx, CX, CY, RIM_R, lvlL === 1 ? BSM_W_L1 : BSM_W_L2, BSM_L_A0, BSM_L_A1,
        hexColor(colL));
    }
    // 右弧（L3838-3842）
    const colR = (hazardR || lvlR >= 2) ? BSM_RED : BSM_ORANGE;   // L3839
    const visR = hazardR ? m.isTurnRight : m.blindSpotRight;      // L3842
    if (visR) {
      strokeArc(ctx, CX, CY, RIM_R, lvlR === 1 ? BSM_W_L1 : BSM_W_L2, BSM_R_A0, BSM_R_A1,
        hexColor(colR));
    }

    // 側帶（L2207-2221 盒 72×280 @(0,93)/(394,93)；繪製 L1242-1274：6 條 12px 由屏緣向內遞淡）
    // 帶值（L3830-3834／L3843-3847）；色 lvl>=2 紅、否則黃（L1260-1261）
    const bandL = hazardL
      ? { v: m.isTurnLeft ? 255 : 80, lvl: 2 }                     // L3832
      : m.blindSpotLeft
        ? { v: lvlL >= 2 ? 205 : 120, lvl: lvlL }                  // L3833
        : { v: 0, lvl: 0 };
    const bandR = hazardR
      ? { v: m.isTurnRight ? 255 : 80, lvl: 2 }                    // L3845
      : m.blindSpotRight
        ? { v: lvlR >= 2 ? 205 : 120, lvl: lvlR }                  // L3846
        : { v: 0, lvl: 0 };
    drawBsmBand(ctx, BSM_BAND_X_L, bandL.v, bandL.lvl);            // navi_set_bsm_band(true,…) L3834
    drawBsmBand(ctx, BSM_BAND_X_R, bandR.v, bandR.lvl);            // navi_set_bsm_band(false,…) L3847
  }

  // ============ ⑥ 轉向弧（L3850-3881） ============
  {
    // 可見性（L3853-3854）：§117③ 回退 §101⑤——單邊／雙閃一律食 isTurn*（淨亮拍
    //  indicator==2）⇒ 同車身硬件方向燈 100% 同相位閃。冇 in_self_test（boot 由 loading 承擔）。
    const activeL = m.isTurnLeft;
    const activeR = m.isTurnRight;
    // §144② 琥珀窗口：順序照固件——先結算「亮→滅」，再落會話重置 ⇒ 新會話第一幀必然返琥珀
    const sessionL = m.turnLevelLeft !== 0 || m.isHazardActive;    // L3864
    const sessionR = m.turnLevelRight !== 0 || m.isHazardActive;
    if (sessionL && sTurnLLitPrev && !activeL) sTurnLAmber = false;
    if (sessionR && sTurnRLitPrev && !activeR) sTurnRAmber = false;
    if (sessionL && !sTurnLPrev) sTurnLAmber = true;
    if (sessionR && !sTurnRPrev) sTurnRAmber = true;
    sTurnLPrev = sessionL;
    sTurnRPrev = sessionR;
    sTurnLLitPrev = activeL;
    sTurnRLitPrev = activeR;
    const colL = sessionL && sTurnLAmber ? TURN_AMBER : TURN_GREEN;
    const colR = sessionR && sTurnRAmber ? TURN_AMBER : TURN_GREEN;
    if (activeL) {
      strokeArc(ctx, CX, CY, TURN_R, TURN_W, TURN_L_A0, TURN_L_A1, hexColor(colL)); // L1765
    }
    if (activeR) {
      strokeArc(ctx, CX, CY, TURN_R, TURN_W, TURN_R_A0, TURN_R_A1, hexColor(colR)); // L1783
    }
  }

  // ============ ⑦ 車門 6 區（觸發 L3735-3747；建立 L2803-2820） ============
  // z 序：init 最尾建立 ⇒ 行車版面最頂（L2801-2802）；每區黑底 16px 先、紅芯 11px 後。
  for (const [a0, a1, field] of DOOR_ZONES) {
    if (!m[field]) continue;                       // apply_indicator(obj, doorOpen) 行車即時切
    strokeArc(ctx, CX, CY, RIM_R, DOOR_BG_W, a0, a1, "#000000");
    strokeArc(ctx, CX, CY, RIM_R, DOOR_FG_W, a0, a1, hexColor(DOOR_RED));
  }
}

/** BSM 側帶 6 條 12px 豎帶（bsm_band_draw_cb L1242-1274 逐字鏡像）。
 *  boxX 係 72×280 盒左緣（左 0／右 394，y=93）；i=0 永遠係最貼屏緣嗰條，opa 最濃。 */
function drawBsmBand(ctx: CanvasRenderingContext2D, boxX: number, v: number, lvl: number): void {
  if (v === 0) return;                             // L1247 冇盲區 ⇒ 完全唔畫
  const col = lvl >= 2 ? BSM_RED : BSM_ORANGE;     // L1260-1261
  const bw = Math.floor(BSM_BAND_W / BSM_BANDS);   // L1253：12 px
  for (let i = 0; i < BSM_BANDS; i++) {
    const fall = Math.floor((v * (BSM_BANDS - i)) / BSM_BANDS);  // L1265 uint32 整除
    if (fall === 0) continue;                      // L1266
    const opa = Math.min(fall, 255) / 255;         // L1267
    // L1269：左 i=0 喺盒左緣（=屏緣）；右 i=0 喺盒右緣 ⇒ x = boxX + (w − (i+1)*bw)
    const x0 = boxX + (boxX === BSM_BAND_X_L ? i * bw : BSM_BAND_W - (i + 1) * bw);
    ctx.fillStyle = rgba(col, opa);
    ctx.fillRect(x0, BSM_BAND_Y, bw, BSM_BAND_H);  // area 全高（L1272-1273）
  }
}
