// 顯示模擬器：喺 web 重現韌體 466×466 圓屏嘅畫面（src/NaviUI.cpp 嘅 canvas 版）。
//
// 定位（唔准歪）：呢個係「讀同一份車況 → 畫韌體版面」嘅**離線目測工具**——
//   同 LED 鏡像同一哲學：唔連屏，只重現「韌體應該顯示嘅內容」。
//   幾何／顏色常量一律照抄 src/NaviUI.h／NaviUI.cpp（每處標行號）；
//   文字經 lvfont.ts 用韌體同一張 glyph bitmap 繪製（逐位一致）。
//
// 圖層 z-order（spec §0，由底到頂）：
//   bg → bg_car(P) → aeb → pedal → traffic_light → ap_warning_box → rim（大燈/煞車/AP/BSM/轉向/車門）
//   → drive（speed_box/fsd/loading/charging → §S3 G 球 → §S5 膠囊 → §S5 黑膠 → §S6 簡報卡）
//   → TPMS → limit/temp → 門弧 → lv_layer_top（gear/heading/sentry）。
// ⚠ §S5/§S6 共用同一粒膠囊 ⇒ 狀態必須按「§S6 先、§S5 後」推（同 NaviUI.cpp update 段
//   L5241/L5319 嘅先後一致）；G 球段排最前，因為佢食嘅 `s_fsd_opa` 同韌體一樣係
//   「上一幀值」（光毯淡出段喺 G 球之後先跑，NaviUI.cpp L5127-5128 明文）。
import { CX, CY, R_PANEL, SCREEN } from "./geom";
import { chargeViewActive, renderChargeView } from "./charge";
import { renderLoadingView } from "./loading";
import { renderDrive, renderGearBadge, renderGearBg, noteNonReverseGear, renderNeutral, renderReverse, renderTempTopband } from "./drive";
import { renderRims } from "./rims";
import { renderOverlayTop, renderOverlayUnderlay } from "./overlay";
import { renderFsd } from "./fsd";
import { gmeterStep, renderGmeter } from "./gmeter";
import { briefStep, renderBriefCard, briefCardOnFlag } from "./brief";
import { mediaStep, renderMediaPill, renderVinyl, vinylVisible } from "./media";
import type { SimCtx } from "./viewctx";

/** canvas 實體像素倍率：466 邏輯 × K = 932（Retina 銳利；非 Retina 亦無害）。 */
export const SIM_CANVAS_K = 2;

/** 一幀合成。ctx 已經 setTransform 到 466×466 邏輯座標。 */
export function renderDisplay(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;

  // §115④：非 R 幀 ⇒ 角標 ◀▶ 喺韌體由 P/D/N 分支每幀隱藏，模擬器遲滯跟蹤器同步歸零
  if (m.gear !== "R") noteNonReverseGear();

  // s_has_ever_linked（NaviUI.cpp L4211-4213）：isLinked ≈ 工具連線狀態
  if (s.connected || m.batterySoc > 0) s.state.hasEverLinked = true;

  // ---- 三大新元素嘅狀態機（先算後畫；順序＝韌體 update 段順序）----
  gmeterStep(s); // §S3（閘門食上一幀 fsdOpa ＋上一幀 TPMS 邊沿）
  briefStep(s); // §S6（輸出 卡/單行 旗標＋借膠囊嗰行字）
  mediaStep(s); // §S5（食 §S6 旗標；輸出膠囊/黑膠）

  // 黑底 + 圓形裁剪（面板係圓屏；圓外 = 工具底色，唔畫）
  ctx.clearRect(0, 0, SCREEN, SCREEN);
  ctx.save();
  ctx.beginPath();
  ctx.arc(CX, CY, R_PANEL, 0, Math.PI * 2);
  ctx.clip();
  ctx.fillStyle = "#000";
  ctx.fillRect(0, 0, SCREEN, SCREEN);

  const charge = chargeViewActive(m);
  const pMain = s.state.hasEverLinked || charge;

  if (m.gear === "P") {
    // 背景車身圖僅 P 檔（NaviUI.cpp s_bg_car_img；§115 16:9 畫布 465×262，
    //   BG_CAR_X/Y=0/90 ⇒ 車身墨帶還原喺 y166..304）。
    // §S5 拍板④＋§S6 優先序（NaviUI.cpp L5763 `bg_car_on`）：黑膠/簡報卡同車圖食同一個帶
    //   ⇒ 有曲就上盤、有簡報就畀卡，車圖讓位；三者永唔重疊。
    const bgCarOn = !vinylVisible() && !briefCardOnFlag();
    if (bgCarOn && s.sprites.neonCar) ctx.drawImage(s.sprites.neonCar.cv, 0, 90);
    if (pMain) renderChargeView(ctx, s);
    else renderLoadingView(ctx, s);
    // drive 層之上、rim／TPMS／溫度帶之下（建立次序 L3289/L3352 晚於充電版面、早於 L3021+）
    renderVinyl(ctx, s);
    renderBriefCard(ctx, s);
    // §116④c：溫度膠囊喺 P 檔**常駐**（泊車＋充電中都顯示），槽位 y312..337
    //  ＝車身墨帶底 304 同續航行墨跡頂 346 之間嘅純黑真空帶；韌體段（L3537-3600）
    //  冇檔位閘 ⇒ Loading 未連線態照樣 call，由 valid 閘（L3549-3554）自己收。
    //  z：膠囊係 lv_scr_act 直子、建立喺 L2388，晚於 s_drive_layer（L2248，充電版面成個
    //  box 喺佢入面）⇒ 膠囊壓喺充電版面之上；兩者 y 無重疊（312..337 vs 346..398），
    //  次序只影響「萬一重疊邊個贏」，呢度照韌體次序（先充電版面、後膠囊）畫。
    renderTempTopband(ctx, s);
    // 提示弧喺 P 檔照樣顯示：車門／BSM／轉向／煞車燈觸發冇檔位閘（NaviUI.cpp L3602-3795
    //  pure car-state；AP 環自帶 gear=='D' 閘 L3786）——§106b「提示弧贏過充電環」⇒ 喺充電環之後畫
    renderRims(ctx, s);
    renderOverlayTop(ctx, s); // TPMS（自帶 D 檔閘）；哨兵閃 lv_layer_top
    ctx.restore();
    return;
  }

  // ================= 非 P：驅動版面 =================
  // z-order 照韌體建立次序（spec §0）：gear bg → aeb/pedal/traffic/apband → rim →
  //  fsd → 內容（車速/N/km/h）→ TPMS → lv_layer_top（檔位徽章；哨兵閃同層更早建立）
  renderGearBg(ctx, s);
  renderOverlayUnderlay(ctx, s);
  renderRims(ctx, s);
  renderFsd(ctx, s);
  // §S3 G 球＋§S5 歌名膠囊：drive 層之內、`s_speed_box`（建立 L3398）之前 ⇒ 車速數字
  //   永遠贏 z 序（紅線 1）。黑膠／簡報卡兩樣嘅閘門寫死「P 檔先會露面」（NaviUI.cpp
  //   L5376/L5267），所以呢度唔重複呼叫——喺呢度再畫一次就係第二份 z 序真相。
  renderGmeter(ctx);
  renderMediaPill(ctx, s);
  if (m.gear === "R") renderReverse(ctx, s);
  else if (m.gear === "N") renderNeutral(ctx, s);
  else renderDrive(ctx, s);
  renderOverlayTop(ctx, s);
  renderGearBadge(ctx, s);

  ctx.restore();
}
