# 戰鬥機陀螺儀姿態環（AeroGyro）原理／代碼／設計 — §172 現行規格

> 本文件係**自包含**技術簡述：冇 repo 都得分析。代碼節錄自 2026-10-21 **staged 樹沙箱**
> （§172 整批重放喺 `origin/master` `3508d2d` 之上，含 §159／§173–§177），
> 全部**行號唔用**——錨點一律係 `#define` 名／函數段名／分支名（§163⑤ 口徑：行號隨後續改動
> 漂移，段名先係穩定錨點；呢條訓 §158 一輪已食過三次）。
> 版本脈絡：§148 G 球退場 → §149–§155 彗星粒子流 → §156 連續丝長 → §157 城市斜率
> → §158 改「平行剪切場」→ **§172 用家直令「賽博粒子流全面刪除，G force 改為 html 中嘅
> 戰鬥機陀螺儀姿態環」⇒ `src/CyberStarfield.{h,cpp}` 連 `HUD_CYBERSTAR` 閘、`-cs`／`-cs-rdiag`
> 兩粒 env 一齊拆走，D 檔 G 視覺唯一消費者改成 `src/AeroGyro.{h,cpp}`**。
> 舊規格書嗰份文檔（`docs/gforce-starfield-tech-brief.md`）已喺檔頭整篇標作廢，只留量法記錄。
> 模組：`src/AeroGyro.h`／`.cpp`；弦表：`src/HudSincos.h`（全倉唯一 1024 點 Q14，§170 抽表，
> 本模組係第二個消費者）。接線：`src/main.cpp`（flush 三掛鉤＋init/attach）、
> `src/NaviUI.cpp`（本檔唯一 `updateTelemetry`／`present` 呼叫點＋`[AG]` 取證行）。
> 編譯閘：`HUD_AERO_GYRO`（**預設 0 ⇒ 出貨映像零 footprint**）；枱架 env：`-gyro`、`-gyro-rdiag`。
> 規格：`/Users/arpunpun/Downloads/esp32_466x466_g_force_hud.html` 嘅 `drawMode7AeroGyro()`
> （本檔全部常數逐條對住嗰度抄，唔准憑印象）。
> 鏡像：`tools/hud_simulator_v2.py::AgGPMirror`（形態鏡像）＋ `ag_mirror_vs_firmware()`（逐格對帳閘）
> ＋ `field_palettes_vs_firmware()`（跨場色值零重疊閘，AG×BG×CF 同場）；
> 枱架行程：`tools/inject_scenarios.py gyro_demo`（`[gyro]` 判詞行，十格，含 ⑤b 兜底上位）；
> 真碼 host 鉗：`tools/gyro_ring_host.cpp`／`.sh`（直接編固件嗰兩檔本體，唔開第二份真相）。
> §159「raw76 真值優先＋推算兜底」由 CyberStarfield 時代嘅 `src/NaviUI.cpp` 餵方段**繼承俾本模組**
> （用家已板級簽收過，唔隨粒子流死）⇒ 見 §3.2／`el=` `er=` 兩欄。
> **板級狀態**：`57e89de`（§172 重放後）已 `-charge` 映像 app-only 燒落板，`gyro_demo` 十格跑完，
> 板上 `[AG]` 穩定態同 V2 鏡像**逐字一致**（含 ⑤b 兜底上位）⇒ 見 §8b；未收口嘅三條全部係
> **用家目測判詞**（翻滾方向／工作點斜率／0 G 靜場），唔再係「冇板上數」。

---

## 0. 一句定義 ＋ 你要遵守嘅硬約束

**定義（§172）**：Tesla HUD（466×466 圓形 AMOLED）D 檔姿態儀：一個由**橫向 G 旋轉**、
由**縱向 G 平移俯仰梯**、由 **|G| 翻色表**嘅陀螺儀刻度盤。無池、無隨機、無逐粒狀態——
成個畫面形態係 `f(bank, pitch, level, fam)` 嘅**純函數**。

**三口徑嚴格分工，一個來源只准推一樣嘢**（規格書 mode 7 原樣）：

| 來源 | 只推 | 唔准推 |
|---|---|---|
| 橫向 G `accelLateral` | **盤面旋轉** bank（Q16 環形角，−g_lat·0.45 rad） | 俯仰、色表、落筆密度 |
| 縱向 G `accelLongitudinal` | **俯仰梯平移** pitch（g_lon·55 px）＋回收綠閘 | 旋轉 |
| 合成 `\|G\|`（平方比較） | **色表翻檔** fam（青→琥珀→紅） | 幾何（唔准因「G 大就畫多啲」） |
| 車速 `car.speed` | **構造上唔係輸入** |  anything——mode 7 冇食 speed |

⚠ 「車速唔入本模組」呢條要講到明：規格書裏面唯一食車速嘅係 `foreground` 嗰條 240° 外圈弧
（唔属本批、亦未實裝）。為咗「接線似啲」而補粒假輸入，就係把 §158 已经刪走嘅
**第二條車速賬**搬返入嚟——`[cs158]` 年代嘅根三案底（速度加性底令 0 G 已有 22 px 丝，
搞到「油門→拉丝」無從分辨）正正就係呢類。host 閘⑥同 V2 selfcheck 閘 7a 直接釘住呢條結構。

**硬約束（倉內鐵律，本模組一條冇豁免）**：
1. 零 LVGL 物件、零浮點、零 `malloc`、零 `sqrt`、零三角函數呼叫（`-ffast-math` 都未開）；
   弦值一律食 `src/HudSincos.h` 嗰條全倉唯一 `SINCOS_LUT_1024`（Q14），**唔准開第二條表**。
2. 半徑比較一律平方（`ag_in_disc`：dx²+dy² ≤ `AG_R_OUT2`）；中央淨空同理唔准開根號。
3. 鐵律 4：唔准 alpha 混合。規格書 `rgba(primary, 0.45/0.55/1.0)` 三檔透明度一律翻譯成
   「查表位置」：`li = ((level−1)·tier)/100`，`tier` 就係嗰個 alpha 數 ×100；**淡入由 `level`
   逐級抬上限，構造上越唔過頭**（同 CS 一套）。
4. 鐵律 5：DRAM 靜態。本模組淨新增 **236 B**（見 §9 帳，`poolBytes()` 逐粒列齊）；
   `sizeof(AgCred)==16` 由 `static_assert` 鎖死。
5. 只准寫黑像素（`ag_put`：目標非 `0x0000` 即跳過）⇒ 前景任何墨永遠唔會俾本模組覆蓋。
6. 推送治理（§106g 紅線）：`present()` 一律 X 恆 `0..465` 全寬，**只准收窄 Y**（見 §6）。
7. fb 直寫者必自擦（§152）：`hudRingFb` 係**持久 shadow**，LVGL 只重繪髒區 ⇒ 上一幀嘅環／梯
   構造上唔會有人清；收口＝回放憑證（見 §5）。
8. 落筆次序＝**亮者先行**（由黑像素閘「先到先得」決定）：粗刻度＋地平線（tier 100）→ 梯翼（55）
   → 外圈環（45）→ 幼刻度（具名暗灰）。呢個次序同時係**繪製／擦除共用**次序，
   因為兩條路都係同一個 `ag_render()` ⇒ 對稱性構造上成立，唔靠「記得倒住擦」。

---

## 0b. 點解要換：粒子流三條根（§172 嘅根據）

用家判詞唔係审美偏好，係「睇唔到 G」呢件事重覆咗三輪之後嘅結構判斷：

- **根一**：粒子場嘅形態係**統計性**嘅——52 粒粒子各有 z／寿命／出生半徑，G 只推其中幾條賬，
  屏上最後一幀係點樣「讀」出一個 G 值？讀唔出。姿態儀本職就係把一個瞬時向量畫成**一個可讀姿態**。
- **根二**：粒子場有三條會郁嘅嘢（成場平移＋逐粒徑向＋剪切），§158 只能砍到剩一條；
  砍完之後 0 G 巡航同「有 G」嘅分別得返丝長——而丝長喺圓形 AMOLED 邊緣根本睇唔清。
- **根三**：DRAM／光柵賬。CS 憑證 52×28 B＝1.46 KB＋每幀要逐粒更新；本模組憑證 16 B，
  每幀成本係「一條圓環＋24 條刻度＋7 級梯」嘅固定光柵（host 實數 3276 格/幀，見 §9）。

**「全面刪除」嘅範圍**（用家原話係刪，唔係「留返閘」）：`src/CyberStarfield.h`／`.cpp` 兩檔
由倉中消失；`src/HudFeatures.h` 嘅 `HUD_CYBERSTAR` 閘同 `[CS]` 取證口徑一齊拆；
`platformio.ini` 嘅 `[env:esp32-s3-devkitc-1-cs]`／`-cs-rdiag` 拆走（而家 16 粒 env 冇 `-cs`）；
V2 鏡像 `CsGPMirror`／`cs_mirror_vs_firmware()` 同 inject `starfield_demo` 劇本改成 AG 版。
**唯留嘅**係 `src/HudSincos.h`（§170 由 `BleGalaxyRadar.cpp` 抽出嘅共用弦表，BG 照食、AG 第二個消費者）。

⚠ 倉內另有 7 檔仍出现 `CyberStarfield`／`HUD_CYBERSTAR` 字串（本批逐檔 grep 實數）：
`src/AeroGyro.h`／`.cpp`、`src/ChargeEnergyField.h`／`.cpp`、`src/BleGalaxyRadar.h`／`.cpp`、
`src/HudFeatures.h`、`tools/hud_simulator_v2.py`——全部係 prose（「照 CS 嗰套口徑，唔另發第二套規則」
呢類歷史錨點句子，或者 `HUD_CYBERSTAR → HUD_AERO_GYRO` 嘅改名記錄），冇一檔係呼叫已刪咗嘅符號
（本批逐檔 grep 實數：`CyberStarfield::` 全倉 15 處，逐處睇過全部喺註解／文檔度，
代碼層零呼叫——`src/ChargeEnergyField.h` 嗰處係 Port 同形註解，`grep -rl` 出嚟嘅 `src/*` 五檔
全部一樣係 prose），構造上唔影響編譯 ⇒ 本批**唔為文辭去改隔籬 session 未提交嘅檔**；
要清呢批引用請另開一批，先至唔會同功能改動撚喺同一 hunk 入面（§170 拆 hunk 嗰手教開嘅訓）。

---

## 1. 規格書 → 固件逐條對應

HTML 嗰邊每粒畫布操作都要翻成「整數＋查表」，翻錯嘅地方要喺本檔講明，唔准留暗賬。

| 規格書（`drawMode7AeroGyro`） | 固件 | 量化後果（實數） |
|---|---|---|
| `CENTER = NATIVE_SIZE/2 = 233` | `AG_C 233` | 同板同制，零偏移 |
| `arc(0,0, r-28, …)` `lineWidth 2` 外圈環 | `AG_R_RING 205`／`AG_R_RING2 206` | lineWidth 2 喺整數只能**兩圈**，唔准開第三圈；圓環係旋轉不變量 ⇒ 唔食 bank、唔使弦表 |
| 每 15° 一條刻度、`deg%45==0` 做粗 | `AG_TICK_DEG 15`／`AG_TICK_MAJOR_DEG 45`（24 條／8 粗） | 角度用 Q16 環形：`AG_TH_PER_DEG_Q16 182`（65536/360=182.04 ⇒ 每度誤 0.04 格 = **0.022°**，細過弦表本身 0.352° 量子 ⇒ 唔係第二份誤差源） |
| `rIn 199/193`、`rOut 205` | `AG_R_TICK_IN_MIN 199`／`AG_R_TICK_IN_MAJ 193`／`AG_R_TICK_OUT 205` | 幼刻度跨 6 px、粗刻度跨 12 px；粗細共用外端＝環半徑（刻度由環向內生） |
| `for step=-3..3`、每格 36 px | `AG_LAD_N 7`／`AG_LAD_STEP_PX 36` | 逐字 |
| `innerClearance = 86` | `AG_LAD_IN_MAJ 86`（地平線）／`AG_LAD_IN_WNG 98`（86+12 一般梯級） | **中央淨空係幾何做嘅**，唔係遮罩 |
| `outerLadder 155`、外端縮 10 px/級 | `AG_LAD_OUT 155`／`AG_LAD_TAPER 10`；地平線 `AG_LAD_OUT_HOR 173`（155+18） | 逐字 |
| 內端 `±7` 指向地平線短豎 | `AG_LAD_DROP 7`（正 step 向上、負 step 向下） | 地平線無短豎（HTML 同款） |
| `\|ladderY\| > r−45` ⇒ 呢一級唔畫 | `AG_LAD_SKIP 188`（233−45） | ⚠ 本模組**另外**仲有圓盤閘 r≤212 ⇒ 極端俯仰時梯級外端會俾圓盤閘**切短**而唔係整條消失（HTML 方畫布冇呢件事）；呢條結構差異見 §10 |
| `lineWidth 2.5 / 1.5`（地平線／梯翼） | `AG_LAD_W_HOR 2`／`AG_LAD_W_WNG 1` | 整數只能 2/1，對比 1.67× 保留（唔准靠加多一圈做「2.5」） |
| `bankAngle = -gx * 0.45` | `AG_ROLL_K_Q16 4694`（65536/(2π)×0.45=4693.5） | 1 G 傾 **25.8°** |
| `pitchPx = gy * 55` | `AG_PITCH_PX_PER_G 55` | 1 G 落 55 px |
| 兩粒滑桿範圍 ±1.5 G | `AG_DISP_CEIL_Q8 384` | 姿態顯示鉗（**唔係總線鉗位**；總線另有 ±3 G 生鉗，見 §3） |
| `getThemeColors()` auto：gMag>0.95 紅／gY<−0.45 綠／gMag>0.55 琥珀／否則青 | `AG_G2_RED_Q16 59148`／`AG_REGEN_Q8 −115`／`AG_G2_AMBER_Q16 19828`＋四張 LUT | 兩條 gMag 閘一律**平方比較**（0.95²×65536／0.55²×65536）⇒ 唔開 sqrt；次序照 HTML：紅 > 回收綠 > 琥珀 > 青 |
| `rgba(255,255,255,0.25)` 幼刻度 | `AG_MINOR_COLOR 0x4208`（量化＝(64,64,64)）＋`AG_MINOR_MIN_LEVEL 8` | 具名暗灰，淡入过半先至有；**本模組構造上永遠唔會寫純白** ⇒ 撞唔到前景數字 |
| 青 #00E5FF／綠 #00F59B／琥珀 #FFB703／紅 #FF334B | 四張 16 格 LUT 嘅**末格**：`0x073F`／`0x07B3`／`0xFDA0`／`0xF989` | 見 §7 |

---

## 2. 幾何

### 2.1 落筆閘（三條，全部整數）

`ag_put()` 係**唯一**寫屏入口，逐格食三閘：

```
if ((uint32_t)x >= AG_SCREEN) return;              // 一次比較食晒 x<0／x≥466
if (y < y_first || y > y_last || (uint32_t)y >= AG_SCREEN) return;
if (!ag_in_disc(x, y)) return;                     // 圓盤閘：dx²+dy² ≤ 212²
```

`AG_R_OUT 212` 選咗喺 HTML 最外筆（環 206＋線寬）之外留 21 px 俾外圈 UI（限速／溫度膠囊）。
⚠ 本模組**冇**中央死區閘——中央淨空由兩條獨立閘夾住：① 幾何淨空（`AG_LAD_IN_*` 一律
由 |x| ≥ 86 先起手，中央數字區構造上永遠冇呢度嘅墨）；② 黑像素先寫。唔准開第三份判據。
host 閘②直接量「盤上墨嘅最細 r²」收口（實數 **7225 ≥ 84²=7056**，見 §9）。

### 2.2 四種筆

| 函數段 | 畫乜 | 口徑 |
|---|---|---|
| `ag_seg()` | 一般斜線（全象限 Bresenham） | 加粗方向照「近橫→向 +Y、近豎→向 +X」；誤差 ≤1 px，繪製／擦食同一函數 ⇒ 對稱 |
| `ag_tick()` | 由圓心放射嘅徑向刻度 | 徑向線旋轉＝角度直接加 bank ⇒ **每條只食一對弦值**（唔使逐端點旋轉） |
| `ag_circle()` | 外圈環（r=205／206 兩圈） | 中點圓 Bresenham 逐格生成：r=205 周長 ~1288 px ⇒ **1024 格弦表取樣構造上會有缺口**，弦表只俾刻度／梯級用 |
| `ag_bar_geom()` + `ag_ladder()` | 一級俯仰梯（左右兩翼：橫段＋非地平線時內端一支短豎） | 見 §2.3 |

### 2.3 `AgBar` 係「落筆幾何同行範圍」嘅唯一一份真相

`AgBar`（棧上局部結構體，唔入 DRAM 帳）一檔 6 個旋轉後端點：
`0=左外 1=左內 2=左短豎尾 3=右內 4=右外 5=右短豎尾`（地平線時 2/5 退化到 1/3）。

- `valid=false` ⇒ `|pitch + step·36| > AG_LAD_SKIP`（HTML 嗰條閘命中），呢一級完全唔畫；
- `ag_bar_ys()` 由同一份端點計行範圍（端點極值 ±1 px 加粗餘量，一律鉗落面板）；
- `ag_band_of()` 用佢推成幀帶（恆含 `AG_C ± AG_R_RING2` ＋七級梯端點聯集）；
- `ag_paint_slice()` 嘅**結清判據**都係呢份 y 極值。

⚠ 呢條設計唔係講究：收口判據同推送帶如果各寫各嘅 ±1，就構造上收唔到口
（§155d 教開嘅訓；§158d 嗰輪 `cs_foot_y()` 兩邊各寫 ±1 就漏過一帧殘渣）。

---

## 3. 訊號鏈（raw76 → 姿態）

```
raw76 int8 tic ＋ NaviUI 推算兜底 tic
    ↓ 兩份來源各自 ÷30 ≈ G ⇒  Q8 = raw·AG_ACCEL_NUM_Q8(128) / AG_ACCEL_DEN(15)
                        （C 向零截斷，同固件整數除法一字唔改）
    ↓ 生鉗 ±AG_G_CEIL_Q8(768)＝±3.0 G（raw ±127 ⇒ 理論 ±4.2 G，呢條係訊號衛生；
      ⚠ 真值同兜底食**同一條換算＋同一個鉗**，唔准兩份來源各寫一份）
    ↓ §159 一次取大仲裁（逐軸，見 §3.2）⇒ s_eff_lon_q8／s_eff_lat_q8（＝取證欄 el／er）
    ↓ 一階整數 EMA  α_q8 = 256·dt/(dt+τ)，τ = AG_TAU_LON_MS／AG_TAU_LAT_MS = 90 ms
      ＋微步補償：step 截到 0 而未達標 ⇒ 行 1 格 Q8（同 CS 一份口徑）
    ↓ 顯示鉗 ±AG_DISP_CEIL_Q8(384)＝±1.5 G（HTML 兩粒滑桿範圍）
    ↓ ag_odd(lon_disp, 55)  → pitch_px
      ag_odd(lat_disp, 4694)→ bank_q16（再乘 −AG_LAT_SIGN）
    ↓ |G|² 閘 → fam
```

幀距 `dt` 先食鉗位 **8..250 ms**（`updateTelemetry()` 檔層literal；V2／host 鏡像叫
`AG_FRAME_DT_MIN`／`AG_FRAME_DT_MAX`——呢兩粒**唔喺固件頭**，係工具側鏡像常數，
故 `ag_mirror_vs_firmware()` 把佢哋列入孤兒豁免）。

### 3.1 `ag_odd()`：奇函數唔係講究，係規格

`(disp·k)>>8` 嘅算術右移**向下取整** ⇒ 負半邊多 1 格。HTML mode 7 兩條映射本身就係奇函數，
所以「左右唔對稱」係**實作偏差**唔係規格。host 舊版實測 pitch 跑到 −83..+82、
|bank| 5465 vs 5464；正解＝**先取幅度、後還符號**（零代價、零新常數）：

```
static inline int ag_odd(int disp, int k) {
    const int mag = (int)(((int32_t)ag_absi(disp) * k) >> 8);
    return disp < 0 ? -mag : mag;
}
```

現在 host 閘⑥釘住：`pitch -82..82`（對稱）、`bank(±0.5 G) = −2347/2347`。

### 3.2 §159 來源仲裁：raw76 真值優先＋推算兜底（由 CyberStarfield 繼承，唔隨佢死）

§159 那輪板級結論係「raw76 有數就用佢，冇數先食推算」，而餵方同仲裁全部寫喺
`src/NaviUI.cpp` 嘅 CyberStarfield 段入面。§172 刪場容易，**刪錯嘅係一條用家已簽收嘅訊號鏈**：
姿態環食嘅正係同一個 `car.accelLongitudinal`／`accelLateral`，而實車橫向 tic 常年近零——
`HUD_GMETER` 預設 0 ⇒ CS 嗰段係唯一仲喺度嘅餵方。故本批將佢原樣接俾 `AeroGyro`，
口徑一字唔改：

- **餵方照舊喺 NaviUI**（`#if HUD_AERO_GYRO` 段，statics 改名 `s_ag_fb_*`）：縱向用速度增量
  `Δv·849/dt`（脈衝式，`GM_SAMPLE_HOLD_MS 400` 後歸零，取樣窗 `GM_MIN_DT_MS 50`..`GM_MAX_DT_MS 500`）；
  橫向用 `v²·tanδ/L`（連續，`GM_STEER_RATIO 10.3`、`GM_WHEELBASE_M 2.875`、鉗 ±3.0 G，
  舵角食 `FSD_STEER_CEIL_DEG 360`），並由 `AG_FB_MIN_SPEED_KMH 20` 閘住唔准泊車編故事。
- **`AeroGyro::set_g_fallback()` 只存輸入**：唔換算、唔平帶、唔做仲裁 ⇒ 換算同取大全部得返
  `updateTelemetry()` 入面嗰一組式，V2／host 先至可能逐字鏡像（第二份真相就係第二份案底）。
- **一次取大、逐軸獨立**：`|raw_q8| ≥ AG_FB_MIN_Q8(8)`（≈0.03 G，raw ±0.94 tic）⇒ 真值贏；
  細過呢格當呢軸冇真值 ⇒ 兜底贏。式入面另一條 `al_f <= al_r` 係防「兜底大過真值時反轉」，
  兩條合埋先至係「取大」而唔係「取真值」。相加＝雙重計數、加權平均＝拖慢跟手，兩條都唔准。
- `el=`／`er=`（`effLonQ8()*15/128` 回乘 tic）係仲裁**輸出**，喺 EMA 之前；兩粒 `s_eff_*`
  明確**唔入** 16 B self-erase 憑證（憑證只記形態：bank/pitch/level/fam），退場路一律歸零。
- 非 D 檔 ⇒ 餵方釋放為 0（唔准留低上次舵角）。

host **閘⑥b** 用真碼食呢條鏈，六條子判詞全綠：冇兜底 == 舊形態；`raw15` 贏 `fb45`
（`pitch` 逐字等於淨餵 raw ⇒ 構造上唔係相加，實數 `el=128` vs 兜底 `384`）；兜底頂落去嘅
`pitch` == 直接餵同一 tic（82 px）；淨橫向兜底推 `|bank|` 0→7041；兩軸獨立（`er=384` 而 `el` 唔郁）；
退 D 後 `lvl/pitch/bank/el/er` 齊零。

⚠ 呢條 host 閘答唔到嘅嘢要講明：佢只證「仲裁式本身啱」，唔證「板上有場會行到兜底」。
**§172 已喺板上補咗呢一半**：`gyro_demo` ⑤b 格 deliberately 注入 `rr=0`＋舵 360°＋v=40 ⇒
板上讀到 `rr=0 er=90 lat=768 bank=-7041`（見 §8b）⇒ 「總線冇數而環照郁」係**板級實數**。
仍未證嘅淨低一條：**實車**橫向總線有冇數（即真車彎道嘅 `rr` 係咪常年近零 ⇒ 兜底幾時先需要出場），
呢條同 §177 對 `[CS]` 嗰句同口徑：**唔准當實車總線有數**，要實車 log 先至答到。

⚠ 仲有**第三條未證嘅來源假設**（2026-10-21，由用家問「斜路有冇角度」帶出來）：以上全部算式默默
假設 `accelLongitudinal` ＝**運動學**加速度。如果佢其實係 body-frame specific force（**含重力**），
定速爬頭就會有一份常量 `rl`，而呢道閘構造上永遠俾「真值」贏 ⇒ 兜底食唔到坡道帳，同時 `pitch=`
會變成近似坡道角（1 tic ≈ 1.9°）。判詞＋換算見 §10 第 10 條；**未實車量之前，唔准改本節任何一式**。

---

## 4. 淡入／淡出＋退場

- `want_on = (gear == 'D')`（固件比較嘅係 `'D'`，同 V1 面板 `car.gear` 落嚟口徑一致）。
- 每秒 `AG_FADE_STEP_PER_S 8` 級、`AG_LEVELS 16` ⇒ 入/退場 **2 s**（唔准突現突冇）。
- 級數用 **dt 累積**（`s_fade_acc`／`s_fade_acc_off`），唔靠幀數（§143 #6 口徑：板咁幀率飄）。
- ⚠ 兩粒累積器放**檔層**而唔係函數內 `static`：`init()` 清唔到函數內嗰份 ⇒ 退場後再入場會食住
  上次零頭（最壞 125 ms ⇒ 淡入起點跨運行唔同）。呢條唔係理论：舊版函數內 `static` 版本
  host 兩次跑出 `e85b8089` vs `7a44154a`，改檔層之後 `207e1586 == 207e1586`（閘⑧）。
- 非 D ⇒ **只郁 level**、唔算物理（早返）；`level` 落到 0 嗰一刻釋放跟隨器＋姿態形態
  （`s_g_lon_q8`／`s_g_lat_q8`／`s_bank_q16`／`s_pitch_px`／`s_fam` 全部歸零）。
- 退 D 唔係「唔畫就算」：`level>0` 期間每幀照推一次把殘影擦清，擦完先至算退場（§5）。

---

## 5. self-erase：回放參數，唔係回放像素

`hudRingFb` 係**持久 shadow**，LVGL 只重繪髒區 ⇒ fb 直寫者必自擦（§152 家族）。
本模組嘅擦法比 CS／BG 更強：**成幀形態係純函數**，所以憑證只需要四粒繪製輸入。

```
struct AgCred { uint32_t fid; int16_t y0, y1; uint16_t bank_q16; int16_t pitch_px;
                uint8_t level, fam, drawn; };      // static_assert sizeof == 16
```

`ag_paint_slice()`（`composite()`／`present()` 共用）三步：

1. **結清**：`s_prev.drawn && s_prev.fid != s_frame_id` ⇒ 用**憑證**裡嘅
   `(bank, pitch, level, fam)` 回放 `ag_render(..., erase=1)`；`erase` 分支逐格條件
   `*px == 復原出嘅色` 先清（只認得上幀自己畫嘅色 ⇒ 前景／隔籬場嘅墨構造上擦唔甩）。
   行範圍完整覆蓋（`lo_c >= y_first && hi_c <= y_last`）先至准 `drawn=0`。
2. **收斂紅線**：上幀一筆未成件結清 ⇒ **呢幀唔准畫新**（否則憑證被覆蓋，舊環永遠留渣）。
3. **落筆＋記帳**：`ag_band_of()` 計帶 → `ag_render(..., erase=0)` → 寫回憑證
   （`fid`／四粒輸入／`y0`／`y1`／`drawn=1`）。

⚠ 紀律同 CS 一樣硬：**擦除嗰幀唔准讀任何會郁嘅全域狀態**。全域 `s_bank_q16`／`s_pitch_px`
一旦跨幀，成圈刻度全部擦錯格 ⇒ 永遠留渣；要嘅嘢一律喺落筆嗰幀 capture 落憑證。

⚠ 同 CS 最大嘅分別：憑證係**成幀**而唔係逐筆。環帶構造上橫跨 27..439 ⇒
部分 slice（flush 只俾到一小段 y）結唔清口，只能靠「帶必含待擦範圍」嘅 `present()` 收口
⇒ 唔准拿 slice 優化做藉口留渣。host 閘⑤用五條劇本×（完整入場／半途硬切）量呢條。

`pendingDrawn()`／`poolBytes()` 兩欄係 host 驗收专用，**唔俾 `[AG]` 行食**：
板上退場判詞「fb 除前景之外冇任何非零格」要由 host 直接掃面板得出（比簿記欄強）；
簿記 zero 而盤上有渣 ＝ §170 案底②（清咗帳但冇擦）嘅形態。

---

## 6. 推送治理（§106g）＋成本賬

`present()`：`ag_active_band()` 攞「待擦 ∪ 待畫」聯集帶 → `ag_paint_slice(fb, 0, y0, y1)`
→ `push_rect(0, y0, AG_SCREEN-1, y1)`（**X 恆全寬**）；節流 `AG_PUSH_MIN_MS 33`（≈30 Hz）。
`ag_active_band()` 空集 ⇒ 直接返 `false`，完全唔碰面板（泊車／P 檔零推送）。

**構造性下界**：圓環恆喺 r=205..206 ⇒ 帶行範圍**恆等** [233−206, 233+206] = **27..439**
= **413 行** ⇒ ×0.06 ms/行（§131 模型）≈ **24.8 ms/推送**。pitch 越極端、梯級端點越出界 ⇒
帶最闊到 427 行（host 實數 413..427，均 415.4）。

同場對比：CS（413..461）／CF（345..427）／BG 同級；呢條賬**構造性**，唔係調參調出嚟
⇒ 要收緊只能收細半徑（`AG_R_RING`）或者降頻（`AG_PUSH_MIN_MS`），**唔准改 X**。

---

## 7. 色表（鐵律 4：查表即色）

四張具名 16 格 RGB565 LUT（索引 0＝最暗、15＝最亮），`s_lut[4]` 指針表揀 fam：

| 表 | 末格（＝規格書主色） | 起手格 | 用處 |
|---|---|---|---|
| `s_lut_cyan` | `0x073F` #00E5FF | `0x0166` | 巡航預設 |
| `s_lut_green` | `0x07B3` #00F59B | `0x0183` | 回收（`g_lon ≤ −115` Q8 ⇒ −0.45 G） |
| `s_lut_amber` | `0xFDA0` #FFB703 | `0x3940` | \|G\|>0.55 |
| `s_lut_red` | `0xF989` #FF334B | `0x3041` | \|G\|>0.95 |

- 地基梯（i=0）一律 ≥ (0,46,51) 級，唔准降返落「從純黑無感浮現」嗰三格（§155 條規照守；
  用家對「最小輸入睇唔到反應」敏感＝口徑級紅線）。
- 三檔亮度由 `tier` 表達：`AG_TIER_BAR 100`（地平線＋粗刻度）／`AG_TIER_WING 55`（梯翼）／
  `AG_TIER_RING 45`（環）⇒ `li = ((level−1)·tier)/100`。幼刻度唔食 tier，用具名 `AG_MINOR_COLOR`。
- ⚠ **琥珀底段起手 k=0.22**（其餘三張 0.20）：0.20 嗰版第 2 格正好 `== BG_LUT[9] 0x4160`
  ⇒ 擦除條件食色值，跨場同值就係留渣根因。**寧可改斜率都唔准改表號豁免。**
- 跨場零重疊由 `field_palettes_vs_firmware()` 逐格對帳（AG 65 格＋BG 51＋CF 32，
  表內重複 0／跨表同值 0），實數見 §9。§168 0x0861／§170 0x47FF 兩手案底就係冇呢條閘食出嚟。

---

## 8. 取證判詞（`[AG]` 同枱架行程）

**板上 1 Hz 行**（`src/NaviUI.cpp` D 檔段，`HUD_DEBUG_UI` 嗰邊）：

```
[AG] lon= lat= lvl= act= rl= rr= el= er= bank= pitch= fam= rows= px=
```

| 欄 | 判詞 |
|---|---|
| `rl=` `rr=` ⇄ `lon=` `lat=` | 四欄互相对帳 ⇒ 刻度 ÷30 啱唔啱睇 |
| `el=` `er=` | §159 仲裁**輸出**（ tic 回乘，`eff*Q8()*15/128` ）：`el≈rl` ⇒ raw76 食住；`el` 同 `rl` 冇關 ⇒ 兜底頂上去，改 `AG_FB_MIN_Q8` 就睇呢兩欄（⚠ 回乘係向零截，讀到差 1 tic 屬表示法唔屬物理） |
| `bank=` | 必須跟 **`er=`**（仲裁**後**嘅橫向）連續爬；`pitch=` 必須跟 **`el=`** 連續爬，**兩者唔准串線**（呢條就係本版主判詞）。⚠ 唔好寫成「跟 `rr=`」：⑤b 已證總線 `rr=0` 而 `bank=-7041`，靠嘅係兜底 ⇒ 判詞食 `el/er` 先收得到口（`src/NaviUI.cpp` `[AG]` 嗰段註解同一口徑） |
| `pitch=` 範圍 | 對住 `AG_DISP_CEIL_Q8·55/256 = ±82` 睇；唔對稱即 `ag_odd` 失效 |
| `fam=` 0..3 | 「紅喺幾多 G 先至食到」睇呢欄同 `rl`／`rr` 嘅對照（0.95² 閘） |
| `rows=` | ×0.06 ms（§131）＝本模組推送賬；構造下界 413 行 ≈ 24.8 ms（板上十格恆 413，見 §8b） |
| `px=`（每秒 ÷ 幀率） | 每幀光柵嘗試格數＝光柵賬（板上係每秒格數，要除返幀率；host 先有逐幀實數 3,276.0 格/幀） |
| `lvl=` `act=` | 淡入/淡出有冇 2 s 斜坡；退 D 之後 `lvl=` 必回 0 |

**枱架行程**：`tools/inject_scenarios.py gyro_demo`（十格，`[gyro]` 判詞行）——
① 淡入水平基線 v=8 rl=0 rr=0 ／② 城市 0→60（14 s，rl=+4）／③ tip-in rl=+17（0.57 G ⇒ 琥珀）／
④ rl=+25（0.83 G）／⑤ 彎道橫滚 rr=+17 rl=0（`AG_LAT_SIGN` 符號判詞格）／
⑤b **兜底上位** v=40 rr=0 舵=+360（注入幀淨縱向 ⇒ 橫向 `rr=0` 而 `er` 由 `v²·tanδ/L` 餵上去，
呢格先係 §159 接返上船嘅板級判詞格）／⑥ rl=+41（1.35 G ⇒ 紅）／
⑦ rl=−19（回收綠）／⑧ 生鉗對帳 rl=+90 vs +127 ＋ 超量程／⑨ 退 P self-erase。
每格預期值由 `_ag_expect()` **現算**（食 V2 嗰份 `AgGPMirror`），落筆色由
`ag_frame_colors()` 現讀固件 LUT ⇒ 全檔唔准抄死數字。⚠ ⑨ 格結尾 +2.0 s 俾淡出跑完
（`AG_LEVELS 16 ÷ AG_FADE_STEP_PER_S 8 = 2 s`），唔係「唔舍得等」。
⚠ 「跨格邊界會有一下 `pitch` 衝擊而預期值唔計」呢句**喺板級唔成立**：`Δv·849/dt` 要
`|raw_q8| < AG_FB_MIN_Q8` 先有資格上位，而本劇本每格都帶非零 raw ⇒ 真值構造上贏，邊界睇到嘅
只有 EMA 追態（板上實數見 §10 #9）。要量呢下脈衝得另外排一格「`rl=0 rr=0` 而車速跳變」。
`g_force_steps`（§149 年代個）照留，只把預期欄改食 `_ag_expect_q8()`（固件鉗 ±768）。

**取證簿記閘**：`_EVID_DEMO_SCENARIOS` 已收 `gyro_demo`，`DEMO_EVID_TAGS` 對住 `("AG",)`，
行鍵 `AG172_LINE_KEYS = (lon,lat,lvl,act,rl,rr,el,er,bank,pitch,fam,rows,px)`（十三欄）
⇒ 劇本跑完冇 `[AG]` 行／欄漏一格都係假綠（同 CF／BG 一套口徑）。

---

## 8b. 板上實數（2026-10-21，`esp32-s3-devkitc-1-charge` 映像，`gyro_demo` 十格跑完）

口徑：下表每一格取**該格末段穩定態**嗰行 `[AG]`（跨格邊界嗰一下脈衝屬形態帳，見 §8 尾＋§10 #9）。
「現算」欄係 `_ag_expect()` 經 V2 `AgGPMirror` 現場算出嘅預期，**唔係抄死** ⇒ 板上＝現算就係
「固件同鏡像逐字一致」，唔使再靠對眼睇趨勢。

| 格 | 板上 `[AG]` 穩定態 | 現算預期 | 判 |
|---|---|---|---|
| ① 淡入 v=8 rl0 rr0 | `lvl` 2→11→16，`el/er/bank/pitch/fam` 全 0，`rows=413` | 同 | G=0 唔憑空翻檔 ✓ |
| ② 城市 0→60 rl=+4 | `el=3 er=0 bank=0 pitch=7 fam=0` | `pitch=+7`／青 | 細 G 讀到，色唔准翻 ✓ |
| ③ tip-in rl=+17 | `el=16 pitch=31 fam=2` `bank=0` | `el=+16 pitch=+31 fam=2` | ✓ |
| ④ 全油門 rl=+25 | `el=24 pitch=45 fam=2` `bank=0` | 同 | ✓ |
| ⑤ 彎道 rr=+17 rl=0 | `er=16 bank=-2658 pitch=0 fam=2` | `er=+16 bank(環形q16)=62878 ≡ -2658 ≡ -14.6°` | 橫 G **只**翻盤 ✓ |
| ⑤b 兜底 v=40 rr=**0** 舵+360 | `rr=0 er=90 lat=768 bank=-7041 pitch=0 fam=3` | `er=+90 bank=-7041 ≡ -38.7°`（±1.5 G 顯示極） | **§159 餵方板上上位** ✓ |
| ⑥ 參考圖 v=160 rl=+41 | `el=40 pitch=74 fam=3 bank=0` | 同 | 1.35 G ⇒ 74 px＝1.35×55 ✓ |
| ⑦ 回收 rl=−19 | `lon=-162 el=-18 pitch=-34 fam=1` | `el=-18`（鏡像照 C 向零截斷） | 綠＋低頭，同 ⑥ 分得開 ✓ |
| ⑧ 超量程 rl=+127 | `el=90 lon=768 pitch=82 fam=3` | `pitch=+82 == rl+90 時嘅 +82` | 總線鉗 ±768q8 ＋顯示鉗齊食到 ✓ |
| ⑨ 退 P | `lvl=0 act=0 rows=0 px=0` | self-erase | 殘影收口 ✓（`rows` 由 413 → 0） |

兩條要講明嘅表示法（都唔係物理帳，但唔講就係假 MISMATCH）：
- `bank=` 板上印 `bankQ16()` ＝ `(int16_t)` 折返嘅**有符最短角**，而環形原值係 0..65535
  ⇒ 62878 ≡ −2658。`[gyro]` 預期欄同 V2 面板已改印板上嗰個形式（`ag_bank_disp_q16()`，
  算式委派同一份，唔留第二條折返式）。
- `el=`／`er=` 係 q8 **回乘 tic**：固件 `eff*Q8()*15/128` 係 C 向零截斷 ⇒ −19 tic 落 −18。
  鏡像舊版用 Python `//`（floor）印咗 −19，差嗰一格係**預期欄寫錯方向**，已改做 `cdiv` 口徑，
  並由 V2 selfcheck 新閘「§159 取整口徑」釘住（`q8=-162 ⇒ disp=-18`，負正對稱）。

**冷場交棒（`[SWITCH]`，`src/main.cpp`）**：本輪兩行齊——
`P>D first=69 bg=430 ag=1705`／`D>P first=0 bg=-1 ag=-1`。
判詞：`first=69 ms` ⇒ 檔位邊緣到第一次 flush 冇阻塞；`ag=1705 ms` 係 `lvl` 0→16 全程
（設計值 `AG_LEVELS 16 ÷ AG_FADE_STEP_PER_S 8 = 2.0 s`，實測 1.7 s ⇒ dt 累積同幀距鉗位食咗
少少，形態吻合）。⚠ 呢個 1,705 ms 就係 §10 #8 嗰粒「AG 冇繼承 §173 對 CS 做過嘅淡入加敏」
嘅板上實數——**量到咗，但「2 s 交棒算唔算慢」仍係用家手感判詞，唔准當已拍板**。
`D>P` 兩欄 −1 係「唔適用」（退 P 唔等淡入／淡出唔入簿記），唔係量唔到。

**成本账（板上）**：`rows=` 十格全程**恆 413**（0 G 都係 413，構造下界，唔會因形態變窄）
⇒ ×0.06 ms（§131）＝**24.8 ms/推送**；`px=` 穩定態中位數 12.4–14.6 ×10⁴ 格/秒，
除以 host 實測 3,276.0 格/幀 ⇒ **板上光柵節奏 ≈37–45 幀/秒**（推算，唔係直接量到：
`-charge` 映像冇 `[FRAMESTAT] render p50`，要逐幀實數就轉 `-gyro-rdiag`）。
⚠ ① 格 0 G 同 ④ 格 0.83 G 嘅 `px=` 冇差別 ⇒ **靜場照食全额光柵**（光柵係「每幀固定
一條圓環＋24 條刻度＋7 級梯」，同 G 有冇數無關）；呢條就係 §10 #4「0 G 環係靜嘅」背後嘅成本真相。

---

## 9. 實測數字（全部本批量到，唔係模型）

**真碼 host 鉗**（`bash tools/gyro_ring_host.sh` ⇒ rc=0，編嘅係 `src/AeroGyro.cpp`＋
`src/HudSincos.cpp` 本體，`-Itools/host_stubs` 只清 `DRAM_ATTR`，假 466×466 framebuffer＋假 ring port）：

```
① 圓盤閘   3073 幀、零越界落筆（閘 r²≤44944）
② 中央淨空 盤上墨最細 r²=7225（≥84²=7056 先算淨空），首見於第 5 幀
③ 前景保護 前景墨 44062 格，被郁過 0 幀
④ 推送治理 present 538 次｜X 恆 0..465｜郁行全部覆蓋
⑤ 收斂     六條退場形態一律 residue=0 pending=0
            （全幀 composite／閒置 present／混行 slice(16)+present／
              細 slice(16) 延後／細 slice(7) 半途切／半途硬切）
⑥ 口徑分工 pitch −82..82 跟 rl 單調｜rr 時 pitch 凍結｜bank(±0.5 G)=−2347/2347 ±對稱｜
            |bank|@0,0.5,1.17 G = 0,2347,5464 隨|rr|爬｜極性跟 AG_LAT_SIGN｜回收 fam=1｜
            |G|翻檔單調｜rr=0 時 bank=0｜幀距脫鈐（同 G 用 90×33 同 30×100 兩套 dt 形態一致）
⑥b §159 仲裁 冇兜底==舊形態｜raw15 贏 fb45（pitch 逐字等於淨餵 raw ⇒ 唔係相加；
            el=128 vs 兜底 384）｜兜底頂落==直接餵同一 tic（pitch 82）｜
            淨橫向兜底推 |bank| 0→7041｜兩軸獨立（er=384 而 el 唔郁）｜退 D 簿記歸零
⑦ 查表即色 單幀色數峰值 4（上限 4＝三檔 LUT＋具名幼刻度灰）
⑧ 確定性   hash 207e1586 vs 207e1586｜退場 residue 0/0 pending 0/0
⑨ 有嘢畫   峰 3281 格／8 條半徑帶（下限 1200 格、5 帶）

帳：DRAM 池 236 B（四張 16 格 LUT＝128 B ＋指針表 ＋成幀憑證 16 B ＋狀態，
    含 §159 嗰四粒 `s_fb_*`／`s_eff_*`；HudSincos 弦表 2,048 B 屬全倉共用，唔算本模組新增帳）
    光柵嘗試 10,067,224 格 / 3,073 幀 = 3276.0 格/幀
    推送帶 538 次，均 415.4 行（413..427 行）×0.06 ms = 24.9 ms/推送（§131 模型）
```

⚠ 池由 218 B 變 236 B 係本批 §159 接船嘅账（`s_fb_lon/lat` int8×2 ＋ `s_eff_lon/lat_q8` int32×2
＝ 10 B，連同 `poolBytes()` 補返嘅淡入累積器等之前漏計嘅靜態＝逐粒列齊先算帳）。
`poolBytes()` 而家把**每一粒**本模組靜態寫落去，唔再靠「大項估一次」——估漏嗰啲就係
§155d 嗰類「兩份真相各講一半」。

**工具鏈**（`--selfcheck`，全部喺 **staged 樹沙箱** `/tmp/box172` 跑，唔係工作樹）：

| 工具 | rc | 關鍵數 |
|---|---|---|
| `tools/hud_simulator_v2.py` | 0 | OK 行 **96**（§172b 補板級後 **97**，見 §8b 兩條表示法口徑）、MISMATCH 0；`ag_mirror_vs_firmware()` compared=**52**、bad=0、殭屍欄=0（豁免 `AG_FRAME_DT_MIN/MAX`）；§159 餵方鏡像 6 粒常數逐格對帳（`FB_LON_TIC_PER_MS 849`／`GM_*`／`FSD_STEER_CEIL_DEG 360`）；色表 counts **AG (5,65)／BG (5,51)／CF (2,32)** missing=[]；16 粒 env 斷言全過 |
| `tools/inject_scenarios.py` | 0 | scenarios=**48** states=**4955** silent_ticks=537 fields_known=128；閘 ⑧「AG 鏡像常數」下限 35（實算 52）；閘 ⑦ 委托 V1 |
| `tools/hud_simulator.py`（V1，被 V2 委托） | 0 | LED compared=84 三閘＋ltx 十三閘；`[cfg]` compared=**13**（§175 拆走 `chg=` 之後跟固件 printf 改口徑） |
| `tools/gyro_ring_host.sh` | 0 | 20 條 PASS（含六條退場形態 ×2 面＋⑥b），見上面帳 |

**建置**（`pio run`，全部喺沙箱，見 §10b 對帳）：

| env | RAM | Flash | 意義 |
|---|---|---|---|
| `esp32-s3-devkitc-1`（出貨） | **145,752 B / 44.5%** | **2,404,293 B / 65.5%** | `HUD_AERO_GYRO=0` ⇒ 閘 0 對帳基準 |
| `esp32-s3-devkitc-1-gyro` | **148,064 B / 45.2%** | **2,411,277 B / 65.7%** | 本批取證映像：**＋2,312 B RAM／＋6,984 B Flash** |
| `esp32-s3-devkitc-1-charge` | **151,292 B / 46.2%** | **2,424,477 B / 66.1%** | 板上實際要燒嘅映像（AG＋BG＋CF 三旗標同開） |

⚠ RAM ＋2,312 B 而 host 淨新增池只有 236 B ⇒ 差額係 `HudSincos` 弦表 2,048 B（BG 未開閘時
嗰 2 KB 由本 env 承擔）＋編譯器對齊；**唔准把 2,048 B 計做本模組新增帳**（全倉共用，§170 已入帳）。
⚠ 三個數全部嚟自 `git checkout-index` 嚴格 staged 沙箱，同「工作樹混住隔籬批」嗰份唔同檔，
逐粒歸因見 §10b。

---

## 10. 未收口（只能上板答，唔准當已證）

1. **`AG_LAT_SIGN` 符號**：總線 `accelLateral` 正負未對過駕駛員視角 ⇒ 成個盤旋轉方向可能反。
   呢粒係唯一合法 A/B 旋鈕；host 唔准翻符號（`gyro_ring_host.sh` 檔頭講死），
   改完**一定要重燒**先量到（串口改唔到符號）。判詞格＝`gyro_demo` 第 ⑤ 格（彎道橫滚）。
2. **±1.5 G 顯示鉗係唔係用家想要嘅工作點**：1.0 G 已經傾 **25.8°**、落 **55 px**。
   `AG_ROLL_K_Q16`／`AG_PITCH_PX_PER_G`／`AG_DISP_CEIL_Q8` 三粒全部留掣，
   判詞＝⑥／⑦／⑧ 格（生鉗對帳格专门量「鉗位有冇食到」）。
3. **極端俯仰切短 vs 整條唔畫**：`|g_lon|>1.0 G` 時 step ±3 外端俾圓盤閘（r≤212）切短；
   HTML 用 `|ladderY| > r−45` 整條唔畫。呢條係「**圓盤面板 vs 方畫布**」結構差異，唔係 bug，
   但视觉上要邊個由用家拍板。
4. **0 G 巡航成個環係靜嘅**（姿態儀本職）⇒「想要動效」只可以靠加減速推俯仰，
   唔准喺呢度私自加第二條車速賬。呢條同 §0 根一直接冲突，要用家明確改口先至有得做。
5. ~~**未燒未枱架之前，上面所有 `rows=`／`px=` 係 host 模型數**~~ ⇒ **已收口**：`57e89de` 已燒板、
   `gyro_demo` 十格跑完，板上穩定態同鏡像**逐字一致**（含 `bank=-2658`／`-7041`、`el=-18`、
   `pitch=82`），`rows=` 恆 413、`px=` 12.4–14.6 ×10⁴ 格/秒，全部見 §8b。
   ⚠ 唯留一條：**光柵「格/幀」板上係推算**（`px=` 係每秒格數，除以 host 3,276 格/幀先有幀率），
   逐幀實數要轉 `-gyro-rdiag` 食 `[FRAMESTAT] render p50`。
6. **V2 面板只鏡像形態、唔鏡像像素**：`tools/hud_web/lib/hud/sim/*.ts` 未做 AG 渲染
   （`render.ts` 只改咗檔頭嗰句「G 視覺改由 AeroGyro 姿態環承接」）⇒ 枱架目測以板上為準。
   紅線 8 其餘五檔（`docs/effects-by-gear.md`、`docs/fsd-carpet-tech-brief.md`、
   `naviui-spec-behavior.md`、README、`tools/fsd_bbox_sim.py`）已掃過：**冇 CS／粒子流殘字**，
   亦唔需要 AG 欄（呢五檔唔描述 D 檔背景場）。
7. ~~**§159 兜底喺板上從未上位**~~ ⇒ **枱架層面已證**：⑤b 格 deliberately 注入 `rr=0`＋舵 360°＋v=40
   ⇒ 板上 `rr=0 er=90 lat=768 bank=-7041 fam=3`（見 §8b）＝「總線冇數而環照郁」收口。
   ⚠ 未答嘅淨返一half：**實車**橫向總線有冇數（真車彎道 `rr` 係咪常年近零 ⇒ 兜底幾時先需要出場）；
   呢條唔係枱架問題，要實車 log。**唔准當實車總線有數**（同 §177 對 `[CS]` 嗰句同口徑）。
8. **AG 冇繼承 §173 對 CS 做過嘅淡入加敏**（CS 8→32 級/秒 ⇒ 0.5 s；AG 照 `AG_FADE_STEP_PER_S 8`
   ×16 級＝**2.0 s**）⇒ `main.cpp` `[SWITCH]` 嗰格由 `cs=` 改名 `ag=` 之後，「交棒 delay 第三條
   載體」呢條假設喺接手者身上**重新開返**。**板上已量到**：`[SWITCH] P>D first=69 bg=430 ag=1705`
   ⇒ 0→16 全程 **1,705 ms**（設計 2.0 s，形態吻合；`first=69 ms` 話俾你知唔係推送阻塞，
   慢就慢喺淡入斜率本身）。⚠ §177 嗰手量到 147 ms 係「已喺 lvl=8 半場起步」，唔係 0→16 全程，
   **唔准直接引用做答案**。抬到 32 與唔抬，要用家拍板（呢粒係手感，唔係 bug）。
9. **跨格邊界嘅兜底脈衝：本劇本構造上量唔到**（舊版寫法以為「板上抽一下先至收口」，
   抽完發現唔得）。原因係仲裁本身：`Δv·849/dt` 只喺 `|raw_q8| < AG_FB_MIN_Q8` 先有資格上位，
   而 `gyro_demo` 每一格都帶**非零 raw** ⇒ 邊界嗰一下脈衝構造上俾真值蓋住。
   板上實數（⑤b→⑥ 首行 `lat=95 bank=-1741` ＝上格橫向 EMA 回落；⑥ `pitch 64→74` ＝追態）
   全部係 **EMA 追態**，冇一格係 fb 脈衝 ⇒ 呢條要另外排一格「`rl=0 rr=0` 而車速跳變」先量得到。
10. **「車身角度／斜路」呢條欄構造上唔存在**（2026-10-21 用家問「有冇車輛嘅角度？如斜路？」，
    逐條掃過 raw76 全 128 欄之後落帳）：
    - 角度得返兩粒，**兩粒都唔係車身傾角**：`vehicleHeading` 9u@114＝**水平**羅盤方位（0=北、
      §117⑦ 實車證逆時針 90=西，渲染層食咗做 D 檔黃三角）；`steeringAngle` 14u@137＝**方向盤**角
      （官方 0.1°/tic＋offset −819.2；渲染口徑 1°/tic，刻度未收口見 `src/TeslaSerial.h` 嗰段）。
      **冇** pitch／roll／grade／斜坡欄位；未解嘅 `_reserved*` 最大嗰粒（15u@369）喺充電塊，冇證據
      同傾角有関；`stock_s16_43_44`（註解寫「加速度/yaw 候選」）屬舊 stock 框架未解 LE16，
      **唔准當佢係坡道數**。
    - 因此本模組印嘅 `pitch=` 係**縱向 G 換算**（`pitch = g_lon·55 px`），唔係車身俯仰 ⇒
      「泊喺斜路、油門 0、0 G」構造上 `pitch=0`＋成環靜止。呢條同第 4 條同一形狀、命門唔同：
      第 4 條係「0 G 巡航冇動效」，呢條係「**用家以為姿態儀會講坡道**」。改口徑之前喺呢度
      「補坡道」＝憑空加第二條來源（違反鐵律 7／§25⑦）。
    - 唯一可量嘅路（**未量，只能實車答**）：`accelLongitudinal` 究竟係 body-frame specific force
      （**含重力**）定純運動學加速度（**唔含**）。判詞＝**靜態兩格對照**：①平地入 D、煞住唔郁
      （`v=0`）讀 `[AG] rl=` 攞零點偏移；②明顯斜路同一格讀穩定值。含重力 ⇒ `θ ≈ asin(rl/30)`，
      **1 tic ≈ 1.9°（≈3.3% 坡）** ⇒ 坡道有數，但要連第 9 條一齊算：仲裁閘 `AG_FB_MIN_Q8=8`
      （≈0.94 tic ≈1.8°）構造上會俾「坡道常量偏移」吃掉 ⇒ 定速爬頭時 `rl` 非零 ⇒ 兜底永遠上唔到架。
      唔含 ⇒ 總線構造上冇坡道資訊，要斜路就要 GPS 高程或 IMU，而呢兩樣而家都冇
      （`src/NaviUI.cpp` 嗰句「全部由 raw76 推導，冇 IMU」係用家明文）。
    - ⚠ 枱架答唔到呢條：`gyro_demo` 嘅 `rl` 係我哋自己送落去嘅，構造上分唔到「含重力」定
      「注入值」⇒ **只能實車 log**。未量之前，全部口徑維持「`pitch=`＝加速度姿態，唔係坡道」。

## 10b. 建置實數（沙箱重砌＋對住 `origin/master` 逐粒歸因）

本批唔係「喺 HEAD 上面改兩筆」，係把 §172 整批**重放**喺 `origin/master`（`3508d2d`，含 §159／
§173–§177）之上，所以三個數必須同「被刪嗰個模組」對帳先至講得成成本。三粒沙箱全部由
**嚴格 index／commit 樹**展開（`git checkout-index -a --prefix=/tmp/box172/`／
`git archive 3508d2d`），唔係工作樹混住隔籬批嗰份：

| env | `3508d2d`（CS 年代） | 本批 staged 樹（AG） | Δ |
|---|---|---|---|
| `esp32-s3-devkitc-1` | 145,736 B／2,403,025 B | **145,752 B／2,404,293 B** | ＋16 B／＋1,268 B |
| `-cs` ⇄ `-gyro` | 147,380 B／2,409,445 B | **148,064 B／2,411,277 B** | ＋684 B／＋1,832 B |
| `-charge` | 152,648 B／2,424,665 B | **151,292 B／2,424,477 B** | **−1,356 B**／−188 B |

**＋16 B／＋1,268 B 唔係本批嘅帳——呢條有實證**：第三粒沙箱 `/tmp/boxattr` ＝ `3508d2d` 完整樹
＋**只**覆蓋隔籬批嘅 `src/LedLink.{h,cpp}`＋`src/TeslaSerial.cpp`，出貨 env 實測
**145,752 B／2,404,293 B ⇒ 同本批 staged 樹逐字一樣**。故：
- `HUD_AERO_GYRO=0` 嗰邊，本批係**閘 0 逐位相同**（舊文「閘 0＝逐位相同」呢條口徑喺重放之後照立）；
- AG 模組本身嘅賬 ＝ `-gyro` − 同樹 default ＝ **＋2,312 B RAM／＋6,984 B Flash**；
- CS 模組本身（被刪嗰個）＝ `-cs` − 同樹 default ＝ ＋1,644 B RAM／＋6,420 B Flash
  ⇒ 接手者貴 **+668 B RAM／+564 B Flash**（兩邊各自對同樹 default，先至係 apples-to-apples）；
- `-charge` RAM **反降 1,356 B**：方向同「CS 粒粒池退場、AG 只食 236 B 靜態池」一致，
  但本批未逐符號歸因（隔籬批同場郁過 CF／BG），只當形態旁證。

沙箱內另外實測：`bash tools/gyro_ring_host.sh` rc=0（20 條 PASS＋帳逐字同 §9）、
`hud_simulator --selfcheck`／`hud_simulator_v2 --selfcheck`／`inject_scenarios --selfcheck`
全部 rc=0（compared=52、scenarios=48 states=4955 fields_known=128）、三粒 py `py_compile` OK。

⚠ **§172b（板級對帳，2026-10-21）改動只喺工具＋文書，固件零改** ⇒ 上面三條 env 建置數照効，
唔使重燒去「證明」數字冇變；工具側新增一條 selfcheck 閘（V2 OK 96→97），
`gyro_ring_host.sh` 重跑照 rc=0／20 條 PASS／未收口 0 條。板上行程同實數見 §8b。

⚠ `-charge` 照砌係有原因嘅：§171 把 `ChargeEnergyField::haloR()` 連核心呼吸環一齊刪走，
而 `[CF]` 判詞行嗰邊要同步拆 `halo=` 欄（`src/NaviUI.cpp`）⇒ 兩邊拆開 commit 就構造上編唔過
`-charge`。呢條屬隔籬批嘅帳，本批只負責證明「成批搭車之後嘅樹」三條 env 全綠，
**唔代簽 §171 嘅形態判詞**。

---

## 11. 常數總表（`src/AeroGyro.h`，V2 鏡像 52 粒食住）

| 組 | 常數 |
|---|---|
| 面板／幾何 | `AG_SCREEN 466`、`AG_C 233`、`AG_R_OUT 212`、`AG_R_OUT2 (212*212)`（表达式 ⇒ **唔鏡像**） |
| 環 | `AG_R_RING 205`、`AG_R_RING2 206` |
| 刻度 | `AG_TH_PER_DEG_Q16 182`、`AG_TICK_DEG 15`、`AG_TICK_MAJOR_DEG 45`、`AG_R_TICK_OUT 205`、`AG_R_TICK_IN_MAJ 193`、`AG_R_TICK_IN_MIN 199`、`AG_TICK_W_MAJ 2` |
| 俯仰梯 | `AG_LAD_N 7`、`AG_LAD_STEP_PX 36`、`AG_LAD_IN_MAJ 86`、`AG_LAD_IN_WNG 98`、`AG_LAD_OUT_HOR 173`、`AG_LAD_OUT 155`、`AG_LAD_TAPER 10`、`AG_LAD_DROP 7`、`AG_LAD_SKIP 188`、`AG_LAD_W_HOR 2`、`AG_LAD_W_WNG 1` |
| 姿態映射 | `AG_ROLL_K_Q16 4694`、`AG_PITCH_PX_PER_G 55`、`AG_LAT_SIGN (+1)`、`AG_DISP_CEIL_Q8 384`、`AG_G2_RED_Q16 59148`、`AG_G2_AMBER_Q16 19828`、`AG_REGEN_Q8 (-115)` |
| 訊號衛生 | `AG_ACCEL_NUM_Q8 128`、`AG_ACCEL_DEN 15`、`AG_G_CEIL_Q8 768`、`AG_TAU_LON_MS 90`、`AG_TAU_LAT_MS 90` |
| §159 來源仲裁 | `AG_FB_MIN_Q8 8`（≈0.03 G，仲裁閘）、`AG_FB_MIN_SPEED_KMH 20`（餵方閘，NaviUI 姿態環段用）。⚠ 餵方本體唔喺本模組：`GM_MIN_DT_MS 50`／`GM_MAX_DT_MS 500`／`GM_SAMPLE_HOLD_MS 400`／`GM_STEER_RATIO 10.3`／`GM_WHEELBASE_M 2.875`（`src/NaviUI.h`）＋`FSD_STEER_CEIL_DEG 360.0f`（`src/NaviUI.cpp`）六粒由 `FB_MIRROR_PAIRS` 現讀固件對帳；`Δv·849/dt` 嗰粒 **849 係固件度嘅字面數**（無 `#define`，V2 鏡像叫 `FB_LON_TIC_PER_MS`，同 `AG_FRAME_DT_MIN/MAX` 同一類「固件冇命名 ⇒ 正則食唔到」），故佢唔入 compared 帳，改由「7a2」三條斷言守：低速閘（v<20 ⇒ 橫向 0）、滿舵有數、退 D 全歸零 ⇒ 唔准為咗「似好對帳」喺固件加一粒冇人食嘅常數（嗰啲就係第二份真相） |
| 亮度分檔 | `AG_TIER_RING 45`、`AG_TIER_WING 55`、`AG_TIER_BAR 100`、`AG_MINOR_MIN_LEVEL 8`、`AG_MINOR_COLOR 0x4208` |
| 淡入／節流 | `AG_LEVELS 16`、`AG_FADE_STEP_PER_S 8`、`AG_PUSH_MIN_MS 33u` |

## 12. 工具鏈帳（點解呢度有第二份常數）

- `AgGPMirror`（V2）＝固件 `updateTelemetry()` 嘅**全部**賬逐字抄：幀距鉗 → 淡入/淡出 →
  §159 來源仲裁（逐軸一次取大）→ G EMA（含微步）→ 姿態映射（奇函數）→ |G|² 色表；
  全程整數，`float` 只准喺「顯示換算」properties。形態純函數 ⇒ 冇池、冇隨機、
  賬得返 `eff_lon_q8`／`eff_lat_q8`／`now_ms` 三粒（呢個係同 `CsGPMirror` 最大嘅分別）。
- `ag_fallback_state()`／`ag_fallback_tics()`（V2）＝`src/NaviUI.cpp` 餵方段嘅鏡像，
  同固件一樣食 `speed`／`gear`／`steer_deg`／`now_ms` ⇒ inject 嗰邊先可以喺每格印出
  「舵角＋兜底 tic＋預期 el/er」呢三粒**現算**數，唔係抄死。
- `ag_mirror_vs_firmware()`＝正則讀 `src/AeroGyro.h` 嗰批 `#define` 逐格對帳，加 `FB_MIRROR_PAIRS`
  六對餵方常數，返回 `(compared, bad, orphan)`；覆蓋下限 **35**（實算 **52**）。鏡像漂咗，
  `[g149]`／`[gyro]` 印出嘅「預期」就係錯判詞——呢條閘存在嘅理由就係唔准靠目測。
- `_ag_expect_q8(raw)`（inject）＝`clampi(cdiv(raw·128, 15), −768, +768)`，食 V2 嗰份鏡像常數，
  唔准喺 inject 文案抄死「17 tic = 0.57 G」呢類第二份真相。
- **取證欄表示法helpers**（`tools/hud_simulator_v2.py`，§172b 板級對帳補）：
  `ag_tic_disp(q8)`＝固件 `[AG] el=/er=` 嗰條 `eff*Q8()*15/128`（C 向零截斷，算式委派 `cdiv`），
  `ag_bank_disp_q16(bank)`＝固件 `bankQ16()` 嗰個 `(int16_t)` 折返；兩粒都只負責**印字**，
  唔入物理路徑。存在嘅理由：板級實測 `rl=-19 ⇒ el=-18` 而舊鏡像印 −19、
  板上 `bank=-2658` 而舊預期欄印環形 62878 ⇒ 用家要自己做折返就係判詞有handicap。
  selfcheck「§159 取整口徑」釘住 `-162 ⇒ -18`＋正負對稱＋固件 printf 原文喺度。
- `gyro_ring_host.cpp` 編**固件本體**（唔係抄本）⇒ 真碼十條閘（①–⑨ ＋ ⑥b）；
  `tools/host_stubs/esp_attr.h`
  只清 `DRAM_ATTR`，唔准喺呢度加任何 `-D` 改物理／幾何常數。
