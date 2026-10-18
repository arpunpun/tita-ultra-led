# G-Force 粒子流（CyberStarfield）原理／代碼／設計 — 交俾外部 AI 分析版

> 本文件係**自包含**技術簡述：冇 repo 都得分析。代碼節錄自 2026-10-19 工作樹
> （HEAD `8a23b90`＝§156 **連續丝長 streak_f**＋**彗星三段**＋**橫向甩尾** ＋§157 **城市反應加強**：τ_LON 180→90、正 G 項改折線），行號以本檔標明者為準。
> §156 係对外部 AI 四條提案嘅**審核結果**：提案二／三採納（三連同憑證修正），提案一／四否決（原因見 §9）。
> §157 係對**用家本人**判詞（「反應可以再加強」「城市中 0–60 都會緩速」）嘅回應：改嘅係斜率嘅**工作點**，唔係新增任何來源／結構（見 §3.6／§6／§9）。
> 模組：`src/CyberStarfield.h`／`.cpp`；接線：`src/main.cpp`、`src/NaviUI.cpp`。
> 編譯閘：`HUD_CYBERSTAR`（**預設 0 ⇒ 出貨映像零 footprint**）；枱架 env：`-cs`、`-cs-rdiag`。

---

## 0. 一句定義 ＋ 你要遵守嘅硬約束

**定義**：Tesla HUD（466×466 圓形 AMOLED）D 檔全螢幕背景星場。粒子由消失點徑向飛出，
車速決定輻射速度同拉絲長度，**總線真值 G**（raw76 `accelLongitudinal`/`accelLateral`）決定
①縱向拉絲加長／收回 ②消失點偏移 ③色彩（加速青 → 煞車琥珀→紅）。

**硬約束（違反任何一條，提案直接作廢，唔使分析）**：
1. 唔准改 LVGL 源碼（本倉鐵律）。
2. 每幀迴圈內唔准出現 float／`sin`／`cos`／`sqrt`／浮點除法；全程 Q8.8 定點＋整數除法。
3. 唔准 `malloc`／動態容器；池係 `DRAM_ATTR` 靜態編譯期常數。
4. 距離判定一律**平方比較**（`dx*dx+dy*dy` vs `R²`）。
5. 一切直寫推送 **X 必須 0..465 全寬，只准 Y 收窄**（§106g／§106h 實證：partial-X 窗口喺
   CO5300 會產生黑凹口）。
6. 唔准為本模組另開第二條推送路（必復用同一對 `hudRingFb`／`hudRingPushRect`）。
7. 唔准喺模組內砌第二份物理／第二份 cache 寫回口徑（判據只准有一份）。
8. 任何性能／視覺結論必須附**可量測判詞**（串口行 ＋ 對照 env），唔准「目測應該冇事」。

---

## 1. 點解要呢個架構（本倉用實證換嚟嘅前提）

| 事實 | 數值／出處 |
|---|---|
| 面板 | CO5300 466×466 RGB565 圓屏，QSPI 4-line @80 MHz |
| LVGL | 8.3.11，`full_refresh=1` ⇒ **任何一次 invalidate = 整屏 466×466 重組＋推送** |
| 整屏幀成本 | 實測 111–136 ms/幀（≈7–9 fps），§134／§140 枱架實測 |
| 推送模型 | ≈0.06 ms/行（§131），全屏 466 行 ≈ 28 ms 純匯流排 |
| 物件路之死 | 「1 粒全屏物件＋DRAW_MAIN 回調」每幀 invalidate 全屏 ⇒ ~116 ms/幀（§106/§122 充電環舊路徑死因）|
| 每粒子一物件 | 撐爆物件樹＋排版 ⇒ 直接否決 |

⇒ 本模組採**複寫路徑（fb 直寫）**：
- 有幀上屏時：搭 LVGL flush 順風車，喺 `flush_cb` 嘅「行距 466 切片」上直接改像素（零額外推送）；
- 冇幀上屏（閒置幀）時：`present()` 自己用環直寫 API 推一條全寬 Y 帶（33 ms 節流）。

**前景安全雙閘＋自擦除閉環**（誰先誰後都有意義，三條都要守）：
- ① 環帶閘：投影後 `r² < 20²` 或 `r² > 226²` 唔寫（中央只留極小死區防輻射中心過曝）；
- ② 黑像素先寫：目標 `*px != 0` ⇒ 跳過。AMOLED 背景恆黑，前景任何墨落筆後必非黑 ⇒
  呢條先係「粒子永遠喺最底」嘅**真正載體**（讀取＋條件寫入，唔係 alpha RMW）；
- ③ §152 self-erase：`hudRingFb()` 返回嘅 shadow 係**持久鏡像**（LVGL 只重繪髒區），
  舊星像素冇人清，而②又令新星畫唔過舊星頭上 ⇒ 呢個就係「條碼堆積」根因。
  每幀繪畫前先把「上幀**實際寫入**嘅線」逐像素擦回 0（§156 三段 ⇒ 條件 `*px == pcol_head|body|tail`
  精確匹配，見 §4.3）；
  推送帶＝「待擦 ∪ 待畫」聯集；退 D 檔（`level→0`）照推一次把殘影擦清。

---

## 2. 訊號來源與刻度（含懸案）

### 2.1 來源鏈
```
raw76 車況幀  →  src/Raw76Codec.cpp:131-132  X(accelLongitudinal, 432, 8, true)
                                          X(accelLateral,      440, 8, true)
                →  Raw76Codec.cpp:264-265  snap.accelLongitudinal = int8_t(vdfGetS(frame, F_accelLongitudinal));
                                           snap.accelLateral      = int8_t(vdfGetS(frame, F_accelLateral));
                →  Raw76Codec.cpp:443-444  car.accelLongitudinal = s.accelLongitudinal; ...
                →  NaviUI.cpp:4989         CyberStarfield::updateTelemetry((uint16_t)car.speed, (uint8_t)car.gear,
                                                now, car.accelLongitudinal, car.accelLateral);
```
兩欄係 **int8 tic**（±127）。§149 之前模組曾用 Δv/Δt 同 `v²·tanδ/L` 推算 ⇒ 已成條刪除，
本模組**冇自己嘅第二份物理**。

### 2.2 刻度（÷30 ≈ G）
```c
// CyberStarfield.h:112-114
#define CS_ACCEL_NUM_Q8 128           // raw·128/15 ≡ raw/30 G
#define CS_ACCEL_DEN    15
#define CS_G_CEIL_Q8       768      // ±3.0G 鉗位（raw ±127 ⇒ 理論 ±4.2G）
```
```cpp
// CyberStarfield.cpp:174-177
const int32_t lon_target_q8 = cs_clampi(((int32_t)accel_lon * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                        -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
const int32_t lat_raw_q8    = cs_clampi(((int32_t)accel_lat * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                        -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
```
**刻度依據只有 2026-10-10 一日實車單樣本**（`Raw76Codec.cpp:266-268` 原註）：
> 縱向在加速/動能回收時約在 +25 ~ −19 之間跳動；橫向過彎時約在 ±17 之間跳動。
> 可除以常數 30 來模擬 0.X G（例如 +25/30 ≈ +0.83G 加速）。

⇒ 常用換算（`g_q8 = raw·256/30`）：

| raw tic | G | g_q8 | 用處（§156：`sf`＝丝長係數，見 §3.6）|
|---|---|---|---|
| 0 | 0 | 0 | 40 km/h 巡航 ⇒ `sf = v_q8>>6 = 44`（`v_q8=2844`）|
| +12 | 0.40 | 102 | `sf += (102·120)>>8 = 47` ⇒ 91（**連續**爬升，唔再跨檔爆）|
| +25 | ≈0.83 | 213 | 倉內「日常加速」參考值 ⇒ `sf += 99` ⇒ 143 |
| +38 | ≈1.25 | 324 | 地板油 ⇒ `sf += 152` ⇒ 196（`CS_STREAK_F_MAX=200` ⇒ raw ≈+39 飽和）|
| −19 | ≈−0.63 | −162 | 動能回收／煞車常見值 |
| ±17 | ≈±0.57 | ±145 | 橫向彎道常見值 |
| ±127 | ≈±4.2 | ±768（鉗位）| 訊號衛生上限 |

### 2.3 速度／檔位
- `car.speed` 單位係 **km/h**（`src/TeslaSerial.h:157`）。
- `car.gear` 係字元 `'D'/'P'/'R'/'N'`；firmware 檔位仲裁：raw code 4 ⇒ `'D'`（`TeslaSerial.cpp:639`），
  而 **raw P 但 speed>0 ⇒ 修正成 `'D'`**（basis `OVR-SPEED`，`:645`），`HOLD` 時亦 ⇒ `'D'`（`:646`）。
- 本模組入場條件只有一句：`want_on = (gear == 'D')` ⇒ HOLD／低速蠕行都會入場（呢條係用家拍板，唔係 bug）。

---

## 3. 每幀管線（`updateTelemetry`，全代碼逐段）

呼叫點：**全倉唯一**一处（`NaviUI.cpp:4989`，`NaviUI::update()` 段尾，同 G 球舊段同一個 tick），
之後即刻 `CyberStarfield::present(now)`（`:4991`）。本函數**只推幾何，唔碰 framebuffer**。

### 3.1 dt ＋幀號
```cpp
// CyberStarfield.cpp:141-144
uint32_t dt = (s_last_now_ms == 0) ? 16u : (uint32_t)(now_ms - s_last_now_ms);
s_last_now_ms = now_ms;
s_frame_id++;                          // §152：self-erase 判「同幀唔准重擦」
dt = cs_clampi((int)dt, 8, 250);       // 幀距鉗位
```

### 3.2 淡入／淡出（唔准 alpha 混合 ⇒ LUT 上限逐級收）
```cpp
// CyberStarfield.cpp:147-170
const bool want_on = (gear == 'D');
if (want_on) { if (s_level < CS_LEVELS) { static uint32_t acc = 0; acc += dt;
            while (acc >= 1000u / CS_FADE_STEP_PER_S && s_level < CS_LEVELS) {
                acc -= 1000u / CS_FADE_STEP_PER_S; s_level++; } } }
else if (s_level > 0) { static uint32_t acc_off = 0; acc_off += dt;
            while (acc_off >= 1000u / CS_FADE_STEP_PER_S && s_level > 0) {
                acc_off -= 1000u / CS_FADE_STEP_PER_S; s_level--; }
            if (s_level == 0) { s_g_lon_q8 = 0; s_g_lat_q8 = 0; s_brake_hold_until = 0; } }
if (s_level == 0) return;              // 完全退場唔算物理（省電）
```
`CS_LEVELS 16`、`CS_FADE_STEP_PER_S 8` ⇒ 入／退場各 ≈2 s。累計用 dt 而唔靠幀數 ⇒
幀率浮動唔會改淡入速度。

### 3.3 EMA 跟隨（＋§151 微步補償）
```cpp
// CyberStarfield.cpp:183-195
const int32_t a_lon = (256 * (int32_t)dt) / ((int32_t)dt + CS_TAU_LON_MS);   // §157：τ=90 ms
int32_t step = ((lon_target_q8 - s_g_lon_q8) * a_lon) >> 8;
if (step == 0 && lon_target_q8 != s_g_lon_q8) step = (lon_target_q8 > s_g_lon_q8) ? 1 : -1;
s_g_lon_q8 += step;
const int32_t a_lat = (256 * (int32_t)dt) / ((int32_t)dt + CS_TAU_LAT_MS);   // τ=90 ms
step = ((lat_raw_q8 - s_g_lat_q8) * a_lat) >> 8;
if (step == 0 && lat_raw_q8 != s_g_lat_q8) step = (lat_raw_q8 > s_g_lat_q8) ? 1 : -1;
s_g_lat_q8 += step;
```
- 縱向 τ 180 ms（液壓感）、橫向 τ 90 ms（跟手）。
- 微步補償解決「`>>8` 截 0 ⇒ 永遠差住唔到目標」呢條停滯（§150 前實測停喺 −12 Q8 ≈ 0.05 G）；
  符號由 target 比較決定 ⇒ 構造上**過唔到頭**（唔會振鈴）。
- ⚠ 微步代表 0.004 G/幀嘅永久慢步：目標恆定時最終以 1 Q8 步爬，理論上會掠過目標 1 格再返返嚟；
  呢條係**已知取態**，唔係 bug。

### 3.4 消失點偏移（±55 px 鉗死）
```cpp
// CyberStarfield.cpp:198-199
s_vp_x = CS_C + cs_clampi((CS_LAT_SIGN * (s_g_lat_q8 * CS_VP_LAT_GAIN) / 256), -55, 55);
s_vp_y = CS_C + cs_clampi((CS_LON_SIGN * (s_g_lon_q8 * CS_VP_LON_GAIN) / 256) * -1, -55, 55);
```
`CS_VP_LAT_GAIN = CS_VP_LON_GAIN = 55` px/G ⇒ 1 G 就食满 ±55 px 上限。
`CS_LAT_SIGN`／`CS_LON_SIGN` 出廠 `+1`，**實車方向未收口**（見 §8）。

### 3.5 輻射速度 vz
```cpp
// CyberStarfield.cpp:202-205
const int32_t v_q8 = ((int32_t)speed_kmh * 640) / 9;      // km/h→m/s Q8（×256/3.6）
int32_t vz = CS_VZ_BASE_Q8 + ((v_q8 * CS_VZ_GAIN_Q8) >> 8);   // 256 + v·1.5
if (s_g_lon_q8 < 0) vz -= ((-s_g_lon_q8) * CS_BRAKE_K_Q8) >> 8;   // −G 拖累，每 1G 減 1.25 wu/s
if (vz < 102) vz = 102;                                   // 0.4 wu/s 下限
const int32_t dz = (vz * (int32_t)dt) >> 10;              // ≈ vz·dt/1000（誤差 2.3%）
```
`CS_VZ_BASE_Q8=256`（1.0 wu/s）、`CS_VZ_GAIN_Q8=384`（1.5）、`CS_BRAKE_K_Q8=320`。
車速 0 ⇒ 1.0 wu/s 漂浮；40 km/h（`v_q8 = 40·640/9 = 2844`）⇒ `vz = 256 + (2844·384 >> 8) = 4522` Q8 ≈ 17.7 wu/s。

### 3.6 连续丝長係數 `streak_f`（§156；取代 §155 嘅 `ext` 五檔階梯）
```cpp
// CyberStarfield.cpp:226-235
int32_t streak_f = (v_q8 >> CS_STREAK_V_SHIFT);              // 速度項：40 km/h ⇒ 44
if (streak_f > CS_STREAK_V_MAX) streak_f = CS_STREAK_V_MAX;  // 封頂 72（≈65 km/h 之後只由 G 加長）
if (s_g_lon_q8 > 0) {
#if CS_STREAK_G_KNEE_Q8 > 0                                  // §157：低段陡、高段收
    if (s_g_lon_q8 > CS_STREAK_G_KNEE_Q8) {
        streak_f += ((CS_STREAK_G_KNEE_Q8 * CS_STREAK_G_K) >> 8) +
                    (((s_g_lon_q8 - CS_STREAK_G_KNEE_Q8) * CS_STREAK_G_K2) >> 8);
    } else
#endif
    streak_f += ((s_g_lon_q8 * CS_STREAK_G_K) >> 8);         // 低段：每 1.0 G 加 220
} else if (s_g_lon_q8 < 0) {
    streak_f -= (((-s_g_lon_q8) * CS_STREAK_GBRAKE_K) >> 8); // −G：每 1.0 G 收回 96
}
streak_f = cs_clampi((int)streak_f, 0, CS_STREAK_F_MAX);     // 鉗 0..200
s_streak_f = (int)streak_f;                                  // [CS] sf= 食呢個真相
s_ext_ladder = (int)(streak_f / CS_STREAK_EXT_STEP);         // ext= 貶值做取證桶（0..5）
```
設計要點（兩輪判詞接住同一條根）：
- §155 修正咗「閘太高」：舊 200/512 Q8 = 0.78 G／2 G，而日常加速≈0.83 G ⇒ **貼住閘邊＋EMA
  retard ⇒ 成日食 ext=0**；改做「速度俾基本拖尾、+G 只係加長」。
- §157（用家判詞「反應可以再加強」「城市中 0–60 都會緩速」）修正咗**斜率嘅工作點**：
  舊口徑每 1.0 G 加 120 ⇒ 城市緩速真實加速度（0–60 用 14 s ≈ 0.12 G ≈ raw +4 tic）
  成段只加 17/200，丝長读落去「只跟車速、唔跟右腳」。折線將日常帶（0..0.5 G）斜率
  提到 220、0.5 G 以上收到 80 ⇒ 同一腳 +4 tic 喺 v=30 由 sf 48→62（外圈丝 36→45 px）、
  tip-in +8 tic 由 75→102；`CS_STREAK_F_MAX` 冇改 ⇒ 光柵最坏情況冇變，成本唔使重講。
- §156（外部 AI 提案二）修正咗「階梯本身」：油門係連續量、`s_g_lon_q8` 都係連續量，五檔
  階梯會令丝長「死住一截，跨過某個 tic 一瞬间全場暴增」⇒ 同右腳脫鈎。改做定點連續係數。
- **負 G 分支刻意寫成兩條（先取絕對值）**：項本身恆正、符號由分支決定 ⇒ 構造上唔可能出现
  「煞車反而加長」。負 G 同時拖慢 `vz`（§3.5），兩條同向。
- 色彩收回獨立：`CS_BRAKE_HOLD_MS` 窗管琥珀→紅，`sf` 管長短（兩條閘唔混用）。

### 3.7 粒子積分＋透視投影＋徑向拉絲
```cpp
// CyberStarfield.cpp:221-260（節錄）
for (int i = 0; i < CS_MAX_PARTICLES; i++) {
    CsParticle& p = s_p[i];
    p.z_q8 -= ((dz * (224 + ((int)p.seed & 15) * 8)) >> 8);   // §150 逐粒 0.875..1.344× 步伐
    if (p.z_q8 <= CS_Z_NEAR_Q8) { cs_respawn(p, CS_Z_FAR_Q8); continue; }

    const int32_t oxr = ((p.x_q8 * CS_FOCAL_Q8) / p.z_q8) >> 8;
    const int32_t oyr = ((p.y_q8 * CS_FOCAL_Q8) / p.z_q8) >> 8;
    // §155b 射線保形盒鉗：near 粒子 off 可長到 ~10,858 px ⇒ Bresenham 步數必須有界
    int32_t ox = oxr, oy = oyr;
    const int32_t ax = ox < 0 ? -ox : ox, ay = oyr < 0 ? -oyr : oyr;
    const int32_t m = ax > ay ? ax : ay;
    if (m > CS_SCREEN) { ox = (ox * CS_SCREEN) / m; oy = (oy * CS_SCREEN) / m; }
    p.hx = (int16_t)(s_vp_x + ox);
    p.hy = (int16_t)(s_vp_y + oy);

    // §155c 徑向拖尾＋§156 連續 f／橫向甩尾：tail_off = head_off · 256/(256+f), f = streak_f
    int tx = p.hx, ty = p.hy;
    if (streak_f > CS_STREAK_MIN) {                          // >4 先至開丝（泊車＝畫粒）
        const int32_t den = 256 + streak_f;
        tx = (int16_t)(s_vp_x + (int32_t)((ox * 256) / den));
        ty = (int16_t)(s_vp_y + (int32_t)((oy * 256) / den));
        tx = (int16_t)(tx + ((s_g_lat_q8 * streak_f) >> 13)); // §156 甩尾，**只准加喺 X**
    }
    p.tx = (int16_t)tx; p.ty = (int16_t)ty;

    p.visible = (cs_in_band(p.hx, p.hy) || cs_in_band(p.tx, p.ty)) ? 1 : 0;
}
```
世界模型：**單一透視投影**，`off_px_q8 = x_q8 * FOCAL / z_q8`，`CS_FOCAL_Q8=1024`（焦距 4.0）、
`CS_Z_NEAR_Q8=512`（2.0，近裁剪＝重生條件）、`CS_Z_FAR_Q8=24576`（96.0，重生平面）。
粒子只郁 z（x/y 固定）⇒ 一生永遠沿同一條射線徑向 outward，**唔使逐幀算角度**。

拉絲長度（可验證）：`L = off − (off·256)//(256+f)`，`f = streak_f`（§156 連續；下表取幾個代表點）：

| f（=`[CS] sf=`）| 觸發條件 | 精確 L/off | off=100 整數實得 | off=226 |
|---|---|---|---|---|
| 8 | 7.2 km/h，0 G | 0.030 | 4 px | 7 px |
| 44 | 40 km/h 巡航 | 0.147 | 15 px | 34 px |
| 72 | 速度項封頂（≈65 km/h）| 0.219 | 22 px | 50 px |
| 143 | 40 km/h ＋ raw +25 tic（日常加速）| 0.358 | 36 px | 81 px |
| 200 | 飽和（≈65 km/h＋地板油）| 0.438 | 44 px | 100 px |

（整數算法：`tail_off = (off*256)/den` 向零截斷，`L = off − tail_off`。例：off=226、f=44 ⇒ `57856/300=192` ⇒ L=34 px。）
**橫向甩尾**（§156 提案二後半）：尾端再偏移 `(s_g_lat_q8·f)>>13` ⇒ 峰值 `768·200/8192 = 18 px`
（0.57 G 彎＋巡航 ⇒ 約 6 px）。只准加喺 **X**：Y 偏移會撐大推送帶行聯集＝實打實嘅推送賬
（§131 0.06 ms/行），X 方向帶本已全寬 0..465（§106g）⇒ 零推送成本。
點解唔用「上一幀位置當尾」：①丝長會跟幀距變（枱架 10 Hz 同板 30 Hz 行同一條物理畫出唔同長度，
判詞對唔齊）；②重生幀會拖出一條跨屏垃圾線（旧版本要特判 `z >= FAR-2dz`）。

### 3.8 重生（密度主槓桿）
```cpp
// CyberStarfield.cpp:96-113
static void cs_respawn(CsParticle& p, int32_t z_q8) {
    int dx = 0, dy = 0;
    for (int tries = 0; tries < 8; tries++) {
        dx = (int)(cs_rng32() % (2 * CS_R_SPAWN_OUT + 1)) - CS_R_SPAWN_OUT;
        dy = (int)(cs_rng32() % (2 * CS_R_SPAWN_OUT + 1)) - CS_R_SPAWN_OUT;
        const int32_t r2 = dx * dx + dy * dy;
        if (r2 >= CS_R_IN2 && r2 <= CS_R_SPAWN_OUT2) break;
        if (tries == 7) { dx = CS_R_IN + 8; dy = 0; }    // 兜底（機率 <2^-64）
    }
    p.x_q8 = ((int32_t)dx * 256 * z_q8) / CS_FOCAL_Q8;   // 反推 far 平面世界座標
    p.y_q8 = ((int32_t)dy * 256 * z_q8) / CS_FOCAL_Q8;
    p.z_q8 = z_q8;
    p.hx = (int16_t)(CS_C + dx); p.hy = (int16_t)(CS_C + dy);
    p.tx = p.hx; p.ty = p.hy;                            // 重生唔准拖垃圾線
    p.visible = 0;
    p.seed = (uint8_t)cs_rng32();                        // 每世重新擲 seed
}
```
`cs_rng32()` 係 xorshift32（零分配、可重現，seed `0x9E3779B9`）。
出生屏幕半徑限喺 `[20, 90]`（`CS_R_SPAWN_OUT=90`）——呢條係 §155 **最實質嘅密度槓桿**，
數字見 §7.1。

---

## 4. 光柵化／自擦除閉環（`cs_put`／`cs_line`／`cs_paint_slice`）

### 4.1 單一寫入口（逐像素雙閘）
```cpp
// CyberStarfield.cpp:296-307
static inline void cs_put(uint16_t* buf, int y_base, int y_first, int y_last,
                          int x, int y, uint16_t col, int erase) {
    if ((uint32_t)x >= CS_SCREEN) return;                    // 一次比較食晒 x<0／x≥466
    if (y < y_first || y > y_last || (uint32_t)y >= CS_SCREEN) return;
    if (!cs_in_band(x, y)) return;                           // 環帶＋中央禁區
    uint16_t* px = &buf[(size_t)(y - y_base) * CS_SCREEN + x];
    if (erase) { if (*px == col) { *px = 0; s_stat_px++; } return; }   // 只認得上幀自己寫嘅色
    if (*px == 0) { *px = col; s_stat_px++; }                // 黑像素先寫（前景墨自保）
}
```

### 4.2 Bresenham（寬度做參數）＋ §156 彗星三段
```cpp
// CyberStarfield.cpp:313-341（cs_line；wide 由調用者決定 ⇒ 得星核用 2×2）
static void cs_line(uint16_t* buf, int y_base, int y_first, int y_last,
                    int x0, int y0, int x1, int y1, uint16_t col, int erase, int wide) {
    ...
        if ((uint32_t)x0 < CS_SCREEN && (uint32_t)y0 < CS_SCREEN) {
            cs_put(buf, y_base, y_first, y_last, x0, y0, col, erase);
            if (wide) {                    // §156：只向 X＋1 同行、Y＋1 一列生長
                cs_put(buf, ..., x0 + 1, y0,     col, erase);
                cs_put(buf, ..., x0,     y0 + 1, col, erase);
                cs_put(buf, ..., x0 + 1, y0 + 1, col, erase);
            }
        }
    ...
}

// CyberStarfield.cpp:347-359（cs_comet：星核 2×2 → 頭段 1×1 → 尾段 1×1）
static inline void cs_comet(uint16_t* buf, int y_base, int y_first, int y_last,
                            int hx, int hy, int tx, int ty,
                            uint16_t c_head, uint16_t c_body, uint16_t c_tail, int erase) {
    const int wide = (CS_PX_WIDE >= 2) ? 1 : 0;
    if (hx != tx || hy != ty) {                              // 有丝 ⇒ 三段
        const int mx = (hx + tx) / 2, my = (hy + ty) / 2;    // mid 唔使存（確定性推出）
        cs_line(buf, y_base, y_first, y_last, hx, hy, hx, hy, c_head, erase, wide);
        cs_line(buf, y_base, y_first, y_last, mx, my, hx, hy, c_body, erase, 0);
        cs_line(buf, y_base, y_first, y_last, tx, ty, mx, my, c_tail, erase, 0);
    } else {                                                 // 泊車／極慢：只畫一粒
        cs_line(buf, y_base, y_first, y_last, hx, hy, hx, hy, c_body, erase, wide);
    }
}
```
**點解「常數」寬度而唔係「近大遠小」**：self-erase 要擦「上幀實際畫過嘅 footprint」，
逐粒變寬就要再存一份寬度憑證＋收斂證明。§156 把寬度收窄做**只得星核**（常數 2×2），
段線一律 1×1 ⇒ footprint 係 §155「成條線 2×2」嘅**子集**，containment／帶聯集照舊成立。
深度線索仍然交俾**亮度**（三段三色 LUT），唔交俾尺寸。
寬度只向 X＋1 同行、Y＋1 一列生長：X 方向零推送成本（帶本已全寬），
Y＋1 嗰一列已由帶聯集嘅 `+1` 食咗 ⇒ **加粗唔會多推一行**。
**落筆次序＝星核先行**：黑像素閘（`*px==0`）係先到先得 ⇒ 最亮嘅色必然據住頭位；
三段次序喺繪製／擦除兩條路一致（`cs_comet` 單一入口）⇒ 冪等口徑照守。

### 4.3 逐幀「先結清、後繪畫」閉環
```cpp
// CyberStarfield.cpp:361-413（節錄）
static void cs_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    const bool drawing = (s_level > 0);
    const bool brake = ((uint32_t)(s_last_now_ms) < s_brake_hold_until);   // §149 紅調保持窗 500 ms
    const uint16_t* lut = brake ? s_lut_brake : s_lut_cyan;

    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        CsParticle& p = s_p[i];
        if (p.pdrawn && p.phid != s_frame_id) {                    // ① 結清上幀痕跡
            cs_comet(buf, y_base, y_first, y_last,
                     p.phx, p.phy, p.ptx, p.pty,
                     p.pcol_head, p.pcol_body, p.pcol_tail, 1);    // §156：三段各擦自己嘅色
            const int lo = p.phy < p.pty ? p.phy : p.pty;
            int hi = p.phy > p.pty ? p.phy : p.pty;
            if (hi + 1 < CS_SCREEN) hi += 1;                       // 星核加粗嗰列都要入 containment
            const int lo_c = cs_clampi(lo, 0, CS_SCREEN - 1);      // §155d 收口必須用鉗後範圍
            const int hi_c = cs_clampi(hi, 0, CS_SCREEN - 1);
            if (lo_c >= y_first && hi_c <= y_last) p.pdrawn = 0;
        }
        if (!drawing || !p.visible) continue;
        if (p.pdrawn && p.phid != s_frame_id) continue;            // 收斂紅線：未成條結清 ⇒ 唔准畫新線
        int li = 15 - (int)(((uint32_t)(p.z_q8 - CS_Z_NEAR_Q8) * 15u) /
                            (uint32_t)(CS_Z_FAR_Q8 - CS_Z_NEAR_Q8));   // §155 全值域線性映射
        if (p.seed & 16) li--;                                     // §150 半數粒子降一級
        if (li > s_level - 1) li = s_level - 1;                    // 淡入：LUT 上限逐級收
        if (li < 0) continue;
        const uint16_t c_body = lut[li];                           // §156 三段色
        const uint16_t c_head = lut[(li + 2 <= s_level - 1) ? (li + 2) : li];
        const uint16_t c_tail = lut[li >> 1];
        cs_comet(buf, y_base, y_first, y_last, p.hx, p.hy, p.tx, p.ty,
                 c_head, c_body, c_tail, 0);
        p.phx = p.hx; p.phy = p.hy; p.ptx = p.tx; p.pty = p.ty;
        p.pcol_head = c_head; p.pcol_body = c_body; p.pcol_tail = c_tail;  // ⚠ 存實際色值
        p.phid = s_frame_id; p.pdrawn = 1;
    }
}
```
**⚠ §156 憑證修正（外部 AI 提案三原文嘅證明缺口）**：佢提議「只存 `pli`＋`pbrake`，
擦除時重算三色」。但 `li` 食 `s_level-1` 上限、星核食 `li+2 <= s_level-1`，而 **`s_level`
喺兩幀之間會郁**（淡入/淡出中必郁）⇒ 重算出色值 ≠ 上幀實際寫落嘅色 ⇒ `*px == col`
唔匹配 ⇒ 條碼漏。host 鏡像（`/tmp/cs155/sim7.py`，同一條 1800 幀＋淡入淡出劇本）實測：
存實際色值 ⇒ 退場後殘影 **0** 粒；只存 `li` 重算 ⇒ 殘影 **332** 粒。
⇒ 改存三粒 `uint16_t`（+4 B/粒 ×44 ＝ **176 B DRAM**）。

三條收斂紀律（呢度最容易出错，AI 請重點驗）：
1. **partial erase 唔准結清** `pdrawn`（只有成條線喺同一個 slice 內先清旗）；
2. **上幀線未成條結清 ⇒ 本幀唔准畫新線**（否則憑證被覆蓋，舊線餘渣永遠 leak）；
3. 帶聯集（下面 §5.2）必須包含待擦線 ⇒ 下一幀必然收口。

`§155d` 修正咗呢套紀律入面嘅一個真 bug：舊收口判據攞**未鉗面板**嘅 trace Y 同 slice 比較，
而 head 飞出 r>226 之後 Y 可以超出 0..465，屏外像素構造上寫唔落 ⇒ 永遠收唔到口，
粒永久卡喺 `pdrawn=1`（每幀白擦一條擦唔到嘅線＋再也画唔出新線）。host 鏡像重現：
第 ~1800 幀屏上亮粒**歸零**（呢條先係用家「越睇越冇嘢」嘅真兇）。

### 4.4 色彩 LUT（16 級實色，查表即色，冇混合）
```c
// CyberStarfield.cpp:21-28
static DRAM_ATTR uint16_t s_lut_cyan[CS_LEVELS] = {
    0x02CC, 0x032D, 0x036F, 0x03D0, 0x0431, 0x0492, 0x04D4, 0x0535,
    0x0596, 0x05F7, 0x0639, 0x069A, 0x16FB, 0x275C, 0x379E, 0x47FF };
static DRAM_ATTR uint16_t s_lut_brake[CS_LEVELS] = {
    0x6880, 0x8120, 0x91E0, 0xAA80, 0xBB40, 0xD3E0, 0xE4A0, 0xFD40,
    0xFD40, 0xFC81, 0xFBC2, 0xFB03, 0xFA43, 0xF984, 0xF8C5, 0xF806 };
```
- 青（巡航／加速）：級 0 `0x02CC`（RGB565 R0/G22/B12，肉眼級暗青）→ 級 11 純青 →
  級 12..15 加 R 做**白熱核心** → 級 15 `0x47FF`（接近滿亮青白）。
- 琥珀→紅（煞車／動能回收）：級 0 `0x6880` 暗火 → 級 7 `0xFD40` 琥珀峰 →
  級 8..15 逐步抽 G 落 `0xF806` 警示紅。
- §155 將兩張表**抬高地基** ⇒ 側面代价：淡入頭半秒由「黑慢慢升」變「暗但已經見到」（用家判詞要求，待眼驗）。
- 深度線索＝亮度（`li` 同 z 線性）＋ seed 減一格；**唔係**尺寸。

---

## 5. 推送路徑（复用地 §106 環直寫 API）

### 5.1 attach／composite 掛鉤
```cpp
// main.cpp:3436-3438
static CyberStarfield::Port s_cs_port = { hudRingFb, hudRingPushRect };
CyberStarfield::init();
CyberStarfield::attach(&s_cs_port);

// main.cpp:1075（合併推送 shadow 切片）／:1109（draw buffer 切片）／:1187（整屏）
CyberStarfield::composite(&s_panelShadow[(uint32_t)bb.y1 * SCREEN_WIDTH], bb.y1, bb.y2);
```
順序：環行複寫 → **星場複寫** → `Cache_WriteBack_Addr` ⇒ 星場像素一併落 PSRAM，
而黑像素閘天然贏唔過環／前景。

### 5.2 自主補推（閒置幀）
```cpp
// CyberStarfield.cpp:361-394（帶聯集）＋ 407-423（present）
static bool cs_active_band(int* y0o, int* y1o) {
    int y0 = CS_SCREEN, y1 = -1;
    for (each particle) {
        if (p.pdrawn && p.phid != s_frame_id) { /* 待擦：phy/pty 聯集 ＋ (max+1) 列 */ }
        if (s_level > 0 && p.visible)        { /* 待畫：hy/ty 聯集 ＋ (max+1) 列 */ }
    }
    if (y1 < y0) { s_band_rows = 0; return false; }
    const int yc0 = cs_clampi(y0, 0, CS_SCREEN - 1);
    const int yc1 = cs_clampi(y1, 0, CS_SCREEN - 1);
    s_band_rows = yc1 - yc0 + 1;              // §155 推送成本直接指標
    *y0o = yc0; *y1o = yc1;
    return true;
}

bool CyberStarfield::present(uint32_t now_ms) {
    if (!s_port || !s_port->fb || !s_port->push_rect) return false;
    int ry0, ry1;
    if (!cs_active_band(&ry0, &ry1)) return false;   // 冇痕要擦亦冇星要畫 ⇒ 唔碰面板
    if (s_last_push_ms != 0 && (uint32_t)(now_ms - s_last_push_ms) < CS_PUSH_MIN_MS) return false;
    const int y0 = cs_clampi(ry0, 0, CS_SCREEN - 1), y1 = cs_clampi(ry1, 0, CS_SCREEN - 1);
    uint16_t* fb = s_port->fb();  if (!fb) return false;
    cs_paint_slice(fb, 0, y0, y1);
    s_port->push_rect(0, y0, CS_SCREEN - 1, y1);      // X 恆 0..465（§106g 紅線）
    s_last_push_ms = now_ms;  return true;
}
```
`hudRingPushRect`（`main.cpp:805-`）內部：偶數對齊（CO5300 GRAM 以 2 px 為最小寫入單位）、
`RG_YBAND` 模式鎖全寬、掃描線閘（可選）、`writeAddrWindow` + `writePixels`（1024 px 一筆）。

⚠ **計量盲點（AI 必需要知）**：`[FRAMESTAT]`／`[FLUSH_STAT]` 只計 **LVGL flush_cb** 嗰啲輪次，
環直寫推送（星場／雷達）**結構上睇唔到**。星場自己嘅賬只能靠 `[CS] rows=`／`px=` ＋ fps 差推。
同理：靜態前景下（定速行車）`fr=0 render p50=0` ⇒ 呢個 A/B 一定要揾**有动效嘅行程**先有意。

---

## 6. 常數總表（值＝2026-10-19 出廠）

| 常數 | 值 | 含義 | 郁佢嘅后果 |
|---|---|---|---|
| `CS_SCREEN`/`CS_C` | 466 / 233 | 面板／圓心 | — |
| `CS_R_IN` | 20 | 中央死區（§152 由 105→80→20）| 越大越疏但中心越「空」|
| `CS_R_OUT` | 226 | 外圈保護帶（圓邊 −7 px）| 影響出帶判定 |
| `CS_R_SPAWN_OUT` | 90 | **出生帶外沿**（§155）| 密度主槓桿；20..60 更密但擠內圈 |
| `CS_MAX_PARTICLES` | 44 | 池（§155，28→44）| 密度次槓桿；DRAM ≈1.8 KB |
| `CS_Z_NEAR_Q8`/`FAR` | 512 / 24576 | 近裁剪／重生平面（2.0/96.0 wu）| 改 FAR 即改寿命＋速度感 |
| `CS_FOCAL_Q8` | 1024 | 焦距 4.0 ⇒ 視場角 | 越大越「广角拉伸」|
| `CS_ACCEL_NUM_Q8`/`DEN` | 128 / 15 | raw→G（÷30）| **刻度懸案，只准郁呢一对** |
| `CS_G_CEIL_Q8` | 768 | ±3.0 G 鉗位 | 訊號衛生 |
| `CS_TAU_LON_MS`/`LAT` | **90**（§157，舊 180）/ 90 | EMA τ | 城市 +4tic 落定 0.72→0.36 s；代價＝纹波 2→3 Q8（丝長抖 <1 px）|
| `CS_BRAKE_HOLD_MS` | 500 | 紅調保持窗 | 決定煞車色滯後 |
| `CS_VZ_BASE`/`GAIN`/`BRAKE_K` | 256/384/320 Q8 | 輻射速度 | 穿梭快慢 |
| `CS_VP_LAT_GAIN`/`LON` | 55 / 55 px/G | 消失點偏移 | 彎道視覺強度 |
| `CS_LAT_SIGN`/`LON_SIGN` | +1 / +1 | 符號 A/B 旋鈕 | **未收口**，改咗要重燒 |
| `CS_STREAK_V_SHIFT`/`V_MAX` | 6 / 72 | 速度項 `v_q8>>6`＋封頂 | 「行車有冇線」由呢條承擔（40 km/h ⇒ 44）|
| `CS_STREAK_G_K`/`KNEE`/`K2` | **220 / 128 / 80**（§157，舊 120 單段）| +G 折線斜率 | 低段（≤0.5 G＝日常城市帶）×1.83 解析度；轉折點實測連續（rl+15→143、+16→145）；飽和 1.40→1.23 G，全油門 +25tic 留 169/200 頭份 |
| `CS_STREAK_GBRAKE_K` | 96 | −G 收回 | 負 G 唔准加長（分支恆正＋符號由分支決定）|
| `CS_STREAK_F_MAX` | 200 | 係數上限（鉗死）| 丝/off ≤ 200/456 = 0.438 ⇒ 光柵步數有界 |
| `CS_STREAK_MIN` | 4 | 開丝下限 | 低於呢個值只畫星核（泊車唔砌垃圾段）|
| `CS_STREAK_EXT_STEP` | 40 | `[CS] ext=` 取證桶寬 | 僅取證，唔係繪製輸入（0..5）|
| `CS_PX_WIDE` | 2 | **星核**寬度（§156 起段線恆 1×1）| 太幼就改 3（一字 A/B）|
| `CS_PUSH_MIN_MS` | 33 | 自主補推節流 ≈30 Hz | 降頻＝最便宜嘅省錢刀 |
| `CS_LEVELS`/`FADE_STEP_PER_S` | 16 / 8 | 淡入級數／速度 | 入退場 ≈2 s |

---

## 7. 已實測證據（唔係推測；AI 可反駁但請用同一套量法）

### 7.1 host 鏡像（逐粒照抄固件整數路徑：xorshift32＋C 截斷除法，40 km/h、600/1800 幀穩定態）
屏上**可見粒子數**嘅四次修正：
```
舊映像（28 粒＋舊亮度映射＋舊出生帶）        3.1 粒/幀
① 修深度→亮度映射（li 唔再變負）            10.1
② 池 28→44                                  15.9
③ 出生帶 20..226 → 20..90                   33.4   ← 主根
（20..60 ⇒ 36.8，但全部擠內圈，觀感差過 90 ⇒ 取 90）
```
光柵賬：44 粒／ext=2（§155 口徑）／穩定態 ⇒ 每幀 **2092 次落筆**＋1330 次俾黑像素閘剔走 ≈ 0.3 ms 級（240 MHz）。
自擦除收斂（鏡像全盤往返）：繪製 3,765,269 px ≈ 擦除 3,762,791 px，退場後面板全黑，
`pdrawn` 未結清計數 0，前景像素零傷亡。

**§156 鏡像復測（`/tmp/cs155/sim7.py`，1800 幀＋淡入→G 台階→退 P 淡出，逐粒照抄新整數路徑）**：

| 場景 | `cs_put` 呼叫/幀 | 實際落筆/幀 | 實際擦走/幀 | 退場殘影 | 未結清（峰值/末）|
|---|---|---|---|---|---|
| §155 對照（成條線 2×2 單色）| 4803.2 | 1396.5 | 1396.5 | **0** | 44 / 0 |
| §156 彗星三段＋存實際色（`present` 全帶一路徑）| 1492.2 | 648.9 | 648.9 | **0** | 44 / 0 |
| §156 彗星三段＋隨機 3 刀（`composite` 多 slice 路徑）| 2241.8 | 615.3 | 615.3 | **0** | 44 / 0 |
| 提案三原文（只存 `li`，擦除時重算三色）| 1492.2 | 647.7 | **647.5** | **332** | 44 / 0 |

⇒ 三條結論：①**成本**：彗星三段令 `cs_put` 呼叫 **−68.9%**、實際落筆 **−53.5%**（提案宣稱
　「−42%」方向啱、幅度低估）；②**收斂**：淡入/淡出窗（`s_level` 逐幀郁）照樣零殘影，
　`pdrawn` 全部結清 ⇒ 三條紀律喺三段形態下仍然成立；③**憑證修正係必需唔係講究**——
　按提案原文只存 `li` 重算，退場後漏 **332 粒**非黑像素（擦除色 ≠ 寫入色），呢個就係
　§152 條碼 bug 嘅變種復發。
⚠ 同一趟鏡像顺手推翻提案一嘅一條因果：實際落筆過嘅 **最大 LUT 索引 = 15**（級 12..15
　構造上食到），佢哋「z≈5980 就出帶 ⇒ 高光級別永遠觸發唔到」嘅推算冇計 §155b 盒鉗＋
　§155c 徑向尾（head 出帶而 tail 仍在帶 ⇒ 亮段照畫）。

### 7.2 板級 `[CS]`（1 Hz 取證，`-cs` 映像，`g_force_steps` 行程）——⚠ 以下係 **§155 时代**
### 嘅實錄（`ext=` 當時仍係五檔階梯）；§156 之後 `ext=` 貶值做 `sf/40` 桶，並新增 `sf=` 欄
```
[CS] lon=0   lat=0    lvl=16 act=1 v=40 rl=0   rr=0  ext=2 rows=392 px=75250
[CS] lon=216 lat=0    lvl=16 act=1 v=40 rl=30  rr=0  ext=3 rows=447 px=121242
[CS] lon=768 lat=0    lvl=16 act=1 v=40 rl=90  rr=0  ext=4 rows=466 px=117284
[CS] lon=-768 lat=0   lvl=16 act=1 v=40 rl=-90 rr=0  ext=0 rows=257 px=3656
[CS] lon=0   lat=768  lvl=16 act=1 v=40 rl=0   rr=90 ext=2 rows=401 px=69576
[CS] lon=0   lat=0    lvl=0  act=0 v=0  rl=0   rr=0  ext=0 rows=0   px=0     ← 退 D 檔：擦清、唔推
```
判讀：ext 階梯食到日常加速度（閘值 = raw ≥12 tic；實測 rl=15 → lon=128 → ext=3、rl=60 → ext=4）；`rows=` 最大值 466（§155 先修正咗
未鉗面板时报出 503/515 嘅假賬）；負 G 收回拖尾；退場收口乾淨。

**§156 复測時嘅預期（判詞照住改，唔准再攞上表當 §156 基線）**：40 km/h 巡航 ⇒ `sf=44`；
`rl=+12 → sf≈91`、`+25 → ≈143`、`+38 → ≈196`、`+90（鉗 768）→ 200 飽和`；
負 G 每 1.0 G 收回 96 ⇒ `rl=-12 → sf≈6`（仍 >`CS_STREAK_MIN`，丝收回但唔清零）、
`rl=-30 → sf=0`（44−96 ⇒ 鉗 0，全場變返星核粒）、`rl=-90 → sf=0`。
`px=` 應比 §155 同條件**跌約一半**（鏡像 −53.5%）；跌唔到即板上行嘅唔係呢條路徑。

### 7.3 代價 A/B（**§146 欠住嘅判詞，已閉環**）
單變量對照：`-rdiag`（無星場）vs `-cs-rdiag`（多 `-DHUD_CYBERSTAR=1`），
同一条 `tools/inject_scenarios.py carpet_sweep_d` 行程，兩邊各 2 抽：

| | render p50 | render mean | 幀吞吐 fps | period p50 |
|---|---|---|---|---|
| `-rdiag`（基線）| 120 ms（桶邊）| 98–122 ms | 7.9–8.0 | 150 ms |
| `-cs-rdiag`（星場）| 120 ms | 99–103 ms | 7.1–7.3 | 150 ms |

⇒ **`render p50` 漲幅 <15% 判詞通過**；真正付嘅係**吞吐 ≈ −8%**（一秒少畫一幀）。
第 1 抽曾見 `period p95=250`，第 2 抽冇復現 ⇒ 判為節拍 aliasing，唔係系統性。
成本模型上合理：呢個行程每幀本就係整屏推送（`full=8/8`，217,156 px / ≈15.5 ms），
星場帶推送（≤466 行）疊喺上面 ⇒ 代價主要体现喺吞吐而唔係單幀渲染時間。

---

### 7.4 §157 城市反應（板上實測，`-cs` 映像 HEAD `8a23b90`＋本次演示行程 `starfield_demo`）
行程＝**真·城市工況**：`city 0→60 km/h 用 14 s`（rl=+4 tic ≈0.12 G 全程）→ `tip-in v=30 rl=+8`
→ `實車全油門 v=40 rl=+25` → `飽和 rl=+60` → `回收 rl=−19` → `橫向 rr=+17` → 退 P。兩轮（`LOOP=2`），
`[CS]` 逐 1 Hz 回讀，**板值同 `CsGPMirror` 預測逐格對上**（鏡像即固件算式，唔係第二份抄本）：

| 段 | 板回讀（穩態）| 鏡像預測 | §156 舊值 |
|---|---|---|---|
| city v=6/19/32/49/58 | `sf=35/50/64/83/93` | 35/50/64/83/93 | 21/36/50/69/79（+4 tic 只加 15 格）|
| tip-in v=30 rl=+8 | `sf=91 ext=2`（4 抽全同）| 91 | 64（+42%）|
| 全油門 v=40 rl=+25 | `sf=180 ext=4`（5 抽全同）| 180 | 143 |
| 飽和 rl=+60 | `sf=200 ext=5` | 200 | 200 |
| 回收 rl=−19 | `sf=0 ext=0`，`px 40,316→3,945` | 0 | 0 |
| 橫向 rr=+17 | `sf=44`、`lat=145` | 44 | 44 |
| 退 P | `lvl 13→5→0`、`act=0`、`rows=0`、`px=0`（兩轮都收到 0）| — | — |

⚠ 成本口徑（唔准講「加強咗但冇代價」，全部用 §155 已建立嘅賬）：
`CS_STREAK_F_MAX` 冇改 ⇒ 光柵**最坏情況**冇變；板上 `[CS] px=` 全場峰值 **68,678**，
低於 §155 已量過嘅最坏實測 **117,284**（rl=+90）⇒ 本次只係將「典型值」由 ~20k 抬到 ~30k
（因為城市 G 而家真係會開彗星），包络未越線。⚠ **本批未重跑 `render p50` A/B**：`[FRAMESTAT]`
只計 LVGL flush 輪，环直寫推送結構性睇唔到 ⇒ 星場嘅賬只能由 `px=`／`rows=`／吞吐差讀；
要正式數就 `-rdiag` vs `-cs-rdiag` 再跑 `carpet_sweep_d`（靜態前景會令 p50 兩邊讀 0，唔准用）。
✅ 本次一併清咗 `8a23b90` 提交時自報嘅 ⚠(1)：`starfield_demo` docstring 內嘅預期 sf 已由鏡像重量並對帳。

---

## 8. 未收口懸案（請 AI 逐條挑戰／提可量測驗證法）

1. **÷30 刻度 provenance**：一日實車單樣本。枱架用滑桿打 `rl/rr`，`[CS] rl=/rr=` 對帳；
   若唔啱只准郁 `CS_ACCEL_NUM_Q8/CS_ACCEL_DEN` 一pair，唔准加第二條來源。
2. **符號未定**：`CS_LAT_SIGN`/`CS_LON_SIGN` 出廠 +1，`accelLateral` 正負係「向右彎」定「向左」
   未對駕駛員視角校過；`accelLongitudinal` 正負同「加速／回收」嘅對應亦需一張實車相確認。
   呢個只可以喺車上收口（枱架構造上答唔到）。
3. **橫向 G 而家郁消失點＋§156 起 additionally 扯歪尾端（`sf·g_lat>>13`，峰 18 px）**；
   仍未做嘅係**色彩**唔食橫向 G ⇒ 彎道得「geometry」冇「tone」。用家判詞至今集中喺縱向。
4. **±55 px 消失點上限**：1 G 就飽和，係咪應該改「軟鉗」（例如 `55·tanh` 既整數近似／分段）？
5. **`CS_PX_WIDE` 常數寬度**：深度線索全靠亮度，近粒唔變大係咪「冇立體感」嘅根？
   （若要逐粒變寬 ⇒ 要第二份 footprint 憑證＋收斂證明，呢個係代價。）
6. **推送帶策略**：粒子鋪滿環 ⇒ 帶常接近全屏 466 行（峰值即整屏高）。
   有冇辦法將「一條連續全寬帶」換成「多段 Y 帶」而唔違反 §106g 紅線？
7. **淡入地基**：LUT 級 0 已係肉眼級 ⇒ 2 s 淡入頭半秒唔再「由黑慢慢升」，係咪要回调？
8. **吞吐 −8%**：可接受定用 `CS_PUSH_MIN_MS` 降頻／`CS_MAX_PARTICLES` 減粒換返嚟？
   ⚠ 落刀次序倉內口徑：`CS_PUSH_MIN_MS` → `CS_MAX_PARTICLES` → `CS_PX_WIDE`。
9. **逐粒 seed 只有 4 bit 速度／1 bit 亮度**：分佈係咪太窄／太規則（「成池行軍步」感）？
10. **`brake` 判定用時間窗**（最後一次負 G 樣本 + 500 ms），唔係用 EMA 後嘅 `s_g_lon_q8`
    ⇒ 回收停咗之後仲會琥珀 0.5 s，係特態定缺陷？
11. **訊號衛生旁證**： occasionally 見過一行確定性异常 `v=400 rl=0 rr=124`（超速＋越界橫向）
    ⇒ 已判屬 raw76 幀同步／封包層問題（俾 ±768 鉗位contain住），未算本模組職責，
    但 AI 可評「視覺模組該唔該自己再加一道 sanity gate」。

---

## 9. 已否決方案（有實證，唔准重提）

| 提案 | 判死原因 |
|---|---|
| LVGL 物件／`DRAW_MAIN` 回調路（每粒一物件或一粒全屏物件）| 每幀 invalidate 全屏 ⇒ ~116 ms/幀；本倉整屏幀已 111–136 ms |
| alpha 混合／`lv_obj_set_style_*` 淡入 | 鐵律 4：唔准 RMW；改 LUT 上限逐級收 |
| `steer_deg10` 自算橫向 G（`v²·tanδ/L`）| §149 用家直令食總線真值 ⇒ 判據唔准有第二份 |
| 逐粒 int16 世界 z（12 byte struct 節内存）| 整數投影遠端會「行 1 px 跳一格」= 可見 judder（已否決）|
| partial-X 推送窗口 | §106g 實證：CO5300 column counter 行內折返 ⇒ 純黑凹口 |
| 設計稿「D 檔=3」| 的事：raw76 D=4，固件比較嘅係 `'D'` 字元 |
| 「每幀重繪成個屏」| `full_refresh=1` 下即 27–170 ms 一筆，前景直接死 |
| **§156 提案一（幾何重參：`FAR 24576→8192`＋`spawn 90→52`＋vz 三組增益）**| 兩條實測：①佢嘅因果唔成立（鏡像實測最大落筆索引＝15，「級 12..15 永遠觸發唔到」冇計盒鉗＋徑向尾）；②佢嘅數令「等速慢爬」**更壞**——宣稱寿命 1.2–1.8 s，鏡像實測 **4.07 s**，而「內半圈停留時間佔比」由 **22.0% 升到 32.1%**（內圈先係角速度最低嗰段）。要改幾何得用同一面鏡量到「內半停留」下降先准落刀 |
| **§157 候選：`CS_STREAK_V_SHIFT` 6→5（低速丝長直接加倍）**| 流速 `vz` 冇同步加倍 ⇒ 低速會畫出「又長又唔郁」嘅静止丝，正正係 §155 已食開嘅「等速慢爬」判詞返生。要「城市更有感」只准郁**同油門有关**嗰兩粒（折線斜率／τ），唔准郁車速項 |
| **§157 候選：俾 `vz` 加一道 +G 項（油門推快穿梭）**| 鏡像實數太細：城市 +4 tic（g_q8=34）⇒ vz 由 1.00 到 1.2 wu/s（+0.2），肉眼級以下；而代價係打破「星場流速＝車速」呢條單一隱喻（多一條來源＝多一份真相風險）。要「推背感」由丝長承擔，唔由流速承擔 |
| **§156 提案四（LUT 地基降到 0x0082/0x0125/0x01E8）**| 同用家自己嘅判詞直接矛盾：§155 正正係因為「在屏上看很不明顯」先抬地基 ⇒ 降返落去＝退回同一條根。想要「由黑慢慢浮現」應郁 `CS_FADE_STEP_PER_S`／淡入級數，唔准郁地基 |
| **§156 提案三原文嘅憑證方案（只存 `pli`+`pbrake`，擦除時重算三色）**| `s_level` 喺兩幀之間會郁 ⇒ 重算色 ≠ 寫入色 ⇒ `*px==col` 唔匹配。鏡像同劇本實測：存實際色值殘影 **0**，重算方案殘影 **332**。已採納三段形態＋改存三色（+176 B DRAM）|

---

## 10. 如果你（AI）要提改動，請附齊呢四樣

1. **改邊個常數／邊幾行**（本檔 §6 表已俾晒值）＋點解唔係第二份真相；
2. **算賬**：推送行數（×0.06 ms）、每幀落筆次數、DRAM 字節；
3. **判詞**：邊條串口行＋邊條 `tools/inject_scenarios.py` 行程＋對照 env（必須單變量）；
4. **风险**：會唔會破 §1 八條硬約束任一條／會唔令 self-erase 三條收斂紀律失效。

⚠ 特别提醒：涉及 self-erase／footprint／帶聯集嘅改動，**先講收斂證明**（退 D 檔後面板必須全黑、
`pdrawn` 必須歸零、部分擦除唔准結清旗），再講視覺。呢度曾經因為一條「屏外坐標做收口判據」
而令星場跑 1800 幀後全滅（§155d）。

---

### 附：檔內速查
- `src/CyberStarfield.h`（242 行，含設計辯護＋常數）
- `src/CyberStarfield.cpp`（533 行，LUT／池／物理／光柵（cs_line＋cs_comet）／帶／present）
- 接線：`src/main.cpp:1075`、`:1109`、`:1187`（composite）；`:3436-3439`（attach＋init）
- tick／取證：`src/NaviUI.cpp:4985-5008`（`updateTelemetry`＋`present`＋`[CS]`）
- 推送底層：`src/main.cpp:798-903`（`hudRingFb`／`hudRingPushRect`）
- 來源：`src/Raw76Codec.cpp:131-132, 264-268, 443-444`；`src/TeslaSerial.h:229-234`
- 閘：`src/HudFeatures.h:118-131`；env：`platformio.ini` `-cs`(:298)／`-cs-rdiag`(:323)
- 枱架：`tools/hud_simulator_v2.py`（`CsGPMirror` 物理鏡像）、`tools/inject_scenarios.py g_force_steps|carpet_sweep_d`
