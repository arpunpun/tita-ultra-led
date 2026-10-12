// Loading 畫面（P 檔＋從未連過線；NaviUI.cpp init s_p_loading_box＋L4215-4223）。
// 靜態環（源碼冇逐幀轉動）；文字 CENTER 對齊 ⇒ y_top = 233 + ofs − lineHeight/2。
import { strokeArc } from "./geom";
import type { SimCtx } from "./viewctx";

const C = 233;
const ARC_R_OUT = 232; // 464 框、stroke 8（spec §2.10）
const ARC_W = 8;

export function renderLoadingView(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const f = s.fonts;
  // 全圓：MAIN 軌 (20,30,45) 底＋INDICATOR (0,230,118) 0..360 全圓
  strokeArc(ctx, C, C, ARC_R_OUT, ARC_W, 0, 360, "#141e2d");
  strokeArc(ctx, C, C, ARC_R_OUT, ARC_W, 0, 360, "#00e676");

  // "CONNECTING" ms_28 白 @CENTER(0,−128)
  f.ms28.draw(ctx, "CONNECTING", 0, C - 128 - f.ms28.lineHeight / 2, {
    color: "#ffffff",
    align: "center",
  });
  // "WAITING FOR VEHICLE" ms_16 (140,170,205) @CENTER(0,−100)
  f.ms16.draw(ctx, "WAITING FOR VEHICLE", 0, C - 100 - f.ms16.lineHeight / 2, {
    color: "#8caacf",
    align: "center",
  });

  // BLE 除錯面板（HUD_DEBUG_UI=1，僅 Loading 盒；naviui_render_ble_debug L2664-2746）
  // 模擬器冇真 BLE 棧：面板照畫，內容標明 sim 狀態（格式跟源碼行格式）。
  renderBleDebugPanel(ctx, s);
}

// 面板 340×180 @CENTER(0,30)：bg (10,16,26) opa80、border (40,60,85) 1px、r12、
// label ms_12 (160,220,255)。行格式逐字出自 L2664-2746。
function renderBleDebugPanel(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const f = s.fonts;
  const W = 340;
  const H = 180;
  const x = Math.floor((466 - W) / 2);
  const y = 233 + 30 - Math.floor(H / 2); // CENTER(0,30)

  ctx.save();
  ctx.globalAlpha = 0.8;
  ctx.fillStyle = "#0a101a";
  ctx.beginPath();
  ctx.roundRect(x, y, W, H, 12);
  ctx.fill();
  ctx.globalAlpha = 1;
  ctx.strokeStyle = "#283c55";
  ctx.lineWidth = 1;
  ctx.stroke();

  const linked = s.connected;
  const line1 = "FW hud_web (display sim)";
  const line2 = linked ? "[LINKED] T+0:00  0s" : "[IDLE] T+0:00  0s";
  const txt = `${line1}\n${line2}\ntgt:(none)\nERR:-  retry:0/0\nscan: 0 devices`;
  f.ms12.draw(ctx, txt, x + 8, y + 8, { color: "#a0dcff" });
  ctx.restore();
}
