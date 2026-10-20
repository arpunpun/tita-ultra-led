# G-Force 粒子流（CyberStarfield）原理／代碼／設計 — 交俾外部 AI 分析版

> 本文件係**自包含**技術簡述：冇 repo 都得分析。代碼節錄自 2026-10-19 工作樹
> （HEAD `28ec170`；§158 一批固件＋工具已入 `1c0f724`，§169／§168 demo 批已入 HEAD），
> 本檔**未提交**部分＝§7.2／§8 的三圈板級實測 ＋ **§158d 圆點尺寸三帶**
> （§2.2／§4.2／§4.3／§4.4／§5.2／§6／§7.1b／§10；對應固件改動 `cs_dot_tier` 亦**未提交、未上板**），
> **行號一律唔用**——錨點全部係 `#define` 名／
> 函數段名／分支名（§163⑤ 口徑：行號隨後續改動漂移，段名先係穩定錨點）。
> 版本脈絡：§148–§155 彗星／深度映射／自擦除閉環 → §156 連續丝長＋三段 → §157 城市斜率
> → **§158 幾何改口徑：透視徑向場成條作廢，改「平行剪切場」（warp rain）**
> → **§158d 圆點尺寸三帶：用同一粒 `dq` 補返「快嘅大粒、慢嘅細粒」呢條缺口（拉丝形態零改動）**。
> §158 嘅**根據**係用家實機判詞＋兩張參考圖像素級測量，唔係审美偏好（判詞見 §0b）。
> 舊 §156/§157 文書中「消失點偏移／z 投影／徑向拉絲」全部作廢，**喺本檔唔再存在**；
> §157 唯一原樣搬過嚟嘅係**折線形狀**（而家用家判詞「城市中 0–60 都會緩速」換嚟嘅斜率工作點）。
> 模組：`src/CyberStarfield.h`／`.cpp`；接線：`src/main.cpp`、`src/NaviUI.cpp`。
> 編譯閘：`HUD_CYBERSTAR`（**預設 0 ⇒ 出貨映像零 footprint**）；枱架 env：`-cs`、`-cs-rdiag`。
> 鏡像：`tools/hud_simulator_v2.py::CsGPMirror`（物理鏡像）＋ `cs_mirror_vs_firmware()`
> （逐格對帳閘）；枱架行程：`tools/inject_scenarios.py starfield_demo`（`[cs158]` 判詞行）。

---

## 0. 一句定義 ＋ 你要遵守嘅硬約束

**定義（§158）**：Tesla HUD（466×466 圓形 AMOLED）D 檔全螢幕背景星場。場係**平行剪切場**：
粒子由盤頂外面入場、單向向下掃（唔係由中心爆出去）。**三口徑嚴格分工，一條來源只准推一樣嘢**：

| 來源 | 只推 | 唔准推 |
|---|---|---|
| 車速 `car.speed` | **流速** flow px/s（掃幾快） | 丝長（§158 削除嘅速度加性底，見 §0b 根三） |
| 縱向 `\|G\|` | **丝長** sf px（0 G ⇒ 圓點）＋熱表色 | 流速由車速決定，−G 只准拖慢唔准加長 |
| 橫向 G | **剪切** shear（成場斜切，丝越長越斜） | 偏移消失點（呢個概念已連同透視一齊刪走） |
| 逐粒深度 `dq` | 快／長／粗／亮＋**圆點大細**（§158d）五樣單調同向 | 唔准為五樣各開一條旋鈕；大細只准做**離散三帶**，唔准由距離連續推尺度（那係已刪走的透視投影） |

**硬約束（違反任何一條，提案直接作廢，唔使分析）**：
1. 唔准改 LVGL 源碼（本倉鐵律）。
2. 每幀迴圈內唔准出現 float／`sin`／`cos`／`sqrt`／浮點除法；全程 Q8.8 定點＋整數除法。
3. 唔准 `malloc`／動態容器；池係 `DRAM_ATTR` 靜態編譯期常數。
4. 距離判定一律**平方比較**（`dx*dx+dy*dy` vs `R²`）；色彩一律**查表實色**，唔准 alpha／RMW。
5. 一切直寫推送 **X 必須 0..465 全寬，只准 Y 收窄**（§106g／§106h 實證：partial-X 窗口喺
   CO5300 會產生黑凹口）。
6. 唔准為本模組另開第二條推送路（必復用同一對 `hudRingFb`／`hudRingPushRect`）。
7. 唔准喺模組內砌第二份物理／第二份 cache 寫回口徑（判據只准有一份；取證 getter 只准包裝）。
8. 任何性能／視覺結論必須附**可量測判詞**（串口行 ＋ 對照 env ＋ 鏡像斷言），唔准「目測應該冇事」。

---

## 0b. §158 點解要改幾何（先講證據，因為呢條係本檔最大嘅口徑翻轉）

用家實機判詞（`-cs` 映像、D 檔行車）：
> 「在螢幕上看，粒子流幾乎冇『由中心向外加速爆射穿梭（Warp Speed）』嘅流動感，反而好似
> 一張**固定嘅放射狀圖案**跟著中心消失點做整體嘅左右／上下平移（只感覺中心在偏移）。」

兩張參考圖（用家口徑「我期待嘅賽博粒子流係咁嘅」）：111 km/h @ 0 G ＝**青色圓點場**；
160 km/h @ +1.35 G ＝**紅色平行豈列长丝**（逐粒長短有散布、全部偏垂直 ~2.4°）。

三條根，全部用**可量化對照**定案（唔係眼見）：

| # | 診斷 | 量法 | 數 |
|---|---|---|---|
| 根一 | 徑向場本身就係「放射圖案」 | 鏡像逐粒 `corr(丝長, 距中心半徑)` | 舊徑向模型 **+0.92**（丝長∝半徑 ⇒ 構造上就係放射圖案）；參考圖 **+0.09** ⇒ 參考目標唔係透視徑向場 |
| 根二 | 「跟住消失點平移」係第二幾何 | 舊模型同時有「成場幾何平移（消失點偏移）」＋「逐粒徑向 outward」兩條郁嘅嘢 | 平行場**本身已經係平移** ⇒ 冇第二個幾何俾佢跟住郁，呢條賬構造上消失（唔係調參調走） |
| 根三 | 0 G 都有丝 ⇒「油門→拉丝」無從分辨（兩邊都冇講到，鏡像先捉到） | 舊 `CS_STREAK_V_SHIFT` 條**速度加性底**：巡航 len p50 | 實測 **22 px**（0 G 已拉丝）；舊版屏上永遠係嗰舊放射图案。參考圖 0 G 係**純圓點** |

⇒ 本版三刀：① **刪透視投影**（`z_q8`／`CS_FOCAL_Q8`／`CS_Z_NEAR/FAR`／反推出生半徑／消失點偏移
`CS_VP_*_GAIN` 成條路徑移除）；② **流速只食車速**、**丝長只食 |G|**（0 G ⇒ 圓點）；
③ 彎道用整數**剪切**取代偏移。連帶效應：中央禁區 `CS_R_IN` 20→**0**（平行場冇輻射中心，
「防中心過曝」呢條存在理由一齊消失，參考圖 r<60 係有點嘅）——環帶外沿閘照留，
閱讀區保護全部交俾「黑像素先寫」閘（即 §1 嘅閘②）。

---

## 1. 點解要呢個架構（本倉用實證換嚟嘅前提，§158 冇動呢一段）

| 事實 | 數值／出處 |
|---|---|
| 面板 | CO5300 466×466 RGB565 圓屏，QSPI 4-line @80 MHz |
| LVGL | 8.3.11，`full_refresh=1` ⇒ **任何一次 invalidate = 整屏 466×466 重組＋推送** |
| 整屏幀成本 | 實測 111–136 ms/幀（≈7–9 fps），§134／§140 枱架實測 |
| 推送模型 | ≈0.06 ms/行（§131），全屏 466 行 ≈ 28 ms 純匯流排 |
| 物件路之死 | 「1 粒全屏物件＋`DRAW_MAIN` 回調」每幀 invalidate 全屏 ⇒ ~116 ms/幀（§106／§122 充電環舊路徑死因）|
| 每粒子一物件 | 撐爆物件樹＋排版 ⇒ 直接否決 |

⇒ 本模組採**複寫路徑（fb 直寫）**：
- 有幀上屏時：搭 LVGL flush 順風車，喺 `flush_cb` 嘅「行距 466 切片」上直接改像素（`CyberStarfield::composite`，零額外推送）；
- 冇幀上屏（閒置幀）時：`CyberStarfield::present()` 自己用環直寫 API 推一條全寬 Y 帶（`CS_PUSH_MIN_MS` 節流 ≈30 Hz）。

**前景安全雙閘＋自擦除閉環**（誰先誰後都有意義，三條都要守）：
- ① 環帶外沿閘：`cs_in_band()` 平方比較，`r² > CS_R_OUT²`（226²）唔寫；§158 起 `CS_R_IN2 == 0`
  ⇒ 只剩外沿，但**判據形式唔准開第二份**（中央閱讀區保護全部由②承擔）；
- ② 黑像素先寫：目標 `*px != 0` ⇒ 跳過。AMOLED 背景恆黑，前景任何墨（數字／弧／環軌跡／光毯／徽章）
  落筆後必非黑 ⇒ 呢條先係「粒子永遠喺最底」嘅**真正載體**（讀取＋條件寫入，唔係 alpha 混合，鐵律 4）；
- ③ §152 self-erase：`hudRingFb()` 返回嘅 shadow 係**持久鏡像**（LVGL 只重繪髒區），舊星像素冇人清，
  而②又令新星畫唔過舊星頭上 ⇒「條碼堆積」係構造問題、唔係調參問題。
  每幀繪畫前先把「上幀**實際寫入**嘅一筆」逐像素擦回 0（條件 `*px == 上幀復原色`，精確匹配，§4.3）；
  推送帶＝「待擦 ∪ 待畫」聯集（`cs_active_band()`）；退 D 檔（`level→0`）照推一次把殘影擦清。

---

## 2. 訊號來源與刻度（含懸案）

### 2.1 來源鏈（錨點用符號，唔用行號）
```
raw76 車況幀
  → Raw76Codec：欄位註冊表 `X(accelLongitudinal, 432, 8, true)` ／ `X(accelLateral, 440, 8, true)`
  → Raw76Codec：`snap.accelLongitudinal = int8_t(vdfGetS(...))`（有號 8-bit tic）
  → Raw76Codec：`car.accelLongitudinal = s.accelLongitudinal`
  → NaviUI::update() 段尾（本模組**全倉唯一**呼叫點，同 gmeter 同一個 tick）：
       CyberStarfield::updateTelemetry((uint16_t)car.speed, (uint8_t)car.gear, now,
                                       car.accelLongitudinal, car.accelLateral);
       CyberStarfield::present(now);
```
兩欄係 **int8 tic**（±127）。§149 之前模組曾用 Δv/Δt 同 `v²·tanδ/L` 推算 ⇒ 已成條刪除，
本模組**冇自己嘅第二份物理**（呢條係硬約束 7，唔係作風問題）。

### 2.2 刻度（÷30 ≈ G）
```c
// CyberStarfield.h：CS_ACCEL_NUM_Q8 / CS_ACCEL_DEN / CS_G_CEIL_Q8
#define CS_ACCEL_NUM_Q8 128           // raw·128/15 ≡ raw/30 G
#define CS_ACCEL_DEN    15
#define CS_G_CEIL_Q8    768           // ±3.0 G 鉗位（raw ±127 ⇒ 理論 ±4.2 G）
```
```cpp
// CyberStarfield::updateTelemetry（§149 訊號衛生段）
const int32_t lon_target_q8 = cs_clampi(((int32_t)accel_lon * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                        -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
const int32_t lat_raw_q8    = cs_clampi(((int32_t)accel_lat * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                        -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
```
**刻度依據只有 2026-10-10 一日實車單樣本**（`Raw76Codec` 胎壓／加速度段原註）：
> 縱向在加速/動能回收時約在 +25 ~ −19 之間跳動；橫向過彎時約在 ±17 之間跳動。
> 可除以常數 30 來模擬 0.X G（例如 +25/30 ≈ +0.83G 加速）。

⇒ 常用換算（`g_q8 = raw·128/15`，C 向零截斷；**§158 口徑：`sf` ＝深度 1.0 時嘅丝長 px**）：

| raw tic | G | g_q8 | §158 下呢一格有乜（`sf`／色／流速）|
|---|---|---|---|
| 0 | 0 | 0 | `sf=0` ⇒ **全場圓點**（`CS_DOT_LEN=2` 以下走 dot 分支）；色＝青表；**§158d：圓點大細由 `dq` 分三帶**（遠 2 px／中 4 px／近 6 px，同格內三种尺寸並存＝遠近賬）|
| +4 | ≈0.13 | 34 | `sf = 34·46>>8 = 6` px；`g_q8 ≥ CS_HOT_MIN_Q8(32)` ⇒ **已食熱表**（⚠ 見 §8.3）|
| +8 | ≈0.25 | 68 | 轉折點 `CS_LEN_KNEE_Q8=64` 之上 ⇒ `sf = (64·46 + 4·11)>>8 = 11` |
| +25 | ≈0.83 | 213 | 倉內「日常加速」參考值 ⇒ `sf = (2944 + 149·11)>>8 = 17` |
| +41 | ≈1.35 | 349 | **參考圖档** ⇒ `sf = (2944 + 285·11)>>8 = 23` px |
| +90（鉗 768）| 3.0 | 768 | `sf = (2944 + 704·11)>>8 = 41` ⇒ **`CS_LEN_MAX=72` 未頂死，留頭份** |
| −19 | ≈−0.63 | −162 | `|G|` 食 ⇒ `sf = (2944 + 98·11)>>8 = 15`（又長又慢：流速俾 −G 拖慢）|
| ±17 | ≈±0.57 | ±145 | 橫向常見值 ⇒ 剪切 `shear_q8 = 145·90>>8 = 50` ⇒ 11.1° |
| ±127 | ≈±4.2 | ±768（鉗位）| 訊號衛生上限；剪切鉗 `CS_TILT_MAX=128`（±0.5 px/px ≈26.6°）|

（呢張表唔係人眼抄手：`hud_simulator_v2.py` 用同一組常數逐格斷言，`inject_scenarios --selfcheck`
閘 ⑧ 再委托 `cs_mirror_vs_firmware()` 對帳 ⇒ 固件郁一粒而鏡像冇跟，selfcheck 即報。）

### 2.3 速度／檔位
- `car.speed` 單位係 **km/h**（`TeslaSerial.h` 欄註）。
- `car.gear` 係字元 `'D'/'P'/'R'/'N'`；固件檔位仲裁（`TeslaSerial::ingestRaw76` 檔位段）：raw code 4 ⇒ `'D'`，
  而 **raw P 但 speed>0 ⇒ 修正成 `'D'`**（`OVR-SPEED` 分支），`HOLD` 時亦 ⇒ `'D'`。
- 本模組入場條件只有一句：`want_on = (gear == 'D')` ⇒ HOLD／低速蠕行都會入場（呢條係用家拍板，唔係 bug）。

---

## 3. 每幀管線（`updateTelemetry`，逐段）

呼叫點：**全倉唯一**一处（`NaviUI::update()` 段尾 `#if HUD_CYBERSTAR` 段），之後即刻
`CyberStarfield::present(now)`。本函數**只推幾何，唔碰 framebuffer**（寫入由
`composite`／`present` 兩條路負責）。

### 3.1 dt ＋幀號
```cpp
uint32_t dt = (s_last_now_ms == 0) ? 16u : (uint32_t)(now_ms - s_last_now_ms);
s_last_now_ms = now_ms;
s_frame_id++;                          // §152：self-erase 判「同幀唔准重擦」
dt = cs_clampi((int)dt, 8, 250);       // 幀距鉗位（同 §106 環口徑）
```
⚠ `cs_clampi((int)dt, 8, 250)` 呢兩個字面值就係 `CS_FRAME_DT_MIN/MAX` 嘅鏡像來源——
`cs_mirror_vs_firmware()` 係用正則由 `.cpp` 嗰條 literal 抽出嚟（呢度冇第二份常數可抄）。

### 3.2 淡入／淡出（唔准 alpha 混合 ⇒ LUT 上限逐級收）
```cpp
const bool want_on = (gear == 'D');
if (want_on) { if (s_level < CS_LEVELS) { static uint32_t acc = 0; acc += dt;
            while (acc >= 1000u / CS_FADE_STEP_PER_S && s_level < CS_LEVELS) {
                acc -= 1000u / CS_FADE_STEP_PER_S; s_level++; } } }
else if (s_level > 0) { static uint32_t acc_off = 0; acc_off += dt;
            while (acc_off >= 1000u / CS_FADE_STEP_PER_S && s_level > 0) {
                acc_off -= 1000u / CS_FADE_STEP_PER_S; s_level--; }
            if (s_level == 0) { s_g_lon_q8 = 0; s_g_lat_q8 = 0; s_brake_hold_until = 0;
                                s_hot = 0; s_shear = 0; } }   // 呢兩粒只俾「畫」用；擦除食逐粒憑證
if (s_level == 0) return;              // 完全退場唔算物理（省電）；殘影由 present() 擦
```
`CS_LEVELS 16`、`CS_FADE_STEP_PER_S 8` ⇒ 入／退場各 ≈2 s。累計用 dt 而唔靠幀數 ⇒
幀率浮動唔會改淡入速度。

### 3.3 EMA 跟隨（＋§151 微步補償）
```cpp
const int32_t a_lon = (256 * (int32_t)dt) / ((int32_t)dt + CS_TAU_LON_MS);   // τ=90 ms
int32_t step = ((lon_target_q8 - s_g_lon_q8) * a_lon) >> 8;
if (step == 0 && lon_target_q8 != s_g_lon_q8) step = (lon_target_q8 > s_g_lon_q8) ? 1 : -1;
s_g_lon_q8 += step;
const int32_t a_lat = (256 * (int32_t)dt) / ((int32_t)dt + CS_TAU_LAT_MS);   // τ=90 ms
step = ((lat_raw_q8 - s_g_lat_q8) * a_lat) >> 8;
if (step == 0 && lat_raw_q8 != s_g_lat_q8) step = (lat_raw_q8 > s_g_lat_q8) ? 1 : -1;
s_g_lat_q8 += step;
```
- 縱向 τ 90 ms（§157 由 180 收細：城市 0–60 緩速要 ≈0.36 s 落定）、橫向 τ 90 ms（入彎剪切唔准慢半拍）。
- 微步補償解決「`>>8` 截 0 ⇒ 永遠差住唔到目標」呢條停滯（§150 前實測停喺 −12 Q8 ≈ 0.05 G）；
  符號由 target 比較決定 ⇒ 構造上**過唔到頭**（唔會振鈴）。
- ⚠ 微步代表 0.004 G/幀嘅永久慢步：目標恆定時最終以 1 Q8 步爬，理論上會掠過目標 1 格再返返嚟；
  呢條係**已知取態**，唔係 bug。
- 負 G 先寫窗：`if (accel_lon < 0) s_brake_hold_until = now_ms + CS_BRAKE_HOLD_MS;`（食 raw 樣本，
  唔食 EMA 後值 ⇒ 見 §8.9）。

### 3.4 流速：**只食車速**（+G 加流、−G 拖慢，有下限）
```cpp
const int32_t v_q8 = ((int32_t)speed_kmh * 640) / 9;          // km/h→m/s 嘅 Q8（×256/3.6）
int32_t flow = CS_FLOW_BASE_Q8 + ((v_q8 * CS_FLOW_K_Q8) >> 8);
if (s_g_lon_q8 > 0)      flow += (flow *  s_g_lon_q8) >> CS_FLOW_G_SHIFT;
else if (s_g_lon_q8 < 0) flow -= (flow * (-s_g_lon_q8)) >> CS_FLOW_G_SHIFT;
if (flow < CS_FLOW_MIN_Q8) flow = CS_FLOW_MIN_Q8;
```
實算（`CS_FLOW_BASE_Q8=10240` ＝ 40 px/s；`CS_FLOW_K_Q8=1760` ＝斜率 6.875·(m/s)）：
v=0 ⇒ **40 px/s**（D 檔停紅燈都係活嘅場，唔准凍成壁紙）；111 km/h ⇒ **252 px/s**（參考圖 ~240 同量級）；
160 km/h ⇒ **346 px/s**；160 km/h ＋1.35 G ⇒ `flow += flow·349/512` ⇒ **581 px/s**（穿梭感主載體）。
下限 `CS_FLOW_MIN_Q8=5120` ＝ 20 px/s（−G 拖慢之後都要郁）。
⚠ 速度**唔准**再入丝長嗰條數：舊 `CS_STREAK_V_SHIFT` 條加性底就係 §0b 根三。

### 3.5 丝長：**只食 |G|**（0 G ⇒ 圓點；§157 折線形狀原樣搬嚟）
```cpp
const int32_t ag = (s_g_lon_q8 < 0) ? -s_g_lon_q8 : s_g_lon_q8;
const int32_t lo_seg = (ag < CS_LEN_KNEE_Q8) ? ag : CS_LEN_KNEE_Q8;
const int32_t hi_seg = (ag > CS_LEN_KNEE_Q8) ? (ag - CS_LEN_KNEE_Q8) : 0;
int L = (int)(((lo_seg * CS_LEN_K1) + (hi_seg * CS_LEN_K2)) >> 8);
L = cs_clampi(L, 0, CS_LEN_MAX);
s_streak_f = L;                               // §158 真相：深度 1.0 時嘅丝長 px（[CS] sf=）
s_ext_ladder = L / CS_LEN_EXT_STEP;           // ext= 貶做取證桶（0..6）
```
`CS_LEN_K1=46`（低段，≤`CS_LEN_KNEE_Q8=64`＝0.25 G＝日常城市帶）、`CS_LEN_K2=11`（高段收斂，唔准一踩就頂死）、
`CS_LEN_MAX=72`（封頂 ⇒ 光柵步數有界＋`CS_RAIL` 定義）。折線轉折點實測**連續**（`rl=+7 → sf=10`、
`+8 → 11`，唔准「死住一截再爆一档」——§156 已收嗰條賬；呢兩格由 `hud_simulator_v2 --selfcheck` 斷言）。

### 3.6 彎道剪切（取代消失點偏移：整場斜切，零三角函數、零逐粒除法）
```cpp
s_shear = cs_clampi(CS_LAT_SIGN * ((s_g_lat_q8 * CS_TILT_K) >> 8), -CS_TILT_MAX, CS_TILT_MAX);
```
`shear_q8` 嘅含義＝「每下行 1 px，X 橫移幾多 Q8 px」⇒ **丝越長越斜、成場平行**（正正係參考圖形態）。
`CS_LAT_SIGN`（出廠 +1）係符號 A/B 旋鈕——`accelLateral` 正負對應「向左／向右」未對駕駛員視角校過。
⚠ 剪切**只准郁 X**：Y 方向形態就係推送賬（§131 0.06 ms/行），X 恆全寬 0..465（§106g）。
`CS_TILT_K=90` ⇒ 斜角只同 `g_lat_q8` 有関（`shear_q8 = (g_lat_q8·90)>>8`）。下表全部由
`CsGPMirror` 現算（唔係手抄），斜角＝`atan(shear/256)`、橫移＝`72·tanθ`（封頂丝長）：

| 橫向 raw tic | g_q8 | shear_q8 | 斜角 | 72 px 丝橫移 |
|---|---|---|---|---|
| +2（≈0.05 G）| 17 | 5 | 1.1° | 1 px |
| +8 | 68 | 23 | 5.1° | 6 px |
| +15（0.5 G）| 128 | 45 | 10.0° | 13 px |
| +17（實車彎道常見）| 145 | 50 | 11.1° | 14 px |
| +30（1.0 G）| 256 | 90 | 19.4° | 25 px |
| ≥+43（≈1.42 G↑）| 366↑ | **128（鉗死）** | 26.6° | 36 px |

⚠ 兩條未收口（唔准當已證，見 §8.2）：
① **斜率工作點**：1.0 G 已係 19.4°、≈1.42 G 就頂到 `CS_TILT_MAX` ⇒ 大彎可能過猛、小彎偏直；
② **參考圖嗰 2.4° 冇橫向 G 佐證**——用家俾嘅 2.4° 絲條偏斜出自「160 km/h @ +1.35 G」嗰張圖，
而本模型嘅縱向 G **唔推任何斜度**（只推丝長＋色）⇒ 嗰 2.4° 只能係「該幀另有 ~0.05 G 橫向」
（本表第 1 行剛好 1.1°，比參考細 2.2×）或者「參考圖絲條本身唔嚴格垂直」，兩樣都未定。
`CS_TILT_K`／`CS_LAT_SIGN` 一律留做枱架 A/B 旋鈕，唔准靠呢張表宣稱已對齊。
`CS_LAT_SIGN`（出廠 +1）係符號 A/B 旋鈕——`accelLateral` 正負對應「向左／向右」未對駕駛員視角校過。
⚠ 剪切**只准郁 X**：Y 方向形態就係推送賬（§131 0.06 ms/行），X 恆全寬 0..465（§106g）。

### 3.7 色調表：一刀決定成場係「青」定「紅雨」
```cpp
const bool brake_hold = ((uint32_t)s_last_now_ms < s_brake_hold_until);
s_hot = ((ag >= CS_HOT_MIN_Q8 && (CS_HOT_ON_POS_G || s_g_lon_q8 < 0)) || brake_hold) ? 1 : 0;
```
- 逐粒形態**唔再揀表** ⇒ 唔留第二份口徑（要嘛全場紅、要嘛全場青）。
- `CS_HOT_MIN_Q8=32`（0.125 G）：0 G 必須留返青點 ⇒ 呢條先至有「圓點→紅雨」對比。
- ⚠ `CS_HOT_ON_POS_G=1` 跟用家參考圖（+1.35 G 係紅），同 §148「只有回收先紅」**直接衝突** ⇒
  做掣唔做辯論，枱架目測先收口（§8.3）。
- 煞車保持窗（`CS_BRAKE_HOLD_MS=500`）照 §155 口徑食熱表；丝長同色**兩條閘唔混用**。

### 3.8 逐粒推進＋形態（每粒三次移位乘法、零除法）
```cpp
const int32_t base_q8 = (flow * (int32_t)dt) / 1000;          // 深度 1.0 每幀 px（Q8）
for (int i = 0; i < CS_MAX_PARTICLES; i++) {
    CsParticle& p = s_p[i];
    p.y_q8 += (base_q8 * (int32_t)p.dq) >> 8;                 // 深度直接入流速 ⇒ 近嘢行得快
    // flow 恆正 ⇒ 只可能由底邊出場（頂邊出場構造上唔存在 ⇒ 唔使寫第二條分支）
    if ((int)(p.y_q8 >> 8) > CS_C + CS_RAIL) { cs_respawn(p); continue; }

    int ln = (int)((L * (int32_t)p.dq) >> 8);
    if (ln > CS_LEN_MAX) ln = CS_LEN_MAX;                     // 封頂 ⇒ 光柵步數有界
    p.ln = (uint8_t)ln;

    const int hy = (int)(p.y_q8 >> 8);
    p.visible = (cs_in_band(p.x, hy) || cs_in_band(p.x, hy - (ln > 0 ? ln - 1 : 0))) ? 1 : 0;
}
```
世界模型：**無透視**。每粒只有三樣嘢——列 `x`（重生後恆定＝平行場嘅「軌道」）、頭行 `y_q8`
（每幀 `+flow·dt·dq`）、深度 `dq`（Q8.8，`CS_DQ_MIN_Q8=128`..`CS_DQ_MAX_Q8=640`＝0.5..2.5×）。
`dq` 一粒決定**快／長／粗／亮＋圆點大細（§158d）五件事，全部單調同向** ⇒ 唔使五條旋鈕互相扯皮
（參考圖逐粒長短 17..60 px、峰亮 73..248 嘅散布就係呢度嚟）。
⚠ 大細呢條**只喺圆點分支存在**（`ln ≤ CS_DOT_LEN` ⇒ `cs_dot_tier(dq)` 三帶 2/4/6 px）；
拉丝形態嘅粗細一向由 `CS_LW_BASE + dq>>8` 管，兩條路靠 `ln` 分流，§158d 冇碰呢邊一個 byte
（host 端口 city／warp／regen／corner 四格 ink 逐字冇變，見 §7.1b）。
_wrap plane_ `CS_RAIL = CS_R_OUT + CS_LEN_MAX = 298`：頭未入帶就唔畫，但尾已經可以落帶
⇒ 帶閘自然裁切（丝出邊係**縮短**，唔係「一離帶就成粒消失」），唔准開第二判據。
可見性只睇頭／尾兩點；推送帶聯集統一由 `cs_active_band()` 計，唔喺呢度積 y。

### 3.9 重生（密度主槓桿）
```cpp
static void cs_respawn(CsParticle& p) {
    int dx = 0;
    for (int tries = 0; tries < 8; tries++) {
        const int ax = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        const int ay = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        if (ax * ax + ay * ay <= CS_R_OUT2) { dx = ax; break; }
        if (tries == 7) dx = 0;
    }
    p.x = (int16_t)(CS_C + dx);
    p.y_q8 = (int32_t)(CS_C - CS_RAIL) << 8;      // 頭喺盤頂外面：丝由「冇」慢慢伸入帶
    p.dq = (uint16_t)(CS_DQ_MIN_Q8 + (cs_rng32() % (CS_DQ_MAX_Q8 - CS_DQ_MIN_Q8 + 1)));
    p.ln = 0; p.visible = 0;
}
```
抽樣口徑：喺 `[-226, 226]²` 方內抽、只收盤內 ⇒ **列 dx 嘅邊緣分佈 ∝ 弦長**（中心密、邊緣疏，
同參考圖密度梯度對齊）。⚠ 唔准改做「dx 直接均勻」，否則兩側過密成柵欄。
8 次全唔中嘅兜底係中心列（miss 機率 `(1−π/4)^8 < 4e-6`）——寧願犧牲均勻度都唔准浮點歸一化。
`cs_rng32()` 係 xorshift32（零分配、可重現，seed `0x9E3779B9`）。
`init()` 把成池 `y_q8` 喺成條軌道 `[頂, 底]` 均勻铺开 ⇒ 唔准粒粒由頂邊排成一支隊落嚟。

---

## 4. 光柵化／自擦除閉環

### 4.1 單一寫入口（逐像素雙閘）
```cpp
static inline void cs_put(uint16_t* buf, int y_base, int y_first, int y_last,
                          int x, int y, uint16_t col, int erase) {
    if ((uint32_t)x >= CS_SCREEN) return;                    // 一次比較食晒 x<0／x≥466
    if (y < y_first || y > y_last || (uint32_t)y >= CS_SCREEN) return;
    if (!cs_in_band(x, y)) return;                           // 外沿閘（§158：R_IN=0）
    uint16_t* px = &buf[(size_t)(y - y_base) * CS_SCREEN + x];
    if (erase) { if (*px == col) { *px = 0; s_stat_px++; } return; }   // 只認得上幀自己寫嘅色
    if (*px == 0) { *px = col; s_stat_px++; }                // 黑像素先寫（前景墨自保）
}
```

### 4.2 footprint 只有一份真相：`cs_foot_y`（§158d：圓點多咗一個尺寸帶參數）
```cpp
// §158d：圓點尺寸帶——只食**已存在**嘅 dq（唔新開逐粒旋鈕）
static inline int cs_dot_tier(int dq) {
    return (dq >= CS_DOT_T2_Q8) ? 2 : (dq >= CS_DOT_T1_Q8 ? 1 : 0);
}

static inline void cs_foot_y(int hy, int ln, int t, int* lo, int* hi) {
    if (ln > CS_DOT_LEN) { *lo = hy - (ln - 1); *hi = hy; return; }  // 豈列丝：頭向上排 ln 格
    if (t == 0)          { *lo = hy;            *hi = hy + 1; }      // 远：核心 2×2
    else if (t == 1)     { *lo = hy - 1;        *hi = hy + 2; }      // 中：4×4 盒
    else                 { *lo = hy - 2;        *hi = hy + 3; }      // 近：盒＋四支暗暈臂
}
```
⚠ `cs_paint_slice` 嘅**收口判據**同 `cs_active_band` 嘅**推送帶**必須食呢同一個函數：
兩者各寫各嘅 ±1 就構造上收唔到口（§155d 嗰刀教開嘅訓）。
⚠ §158d 把呢條紀律**測試過一次**：草案第一版把尺寸帶寫成 `side = 2·(t+1)` 一般式，footprint 卻漏咗
手臂兩行 ⇒ host 端口退場後 `residual_px=24`（正正係 §152 嗰類留渣）。故三帶几何一律**逐帶寫明**，
唔准用一條公式推「大細＋暈」，而收口判據同推送帶必食**同一份** `t`（繪製側現算、擦除側食憑證 `plw`）。
加粗一律只向 **X** ⇒ 拉丝行數完全由 `ln` 決定；圓點三帶嘅行數（2/4/6）全部落在原本 6 行預算**以內**
⇒ 帶聯集只会唔增加（host 端口實測巡航推送帶 441→438 行）。

### 4.3 兩形態一筆過：`cs_stroke`（§158：連 Bresenham 都唔使）
```cpp
static inline uint16_t cs_stroke_col(const uint16_t* lut, int i, int ln, int li) {
    int k = (i < 3) ? li : (li - (i * li) / ln);   // 頭 3 格食 li（亮頭），之後線性衰到 1（尖尾）
    if (k < 1) k = 1;
    return lut[cs_clampi(k, 0, CS_LEVELS - 1)];
}

static void cs_stroke(uint16_t* buf, int y_base, int y_first, int y_last,
                      int hx, int hy, int ln, int lw, int li,
                      const uint16_t* lut, int shear, int erase) {
    if (ln <= CS_DOT_LEN) {                                   // —— 圆點：lw 欄呢度＝尺寸帶 t ——
        // t=0 無盒無臂 ⇒ 核心唔准抬級（抬咗就「遠嘅細但最亮」，深度判詞反向）
        const uint16_t c_core = lut[cs_clampi(li + (lw ? CS_DOT_CORE_BOOST : 0), 0, CS_LEVELS - 1)];
        if (lw == 0) {                                        // 远：核心 2×2
            for (int dy = 0; dy <= 1; dy++)
                for (int dx = 0; dx <= 1; dx++)
                    cs_put(buf, y_base, y_first, y_last, hx + dx, hy + dy, c_core, erase);
            return;
        }
        const uint16_t c_box  = lut[cs_clampi(li - 1, 0, CS_LEVELS - 1)];
        for (int dy = -1; dy <= 2; dy++) for (int dx = -1; dx <= 2; dx++) {   // 中：4×4 盒
            const bool core = (dx >= 0 && dx <= 1) && (dy >= 0 && dy <= 1);
            cs_put(buf, y_base, y_first, y_last, hx + dx, hy + dy, core ? c_core : c_box, erase);
        }
        if (lw < 2) return;                                   // t=1：盒到此為止（跨 4 px）
        const uint16_t c_halo = lut[cs_clampi(li - 5, 0, CS_LEVELS - 1)];     // 近：＋四支暗暈臂
        static const int8_t kArm[4][2] = { {-2, 0}, {3, 1}, {0, -2}, {1, 3} };
        for (int k = 0; k < 4; k++)
            cs_put(buf, y_base, y_first, y_last, hx + kArm[k][0], hy + kArm[k][1], c_halo, erase);
        return;
    }
    for (int i = 0; i < ln; i++) {                            // —— 豈列丝＋整數剪切 ——
        const int yy = hy - i;
        const int xx = hx + ((shear * i) >> 8);               // 負 shear 向 X− 斜（算術右移＝確定性）
        const uint16_t col = cs_stroke_col(lut, i, ln, li);
        const int w = (i + 4 < ln) ? lw : 1;                  // 尾 4 格收返 1 px ⇒ 尖尾
        for (int d = 0; d < w; d++)
            cs_put(buf, y_base, y_first, y_last, xx + d, yy, col, erase);
    }
}
```
- 「頭亮尾暗」由**實色梯級**提供（`cs_stroke_col`），唔係 alpha 混合（鐵律 4）；
  繪製／擦除兩條路共用呢個**純函數** ⇒ 色必然對稱。
- **落筆次序＝頭先行**：黑像素閘係先到先得 ⇒ 最亮嘅色必然據住頭位；冪等口徑照守（同輸入＋同次序，
  邊幀、邊個 slice 先畫都一樣）。
- ⚠ `lw` 呢粒欄位係**雙義**嘅（§158d）：拉丝時＝線寬 px（2..4），圆點時＝尺寸帶 t（0/1/2）。
  兩條路靠 `ln ≤ CS_DOT_LEN` 分流，構造上撞唔到；憑證 `plw` 存同一份 ⇒ 擦除必然對稱。
- 深度線索交俾**亮度＋線寬＋圆點尺寸帶**（全部由 `dq` 單調推出），**唔**交俾「近大遠小」嘅
  **透視投影**（z／焦距／反推出生半徑已刪，見 §9）：呢度嘅「大細」係三格離散帶，唔係由距離連續
  推尺度 ⇒ 同 §158 删透視嘅立論冇衝突（透視問題係「射線由中心发散」，唔係「有冇深度」）。

### 4.4 先結清、後繪畫（`cs_paint_slice`）＋ 三條收斂紀律
```cpp
static void cs_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    const bool drawing = (s_level > 0);
    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        CsParticle& p = s_p[i];
        if (p.pdrawn && p.phid != s_frame_id) {                 // ① 結清上幀一筆（同幀多區只准擦一次）
            cs_stroke(buf, y_base, y_first, y_last, p.phx, p.phy, p.pln, p.plw, p.pli,
                      p.plut ? s_lut_hot : s_lut_cyan, p.pshear, 1);
            int lo, hi; cs_foot_y(p.phy, p.pln, p.plw, &lo, &hi);   // 圆點：plw 存嘅就係尺寸帶
            const int lo_c = cs_clampi(lo, 0, CS_SCREEN - 1);   // §155d：收口必食**鉗後**範圍
            const int hi_c = cs_clampi(hi, 0, CS_SCREEN - 1);
            if (lo_c >= y_first && hi_c <= y_last) p.pdrawn = 0;
        }
        if (!drawing || !p.visible) continue;
        if (p.pdrawn && p.phid != s_frame_id) continue;         // 收斂紅線：未成條結清 ⇒ 唔准畫新筆
        const int hy = (int)(p.y_q8 >> 8);  const int ln = p.ln;
        int li = cs_clampi(CS_LI_BASE + (int)(p.dq >> 6), 0, CS_LEVELS - 1);   // 7..15，「近嘢亮」
        const int ceiling = (s_level - 1) - (ln <= CS_DOT_LEN ? CS_DOT_CORE_BOOST : 0);
        if (li > ceiling) li = ceiling;                         // 淡入上限要預留核心抬級
        if (li < 0) continue;                                   // 淡出中：呢粒已黑到唔使畫
        // ⚠ `lw` 雙義（§158d）：圆點時＝尺寸帶 0/1/2（cs_dot_tier），拉丝時＝線寬 px（2..4）
        const int lw = (ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq)
                                          : CS_LW_BASE + (int)(p.dq >> 8);
        const int hot = s_hot;
        cs_stroke(buf, y_base, y_first, y_last, p.x, hy, ln, lw, li,
                  hot ? s_lut_hot : s_lut_cyan, s_shear, 0);
        p.phx = p.x; p.phy = (int16_t)hy; p.pln = (uint8_t)ln; p.plw = (uint8_t)lw;
        p.pli = (uint8_t)li; p.plut = (uint8_t)hot; p.pshear = (int16_t)s_shear;
        p.phid = s_frame_id; p.pdrawn = 1;
    }
}
```
**憑證口徑（§156 紀律照守＋§158 升級）**：erase 由**存入嘅繪製輸入**（`phx/phy/pln/plw/pli/plut/pshear`）
復原，喺擦除嗰幀**唔讀任何會郁嘅全域狀態**。
- §156 之所以要存三粒色值，係因為嗰陣幾何（mid）可重算而色值唔可（`s_level` 兩幀之間會郁 ⇒
  重算色 ≠ 寫入色 ⇒ `*px==col` 唔匹配 ⇒ 條碼漏；鏡像實測：存實際色值殘影 **0**、只存 `li` 重算殘影 **332**）。
- §158 把 `cs_stroke` 做成「輸入 → 逐格色」嘅純函數，而所有輸入嘅浮動源（`s_level`／`s_hot`／`L`／`shear`）
  已經喺落筆嗰幀 capture ⇒ 擦除嗰幀重算必然得出同一個色 ⇒ 存**輸入**就夠（唔使再存色值）。
  同一條規兩版都係：**唔准喺擦除嗰幀讀任何會郁嘅全域狀態。**
- ⚠ `pshear` 必存**逐粒**值而唔准食全域：`updateTelemetry` 與 `composite`/`present` 嘅呼叫次數配對
  唔係本模組可以假設嘅事；全域剪切一旦跨幀變（入彎中右腳郁），斜線每一列都會擦錯一格 ⇒ **永遠留渣**。

三條收斂紀律（呢度最容易出错，AI 請重點驗）：
1. **partial erase 唔准結清** `pdrawn`（只有成筆喺同一個 slice 內先清旗）；
2. **上幀一筆未成條結清 ⇒ 本幀唔准畫新筆**（否則憑證被覆蓋，舊線餘渣永遠 leak）；
3. 帶聯集（§5.2）必須包含待擦筆 ⇒ 下一幀必然收口。

`§155d` 修正咗呢套紀律入面一個真 bug：舊收口判據攞**未鉗面板**嘅 trace Y 同 slice 比較，而屏外像素
構造上寫唔落 ⇒ 永遠收唔到口，粒永久卡喺 `pdrawn=1`（每幀白擦一筆擦唔到嘅線＋再也画唔出新筆）。
host 鏡像重現：第 ~1800 幀屏上亮粒**歸零**（呢條先係用家「越睇越冇嘢」嘅真兇）。

### 4.5 色彩 LUT（16 級實色，查表即色，冇混合）
```cpp
static DRAM_ATTR uint16_t s_lut_cyan[CS_LEVELS] = {
    0x02CC, 0x032D, 0x036F, 0x03D0, 0x0431, 0x0492, 0x04D4, 0x0535,
    0x0596, 0x05F7, 0x0639, 0x069A, 0x16FB, 0x275C, 0x379E, 0x47FF };
static DRAM_ATTR uint16_t s_lut_hot[CS_LEVELS] = {
    0x3061, 0x3081, 0x38A2, 0x40C2, 0x48E3, 0x5103, 0x6124, 0x6944,
    0x7965, 0x8985, 0x99C6, 0xA9E6, 0xBA87, 0xD348, 0xE4ED, 0xFE92 };
static_assert(CS_LEVELS == 16, "LUTs are 16-entry by construction");
```
- 青（0 G／巡航）：`0x02CC` 暗青（肉眼級）→ 級 11 純青 → 級 12..15 加 R 做白熱頭 → `0x47FF`。
- 熱（§158 重建，由用家參考圖**逐粒取色**反推：body 深紅 (48,12,8) → 中段 (120,44,40) →
  (168,60,48) → 只有頭段先至到琥珀白 (248,208,144)，量化後亮度梯單調）：
  最低一格就係為咇住「底唔准黑到睇唔到」，琥珀只佔頂兩級 ⇒ 成場讀落係「紅雨」唔係「橙霧」。
- §155 條規照守：地基唔准降返落「從純黑無感浮現」嗰三格（用家判詞「在屏上看很不明顯」）。
- ⚠ self-erase 認「上幀色 ＋ 上幀表號 `plut`」兩樣 ⇒ 兩張表就算有同值格都唔會互相擦錯。

---

## 5. 推送路徑（复用 §106 環直寫 API）

### 5.1 attach／composite 掛鉤
```cpp
// main.cpp（`setup()` 內，環直寫 attach 之後順手掛）
static CyberStarfield::Port s_cs_port = { hudRingFb, hudRingPushRect };
CyberStarfield::init();
CyberStarfield::attach(&s_cs_port);

// main.cpp `flush_cb` 三處（合併推送 shadow 切片／draw buffer 切片／整屏）
CyberStarfield::composite(&s_panelShadow[(uint32_t)bb.y1 * SCREEN_WIDTH], bb.y1, bb.y2);
```
順序：環行複寫 → **星場複寫** → `Cache_WriteBack_Addr` ⇒ 星場像素一併落 PSRAM，
而黑像素閘天然贏唔過環／前景。

### 5.2 自主補推（閒置幀）＋ 帶聯集
```cpp
static bool cs_active_band(int* y0o, int* y1o) {
    int y0 = CS_SCREEN, y1 = -1;
    for (each particle) {
        int lo, hi;
        if (p.pdrawn && p.phid != s_frame_id) {                 // 待擦：plw 存嘅就係 §158d 尺寸帶
            cs_foot_y(p.phy, p.pln, p.plw, &lo, &hi);
        }
        if (s_level > 0 && p.visible) {                         // 待畫：圆點帶要現計（线分支唔食 t）
            const int t = (p.ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq) : 0;
            cs_foot_y((int)(p.y_q8 >> 8), p.ln, t, &lo, &hi);
        }
    }
    if (y1 < y0) { s_band_rows = 0; return false; }
    const int yc0 = cs_clampi(y0, 0, CS_SCREEN - 1);
    const int yc1 = cs_clampi(y1, 0, CS_SCREEN - 1);
    s_band_rows = yc1 - yc0 + 1;                     // ×0.06 ms（§131）就係推送賬
    *y0o = yc0; *y1o = yc1; return true;
}

bool CyberStarfield::present(uint32_t now_ms) {
    if (!s_port || !s_port->fb || !s_port->push_rect) return false;
    int ry0, ry1;
    if (!cs_active_band(&ry0, &ry1)) return false;   // 冇痕要擦亦冇星要畫 ⇒ 唔碰面板
    if (s_last_push_ms != 0 && (uint32_t)(now_ms - s_last_push_ms) < CS_PUSH_MIN_MS) return false;
    const int y0 = cs_clampi(ry0, 0, CS_SCREEN - 1), y1 = cs_clampi(ry1, 0, CS_SCREEN - 1);
    uint16_t* fb = s_port->fb();  if (!fb) return false;
    cs_paint_slice(fb, 0, y0, y1);
    s_port->push_rect(0, y0, CS_SCREEN - 1, y1);     // X 恆 0..465（§106g 紅線）
    s_last_push_ms = now_ms;  return true;
}
```
`hudRingPushRect` 內部：偶數對齊（CO5300 GRAM 以 2 px 為最小寫入單位）、`RG_YBAND` 模式鎖全寬、
掃描線閘（可選）、`writeAddrWindow` + `writePixels`（1024 px 一筆）。
⚠ 只要仲有 `pdrawn` 未結清，`present()` 就唔准早退（退 D 檔嗰一下就靠呢條把殘影擦走）。

⚠ **計量盲點（AI 必需要知）**：`[FRAMESTAT]`／`[FLUSH_STAT]` 只計 **LVGL flush_cb** 嗰啲輪次，
環直寫推送（星場／雷達）**結構上睇唔到**。星場自己嘅賬只能靠 `[CS] rows=`／`px=` ＋ fps 差推。
同理：靜態前景下（定速行車）`fr=0 render p50=0` ⇒ 呢個 A/B 一定要揾**有动效嘅行程**先有意。

### 5.3 取證行（1 Hz，`HUD_DEBUG_UI`）
```
[CS] lon= lat= lvl= act= v= rl= rr= sf= ext= rows= px=
```
§158 判詞口徑（**sf= 語義再變一次**）：
- `sf=` = **深度 1.0 時嘅丝長 px**（0..`CS_LEN_MAX`=72）⇒ 判「油門→拉丝」就睇 sf 有冇跟 **|rl|**
  連續爬，而**唔係**跟 `v=`；0 G 必須落返 `CS_DOT_LEN` 以下（先至有「圓點→紅雨」對比——呢條就係本版主判詞）。
- `ext=` = `sf / CS_LEN_EXT_STEP(12)` 取證桶（0..6），前端／工具冇人 parse，改口徑安全。
- `rl=/rr=` 就係總線 raw tic ⇒ 同 `lon=/lat=`（EMA 後 q8）一齊睇先量到「÷30 刻度啱唔啱」。
- `rows=` × 0.06 ms ＝本模組嘅**推送賬**；`px=`（讀後歸零）÷ 幀率 ＝每幀**光柵嘗試粒數**。

---

## 6. 常數總表（值＝2026-10-19 §158 出廠 ＋ §158d 三帶兩粒，後者**未上板**）

| 常數 | 值 | 含義 | 郁佢嘅后果 |
|---|---|---|---|
| `CS_SCREEN`/`CS_C` | 466 / 233 | 面板／圓心 | — |
| `CS_R_IN`/`CS_R_IN2` | **0 / 0**（§158，舊 20）| 中央禁區歸零 | 平行場冇輻射中心 ⇒「防中心過曝」存在理由消失；閱讀區保護全部交俾黑像素閘 |
| `CS_R_OUT`/`2` | 226 / 51076 | 外沿閘（圓半徑 233 − 226 ＝ **7 px** 保護帶）| 影響出帶判定＋`CS_RAIL` 定義 |
| `CS_MAX_PARTICLES` | **52**（§158，44→52）| 池 | 密度主槓桿；DRAM 52×28 B＝**1.46 KB**（舊 44×48＝2.11 KB，**反而減**，因為唔再存世界座標）；`static_assert(sizeof(CsParticle)==28)` 鎖死 |
| `CS_DQ_MIN_Q8`/`MAX` | 128 / 640 | 深度 0.5..2.5×（跨度 5×）| 就係場嘅「深度感」本體：快／長／粗／亮＋圆點大細一次過跟 dq（§158d 三帶閘門 `CS_DOT_T1/T2` 就係喺呢段跨度上切）|
| `CS_RAIL` | 298 = `R_OUT + LEN_MAX` | wrap 平面 | 細過 `LEN_MAX` 會喺頂邊「整條丝突然出現」 |
| `CS_FLOW_BASE_Q8` | 10240（40 px/s）| v=0 漂移 | 歸零 ⇒ 停紅燈變壁紙（用家判詞：唔准） |
| `CS_FLOW_K_Q8` | **1760**（6.875·m/s）| 流速斜率 | 111 km/h ⇒ 252 px/s、160 ⇒ 346；**未收口**（§8.4）|
| `CS_FLOW_G_SHIFT` | 9 | +G 加流（1.35 G ⇒ ×1.68）| 穿梭感主載體；細=G 對流速越強 |
| `CS_FLOW_MIN_Q8` | 5120（20 px/s）| −G 下限 | 唔准凍住 |
| `CS_LEN_K1`/`KNEE`/`K2` | **46 / 64 / 11** | 丝長折線（低段陡、高段收斂）| 轉折點 0.25 G＝日常城市帶上界；§157 形狀原樣搬嚟、單位由「係數」改做「px」|
| `CS_LEN_MAX` | 72 | 丝長封頂 | 光柵步數有界＋`CS_RAIL` 定義；3.0 G 先至 41 px ⇒ 有頭份 |
| `CS_DOT_LEN` | 2 | `ln ≤` 呢格 ⇒ 畫圓點唔畫線 | 0 G 形態由呢條決定（參考圖 0 G＝圓點場）；**呢格以下先有「大細」問題**（拉丝嘅粗細一向由 `CS_LW_BASE`+dq 管，§158d 唔關佢事）|
| `CS_LEN_EXT_STEP` | 12 | `[CS] ext=` 取證桶寬（sf/12 ⇒ 0..6）| 僅取證，唔係繪製輸入 |
| `CS_LW_BASE` | 2 | 線寬 = 2 + dq>>8 ⇒ 2..4 px（**僅拉丝**；圆點時 `lw` 欄改承載尺寸帶，見 §4.3）| 只向 X 生長 ⇒ 零推送賬；參考實測 2.1..4.8 |
| `CS_LI_BASE` | 5 | 頭部亮度級 = 5 + dq>>6 ⇒ 7..15 | 「近嘢亮」；參考峰 73..248 |
| `CS_DOT_CORE_BOOST` | 3 | 圆點核心抬級（有盒嘅帶先食）| 淡入上限要預留呢 3 級，否則頭 0.4 s 核心直接頂最亮（淡入等於冇做）；**§158d：t=0 無盒 ⇒ `lw==0` 構造上唔食抬級**，否則「遠嘅細但最亮」＝深度判詞反轉 |
| `CS_DOT_T1_Q8` | **256**（§158d）| dq &lt; 呢格 ⇒ 最遠帶 t=0（2×2 核心）| 占 dq 跨度 128..640 嘅 **25%**；調低 ⇒ 遠帶變少、ink 回升；調高過 512 ⇒ 三帶退化，遠近賬消失（V2 閘 7d 釘住「無一帶少過 20%」）|
| `CS_DOT_T2_Q8` | **512**（§158d）| dq ≥ 呢格 ⇒ 最近帶 t=2（4×4＋四臂，跨 6 px）| 占跨度 **25%**；呢格以下係 t=1（4×4 盒）；**近帶几何照 §158 原版一字唔改** ⇒ 本批唔係「把場縮細」。⚠ 25% 係**理論**跨度占比，唔係池樣本：本次種子 `dq ≥ 512` 得 6/52 粒（11.5%）⇒ 見 §8.7① |
| `CS_TILT_K` | **90** | 剪切斜率 | **未收口**：raw +2 tic 只有 1.1°、1.0 G 已 19.4° ⇒ 斜率工作點＋參考圖 2.4° 嘅橫向 G 佐證都未定（§8.2）|
| `CS_TILT_MAX` | 128（±0.5 px/px ≈26.6°）| 剪切鉗位 | 唔准橫向 G 把場扳到橫躺 |
| `CS_LAT_SIGN` | +1 | 剪切符號 A/B 旋鈕 | **未收口**，只能喺車上答（§8.1）|
| `CS_HOT_MIN_Q8` | 32（0.125 G）| 切熱表門檻 | 呢格令城市 tip-in（+4 tic ⇒ 34）已經全場紅 ⇒ 懸案（§8.3）|
| `CS_HOT_ON_POS_G` | **1** | 1=加速都食熱表（照參考圖）；0=退回 §148 | 同 §148 衝突 ⇒ 做掣唔做辯論 |
| `CS_ACCEL_NUM_Q8`/`DEN` | 128 / 15 | raw→G（÷30）| **刻度懸案，只准郁呢一对**（§8.1）|
| `CS_G_CEIL_Q8` | 768 | ±3.0 G 鉗位 | 訊號衛生 |
| `CS_TAU_LON_MS`/`LAT` | 90 / 90 | EMA τ | 城市 +4tic 落定 ≈0.36 s；代價＝纹波（丝長抖 <1 px）|
| `CS_BRAKE_HOLD_MS` | 500 | 熱調保持窗 | 決定煞車色滯後 |
| `CS_PUSH_MIN_MS` | 33 | 自主補推節流 ≈30 Hz | 落刀次序第一位（最便宜嘅省錢刀）|
| `CS_LEVELS`/`FADE_STEP_PER_S` | 16 / 8 | 淡入級數／速度 | 入退場 ≈2 s |

（`CS_VZ_*`／`CS_VP_*_GAIN`／`CS_FOCAL_Q8`／`CS_Z_NEAR/FAR`／`CS_STREAK_V_SHIFT`／`CS_STREAK_F_MAX`
／`CS_PX_WIDE`／`CS_R_SPAWN_OUT` 全部已連同透視路徑一齊刪走——見 §9，唔准当仍然存在。）

---

## 7. 已實測證據（唔係推測；AI 可反駁但請用同一套量法）

### 7.1 鏡像／端口（host，逐字對抄固件整數路徑：xorshift32＋C 向零截斷，`dt=33 ms`）
**形態對帳**（呢條先係 §158 嘅立論基礎）：

| 量 | 舊徑向模型（§157）| 參考圖 | §158 平行剪切場 |
|---|---|---|---|
| `corr(丝長, 距中心半徑)` | **+0.92**（＝放射圖案）| **+0.09** | 結構上無相關（丝長只食 `\|G\|·dq`，同位置脫鈎）|
| 0 G 巡航丝長 | len p50 **22 px**（速度加性底）| 純圓點 | `sf=0` ⇒ dot 分支，35 粒 6 px 圓粒（參考 33 粒 5–6 px）；**§158d 起 35 粒按 `dq` 分三帶 2/4/6 px（12/20/3 粒）⇒ 見 §7.1b，兩版本皆未上板判「大細」** |
| 1.35 G 丝長散布 | 一齊長一齊短（∝半徑）| p10 17／p50 27／p90 39／max 60 | p50 **29**／p90 **49**／max **53** px（`ln = L·dq`）|
| 屏上可見粒數 | — | 33 粒 | 巡航 **35**／+1.35 G **38** 粒（`CS_MAX_PARTICLES` 44→52 嘅依據）|

**成本**：巡航 0 G ink **700 px/幀**；+1.35 G ink **3,026 px/幀**；推送帶 **441..461 行**
⇒ 自主補推上界 ≈27 ms（§131 模型）。**DRAM**：52×28 = **1,456 B**（舊 44×48 = 2,112 B，減 656 B）。
**收斂**：同 §155/§156 嗰套（繪製 ≡ 擦除、退場全黑、`pdrawn` 歸零）——口徑冇改，改嘅係幾何。

### 7.1b §158d 圓點三帶（host 端口 A/B，**未上板**）
（`/tmp/cs158/fw158.py` 係一次性驗證端口、**冇入倉**，每次要用就照 §7.1 口徑逐字重抄固件整數路徑；
掣喺環境變數唔喺源码 ⇒ 兩條命令之外零差別。）
同一端口、同一 xorshift 種子、同一 300 幀，唯一分別係一個環境掣：
`CS_TIERS=off python3 /tmp/cs158/fw158.py` ⇒ 圆點一律食最近帶（幾何逐字退回 §158 原版）；
`CS_TIERS=on`（預設）＝落地版。以下全部係嗰兩條命令嘅實際輸出：

| 量（巡航 111 km/h @0 G）| §158 原版（`off`）| §158d（`on`）| 判嘅係乜 |
|---|---|---|---|
| 屏上粒數 | 35 | **35** | 密度冇郁 ⇒ 本批唔係「把場縮細」，係「把遠嘅收返」|
| 逐粒外接高 h p50/p90/max | **6/6/6**（成場一樣大 ⇒ 遠近淨餘亮度）| **4/4/6** | 「快嘅大粒、慢嘅細粒」呢條賬構造上建立咗 |
| 三帶粒數（按 `dq` 分帶）| — | 遠 12／中 20／近 **3** | ⚠ 見下面第 1 條（樣本偏斜）|
| 峰亮（RGB 最大通道，0..255）| 200..252 | 遠 **168..176**／中 **220..252**／近 **252** | 三帶**零重疊** ⇒ 「近嘅光、遠嘅暗」成立；靠嘅正係 t=0 唔食 `CS_DOT_CORE_BOOST`（否則遠帶反而最亮，判詞反轉）|
| ink | 700 px/幀 | **428 px/幀（−39%）** | 光柵賬落返去 |
| 推送帶 | 441 行 | **438 行** | 帶係聯集，細粒唔使多推行（3 行 = 0.18 ms）|
| city +4tic／warp 1.35 G／regen −19／corner +25+17 嘅 ink | 425／3,026／1,792／1,544 | **一字唔改** | 拉丝分支零改動（`ln > CS_DOT_LEN` 先決定行邊條路）|
| 五條退場路（由上面五格切 P）`residual_px` | 0 ×5 | **0 ×5** | 三帶冇打破 self-erase 收口（§4.2 嗰個 `residual_px=24` 草案就係喺呢度被捉）|
| long-run 4,000 幀混合訊號最大 ink | 1,856 | **1,856** | 冇無界增長 ⇒ 唔係 leak 家族 |

⚠ 兩條要老實講，唔准當已證：
1. **近帶只有 3 粒**（按 `dq` 跨度應該 ~25% 即 ≈9 粒）：52 粒池嘅 xorshift 樣本只得 6 粒
   `dq ≥ 512`（11.5%）⇒ 「大粒」喺板上會偏稀。呢條係**取樣**帳唔係算式帳，但正正因為咁，
   上板判「近嘅大粒太少」時**唔准另開旋鈕**，正解係落調門檻：實測
   `CS_DOT_T2_Q8` 512→448 ⇒ 近帶 3→**6** 粒、h p50 4→6、ink 428→**440**（+12 px/幀）、推送帶照 438 行；
   再落 440 ⇒ 近帶 7 粒、ink 444。成本係線性嘅，眼睛先係閘。
2. §158 嗰版「35 粒 6 px 圓粒」係對住參考圖 33 粒 5–6 px 校出来嘅；§158d 把**遠帶收到 2 px、
   中帶 4 px** ⇒ 平均比參考圖細。若用家判「細得滯」，正解係抬近帶（t=2 加臂長／加盒），
   唔係把三帶改返一格（改返一格＝遠近賬又冇咗）。

### 7.2 板級 `[CS]`（1 Hz，`-cs` 映像，`LOOP=3 python3 -u tools/inject_scenarios.py starfield_demo`，2026-10-19）
行程＝§158 三口徑逐格拆開（每格只郁一條），**板值同 `CsGPMirror` 預測逐格對上**
（鏡像即固件算式，唔係第二份抄本）；下表格值為三圈共同嘅**穩定值**：

| 格 | 輸入 | 板回讀（`[CS]` 實際欄位）| 鏡像預測（`[cs158]`）| 判嘅係乜 |
|---|---|---|---|---|
| ① 淡入基線 | v=8 rl=0 | `sf=0`、`lon=0`、`lvl` 爬升 | sf 0／flow 55 px/s／青表 | 0 G 必須係**圓點**（根三收口）|
| ② city 0→60 / 14 s | rl=+4 恆定 | `sf=6`、`lon=34` **全程唔郁**（41 抽、`v=` 欄 0…59 照爬）| sf 恆 6／flow 40→155 px/s | **速度唔准入丝長**：車速只推流速 ⇒「有冇越跑越快」同「踩幾深」分得開 |
| ③ tip-in | v=30 rl=+8 | `sf=11` | 11 | 低段 `CS_LEN_K1`（+4→+8 由 6→11）|
| ④ 日常全油門 | v=40 rl=+25 | `sf=17`、`lon=213` | 17 | 高段 `CS_LEN_K2` 收斂 |
| ⑤ **參考圖档** | v=160 rl=+41（1.35 G）| `sf=23`（用家目視＝紅雨）| 23／flow 581 px/s／`hot=1` | 對住用家第二張圖判形態 |
| ⑥ 動能回收 | v=40 rl=−19 | `sf=15`、`lon=−162` | 15／flow 79.6 px/s（同速 0 G 係 116.4）| `\|G\|` 食丝長＋−G 只拖慢唔加長＝「又長又慢」|
| ⑦ 彎道剪切 | v=40 rl=+25 **rr=+17** | `sf=17`、`lat=145` | shear 0.195 px/px（11.1°）| 剪切要**有丝先睇到**（0 G 圓點無方向可言）⇒ 故同格保留 rl=+25 |
| ⑧ 退 P | gear=P | `lvl→0`、`act=0`、`v=0 rl=0 rr=0 sf=0 ext=0`、**`rows=0`（三圈每條退場行都係 0）**、`px` 由 8,513／11,148（最後一刀擦除賬）歸 **0** | — | self-erase 閉環收口（面板全黑）|

⚠ 欄位邊啲係板上印、邊啲係鏡像算，要分清楚：`[CS]` **冇** flow／shear／hot 三欄（只有
`lon/lat/lvl/act/v/rl/rr/sf/ext/rows/px`）⇒ 流速同剪切係**推出來嘅預測**，色同形态先係用家目視。
要將呢三欄變成板級實測，就得喺 `HUD_DEBUG_UI` 嗰行加欄（改取證行＝改 `NaviUI.cpp`，要重燒）。

本節數值出自 `LOOP=3` 三圈連跑（`/tmp/cs158_loop3.log`：139 條 `[CS]`、退場 7 行），
**三口徑逐格穩定值三圈全數對齊**（②`sf=6` 共 41 抽、③11、④17、⑤23、⑥15、⑦17；`lon` 34/68/213/349/−162）。

**光柵旁證**（`px=` 係光柵**嘗試**粒數/秒，÷ 幀率 ≈30 即每幀粒數；只取 `lvl=16` 淡入完成後嘅抽樣）：

| 格 | 板上 px/秒 p50（max）| ≈ px/幀 | §7.1 端口 | 差 |
|---|---|---|---|---|
| ①/⑧ 0 G 圓點 | 23,011（25,870）| 767 | 700 | +10% |
| ② city（`sf=6` 恆）| 17,785（28,740）| 592 | — | 比圓點格仲細：車速只推 flow，丝長未起 ⇒ 光柵賬由 dq 分布話事 |
| ⑤ 160 km/h +1.35 G | 87,916（**103,952**）| 2,930 | 3,026 | **−3%**（峰值抽 3,465＝+15%）|

⇒ 板上行嘅就係鏡像嗰條路徑（呢條係旁證，唔係抄宣稱）；板級峰值 `px=` **103,952 粒/秒**出自 ⑤，
唔係 ⑥／⑦。

⚠ **1 Hz 取證必食 EMA 瞬態**：τ=90 ms 只係物理落定時間，但取證行每秒先一條 ⇒ 每格**第一條**常讀半值
（第 1、2 圈實測 `sf` 2→6／10→11／15→17／18→23／12→15；第 3 圈格距夠長，首抽即 6/11/17/23/15）。
判詞一律食**穩定值**，唔准拿首抽當漂移。同一條數嘅反證：`rl` 由 +25 退 0 嘅中間抽讀到 `lon=32 sf=5`
＝`CS_LEN_K1` 條數 32·46>>8=5，而 32 正正係 `CS_HOT_MIN_Q8` 嘅色閘邊界 ⇒ 嗰個 G 級已食熱表（落 G 尾，
唔係 bug，但坐實「+4 tic 級別就係紅色」）。

⚠ 兩條賬未清，唔准講「改咗但冇代價」：
① **`render p50` A/B 本批未重跑**（`[FRAMESTAT]` 結構性睇唔到環直寫 ⇒ 要用 `-rdiag` vs `-cs-rdiag`
＋`carpet_sweep_d` 先量到；靜態前景會令兩邊讀 0，唔准用）；
② 板上 `rows=` 三圈實測 **323–466** ⇒ 接近整屏高（場鋪满環），推送賬仍係 §131 嗰筆（≤28 ms），
只係呢條代價主要体现喺**吞吐**而唔係單幀渲染時間（§7.3 已量過）。

⚠ 老問題三圈再現 1 次（139 抽得 1，包喺 clamp 內）：`v=402 rl=0 rr=124 lat=758`——raw76 定時錯位幀，
`CS_G_CEIL_Q8` ±768 收住、該抽 `sf=0` 唔受影響 ⇒ 属**封包層**帳，唔係星場嘅活（§156 已記同一格）。

### 7.3 代價 A/B（**§146 欠住嘅判詞，§155 時代已閉環；數值仍係目前唯一板級成本基線**）
單變量對照：`-rdiag`（無星場）vs `-cs-rdiag`（多 `-DHUD_CYBERSTAR=1`），
同一条 `carpet_sweep_d` 行程，兩邊各 2 抽：

| | render p50 | render mean | 幀吞吐 fps | period p50 |
|---|---|---|---|---|
| `-rdiag`（基線）| 120 ms（桶邊）| 98–122 ms | 7.9–8.0 | 150 ms |
| `-cs-rdiag`（星場）| 120 ms | 99–103 ms | 7.1–7.3 | 150 ms |

⇒ **`render p50` 漲幅 <15% 判詞通過**；真正付嘅係**吞吐 ≈ −8%**（一秒少畫一幀）。
第 1 抽曾見 `period p95=250`，第 2 抽冇復現 ⇒ 判為節拍 aliasing，唔係系統性。
⚠ 呢張表係**徑向模型**量嘅；§158 光柵量同池大小都變咗（52 粒、ink 3,026 px/幀），
故 §158 落板後要重跑一次先准講「一樣嘅代價」。

---

## 8. 未收口懸案（請 AI 逐條挑戰／提可量測驗證法）

1. **÷30 刻度＋符號 provenance**：一日實車單樣本。枱架用兩粒 G-Force 滑桿打 `rl/rr`，
   `[CS] rl=/rr=` 對帳；唔啱只准郁 `CS_ACCEL_NUM_Q8/CS_ACCEL_DEN` 一pair，唔准加第二條來源。
   `CS_LAT_SIGN`（剪切符號）正負未對駕駛員視角校過 ⇒ **只能喺車上答**（枱架構造上答唔到）。
2. **剪切斜率＋參考圖 2.4° 嘅歸屬**：`CS_TILT_K=90` 令 1.0 G 到 19.4°、≈**1.42 G** 先頂到
   `CS_TILT_MAX`（26.6°）⇒ 大彎有鉗位、小彎（0.05 G 級）只有 0.9°。而參考圖嗰 **2.4° 偏斜**出自
   「160 km/h @ **+1.35 G 縱向**」嗰張截圖，本模型縱向 G **唔推斜度** ⇒ 呢 2.4° 有兩個互斥解釋：
   ①該幀另有 ~0.05 G 橫向（噉本斜率比參考細 2.6×，`CS_TILT_K` 要加）；②參考圖丝條本身唔嚴格垂直
   （掃描／畫筆失真，斜率根本唔使改）。**呢條唔係調參問題，係口徑問題**：如果用家認為「踩油門都應該
   有少少斜」，就要多一條來源入剪切（縱向 G 亦食），正正违反 §0 三口徑分工 ⇒ 要郁先講點樣唔砌第二份真相。
   量法：`[CS] lat=` 同屏上丝嘅目測斜角對帳；或同格跑兩檔 `CS_TILT_K`（單變量 A/B 幀）；
   實車嗰邊要一張「已知係直路全油門」嘅相先答到 ①／②。
3. **`CS_HOT_MIN_Q8=32` ＋ `CS_HOT_ON_POS_G=1`**：城市輕踩油門（raw +4 tic ⇒ g_q8=34）已經**全場轉紅**。
   參考圖嘅紅係 1.35 G ⇒ 门槛同「加速食唔食熱表」兩條都要枱架目測拍板（呢條直接蓋过 §148 舊口徑）。
4. **流速刻度**：`CS_FLOW_K_Q8=1760`（160 km/h ⇒ 346 px/s）係鏡像算出嚟、同參考圖 240 px/s 同量級，
   但「參考圖嘅 240」本身係從静态截圖反推 ⇒ 要板上目測確認穿梭感係咪落在同一檔。
5. **剪切只郁 X**：呢條係**推送賬**逼出嚟嘅取態（Y 形態＝多推行）。參考圖嘅丝係**接近垂直** ⇒
   目前形態吻合；但如果將來要「斜到睇落有 Y 分量」，就要先講點樣唔破 §106g／唔多推行數。
6. **推送帶策略**：場鋪满環 ⇒ 聯集行數接近全屏 466（`LOOP=3` 三圈實測 **323–466**，最細一格都有 323 行 ⇒「多段 Y 帶」要嘅係分割簿記，唔係調參）。有冇辦法將「一條連續全寬帶」
   換成「多段 Y 帶」而唔違反 §106g 紅線？（§158 冇改呢條。）
7. **圆點尺寸三帶（§158d，未上板）**：形態由「4×4 盒＋四支暗暈臂」改成 `dq` 三帶
   （t=0 核心 2×2／t=1 盒 4×4／t=2 盒＋臂跨 6 px），`CS_DOT_CORE_BOOST` 同淡入上限嘅耦合照守，
   但 t=0 構造上唔食抬級（否則遠帶反而最亮）。三條未答：
   ①**近帶只有 3 粒**（池樣本 `dq ≥ 512` 得 6/52，理論 25%）⇒ 板上「大粒」會偏稀；正解係落調
   `CS_DOT_T2_Q8`（512→448 ⇒ 近帶 6 粒、ink +12 px/幀），唔准另開旋鈕；
   ②平均比參考圖細（原版 35 粒全 6 px 對住參考 33 粒 5–6 px，新版 p50 落返 4 px）⇒
   「細得滯」定「先至有遠近」要用家目視拍板，端口答唔到；
   ③「泊車／極慢係咪要仲有場」仍未定（`CS_FLOW_MIN_Q8` 管流速，唔管有冇場）。
8. **`CS_LEN_MAX=72` 同 `CS_RAIL=298` 嘅耦合**：封頂一改，wrap 平面同光柵最坏步數都要重計
   ⇒ 呢兩粒唔准獨立郁（要郁就三個一齊重新量）。
9. **`brake` 判定用時間窗**（最後一次負 G raw 樣本 + 500 ms），唔係用 EMA 後嘅 `s_g_lon_q8`
   ⇒ 回收停咗之後仲會紅 0.5 s，係特態定缺陷？
10. **吞吐 −8%（§7.3，徑向時代）**：可接受定用 `CS_PUSH_MIN_MS` 降頻／`CS_MAX_PARTICLES` 減粒換返嚟？
    ⚠ 落刀次序倉內口徑：`CS_PUSH_MIN_MS` → `CS_MAX_PARTICLES` →（線寬只向 X，唔係刀）。
11. **訊號衛生旁證**：偶尔見過一行確定性异常 `v=400 rl=0 rr=124`（超速＋越界橫向）
    ⇒ 已判屬 raw76 幀同步／封包層問題（俾 ±768 鉗位 contain 住），未算本模組職責，
    但 AI 可評「視覺模組該唔該自己再加一道 sanity gate」。

---

## 9. 已否決方案（有實證，唔准重提）

| 提案 | 判死原因 |
|---|---|
| **透視徑向場（§148–§157 本模組舊形態本身）** | 用家實機判詞＋鏡像量化：`corr(丝長, 半徑)=+0.92` vs 參考圖 `+0.09` ⇒ 徑向場構造上就係「一張放射圖案」，穿梭感嚟自「成排长丝掃過屏幕」而唔係「由中心爆出去」。**自家模組都唔准例外**：呢條係用實測推翻自己上一版 |
| **消失點偏移（`CS_VP_LAT/LON_GAIN` ±55 px）** | 就係用家嗰句「跟住消失點做整體平移」嘅載體；第二個會郁嘅幾何 ⇒ 同「逐粒 outward」疊埋先至有「剛體平移」感。平行場本身已係平移，呢條賬構造上消失 |
| **`CS_STREAK_V_SHIFT`（丝長嘅速度加性底）** | §0b 根三：0 G 巡航 len p50 = 22 px ⇒ 屏上永遠有放射图案、「油門→拉丝」無從分辨。新版：速度只推流速，`\|G\|` 推丝長（0 G ⇒ 圓點）|
| LVGL 物件／`DRAW_MAIN` 回調路（每粒一物件或一粒全屏物件）| 每幀 invalidate 全屏 ⇒ ~116 ms/幀；本倉整屏幀已 111–136 ms |
| alpha 混合／`lv_obj_set_style_*` 淡入 | 鐵律 4：唔准 RMW；改 LUT 上限逐級收 |
| `steer_deg10` 自算橫向 G（`v²·tanδ/L`）| §149 用家直令食總線真值 ⇒ 判據唔准有第二份 |
| 逐粒 int16 世界 z（舊池欄位）| 整數投影遠端會「行 1 px 跳一格」= 可見 judder（§158 連透視一齊唔再需要）|
| partial-X 推送窗口 | §106g 實證：CO5300 column counter 行內折返 ⇒ 純黑凹口 |
| 設計稿「D 檔=3」| 事實：raw76 D=4，固件比較嘅係 `'D'` 字元 |
| 「每幀重繪成個屏」| `full_refresh=1` 下即 27–170 ms 一筆，前景直接死 |
| 逐粒變寬（近大遠小）| self-erase 要擦「上幀實際 footprint」；§158 已用 `plw`（逐粒線寬）解決憑證，但**寬度只食 dq、只向 X 生長**——逐粒變寬如果同時郁 Y 就破 §106g／多推行數 |
| **§156 提案三原文嘅憑證方案（只存 `pli`，擦除時重算三色）**| 同 §156 舊幾何之下：`s_level` 兩幀之間會郁 ⇒ 重算色 ≠ 寫入色 ⇒ `*px==col` 唔匹配；鏡像實測殘影 **332**。§158 之所以可以改存「輸入」，係因為浮動源全部喺落筆嗰幀 capture（紀律冇放寬，只係純函數化）|
| 「dx 直接均勻抽樣」（重生）| 邊緣分佈 ∝ 弦長先對齊參考圖密度梯度；均勻 dx 會兩側過密成柵欄（鏡像逐格核過）|

---

## 10. 如果你（AI）要提改動，請附齊呢四樣

1. **改邊個常數／邊幾行**（本檔 §6 表已俾晒值）＋點解唔係第二份真相；
2. **算賬**：推送行數（×0.06 ms）、每幀落筆次數、DRAM 字節；
3. **判詞**：邊條串口行（`[CS]` 嗰行）＋邊條 `tools/inject_scenarios.py` 行程（`starfield_demo` 八格）
   ＋對照 env（必須單變量）＋`hud_simulator_v2.py` 嗰邊要加邊條鏡像斷言；
4. **风险**：會唔會破 §0 八條硬約束任一條／會唔令 self-erase 三條收斂紀律失效／
   會唔會將 §0b 三口徑分工重新混埋（**呢條最易犯**：任何「車速都入丝長」或「G 都入流速」
   嘅寫法就係回到 §158 之前嘅病）。

⚠ 特别提醒：涉及 self-erase／footprint／帶聯集嘅改動，**先講收斂證明**（退 D 檔後面板必須全黑、
`pdrawn` 必須歸零、部分擦除唔准結清旗、`pshear` 必存逐粒值），再講視覺。呢度曾經因為
一條「屏外坐標做收口判據」而令星場跑 1800 幀後全滅（§155d）。

⚠ 工具同步紅線（本倉 紅線 8）：`[CS]` 欄位語義／常數一改，就要同時改
`tools/hud_simulator_v2.py`（`CsGPMirror` ＋ `cs_mirror_vs_firmware()` ＋ selfcheck 斷言）、
`tools/inject_scenarios.py`（`_cs_expect_158()`／`[cs158]` 判詞行＋selfcheck 閘 ⑧）、
本檔，以及（若涉及前景版面）`docs/effects-by-gear.md`、`tools/hud_web/docs/naviui-spec-behavior.md`、
README。鏡像對帳而家係**机械化**：`cs_mirror_vs_firmware()` compared=**39**（§158d 加咗
`CS_DOT_T1_Q8`／`CS_DOT_T2_Q8` 兩粒，由 37→39）、殭屍欄 0；
`hud_simulator_v2 --selfcheck` 閘 7d 釘住三條圆點賬——①三帶全部 reachable 且**無一帶少過 20%**
（`frac={0: 0.25, 1: 0.499, 2: 0.251}`；退化成一格＝遠近賬又冇咗，呢條正正係 §158d 最易壞嘅形態），
②`tier` 對 `dq` 單調非遞減（大細同快慢同向，唔准各開旋鈕；逆轉位數 0），
③t=0 唔食 `CS_DOT_CORE_BOOST` ⇒ far 有效級必低過 near 核心（`far_li=7 < near_core=15`，
即「遠嘅暗、近嘅光」由斷言守住，唔靠人眼）；
`inject_scenarios --selfcheck` scenarios=**47**、states=**4735** 全過（含閘 ⑧ CS 鏡像常數）。
`tools/hud_web/lib/hud/sim/render.ts` **冇**星場鏡像（佢嘅註解已寫明「G 視覺由韌體 fb 直寫路徑承接、
sim 未鏡像，枱架目測以板上為準」）⇒ 唔使同步亦唔准喺度砌第四份抄手。

---

### 附：檔內速查（錨點＝符號，唔係行號）
- `src/CyberStarfield.h`：檔頭（§158 口徑＋三口徑分工＋③條前景閘＋未收口清單）、`CS_*` 常數表
- `src/CyberStarfield.cpp`：`s_lut_cyan`／`s_lut_hot`／`struct CsParticle`（＋`static_assert(sizeof==28)`）／
  `cs_rng32`／`cs_clampi`／`cs_in_band`／`cs_respawn`／`CyberStarfield::init`／
  `::updateTelemetry`（dt→fade→G→flow→len→shear→hot→逐粒推進）／`cs_put`／`cs_dot_tier`／`cs_foot_y`／
  `cs_stroke_col`／`cs_stroke`／`cs_paint_slice`／`cs_active_band`／`::composite`／`::present`／取證 getter
- 接線：`src/main.cpp`（`s_cs_port = { hudRingFb, hudRingPushRect }`＋`init`/`attach`；`flush_cb` 三處 `composite`）
- tick／取證：`src/NaviUI.cpp`（`#if HUD_CYBERSTAR` 段：`updateTelemetry`＋`present`＋`[CS]` 1 Hz 印行）
- 推送底層：`src/main.cpp`（`hudRingFb`／`hudRingPushRect`，§106 環直寫）
- 來源：`src/Raw76Codec`（`accelLongitudinal` 8s@432／`accelLateral` 8s@440、`ingestRaw76` 語義段）；`src/TeslaSerial.h`（`car.speed` km/h 欄註）
- 閘：`src/HudFeatures.h`（`HUD_CYBERSTAR` 預設 0 段）；env：`platformio.ini`（`-cs`／`-cs-rdiag`／`-bgalaxy-rdiag`）
- 枱架：`tools/hud_simulator_v2.py`（`CsGPMirror` 物理鏡像＋`cs_mirror_vs_firmware()`＋`--selfcheck`）、
  `tools/inject_scenarios.py`（`starfield_demo` 八格＝`[cs158]`、`g_force_steps`＝`[g149]`、`--selfcheck` 閘 ⑧）
