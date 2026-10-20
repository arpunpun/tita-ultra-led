// 充電版面（P 檔）—— 逐行對應 NaviUI.cpp L4210-4530。
// 用家紅線：所有數值／色值／字串照抄源碼，唔准憑感覺調。
import { SCREEN, strokeArc } from "./geom";
import type { SimCtx } from "./viewctx";
import type { PanelModel } from "../raw76/apply";

/** 充電版面閘（NaviUI.cpp L367 charge_view_active／L4214 charging_view）。
 *  由 render.ts 搬嚟呢度：charge.ts 本身都要食同一個閘（§116④a 狀態色）。 */
export function chargeViewActive(m: PanelModel): boolean {
  return m.isChargingNow || (m.chargeStatusCode >= 1 && m.chargeStatusCode <= 5);
}

// ---- 常量（NaviUI.h L109-112／L55-62／L80-81）----
const CHG_Y_CLOCK = 44;
const CHG_Y_SOC = 92;
const CHG_Y_RANGE = 382;     // §139 兩行互換（續航行 ms_48 落底）＋§141「P 擋公里數向上 20px」：402→382
const CHG_Y_STATUS = 346;    // §139：狀態字（ms_16，含 §111③ kW）升上續航行原址
const RING_W = 6;            // NaviUI.h L55（18→16→14→10→8→6，LUT 帶 r∈(226,232]）
const RING_R_OUT = 232;      // NaviUI.h L58（中心 232.5）
const RING_C = 232.5;
const RING_ROT = 270;        // NaviUI.h L57：0% 起點 = 12 點鐘
const RING_TAIL_DEG = 40;    // NaviUI.h L80 §110④（原 20° 用家話太短）
const RING_SWEEP_MS = 3000;  // NaviUI.h L81
const SOC_GREEN_ABOVE = 50;  // NaviUI.h L61（>50 綠；50 歸橙）
const SOC_RED_ABOVE = 20;    // NaviUI.h L62（>20 橙；≤20 紅）
const ICON_GAP = 2;          // NaviUI.cpp L4238（8→2，食墨跡唔食 advance）
const ICON_PAD_X = 13;       // NaviUI.cpp L4237（§102 墨跡 x=13..50，左右各 13 透明邊）
const ICON_INK_W = 64 - 2 * ICON_PAD_X; // 38
const KM_GAP = 6;            // NaviUI.cpp L4513
const KM_W = 40;             // NaviUI.cpp L4514（「KM」寬度近似，代碼硬編碼）
// §111② 彗星相位累積狀態（同固件 static；ms=上次 tick、deg=當前頭相位）
const ringPhase = { anim: false, ms: 0, deg: 0 };
/** 未點亮軌跡色（NaviUI.cpp L277-281 charge_ring_track_color，§110②：跟 tier 嘅暗色版）。 */
export function chargeRingTrackColor(soc: number): string {
  if (soc > SOC_GREEN_ABOVE) return "#0b3a27";
  if (soc > SOC_RED_ABOVE) return "#3a2208";
  return "#3a0d18";
}

const WHITE = "#ffffff";

/** 充電環分級色（NaviUI.cpp L269-273 charge_ring_color，入參 = clamp 後 soc_ring）。 */
export function chargeRingColor(soc: number): string {
  if (soc > SOC_GREEN_ABOVE) return "#00e676";
  if (soc > SOC_RED_ABOVE) return "#ff950a";
  return "#ff1e38";
}

/** SOC 數字色：§110① 用家指令恆白（固件已刪低電量跳色＋§106g 已刪白↔灰脈動）。 */
export function socTextColor(): string {
  return WHITE;
}

/** 狀態字（NaviUI.cpp L4466-4475；充電版面閘外用空字串）。 */
export function chargeStatusText(m: SimCtx["model"], chargingView: boolean): string {
  if (!chargingView) return "";
  if (m.chargeComplete) return "CHARGE COMPLETE";
  if (m.chargeStatusCode === 5) return "CHARGE STOPPED";
  if (m.isChargingNow && m.chargeRemainMin > 0) {
    const mins = Math.floor(m.chargeRemainMin);
    // §174（用家「充電顯示餘下時間 但不用寫 remaining」）：固件底帶第 2 行字串改做
    //  `%d hr %d min`／`%d min`（唔零填充），舊 `<H>H<MM>M LEFT` 已退場 ⇒ 呢度照抄，
    //  唔准喺網頁側另外保留一份「LEFT」口徑。
    return mins >= 60 ? `${Math.floor(mins / 60)} hr ${mins % 60} min` : `${mins} min`;
  }
  return "";
}

export function renderChargeView(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;
  const now = s.now;
  const f = s.fonts;

  // 緊喺入電（NaviUI.cpp L4266-4267）：COMPLETE/STOPPED 動畫企住
  const actively = m.isChargingNow && !m.chargeComplete && m.chargeStatusCode !== 5;
  // charging_view（NaviUI.cpp L4214 = charge_view_active(car)，L367）：P 檔未插槍 ⇒ 狀態行恆空
  const chargingView = chargeViewActive(m);
  const socRaw = m.batterySoc;
  const socRing = Math.max(0, Math.min(100, socRaw));

  // ---- 充電環 §106（NaviUI.cpp L4273-4460；畫素數學 charge_ring_repaint L308-359＋帶 LUT init L2629-2647）----
  const tier = chargeRingColor(socRing);
  const track = chargeRingTrackColor(socRing);
  // 全圈軌跡（canvas 模式先鋪軌跡色，唔係黑；§110② 軌跡跟 tier 暗色）
  strokeArc(ctx, RING_C, RING_C, RING_R_OUT, RING_W, RING_ROT, RING_ROT + 360, track);
  if (actively) {
    // §111② 功率可變掃速＋相位累積（NaviUI.cpp L4342-4357）：f = min(4, 1+kW/10)，週期 = 3000/f
    const f = Math.min(4, 1 + Math.max(0, m.chargingPowerKw) * 0.1);
    const sweepMs = RING_SWEEP_MS / f;
    let dt = now - ringPhase.ms;
    ringPhase.ms = now;
    if (!ringPhase.anim || dt > 250 || dt < 0) {
      if (!ringPhase.anim) ringPhase.deg = 0;
      dt = Math.min(Math.max(dt, 0), 250);
    }
    ringPhase.deg = (ringPhase.deg + (360 * dt) / sweepMs) % 360;
    ringPhase.anim = true;
    const headDeg = ringPhase.deg;
    // dist = (head_q4 − deg_q4) mod 1440；dist<160 ⇒ a=(160−dist)/160；帶後 = 軌跡（掃過清走）
    for (let k = 0; k <= RING_TAIL_DEG; k++) {
      const a0 = RING_ROT + headDeg - RING_TAIL_DEG + k;
      ctx.globalAlpha = k / RING_TAIL_DEG;
      strokeArc(ctx, RING_C, RING_C, RING_R_OUT, RING_W, a0, a0 + 1, tier);
    }
    ctx.globalAlpha = 1;
  } else {
    ringPhase.anim = false; // 固件同款：離開動畫 ⇒ 下次入動畫由 12 點重新起掃
    // 靜態：0% 起 12 點鐘順時針至 SOC% 實色（L4286 total_q4 = soc×4×360/100；repaint L308-359）
    strokeArc(ctx, RING_C, RING_C, RING_R_OUT, RING_W, RING_ROT, RING_ROT + socRing * 3.6, tier);
  }

  // ---- Hero：閃電＋SOC＋%（§121 次序；L4220-4280）----
  const val = `${Math.round(socRaw)}`;
  const wVal = f.uni80.width(val);
  // 墨跡右緣（同固件）：w_val − last_adv + ofs_x + box_w；last_adv 係原始 >>4（冇 +8 四捨五入）
  const lastCp = val.codePointAt(val.length - 1) ?? 0;
  const lastGid = f.uni80.gidOf(lastCp);
  const lastDsc = f.uni80.dscOf(lastGid);
  let inkRight = wVal;
  if (lastDsc) {
    const lastAdv = lastDsc.adv164 >> 4;
    const ir = wVal - lastAdv + lastDsc.ofsX + lastDsc.boxW;
    if (ir > 0 && ir <= wVal + 8) inkRight = ir;
  }
  const PCT_GAP = 2; // §121 固件 pct_gap（數字墨跡右緣 →「%」）
  const pctW = f.ms28.width("%");
  // §116④b 閘照舊：未插槍 ⇒ 閃電收埋，用「數字＋%」墨跡寬重新置中
  const gunPlugged = !(m.chargeStatusCode === 0 && !m.isChargingNow); // L4250
  const groupW = (gunPlugged ? ICON_INK_W + ICON_GAP : 0) + inkRight + PCT_GAP + pctW;
  const startX = Math.floor((SCREEN - groupW) / 2);
  const xNum = startX + (gunPlugged ? ICON_INK_W + ICON_GAP : 0);
  f.uni80.draw(ctx, val, xNum, CHG_Y_SOC, { color: socTextColor() });
  if (gunPlugged) {
    const bolt = s.sprites.lightning64;
    // 閃電喺數字前面：錨墨跡**右緣**（object_x + (64−ICON_PAD_X)）= 數字位 − 縫（§121 修正重疊）
    if (bolt) ctx.drawImage(bolt.cv, xNum - ICON_GAP - (64 - ICON_PAD_X), CHG_Y_SOC);
  }
  // 「%」基線對齊數字：原點→基線 = lineHeight − baseLine（uni80: 59−1；ms28: 30−5）
  f.ms28.draw(ctx, "%", xNum + inkRight + PCT_GAP,
    CHG_Y_SOC + (f.uni80.lineHeight - f.uni80.baseLine) - (f.ms28.lineHeight - f.ms28.baseLine),
    { color: WHITE });

  // ---- 時鐘 HH:MM（L4206-4213；montserrat_28 白）----
  const clk = `${String(m.hour).padStart(2, "0")}:${String(m.minute).padStart(2, "0")}`;
  const wClk = f.ms28.width(clk);
  f.ms28.draw(ctx, clk, Math.floor((SCREEN - wClk) / 2), CHG_Y_CLOCK, { color: WHITE });

  // ---- 續航：數字 48px＋「km」細字（L4192-4205）----
  const rng = `${Math.round(m.remainRangeKm)}`;
  const wRng = f.ms48.width(rng);
  const rngX = Math.floor((SCREEN - (wRng + KM_GAP + KM_W)) / 2);
  f.ms48.draw(ctx, rng, rngX, CHG_Y_RANGE, { color: WHITE });
  f.ms28.draw(ctx, "km", rngX + wRng + KM_GAP, CHG_Y_RANGE + f.ms48.lineHeight - f.ms28.lineHeight - 3, {
    color: WHITE,
  });

  // （§111③：kW 已併入狀態行，呢度唔再畫右側獨立標籤）

  // ---- 狀態字（L4462-4503＋init：ms_16 ls2 綠，TOP_MID；§139 起 y=346 喺續航行上面）----
  // §111③：kW 併入狀態行（§174 後示例＝「x.xkW 1 hr 15 min」，舊「2H50M LEFT」已退場）；
  //   COMPLETE/STOPPED 時功率已歸零 ⇒ 唔會拼出超寬組合。
  //   ⚠ §170 把充電版面改做三帶（頂帶時鐘＋「⚡ NNN kW」副行／中心環＋SOC／底帶續航行＋
  //   時間行），呢個「kW 併入狀態行」嘅舊槽位未跟 §170 重排 ⇒ 屬 hud_web 鏡像 separately
  //   欠緊嘅帳，本批只收「字串口徑」呢格，唔准當做「三帶已同步」。
  //   charging_view（L4214 charge_view_active(car)，同 render.ts chargeViewActive 同口徑）：
  //   P 檔「已連線但未插槍」時 base 恆空，唔會誤顯示狀態字。
  const specBase = chargeStatusText(m, chargingView);
  let spec = specBase;
  if (m.chargingPowerKw > 0.05) {
    const kwStr = m.chargingPowerKw >= 100
      ? `${m.chargingPowerKw.toFixed(0)}kW`
      : `${m.chargingPowerKw.toFixed(1)}kW`;
    spec = specBase ? `${kwStr} ${specBase}` : kwStr;
  }
  if (spec) {
    // §116④a（L4492-4503）：CHARGE STOPPED（插咗槍但停止入電＝異常態）琥珀 #FF9500，
    //   同「進行中／完成」嘅綠 #00E676 分級。
    const specColor = chargingView && m.chargeStatusCode === 5 ? "#ff9500" : "#00e676";
    f.ms16.draw(ctx, spec, 0, CHG_Y_STATUS, {
      color: specColor,
      letterSpace: 2,
      align: "center",
      containerW: SCREEN,
    });
  }
}
