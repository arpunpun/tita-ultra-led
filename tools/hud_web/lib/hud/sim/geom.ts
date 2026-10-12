// LVGL → canvas 幾何助手。角度／半徑語義照 NaviUI.h 註解（唔准憑直覺擰）：
//   · 角度：0° = 3 點鐘、90° = 6 點鐘（螢幕 y 向下）、遞增 = 順時針
//     （lv_draw_arc.c：x=cos(angle)·r、y=sin(angle)·r）——同 canvas ctx.arc 一致。
//   · 半徑：LVGL arc radius 係**墨跡外緣**（lv_draw_sw_arc.c area_out = center ± radius，
//     帶 = [radius−width, radius]）⇒ canvas 用中心線筆畫時 r 取 radius − width/2。
export const SCREEN = 466;
export const CX = 233;
export const CY = 233;
export const R_PANEL = 233;

const D2R = Math.PI / 180;

/** LVGL 度數 → canvas 弧度。 */
export function rad(deg: number): number {
  return deg * D2R;
}

/** LVGL 弧上一點（r = 到圓心距離）。 */
export function lvPoint(cx: number, cy: number, r: number, deg: number): { x: number; y: number } {
  return { x: cx + Math.cos(rad(deg)) * r, y: cy + Math.sin(rad(deg)) * r };
}

/** 畫一條 LVGL 風格弧（stroke 中心線，外緣 = rOuter）。spans=null ⇒ 無（唔畫）。
 *  ccw：LVGL fallback 由 start 掃去 end 一律順時針增量；如需反向畫先傳 true。 */
export function strokeArc(
  ctx: CanvasRenderingContext2D,
  cx: number,
  cy: number,
  rOuter: number,
  width: number,
  startDeg: number,
  endDeg: number,
  color: string,
  ccw = false,
): void {
  if (endDeg <= startDeg) return;
  ctx.beginPath();
  ctx.strokeStyle = color;
  ctx.lineWidth = width;
  ctx.lineCap = "butt";
  ctx.arc(cx, cy, Math.max(0.5, rOuter - width / 2), rad(startDeg), rad(endDeg), ccw);
  ctx.stroke();
}

/** 填色圓扇形（LVGL arc 填滿寫法；用於頂帶等實心塊）。 */
export function fillArc(
  ctx: CanvasRenderingContext2D,
  cx: number,
  cy: number,
  rOuter: number,
  rInner: number,
  startDeg: number,
  endDeg: number,
  color: string,
): void {
  if (endDeg <= startDeg) return;
  ctx.beginPath();
  ctx.arc(cx, cy, rOuter, rad(startDeg), rad(endDeg), false);
  if (rInner > 0) {
    ctx.arc(cx, cy, rInner, rad(endDeg), rad(startDeg), true);
  } else {
    ctx.lineTo(cx, cy);
  }
  ctx.closePath();
  ctx.fillStyle = color;
  ctx.fill();
}

/** 圓角矩形路徑（LVGL box radius 近似；唔 begin/stroke，由 caller 決定 fill/stroke）。 */
export function roundRectPath(
  ctx: CanvasRenderingContext2D,
  x: number,
  y: number,
  w: number,
  h: number,
  r: number,
): void {
  const rr = Math.min(r, w / 2, h / 2);
  ctx.beginPath();
  ctx.moveTo(x + rr, y);
  ctx.arcTo(x + w, y, x + w, y + h, rr);
  ctx.arcTo(x + w, y + h, x, y + h, rr);
  ctx.arcTo(x, y + h, x, y, rr);
  ctx.arcTo(x, y, x + w, y, rr);
  ctx.closePath();
}

/** 黑底白字／任意色 label，textBaseline = middle（LVGL label 中間對齊近似）。 */
export function text(
  ctx: CanvasRenderingContext2D,
  s: string,
  x: number,
  y: number,
  font: string,
  color: string,
  align: CanvasTextAlign = "center",
  baseline: CanvasTextBaseline = "middle",
): void {
  ctx.font = font;
  ctx.fillStyle = color;
  ctx.textAlign = align;
  ctx.textBaseline = baseline;
  ctx.fillText(s, x, y);
}

/** #RRGGBBAA 或 0xRRGGBB + alpha → css rgba。 */
export function rgba(rgb32: number, alpha = 1): string {
  const r = (rgb32 >> 16) & 0xff;
  const g = (rgb32 >> 8) & 0xff;
  const b = rgb32 & 0xff;
  return `rgba(${r},${g},${b},${alpha})`;
}

/** LVGL lv_color_hex 值 → css。 */
export function hexColor(rgb32: number): string {
  return `#${(rgb32 & 0xffffff).toString(16).padStart(6, "0")}`;
}

/** RGB565（LVGL lv_color_t 空間，用喺漸變／混色）→ css。 */
export function hex565(v: number): string {
  const r5 = (v >> 11) & 31;
  const g6 = (v >> 5) & 63;
  const b5 = v & 31;
  return `#${(((r5 << 3) | (r5 >> 2)) << 16 | (((g6 << 2) | (g6 >> 4)) << 8) | ((b5 << 3) | (b5 >> 2)))
    .toString(16)
    .padStart(6, "0")}`;
}
