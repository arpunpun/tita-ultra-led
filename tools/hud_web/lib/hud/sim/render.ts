// 顯示模擬器：喺 web 重現韌體 466×466 圓屏嘅畫面（src/NaviUI.cpp 嘅 canvas 版）。
//
// 定位（唔准歪）：呢個係「讀同一份車況 → 畫韌體版面」嘅**離線目測工具**——
//   同 LED 鏡像同一哲學：唔連屏，只重現「韌體應該顯示嘅內容」。
//   幾何／顏色常量一律照抄 src/NaviUI.h／NaviUI.cpp（每處標行號）；
//   文字經 lvfont.ts 用韌體同一張 glyph bitmap 繪製（逐位一致）。
//
// 圖層 z-order（spec §0，由底到頂）：
//   bg → aeb → pedal → traffic_light → ap_warning_box → rim（大燈/煞車/AP/BSM/轉向/車門）
//   → drive（speed_box/fsd/loading/charging → §S3 G 球【§148 已退場】）→ TPMS → limit/temp → 門弧
//   → lv_layer_top（gear/heading/sentry）。
// ⚠ §148（2026-10-18）：用家直令「D檔刪除左下角的 G force」⇒ G 球由本合成退場
//   （`gmeterStep`／`renderGmeter` 取消掛鉤），同韌體 `HUD_GMETER` 預設改 0 同步；
//   `gmeter.ts` 檔保留係因為韌體碼亦保留喺閘後面（重開＝-DHUD_GMETER=1，先修 sim 再掛）。
//   G 視覺曾經由 AeroGyro 姿態環承接（§172；韌體 fb 直寫路徑，sim 從未鏡像）。
// ⚠ §184（2026-10-22）：用家直令「全面刪除 g force 效果」⇒ `src/AeroGyro.{cpp,h}` 連檔拆走、
//   `-gyro`／`-gyro-rdiag` 兩條 env 移除 ⇒ 固件側構造上已冇任何 G 載體（G 球 §148 退場、姿態環
//   §184 退場）。`car.accelLongitudinal/accelLateral` 兩欄照屬 raw76 協議帳（解碼喺 Raw76Codec），
//   sim 唔准拿佢哋砌第二份 G 效果——嗰份真相已經唔存在。
import { CX, CY, R_PANEL, SCREEN } from "./geom";
import { chargeViewActive, renderChargeView } from "./charge";
import { renderLoadingView } from "./loading";
import { renderDrive, renderGearBadge, renderGearBg, noteNonReverseGear, renderNeutral, renderReverse, renderTempTopband } from "./drive";
import { renderRims } from "./rims";
import { renderOverlayTop, renderOverlayUnderlay } from "./overlay";
import { renderFsd } from "./fsd";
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

  // §148：G 球狀態機退場（`gmeterStep` 只喺 G 球上屏時才有意義）。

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
    // 2026-10-19 用家「P 檔刪除中間車的圖片」：§115 背景車身圖（s_bg_car_img，
    //   465×262 @ (0,90)）已從韌體成組刪除 ⇒ P 檔背景恆純黑，呢度唔再 drawImage。
    if (pMain) renderChargeView(ctx, s);
    else renderLoadingView(ctx, s);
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
  // §148：`renderGmeter(ctx)` 退場（用家直令 D 檔唔准再見左下靶心）。
  if (m.gear === "R") renderReverse(ctx, s);
  else if (m.gear === "N") renderNeutral(ctx, s);
  else renderDrive(ctx, s);
  renderOverlayTop(ctx, s);
  renderGearBadge(ctx, s);

  ctx.restore();
}
