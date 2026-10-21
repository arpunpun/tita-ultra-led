// FSD 光毯（D/R 檔低速轉向引導）—— 逐行對應 src/NaviUI.cpp：
//   觸發閘／淡入淡出／節拍退避／插值 L3820-4015、updateFsdGeometry L1276-1437、
//   fsd_carpet_draw_cb L1051-1197（canvas-buffer 變體 L1611-1671 圖元口徑一致）。
//   defer 啟發式用嘅 s_speed_roll 以 NaviRoll.cpp L24-95 本地等價重現。
// 用家紅線：所有幾何／色值／opa／時序照抄源碼（每處標行號）；
//   所有時間由 s.now 推算；模組頂層變數只係「韌體 static 等價物」。
import type { PanelModel } from "../raw76/apply";
import type { SimCtx } from "./viewctx";

// ======================== 常量（照抄 src/NaviUI.cpp，行號喺右邊） ========================
const FSD_SAMPLES = 24; // §130 20→12；§182（用家直令消除斜邊鋸齒／彎道折角）12→24。⚠ 呢度係**幾何**彈藥唔係性能彈藥（quad 成本綁面積唔綁段數）；判詞：邊界折角 = halfW·Δθ，Δθ=K/N ⇒ 55°/12=4.58° 時外緣甩 80·sin4.58°≈6.4 px，24 段收到 3.2 px。鏡像端用 SVG path fill（原生 AA），所以**睇唔到固件嗰 1 px 階梯** ⇒ 呢格只保证幾何位置同步，抗鋸齒判詞必須落實車。
// —— 觸發閘（L3831-3832）——
const FSD_GEAR_SPEED_GATE_KMH = 25; // L3831-3832 D 檔 ≤25 km/h 先顯示（R 檔常駐）
const FSD_SHOW_DEADBAND_DEG = 5; // §122 修訂：顯示閘返 ±5°（±3 實車「好卡＋古怪」⇒ 用家重申原意）
const FSD_EXIT_HOLD_MS = 3000; // §122 用家「±5 邊沿閃來閃去」：舵角退返 ±5° 內 ⇒ 3 秒窗口維持顯示（跟舵唔凍），再跨出 ±5 取消倒數
// —— 淡入淡出（L3838-3866；淡出即刻歸零 L3854-3858，淡入 60 ms/步 +85）——
const FSD_OPA_FULL = 255; // L3838 fsd_target = show_fsd ? 255 : 0
const FSD_FADE_STEP_OPA = 85; // L3862/3864 每步 ±85（0→85→170→255 恰 3 步）
const FSD_FADE_STEP_MS = 60; // L3859 淡入步距（牆鐘 ms）
// —— 幾何更新節拍（L3887-3941）——
const FSD_ANGLE_DEADBAND_DEG = 1.5; // L3887 噪音閘：|Δ|<1.5° 當抖動唔重算
const FSD_MIN_UPDATE_MS_BASE = 45; // L689 節拍基數
const FSD_MIN_UPDATE_MS_MAX = 1200; // L690 退避封頂
const FSD_BACKOFF_GAP_MS = 300; // L691 幀距 ≥300 ⇒ 退避
const FSD_BACKOFF_GAP_X4_MS = 500; // L3929 幀距 >500 ⇒ 一次退兩級（×4，否則 ×2）
const FSD_CALM_FRAMES = 8; // §123C L4267 連續 8 幀平穩先 ÷2 還原（舊 32：泊車斷續舵要 ~6 s 先落返一級）
const FSD_DEFER_GAP_MS = 120; // L3982 數字郁＋上一幀塞死（幀距 ≥120）⇒ 幾何讓一幀
const FSD_DEFER_RUNS_MAX = 1; // L3982 s_fsd_defer_runs < 1（最長讓一幀，防活鎖）
const FSD_DEFER_EXEMPT_DEG = 15.0; // §123D 大舵角豁免：|Δ|>15°（正快速打舵）唔讓幀
const FSD_STEP_SNAP_DEG = 6.0; // §123B |Δ|≤6° 直接 snap（舊 4°）
const FSD_STEP_CATCH_GAIN = 0.65; // §130 >6° 高增益追趕（取代 6–25°×0.6／>25°×0.8——1 fps 下舊增益要 2–3 幀先收，即大階梯來源）
const FSD_STEP_CATCH_MIN_DEG = 5.0; // §130 追趕步長下限：最細一步都睇得到郁
// —— updateFsdGeometry（L1276-1437）——
const FSD_X_CENTER = 233.0; // L1284
const FSD_Y_BOTTOM = 466.0; // L1285
const FSD_Y_TOP = 0.0; // L1286 上下完全貼邊
const FSD_HEIGHT = 466.0; // L1287 全屏高度
const FSD_HALF_W = 80.0; // L1288 毯寬 160
// §132 方案 A／§138 修訂（雙端同源）：260 而家**只做曲線分母（斜率）**，clamp 交俾
//  FSD_STEER_CEIL_DEG。§132 舊文：實用滿舵角＝曲線分母＋clamp＋插值目標空間三處同源。
//  旧 ±360（實測 lock-to-lock）將 `dx=(1−cos Kt)/K` 嘅 cos 平尾攤到成 110° 行程：
//  同式實算 mid 處（帶左緣 233+dx−80·cos Kt，逐 1° 差分）舊 0.156–0.196 px/°、
//  −360..−250 淨係郁 11.7 px（0.106 px/°）⇒「大舵冇角度變化」係幾何構造問題。
//  分母 260 ⇒ mid 0.215–0.271、遠端 0.86–0.95 px/°（總位移 63.9 px 冇變，只壓返入用得到嘅區間）。
// §138（用家實測「270..360 光毯冇郁」）：§132 連帶嘅 ±260 clamp 就係死區本身（0.000 px/°）。
//  拆法＝斜率照 260、範圍改 360（圓幕可見域質心、arc-length 加權實算）：
//    0..260 0.217 px/°（冇變）｜260..360 0.153 px/°、淨移 15.3 px、逐档單調｜360 處彎度 76.2°。
const FSD_PRACTICAL_LOCK_DEG = 260.0; // L1512 曲率分母（§132 斜率；§138 起唔再做 clamp）
const FSD_STEER_CEIL_DEG = 360.0; // L1499-1500 幾何 clamp ＋ L4582-4583 目標 clamp（§138 訊號衛生閘，同值同源）
const FSD_MAX_HEADING_DEG = 55.0; // L1510 260° 處嘅彎度（§138：唔再係「滿舵最大彎」，360° 實際 76.2°）
const FSD_PI = 3.14159265; // L1290 源碼字面量（唔用 Math.PI，照抄）
const FSD_K_STRAIGHT_EPS = 0.001; // L1297 |K|<0.001 當直行
const FSD_ARROW_MIN_IDX = FSD_SAMPLES / 4; // §182 常量歸一：呢格語義係「最遠回溯到弧長 25%」（舊寫死 3 ＝ 12 樣嘅 25%），唔係「第 3 格」⇒ 12→24 樣自動變 6，段數再加密都唔會滑到近端起點
const FSD_ARROW_ULEN_EPS = 0.5; // 兩點重合 ⇒ 退回行車軸向
const FSD_ARROW_TIP_INSET = 6.0; // §153 頂點沿切線內縮（舊 14px＝「唔貼邊」根源之一；圓端帽向外延伸 ~3px）
const FSD_ARROW_SUBSTEPS = 8; // §153 每格中心線細分 8 子格連續回溯（舊整格 idx ⇒ ~38.8px 格級跳動）
const FSD_ARROW_BACK = 42.0; // 翼長
const FSD_ARROW_SPREAD = 30.0; // 張角
const FSD_ARROW_R_LIMIT = 226.0; // 三點全 ≤226（面板 233 − 線寬/圓帽/AA 7px 餘裕；呢條先係保留嘅「少量 padding」主體）
// —— fsd_carpet_draw_cb（L1051-1197）——
const FSD_FAR_PCT = 50; // L1076 遠端 opa = 近端 ×50%
const FSD_CARPET_OPA_D = 80; // L1077 毯身近端峰值（D）
const FSD_CARPET_OPA_R = 110; // L1077 毯身近端峰值（R 比 D 濃）
const FSD_EDGE_W = 3; // L1116 兩側霓虹邊線寬
const FSD_EDGE_OPA_NEAR = 235; // L1122 邊線近端 opa（遠端 ×50% ⇒ 117）
const FSD_CROSS_OPA_NEAR = 240; // L1168 標尺近端 opa（遠端 ×50% ⇒ 120）
const FSD_ARROW_W = 6; // L1188 箭嘴線寬
const FSD_ARROW_OPA = 200; // L1193 箭嘴 opa（經 scale_opa 跟淡入淡出）

// —— 色值（lv_color_make 照抄；行號喺右邊）——
const CARPET_D = "rgb(0,210,255)"; // L1079-1080 (0x00,0xD2,0xFF)
const CARPET_R = "rgb(255,30,56)"; // L1079 (255,30,56)
const EDGE_D = "rgb(0,255,255)"; // L1119 (0x00,0xFF,0xFF)
const EDGE_R = "rgb(255,59,48)"; // L1119 (255,59,48)
const ARROW_D = "rgb(127,232,255)"; // L1191-1192 (0x7F,0xE8,0xFF)
const ARROW_R = "rgb(255,92,84)"; // L1191 (255,92,84)
// L1145-1151 R 檔 5 道標尺色（近→遠）
const CROSS_R = [
  "rgb(255,30,56)", // L1146
  "rgb(239,68,68)", // L1147
  "rgb(245,158,11)", // L1148
  "rgb(251,191,36)", // L1149
  "rgb(56,189,248)", // L1150
];
// L1152-1158 D 檔 5 道標尺色（近→遠）
const CROSS_D = [
  "rgb(0,229,255)", // L1153 (0x00,0xE5,0xFF)
  "rgb(56,189,248)", // L1154 (0x38,0xBD,0xF8)
  "rgb(0,180,255)", // L1155 (0x00,0xB4,0xFF)
  "rgb(0,144,255)", // L1156 (0x00,0x90,0xFF)
  "rgb(0,102,204)", // L1157 (0x00,0x66,0xCC)
];
// §130 標尺索引改自適應公式（等渲染端口徑）：idx = FIRST + k·(LAST−FIRST)/4，R 倒轉。
//   舊硬編碼 {3,7,11,15,18} 係 FSD_SAMPLES=20 逐個手挑嘅位，12 下 15/18 出界。
// §182 常量歸一：FIRST 嘅語義係「弧長 25%」唔係「第 3 格」⇒ 改食 FSD_SAMPLES/4。
//   24 樣下 D={6,10,14,18,23}——物理位置同舊 12 樣 {3,5,7,9,11} 逐格對齊（t 相同），
//   段數加密唔准順手把標尺推向車尾（嗰度係屏緣切點／圓幕削邊區）。
const FSD_X_IDX_FIRST = FSD_SAMPLES / 4; // §182（舊寫死 3）
const FSD_X_IDX_LAST = FSD_SAMPLES - 1; // 23
const CROSS_IDX_D = Array.from({ length: 5 }, (_, k) =>
  FSD_X_IDX_FIRST + Math.floor((k * (FSD_X_IDX_LAST - FSD_X_IDX_FIRST)) / 4),
);
const CROSS_IDX_R = [...CROSS_IDX_D].reverse(); // R 檔倒轉（段序 i=0 恆近端）

// ======================== 跨幀狀態（韌體 static 等價物） ========================
let sFsdOpa = 0; // s_fsd_opa（L677）：0..255 淡入淡出積分

/** §116⑤ 外部閘門讀點：D 檔「km/h」單位錨要食「光毯唔喺屏」（NaviUI.cpp L4685-4690
 *  用 s_fsd_opa == 0）。render.ts 先 renderFsd（內部積分 opa）後 renderDrive ⇒
 *  呢度攞到嘅係本幀值，同韌體 update() 內嘅先后次序一致。 */
export function fsdOpa(): number {
  return sFsdOpa;
}
let sFsdFadeTs = 0; // s_fsd_fade_ts（L3845）
let sLastShowFsd = false; // s_last_show_fsd（L3823）
let sFsdExitPending = false; // §122 s_fsd_exit_pending：±5° 退場 3 秒倒數緊
let sFsdExitT0 = 0; // §122 s_fsd_exit_t0：倒數起點
let sLastFsdR = false; // s_last_fsd_r（L3824）
let sLastFsdAngle = 9999; // s_last_fsd_angle（L3825；儲存係診斷口徑，唔影響繪製）
let sFsdIsR = false; // s_fsd_is_r（L654）
let sFsdMinUpdateMs = FSD_MIN_UPDATE_MS_BASE; // s_fsd_min_update_ms（L692）
let sFsdLastUpdMs = 0; // s_fsd_last_upd_ms（L668 檔層；0 = 尚未重算過）
let sFsdFramePrevMs = 0; // s_fsd_frame_prev_ms（L3900）
let sFsdCalmFrames = 0; // s_fsd_calm_frames（L3901）
let sFsdDeferRuns = 0; // s_fsd_defer_runs（L3902）
let sFsdAnimAngle = 0.0; // s_fsd_anim_angle（L3959）幾何跟插值角，唔跟量化級距
let sFsdAnimValid = false; // s_fsd_anim_valid（L3960）

interface FsdPt {
  x: number;
  y: number;
}
// s_fsd_pts_c/l/r（L647-649）、s_fsd_cross_pts（L650）、s_fsd_arrow（L656-657）
const fsdPtsC: FsdPt[] = Array.from({ length: FSD_SAMPLES + 1 }, () => ({ x: 0, y: 0 }));
const fsdPtsL: FsdPt[] = Array.from({ length: FSD_SAMPLES + 1 }, () => ({ x: 0, y: 0 }));
const fsdPtsR: FsdPt[] = Array.from({ length: FSD_SAMPLES + 1 }, () => ({ x: 0, y: 0 }));
const fsdCross: [FsdPt, FsdPt][] = Array.from({ length: 5 }, () => [
  { x: 0, y: 0 },
  { x: 0, y: 0 },
]);
let fsdArrow: [FsdPt, FsdPt, FsdPt] = [
  { x: 0, y: 0 },
  { x: 0, y: 0 },
  { x: 0, y: 0 },
];
let fsdArrowValid = false; // s_fsd_arrow_valid（L656）

// ---- s_speed_roll 本地等價物（defer 啟發式 L3978-3980 要讀 shown()）----
// 語義逐行照 NaviRoll.cpp L24-95；初始化參數 init(200,24,1) = NaviUI.cpp L4393。
// 靜態儲存物件喺 C++ 會零初始化（NaviRoll.cpp 構造前 shown=0/resync=false）⇒ 照跟。
const fsdRoll = {
  max: 200, // m_max（NaviRoll.cpp L25；200>0 ⇒ 用 200）
  delayMs: 24, // m_delay_ms（L26）
  step: 1, // m_step（L27）
  shown: 0, // m_shown（靜態零初始化）
  lastMs: 0, // m_last_ms（靜態零初始化）
  resync: false, // m_resync（靜態零初始化；init() 先置 true）
  inited: false, // s_speed_roll_init（NaviUI.cpp L4392）
};
let sRollGearSeenD = false; // s_last_gear_in_speed_box（只喺 D 分支寫 'D'）
// ⇒ gear_just_switched 實際淨係「第一趟入 D」先 true（L4376-4377 照抄呢個口徑）。

/** NaviRoll::update（NaviRoll.cpp L39-95）：固定步進＋固定時距，一次補足步數唔漂拍。 */
function fsdRollUpdate(target: number, now: number): void {
  const r = fsdRoll;
  if (target < 0 || target > r.max) {
    // L44-52 離群值守衛：直接對齊＋下次都直接對齊（唔畀毒化）
    r.shown = target; // L46
    r.lastMs = now; // L50
    r.resync = true; // L51
    return;
  }
  if (r.resync) {
    // L56-64 對齊幀：首次／離群後／呼叫端 resync()
    r.resync = false; // L57
    r.lastMs = now; // L59
    r.shown = target; // L61
    return;
  }
  if (r.shown === target) return; // L70 已收斂
  if (now - r.lastMs < r.delayMs) return; // L73 節流：未到時距
  const gap = Math.abs(r.shown - target); // L80
  let steps = Math.floor((now - r.lastMs) / r.delayMs); // L81
  if (steps > gap) steps = gap; // L82 唔補過頭
  r.lastMs += steps * r.delayMs; // L83 += 而唔係 =，先唔會漂拍
  r.shown = r.shown < target
    ? Math.min(r.shown + r.step * steps, target) // L86-88 朝目標，唔越過
    : Math.max(r.shown - r.step * steps, target); // L90-92
}

/** NaviRoll::jumpTo（NaviRoll.cpp L32-37）。 */
function fsdRollJumpTo(v: number): void {
  fsdRoll.shown = v; // L33
  fsdRoll.resync = true; // L36 已對齊，唔再多滾
}

/**
 * 韌體 update() 入面 D/N 檔視圖段（L4352 起／N 支 L4493）行喺 FSD 段之後 ——
 * 所以本幀 defer 檢查讀到嘅係「上一拍」嘅 shown()（renderFsd 內先檢查、後維護）。
 */
function maintainSpeedRoll(m: PanelModel, now: number): void {
  if (m.gear === "D") {
    if (!fsdRoll.inited) {
      // L4392-4394：init(200,24,1)；構造常量已照上方設定，呢度只打 init 旗
      fsdRoll.inited = true;
    }
    const gearJustSwitched = !sRollGearSeenD; // L4376（static 只寫 'D' ⇒ 實際只第一趟 true）
    sRollGearSeenD = true; // L4377
    // §173（用家「HOLD 介面全面取消」）：撤掉呢度嘅 HOLD 分支。根據＝固件全檔得一粒
    //  `s_was_hold`（喺 drive 層），已連成條顯示分支刪清 ⇒ 本檔嗰條「L4391/L4392」係
    //  **鏡像自己發明**、固件從來冇對應物嘅狀態；HOLD 現在照行數字路徑。
    const eff = m.speed; // effective_speed = car.speed（內部恆 km/h）
    if (gearJustSwitched) {
      fsdRollJumpTo(eff);
    } else if (Math.abs(eff - fsdRoll.shown) > 6) {
      fsdRollJumpTo(eff); // 差 >6 直跳（持續加速唔使逐格滾）
    } else {
      fsdRollUpdate(eff, now); // ±6 以內先滾
    }
  } else if (m.gear === "N") {
    fsdRoll.resync = true; // L4493 N 檔顯示 "N" ⇒ 返 D 直接對齊，唔從舊時速滾過嚟
  }
  // R/P：韌體冇掂 s_speed_roll（R 用 s_r_dist_label 直出）⇒ 唔郁
}

// ======================== updateFsdGeometry（L1276-1437） ========================
/** C roundf/lroundf 等價：half away from zero（Math.round 係 half up，負半值會差 1px）。 */
function roundAway(x: number): number {
  return x < 0 ? -Math.round(-x) : Math.round(x);
}

/** 幾何重算（韌體只在 L3984 條件成立時先叫；點位照抄，存入模組頂層陣列）。 */
function updateFsdGeometry(steeringAngleDeg: number, isR: boolean): void {
  let angle = steeringAngleDeg; // L1280
  if (angle < -FSD_STEER_CEIL_DEG) angle = -FSD_STEER_CEIL_DEG; // L1499（§138：衛生閘改 360，斜率唔郁）
  if (angle > FSD_STEER_CEIL_DEG) angle = FSD_STEER_CEIL_DEG; // L1500

  const maxHeadingRad = (FSD_MAX_HEADING_DEG * FSD_PI) / 180.0; // L1510
  const K = (angle / FSD_PRACTICAL_LOCK_DEG) * maxHeadingRad; // L1512 斜率 55°/260°（§138：360° 處得 76.2°，唔再見頂）

  for (let i = 0; i <= FSD_SAMPLES; i++) {
    // L1293-1325
    const t = i / FSD_SAMPLES; // L1294
    let cx: number;
    let cy: number;
    let nx: number;
    let ny: number;
    if (Math.abs(K) < FSD_K_STRAIGHT_EPS) {
      // L1297-1301 直行：貼中行車軸
      cx = FSD_X_CENTER; // L1298
      cy = isR ? FSD_Y_TOP + t * FSD_HEIGHT : FSD_Y_BOTTOM - t * FSD_HEIGHT; // L1299
      nx = -1.0; // L1300
      ny = 0.0; // L1301
    } else {
      // L1302-1317 圓弧軌跡：dx/dy 係弧長參數化（t = 弧長比例）
      const dx = ((1.0 - Math.cos(K * t)) / K) * FSD_HEIGHT; // L1303
      const dy = (Math.sin(K * t) / K) * FSD_HEIGHT; // L1304
      cx = FSD_X_CENTER + dx; // L1305
      cy = isR ? FSD_Y_TOP + dy : FSD_Y_BOTTOM - dy; // L1306（R 檔由頂向下）
      const tx = Math.sin(K * t); // L1308
      const ty = isR ? Math.cos(K * t) : -Math.cos(K * t); // L1309
      if (isR) {
        nx = -ty; // L1311
        ny = tx; // L1312
      } else {
        nx = ty; // L1314
        ny = -tx; // L1315
      }
    }
    fsdPtsC[i].x = roundAway(cx); // L1319
    fsdPtsC[i].y = roundAway(cy); // L1320
    fsdPtsL[i].x = roundAway(cx + FSD_HALF_W * nx); // L1321
    fsdPtsL[i].y = roundAway(cy + FSD_HALF_W * ny); // L1322
    fsdPtsR[i].x = roundAway(cx - FSD_HALF_W * nx); // L1323
    fsdPtsR[i].y = roundAway(cy - FSD_HALF_W * ny); // L1324
  }

  // 5 道橫向距離標尺（L1327-1335）
  const cIdx = isR ? CROSS_IDX_R : CROSS_IDX_D; // L1330
  for (let k = 0; k < 5; k++) {
    const idx = cIdx[k]; // L1332
    fsdCross[k][0].x = fsdPtsL[idx].x; // L1333（lv_point_t 值複製）
    fsdCross[k][0].y = fsdPtsL[idx].y;
    fsdCross[k][1].x = fsdPtsR[idx].x; // L1334
    fsdCross[k][1].y = fsdPtsR[idx].y;
  }

  // 尾部方向箭嘴（§153）：沿中心線**連續**回溯（每格細分 FSD_ARROW_SUBSTEPS 子格），
  //  取第一個三點全返入 r≤226 嘅位置 ⇒ 回溯量係舵角嘅連續函數，唔再整格跳動。
  fsdArrowValid = false;
  const arrowR2 = FSD_ARROW_R_LIMIT * FSD_ARROW_R_LIMIT; // 平方比較（同固件口徑）
  outer: for (let idx = FSD_SAMPLES; idx >= FSD_ARROW_MIN_IDX; idx--) {
    let ux = fsdPtsC[idx].x - fsdPtsC[idx - 1].x;
    let uy = fsdPtsC[idx].y - fsdPtsC[idx - 1].y;
    let ulen = Math.sqrt(ux * ux + uy * uy);
    if (ulen < FSD_ARROW_ULEN_EPS) {
      // 兩點重合 ⇒ 退回行車軸向
      ux = 0.0;
      uy = isR ? 1.0 : -1.0;
      ulen = 1.0;
    }
    ux /= ulen;
    uy /= ulen; // u = 行車方向（由近端指向外）
    const vx = -uy;
    const vy = ux; // v = 橫向
    for (let st = 0; st < FSD_ARROW_SUBSTEPS; st++) {
      if (idx === FSD_ARROW_MIN_IDX && st > 0) break outer; // 下限格只取 c[3] 本身
      const f = st / FSD_ARROW_SUBSTEPS;
      const ancx = fsdPtsC[idx].x + (fsdPtsC[idx - 1].x - fsdPtsC[idx].x) * f;
      const ancy = fsdPtsC[idx].y + (fsdPtsC[idx - 1].y - fsdPtsC[idx].y) * f;
      const tipx = ancx - ux * FSD_ARROW_TIP_INSET;
      const tipy = ancy - uy * FSD_ARROW_TIP_INSET;
      const cand: [FsdPt, FsdPt, FsdPt] = [
        { x: roundAway(tipx), y: roundAway(tipy) },
        {
          x: roundAway(tipx - ux * FSD_ARROW_BACK + vx * FSD_ARROW_SPREAD),
          y: roundAway(tipy - uy * FSD_ARROW_BACK + vy * FSD_ARROW_SPREAD),
        },
        {
          x: roundAway(tipx - ux * FSD_ARROW_BACK - vx * FSD_ARROW_SPREAD),
          y: roundAway(tipy - uy * FSD_ARROW_BACK - vy * FSD_ARROW_SPREAD),
        },
      ];
      let fits = true;
      for (let p = 0; p < 3; p++) {
        const ddx = cand[p].x - 233.0;
        const ddy = cand[p].y - 233.0;
        if (ddx * ddx + ddy * ddy > arrowR2) {
          fits = false;
          break;
        }
      }
      if (!fits) continue;
      fsdArrow = cand;
      fsdArrowValid = true;
      break outer;
    }
  }
}

// ======================== fsd_carpet_draw_cb（L1051-1197） ========================
/** LVGL opa 等比縮放（L1063-1067）：(base×s_fsd_opa + 127) / 255（整數除法向下）。 */
function scaleOpa(base: number, fsdOpa: number): number {
  return Math.min(255, Math.floor((base * fsdOpa + 127) / 255));
}

/** 段間線性遞淡（L1124-1126）：near − ⌊(near−far)×i / 19⌋（uint32 整數運算照抄）。 */
function segOpa(near: number, far: number, i: number): number {
  return near - Math.floor(((near - far) * i) / (FSD_SAMPLES - 1));
}

/** 主繪製：quad 底帶 → 兩側邊線 →（中心線唔畫，L1138-1142）→ 5 道標尺 → 尾端箭嘴。 */
function drawFsdCarpet(ctx: CanvasRenderingContext2D): void {
  if (sFsdOpa === 0) return; // L1054 全域淡入淡出閘門：opa 0 直接唔畫
  const isR = sFsdIsR;
  const opaNear = isR ? FSD_CARPET_OPA_R : FSD_CARPET_OPA_D; // L1077
  const opaFar = Math.floor((opaNear * FSD_FAR_PCT) / 100); // L1078（=近端×50%）
  const carpetCol = isR ? CARPET_R : CARPET_D; // L1079-1080
  const edgeFar = Math.floor((FSD_EDGE_OPA_NEAR * FSD_FAR_PCT) / 100); // L1123（=117）
  const crossFar = Math.floor((FSD_CROSS_OPA_NEAR * FSD_FAR_PCT) / 100); // L1168（=120）

  // 1. 半透明多邊形光毯（L1097-1107）：20 個逐段凸梯形，每段獨立 opa。
  //    canvas 支援非凸，但每段 opa 由 i 線性插值 ⇒ 照逐段 fill 先做到同款遞淡。
  ctx.fillStyle = carpetCol;
  for (let i = 0; i < FSD_SAMPLES; i++) {
    const base =
      opaNear - Math.floor(((opaNear - opaFar) * i) / (FSD_SAMPLES - 1)); // L1104-1105
    ctx.globalAlpha = scaleOpa(base, sFsdOpa) / 255;
    ctx.beginPath();
    ctx.moveTo(fsdPtsL[i].x, fsdPtsL[i].y); // quad[0]
    ctx.lineTo(fsdPtsR[i].x, fsdPtsR[i].y); // quad[1]
    ctx.lineTo(fsdPtsR[i + 1].x, fsdPtsR[i + 1].y); // quad[2]
    ctx.lineTo(fsdPtsL[i + 1].x, fsdPtsL[i + 1].y); // quad[3]
    ctx.closePath();
    ctx.fill();
  }

  // 2. 兩側霓虹外邊緣線（L1128-1132）：寬 3、圓端帽、逐段跟同一條遞淡曲線
  ctx.strokeStyle = isR ? EDGE_R : EDGE_D; // L1119
  ctx.lineWidth = FSD_EDGE_W; // L1116
  ctx.lineCap = "round"; // L1117-1118
  ctx.lineJoin = "round";
  for (let i = 0; i < FSD_SAMPLES; i++) {
    ctx.globalAlpha = scaleOpa(segOpa(FSD_EDGE_OPA_NEAR, edgeFar, i), sFsdOpa) / 255;
    ctx.beginPath();
    ctx.moveTo(fsdPtsL[i].x, fsdPtsL[i].y);
    ctx.lineTo(fsdPtsL[i + 1].x, fsdPtsL[i + 1].y);
    ctx.stroke();
    ctx.beginPath();
    ctx.moveTo(fsdPtsR[i].x, fsdPtsR[i].y);
    ctx.lineTo(fsdPtsR[i + 1].x, fsdPtsR[i + 1].y);
    ctx.stroke();
  }

  // 3. 中心引導線：唔畫（L1138-1142 明文明言冇 lv_draw_line 呼叫）

  // 4. 5 道橫向距離標尺（L1164-1171）：寬 2（k<3）否則 1、圓端帽、跟行車方向遞淡
  ctx.lineCap = "round"; // L1161-1162
  for (let k = 0; k < 5; k++) {
    ctx.lineWidth = k < 3 ? 2 : 1; // L1165
    ctx.strokeStyle = isR ? CROSS_R[k] : CROSS_D[k]; // L1166
    const idx = Math.floor((k * (FSD_SAMPLES - 1)) / 4); // L1169（uint 整除：0/4/9/14/19）
    ctx.globalAlpha =
      scaleOpa(segOpa(FSD_CROSS_OPA_NEAR, crossFar, idx), sFsdOpa) / 255; // L1168
    ctx.beginPath();
    ctx.moveTo(fsdCross[k][0].x, fsdCross[k][0].y);
    ctx.lineTo(fsdCross[k][1].x, fsdCross[k][1].y);
    ctx.stroke();
  }

  // 5. 尾端 V 形箭嘴（L1185-1196）：寬 6、圓端帽、單層加大（錨點幾何已喺上面預算）
  if (fsdArrowValid) {
    // L1185
    ctx.strokeStyle = isR ? ARROW_R : ARROW_D; // L1191-1192
    ctx.lineWidth = FSD_ARROW_W; // L1188
    ctx.lineCap = "round"; // L1189-1190
    ctx.globalAlpha = scaleOpa(FSD_ARROW_OPA, sFsdOpa) / 255; // L1193
    ctx.beginPath();
    ctx.moveTo(fsdArrow[1].x, fsdArrow[1].y);
    ctx.lineTo(fsdArrow[0].x, fsdArrow[0].y); // 左翼→頂
    ctx.stroke();
    ctx.beginPath();
    ctx.moveTo(fsdArrow[2].x, fsdArrow[2].y);
    ctx.lineTo(fsdArrow[0].x, fsdArrow[0].y); // 右翼→頂
    ctx.stroke();
  }
  ctx.globalAlpha = 1; // 還原，免影響後續齒輪徽章等圖層
}

// ======================== 主入口（L3820-4015 嘅 canvas 版） ========================
export function renderFsd(ctx: CanvasRenderingContext2D, s: SimCtx): void {
  const m = s.model;
  const now = s.now;

  // —— 觸發閘（邊緣檢測照源碼；§122 修訂：±5° 顯示閘＋退場 3 秒窗口、窗口內跟舵唔凍）——
  const rawAngle = Math.trunc(m.steeringDeg); // (int)car.steeringAngle（steeringDeg 已係 1°/tic 整數）
  // §132：插值目標空間要同幾何空間同寬 ⇒ clamp 喺**插值之前**（唔准淨係喺
  // updateFsdGeometry 內收，否則超程嘅 anim 余量會令回舵頭 1–2 幀冇幾何變化）。
  // §138：呢度同 updateFsdGeometry 一齊由 260 改做 FSD_STEER_CEIL_DEG（360）——只改一邊
  //  就違反「同寬」規則，死區會由幾何側搬去回舵側。
  //  ⚠ 顯示閘照食原始 rawAngle（韌體都係：閘喺 clamp 之前），唔准收 m.steeringDeg。
  const fsdTargetAngle = Math.max(
    -FSD_STEER_CEIL_DEG,
    Math.min(FSD_STEER_CEIL_DEG, rawAngle),
  ); // §138 韌體對應：update() 內 raw_angle 嗰兩行 clamp（L4582-4583）
  const fsdShowRaw =
    m.gear === "R" || // R 檔常駐
    (m.gear === "D" && // D 檔 ≤25 km/h ＋ |舵角|>3°
      m.speed <= FSD_GEAR_SPEED_GATE_KMH &&
      Math.abs(rawAngle) > FSD_SHOW_DEADBAND_DEG);
  let showFsd: boolean;
  if (fsdShowRaw) {
    showFsd = true;
    sFsdExitPending = false; // 又跨出 ±5° ⇒ 取消倒數
  } else if (
    m.gear === "D" &&
    m.speed <= FSD_GEAR_SPEED_GATE_KMH &&
    (sFsdOpa !== 0 || sLastShowFsd)
  ) {
    // 唯一令 show_raw 翻 false 嘅係舵角退返 ±5°（且而家仲顯示緊／上次幀顯示緊）
    if (!sFsdExitPending) {
      sFsdExitPending = true;
      sFsdExitT0 = now;
    }
    showFsd = now - sFsdExitT0 < FSD_EXIT_HOLD_MS;
    if (!showFsd) sFsdExitPending = false; // 倒數完結 ⇒ 真・退場
  } else {
    showFsd = false;
    sFsdExitPending = false; // 轉檔／加速跨 25 ⇒ 即刻收，唔好拖
  }

  // —— P2 淡入淡出（L3838-3866；淡出即刻歸零 L3854-3858）——
  const fsdTarget = showFsd ? FSD_OPA_FULL : 0; // L3838
  if (fsdTarget === 0) {
    // L3854-3858：淡出改為即刻歸零（光毯係薄霧，硬切乾淨）
    if (sFsdOpa !== 0) {
      sFsdOpa = 0; // L3856
      sFsdFadeTs = now; // L3857
    }
  } else if (sFsdOpa !== fsdTarget && now - sFsdFadeTs >= FSD_FADE_STEP_MS) {
    // L3859 淡入：60 ms/步
    sFsdFadeTs = now; // L3860
    if (sFsdOpa < fsdTarget) {
      sFsdOpa = Math.min(sFsdOpa + FSD_FADE_STEP_OPA, fsdTarget); // L3861-3862
    } else {
      // L3863-3864：target 只係 255 ⇒ 實際去唔到呢支（死分支，照抄保真）
      sFsdOpa =
        sFsdOpa < FSD_FADE_STEP_OPA || sFsdOpa - FSD_FADE_STEP_OPA < fsdTarget
          ? fsdTarget
          : sFsdOpa - FSD_FADE_STEP_OPA;
    }
  }

  if (showFsd) {
    // L3868
    const curR = m.gear === "R"; // L3869
    // —— 自適應節拍（L3900-3941）——
    const gapMs = now - sFsdFramePrevMs; // L3904
    const freshEntry = sFsdFramePrevMs === 0 || !sLastShowFsd; // L3905
    sFsdFramePrevMs = now; // L3906
    if (freshEntry) {
      // L3907-3913 新進入：退避狀態清返基數（唔帶落今段）
      sFsdMinUpdateMs = FSD_MIN_UPDATE_MS_BASE; // L3911
      sFsdCalmFrames = 0; // L3912
      sFsdDeferRuns = 0; // L3913
    } else if (gapMs >= FSD_BACKOFF_GAP_MS) {
      // L3914-3932 渲染鏈塞死 ⇒ 退避（>500 一次退兩級）
      if (sFsdMinUpdateMs < FSD_MIN_UPDATE_MS_MAX) {
        // L3928
        sFsdMinUpdateMs *= gapMs > FSD_BACKOFF_GAP_X4_MS ? 4 : 2; // L3929
        if (sFsdMinUpdateMs > FSD_MIN_UPDATE_MS_MAX) sFsdMinUpdateMs = FSD_MIN_UPDATE_MS_MAX; // L3930
      }
      sFsdCalmFrames = 0; // L3932
    } else {
      sFsdCalmFrames += 1; // L3933 ++
      if (sFsdCalmFrames >= FSD_CALM_FRAMES) {
        // L3933
        sFsdCalmFrames = 0; // L3938
        if (sFsdMinUpdateMs > FSD_MIN_UPDATE_MS_BASE) {
          sFsdMinUpdateMs = Math.floor(sFsdMinUpdateMs / 2); // L3939 ÷2 還原
        }
      }
    }
    const minUpdateMs = sFsdMinUpdateMs; // L3941
    // —— 插值角（L3959-3999）——
    // §132／§138：目標食 fsdTargetAngle（±FSD_STEER_CEIL_DEG＝360 clamp 後），唔食 rawAngle ⇒ 同幾何空間同寬。
    if (!sFsdAnimValid || freshEntry) {
      sFsdAnimAngle = fsdTargetAngle; // L3962 新進入直接對齊，由零開始追
      sFsdAnimValid = true; // L3963
    }
    const delta = fsdTargetAngle - sFsdAnimAngle; // L3965
    const angleMoved = Math.abs(delta) >= FSD_ANGLE_DEADBAND_DEG; // L3966
    const rateOk = now - sFsdLastUpdMs >= minUpdateMs; // L3967
    const effSpeed = m.unitIsMph ? Math.round(m.speed * 0.621371) : m.speed; // L3978（(int)roundf；正數 ⇒ Math.round 同款）
    // §173：固件 `digit_will_move` 已冇 `!car.isHold` 嗰格（HOLD 顯示整體退場）⇒ 鏡跟手，
    //  唔准喺呢度保留一份「HOLD 時唔讓幀」嘅第二判據。
    const digitWillMove =
      m.gear === "D" && effSpeed !== fsdRoll.shown;
    const deferFsd =
      !freshEntry && // L3981
      digitWillMove &&
      gapMs >= FSD_DEFER_GAP_MS && // L3982
      sFsdDeferRuns < FSD_DEFER_RUNS_MAX && // L3982
      Math.abs(delta) <= FSD_DEFER_EXEMPT_DEG; // §123D 大舵角豁免讓幀
    if (deferFsd) sFsdDeferRuns += 1;
    else sFsdDeferRuns = 0; // L3983
    if (
      !sLastShowFsd || // L3984 第一帧（进入沿）必重算
      curR !== sLastFsdR || // L3984 R/D 切換必重算
      (angleMoved && rateOk && !deferFsd) // L3984 真郁＋夠鐘＋唔使讓
    ) {
      sLastFsdR = curR; // L3985
      const absD = Math.abs(delta); // L3988
      // §130：≤6° snap；>6° max(5°, |Δ|×0.65)（舊 §123B ≤25°×0.6／>25°×0.8）
      const step =
        absD <= FSD_STEP_SNAP_DEG
          ? absD
          : Math.max(FSD_STEP_CATCH_MIN_DEG, absD * FSD_STEP_CATCH_GAIN);
      sFsdAnimAngle += delta >= 0.0 ? step : -step; // L3991
      sLastFsdAngle = roundAway(sFsdAnimAngle); // L3992-3994（量化後角度；診斷口徑）
      sFsdIsR = curR; // L3995
      sFsdLastUpdMs = now; // L3996
      updateFsdGeometry(sFsdAnimAngle, sFsdIsR); // L3997 幾何跟插值角
    }
    sLastShowFsd = true; // L4000
    // L4001-4002 navi_show(s_fsd_carpet)：canvas 版冇隱藏旗標要做
  } else {
    sLastShowFsd = false; // L4004
  }
  // L4007-4015 invalidate／髒矩形聯集：純韌體效能邏輯，canvas 逐幀全畫 ⇒ 唔使做

  // —— 車速滾輪維護（韌體 D/N 視圖段行喺 FSD 段之後 ⇒ 本幀 defer 讀上一拍狀態）——
  maintainSpeedRoll(m, now);

  drawFsdCarpet(ctx); // fsd_carpet_draw_cb（L1051-1197）
}
