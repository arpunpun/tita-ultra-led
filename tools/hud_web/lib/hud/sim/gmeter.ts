// §S3 動態 G 值球（功能二）— 逐行照抄 src/NaviUI.cpp：
//   靜態面 gmeter_draw_cb L693-743／建立 L3088-3111／update 段 L4819-4945；
//   常數 NaviUI.h §S3 L126-149。跟隨器 HudFollow／hudFollowDt = NaviUI.cpp L918-947。
//
// ⚠ 呢度只重現「應該顯示嘅畫面」，唔關渲染成本：韌體嗰邊 write-only-on-change（px/py
//   未跨整數格 ⇒ 零寫入）屬實碼紀律，枱架目測睇唔到，亦唔准因為 sim 逐幀重畫就反推
//   「板上都係逐幀重畫」（紅線 2 嘅判詞只喺板上 `[GM]`／`[FRAMESTAT]` 度攞）。
import { CX, CY } from "./geom";
import { fsdOpa } from "./fsd";
import { tpmsCapShown } from "./overlay";
import type { SimCtx } from "./viewctx";

const GM_BOX_SIZE = 72; // NaviUI.h L138
const GM_BOX_DX = -101; // L139 @CENTER x 偏移
const GM_BOX_DY = 119; // L140 @CENTER y 偏移
const GM_DOT_SIZE = 8; // L141
const GM_RING_PX = 28; // L142 1.0 G ↔ 28 px
const GM_STEER_RATIO = 10.3; // L143 方向盤齒比
const GM_WHEELBASE_M = 2.875; // L144 軸距（Model 3/Y）
const GM_LON_HALF_MS = 400.0; // L145
const GM_LAT_HALF_MS = 250.0; // L146
const GM_SAMPLE_HOLD_MS = 400; // L147
const GM_MIN_DT_MS = 50; // L148
const GM_MAX_DT_MS = 500; // L149
const FSD_STEER_CEIL_DEG = 360; // NaviUI.cpp L803（§138 舵角訊號衛生閘；G 球複用同一條規）

// ---- LVGL lv_style.h LV_OPA_* 定點值（唔係百分比字面量）----
const OPA_40 = 102;
const OPA_50 = 128;
const OPA_60 = 153;
const OPA_70 = 178;

/** NaviUI.cpp L918-936 `struct HudFollow`（只負責算，唔負責寫）。 */
class HudFollow {
  v = 0.0;
  anchored = false; // false＝未對齊 ⇒ 下一拍直接落 target
  step(target: number, dtMs: number, halfMs: number): void {
    if (!this.anchored || halfMs <= 0.0) {
      this.v = target;
      this.anchored = true;
      return;
    }
    if (dtMs === 0) return; // 同一毫秒被叫兩次：原值不動
    const k = Math.exp(-dtMs * 0.6931472 / halfMs);
    // exp 溢出／NaN 守衛：非有限或越界嘅 k 一律當「已收斂」（帶 NaN 落 lround 係 UB）
    if (!(k > 0.0) || !(k < 1.0)) {
      this.v = target;
      return;
    }
    this.v = target + (this.v - target) * k;
    if (Math.abs(this.v - target) < 0.5) this.v = target; // 1 個整數格以内當齊
  }
  release(): void {
    this.anchored = false;
  }
}

/** NaviUI.cpp L941-947 `hudFollowDt`：首拍返 0，長停頓鉗住 max。 */
function followDt(now: number, prevMs: { v: number }, maxDtMs: number): number {
  if (prevMs.v === 0) {
    prevMs.v = now;
    return 0;
  }
  const dt = now - prevMs.v;
  prevMs.v = now;
  return dt > maxDtMs ? maxDtMs : dt;
}

// —— 跨幀狀態（韌體 update 段 static 等價物）——
const gmLon = new HudFollow(); // s_gm_lon
const gmLat = new HudFollow(); // s_gm_lat
const gmFollowPrev = { v: 0 }; // s_gm_follow_prev_ms
let gmVPrev = -1; // s_gm_v_prev
let gmVSeenMs = 0; // s_gm_v_seen_ms
let gmLonRaw = 0.0; // s_gm_lon_raw
let gmLonRawMs = 0; // s_gm_lon_raw_ms
let gmPx = 0; // s_gm_px
let gmPy = 0; // s_gm_py
let gmOn = false; // s_gm_on

/** 球有冇喺屏（render.ts P 檔分支唔使讀；留出口係為咗取證對帳）。 */
export function gmeterOn(): boolean {
  return gmOn;
}

/** 本幀閘門＝D ∧ speed>25 ∧ 光毯收 ∧ 左後胎壓膠囊收（紅線 1；NaviUI.cpp L4850-4852）。
 *  ⚠ 光毯呢一項食嘅係 `fsdOpa()` **本幀**值：韌體嗰邊光毯淡出段喺 G 球段之後先跑，
 *   所以佢食「上一幀」（L4834-4835 明文）⇒ 兩端最多喺淡出尾巴差一幀，唔係永久重疊。 */
function gmeterGate(s: SimCtx): boolean {
  const m = s.model;
  return (
    m.gear === "D" &&
    m.speed > 25 &&
    fsdOpa() === 0 &&
    !tpmsCapShown(2, m, s.now) // s_tpms_cap[2]（RL）必須 HIDDEN
  );
}

/** update 段 L4838-4932：算出今幀靶心盒有冇上屏＋點的整數偏移。 */
export function gmeterStep(s: SimCtx): void {
  const m = s.model;
  const now = s.now;

  if (!gmeterGate(s)) {
    gmOn = false;
    // 全部歸零＋釋放跟隨器：下次入場由「直接對齊」起手（L4859-4868）
    gmLon.release();
    gmLat.release();
    gmFollowPrev.v = 0;
    gmVPrev = -1;
    gmVSeenMs = 0;
    gmLonRaw = 0.0;
    gmLonRawMs = 0;
    gmPx = 0;
    gmPy = 0;
    return;
  }

  gmOn = true;

  // ---- 縱向：只喺整數車速變化嗰一刻取樣（L4879-4901）----
  if (m.speed !== gmVPrev) {
    if (gmVPrev >= 0 && gmVSeenMs !== 0) {
      const dt = now - gmVSeenMs;
      if (dt >= GM_MIN_DT_MS && dt <= GM_MAX_DT_MS) {
        const dv = (m.speed - gmVPrev) / 3.6; // m/s
        let g = dv / ((dt / 1000.0) * 9.81);
        if (g > 1.0) g = 1.0;
        else if (g < -1.0) g = -1.0;
        gmLonRaw = g;
        gmLonRawMs = now;
      } else if (dt > GM_MAX_DT_MS) {
        gmLonRawMs = 0; // 陳舊對：寧可當冇數據，唔造一個假 G
      }
    }
    gmVPrev = m.speed;
    gmVSeenMs = now;
  }
  const lonFresh = gmLonRawMs !== 0 && now - gmLonRawMs < GM_SAMPLE_HOLD_MS;

  const dtf = followDt(now, gmFollowPrev, 250);
  gmLon.step(lonFresh ? gmLonRaw : 0.0, dtf, GM_LON_HALF_MS);

  // ---- 橫向：連續量，每幀算（L4903-4915）----
  let steer = Math.trunc(m.steeringDeg); // car.steeringAngle（1°/tic）
  if (steer > FSD_STEER_CEIL_DEG) steer = FSD_STEER_CEIL_DEG;
  else if (steer < -FSD_STEER_CEIL_DEG) steer = -FSD_STEER_CEIL_DEG;
  const vMps = m.speed / 3.6;
  const deltaFront = steer / GM_STEER_RATIO; // 前輪角（度）
  let gLat =
    (vMps * vMps) * Math.tan(deltaFront * 0.01745329252) / (GM_WHEELBASE_M * 9.81);
  if (gLat > 1.0) gLat = 1.0;
  else if (gLat < -1.0) gLat = -1.0;
  gmLat.step(gLat, dtf, GM_LAT_HALF_MS);

  // ---- 合成＋投影落圓（L4917-4932）----
  let gx = gmLat.v;
  let gy = -gmLon.v; // 加速＝向前＝畫面上方
  const mag = Math.sqrt(gx * gx + gy * gy);
  if (mag > 1.0) {
    const k = 1.0 / mag; // |G|>1 ⇒ 整條向量等比縮落圓上（鉗分量會畫出假角）
    gx *= k;
    gy *= k;
  }
  const px = Math.round(gx * GM_RING_PX); // lroundf
  const py = Math.round(gy * GM_RING_PX);
  // 韌體喺呢度有寫入閘（px/py 冇變 ⇒ 一個 bit 都唔寫）；sim 每幀重畫，視覺等價。
  gmPx = px;
  gmPy = py;
}

/** 靜態面＋動態點（gmeter_draw_cb L693-743 ＋ s_gm_dot L3102-3110）。 */
export function renderGmeter(ctx: CanvasRenderingContext2D): void {
  if (!gmOn) return;
  // 盒左上：CENTER 對齊 ⇒ ((466−72)/2 + DX, (466−72)/2 + DY) = (96, 316)
  const x1 = Math.floor((466 - GM_BOX_SIZE) / 2) + GM_BOX_DX;
  const y1 = Math.floor((466 - GM_BOX_SIZE) / 2) + GM_BOX_DY;
  // lv_obj_get_coords 嘅整數除法圓心（L701-702：a.x1 + width/2）
  const cx = x1 + Math.floor(GM_BOX_SIZE / 2);
  const cy = y1 + Math.floor(GM_BOX_SIZE / 2);

  // 1. 碟面：低亮度深灰＋半透明（睇落係壓喺 pedal 漸層上面嘅玻璃，唔係新面板）
  ctx.save();
  ctx.beginPath();
  ctx.arc(cx, cy, GM_BOX_SIZE / 2, 0, Math.PI * 2);
  ctx.fillStyle = `rgba(12,14,18,${OPA_60 / 255})`;
  ctx.fill();
  ctx.restore();

  // 2. 1.0 G 外圈（r=(72−1)/2=35，border 1 ⇒ 墨跡帶 [34,35]）＋ 0.5 G 內圈（r=14）
  ctx.lineWidth = 1;
  ctx.strokeStyle = `rgba(90,98,110,${OPA_70 / 255})`;
  ctx.beginPath();
  ctx.arc(cx, cy, (GM_BOX_SIZE - 1) / 2 - 0.5, 0, Math.PI * 2);
  ctx.stroke();
  ctx.strokeStyle = `rgba(90,98,110,${OPA_40 / 255})`;
  ctx.beginPath();
  ctx.arc(cx, cy, GM_RING_PX / 2 - 0.5, 0, Math.PI * 2);
  ctx.stroke();

  // 3. 十字準線：只畫到圈內 30 px（出盒會被 clip 截短 ⇒ 呢度照舊唔出盒）
  ctx.strokeStyle = `rgba(70,78,90,${OPA_50 / 255})`;
  ctx.beginPath();
  ctx.moveTo(cx - 30, cy);
  ctx.lineTo(cx + 30, cy);
  ctx.moveTo(cx, cy - 30);
  ctx.lineTo(cx, cy + 30);
  ctx.stroke();

  // 4. 動態點：8×8 圓，home=(72−8)/2=32 ⇒ 盒本地 (32+px, 32+py)
  const home = Math.floor((GM_BOX_SIZE - GM_DOT_SIZE) / 2);
  const dotCx = x1 + home + gmPx + GM_DOT_SIZE / 2;
  const dotCy = y1 + home + gmPy + GM_DOT_SIZE / 2;
  ctx.beginPath();
  ctx.arc(dotCx, dotCy, GM_DOT_SIZE / 2, 0, Math.PI * 2);
  ctx.fillStyle = "#4dd0e1"; // lv_color_make(0x4D,0xD0,0xE1)（建立 L3106）
  ctx.fill();
}
