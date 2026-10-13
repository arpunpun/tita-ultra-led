# FSD 光毯（Light Carpet）技術簡介 — 完整交接版

> 本文目標：令讀者（人類工程師或另一個 AI）**唔使翻代碼**都完全知道呢個功能係咩、點解咁難、而家用咩方法做到、以及改動時嘅紅線。所有數值抄自 2026-10-12 工作區代碼（§118 checkpoint），行號以 `src/NaviUI.cpp` 為主。

---

## 1. 系統背景（為咗明白光毯點解咁貴）

| 項目 | 現實 |
|---|---|
| MCU | ESP32-S3（雙核 FreeRTOS），PlatformIO + Arduino，`pio run -t upload` 落機 |
| 屏 | **466×466 圓形 AMOLED**（CO5300 QSPI），面板半徑 233 px，可繪區係圓唔係方 |
| GUI | **LVGL 8.3**，`full_refresh=1`（紅線，唔准關）＋ §107 起 `HUD_MERGED_FLUSH=1` 時間維度合併刷 |
| 渲染預算 | 全屏一幀 QSPI 推送 ≈ 434 KB @ 80 MHz ⇒ **~43 ms 硬件下限**；一次全螢幕 LVGL 重繪實測 60–227 ms |
| 任務佈局（§115①） | Core 0 專俾 NimBLE host（pri21）；Core 1：loopTask(pri1) + TaskDisplay(pri4) + rx(pri5)。Boot 自校行 `[BOOT] task map:` |
| 記憶體 | 光毯 canvas 651,468 B 喺 **PSRAM**（`heap_caps_malloc(MALLOC_CAP_SPIRAM)`，NaviUI.cpp:2445）；PSRAM 帶寬本身就係成本 |
| 數據來源 | 特斯拉車機 raw76 BLE 幀 → `Raw76Codec` 解碼 → `car.steeringAngle`（1°/tic，lock-to-lock 實測 −355…+356，正數=官方 CCW=左；專案內部幾何跟「θ>0 光毯朝 +x」口徑）、`car.gear`、`car.speed` |

**光毯係咩**：模擬 Tesla FSD 屏上嘅「立體引導光帶」— 一條由車頭向行車方向延伸、跟實時舵角彎曲嘅半透明霓虹帶，用黎表達「如果你繼續咁扭方向盘，車會行呢條線」。泊車／倒車慢速場景嘅主視覺。

---

## 2. 顯示閘（邊時顯示）

`NaviUI.cpp:4015`：

```cpp
bool show_fsd = (car.gear == 'R')                                   // R 檔恆顯示
             || (car.gear == 'D' && car.speed <= 25                 // D 檔＝泊車/慢速引導
                 && abs((int)car.steeringAngle) > 5);               // 直行唔 show
// P / N：永不。
```

- **淡入**：`s_fsd_opa`（0..255 全域透明度）每 **60 ms** 牆鐘步進 **+85** ⇒ ≈180 ms 到 255。
- **淡出＝即時歸零**（§108 特意唔做 fade out）。原因唔係美學：任何非零 `s_fsd_opa` 會 (a) 擋死車速 Tile 快路徑（見 §6）、(b) 令光毯逐幀 invalidate（單次重繪 50–130 ms）。代價係光毯消失係硬切 — 已接受嘅取捨。
- **§140b 收口點**：`opa` 歸零嗰度除咗加 `LV_OBJ_FLAG_HIDDEN`，一定要 `memset` 成個 `s_fsd_cbuf`（651 KB）再清 `s_fsd_dirty_prev`。只清 `dirty_prev` 而唔清 canvas ⇒ 上一條光毯永遠留喺 buffer 入面，下次進入時局部清零只食「prev(空) ∪ curr(新條帶)」，舊條帶不在範圍內 ⇒ 照樣複合上屏＝用家相片「光毯右邊生多左個殘影」。`[INVCHK] ghost=0` 唔係反證：驗證器 A/B 兩幀都从同一個 canvas 複合，canvas 內部嘅陳舊像素喺度睇唔到（結構性盲點）。

---

## 3. 幾何模型（`updateFsdGeometry`，NaviUI.cpp:1299–1459）

**等曲率圓弧模型**，唔係 Bézier：

- 舵角範圍 **±360°**（§138 訊號衛生閘 `FSD_STEER_CEIL_DEG`；歷史：±540 令滿舵只得 66% 彎度 → ±360 跟實測 lock-to-lock → §132 連 clamp 一齊收 260 → **§138 拆返開：260 只做斜率、360 只做範圍**，因為 ±260 clamp 令實車真係打得到嘅 260..355 变成 0.000 px/° 死區，用家實測回報「270..360 光毯冇郁」）。
- `K = (angle/260) · maxHeadingRad`（**§132 斜率分母 260，呢條冇改**），`maxHeadingRad = 55°`（舊 40°，實車嫌唔夠彎）。§138 起佢嘅語義係「**260° 處嘅彎度**」而唔再係「滿舵最大彎」——360° 處實際 76.2°。
  同式逐 1° 差分：mid 帶緣 0.156–0.196 → **0.215–0.271 px/°**、遠端 0.62–0.69 → **0.86–0.95 px/°**；0..260 總位移 63.9 px ＝ 舊 0..360 ⇒ 冇加範圍，只壓返入用得到嘅區間（−360..−250 嗰 110° 舊只得 11.7 px，即「大舵冇角度變化」嘅根）。
  §138 再量（圓幕可見域質心、arc-length 加權、400 段採樣）：0..260 **0.217 px/°（逐位冇變）**｜260..360 **0.153 px/°、淨移 15.3 px、逐档單調**；360° 處中心線遠端 x=−33.7 出圓幕，帶緣 39 點仍有 30 點可見，`fsd_bbox_sim` 最壞幀冇變差（D 240° 147,256 px／67.8%，D 300° 142,516、D 360° 133,036）⇒ 冇新增 push 成本。
- `FSD_SAMPLES = 12`（§130，舊 20；⚠ 實測 quad 9–10 ms 冇落——`fsd_cv_poly_wo` 成本綁總 fill 面積唔綁段數，12 保留屬行為／視覺口徑）⇒ 13 個中心取樣點，`t = i/12`：
  - `dx = (1−cos(Kt))/K · 466`，`dy = sin(Kt)/K · 466`（K≈0 時退化为直線）。
  - 中心線起點：D 檔由底 `y=466` 向上；**R 檔垂直翻轉**（segment 0 永遠係近端）⇒ 同一套代碼兩個方向。
- 帶寬：`halfW = 80`（總寬 **160 px**，舊 66）⇒ 用切線法向量 `n` 生成左右邊界 `s_fsd_pts_l/r[]`。
- **5 道橫向標尺**喺自適應索引 `idx = 3 + k·(FSD_SAMPLES−1−3)/4`（§130；12 樣下 `{3,5,7,9,11}`，R 檔反序 ⇒ 近端第一條永遠係 k=0 色；舊 `{3,7,11,15,18}` 硬編碼只喺 20 樣成立）。
- **尾部 V 形方向箭嘴**（:1369–1405）：圓屏唔比方屏 — 直行時遠端中心喺 y=0，圓幕喺嗰度得返一個切點 ⇒ 直接擺箭嘴會俾圓界削尖。做法：由 idx=FSD_SAMPLES 往回搵到 3，直到箭嘴 3 點全部 `r ≤ 226`（233 − 7 px 筆畫/AA 餘裕）；tip 沿切線內縮 14 px，翼長 42、張角 30（§130 後搜索域自動變 12..3，門檻語義唔變）。
- **實際佔地外接矩形 `s_fsd_geom_bb`**（§99-B，:1418–1458）：所有會被 raster 嘅頂點（左右邊 13×2 ＋ 箭嘴 3）外扩 3 px（§129，舊 6 px）、clamp 落面板。佢係局部清零＋局部弄污嘅基礎（見 §5）。

---

## 4. 渲染器：lv_canvas 直寫（而家嘅唯一主路徑）

### 4.1 點解要 canvas（歷史教訓，必要背景）

舊路徑係 466×466 物件 ＋ `DRAW_MAIN` callback 調 LVGL 圖元。後果：**任何**其他 widget（車速、標尺、倒數）喺重疊區失效，LVGL 都會重跑成個光毯 cb（實測靜態幀 60–85 ms、變更幀 143–227 ms）。canvas 模式將「光毯 raster」同「LVGL blit」徹底脫鉤：光毯只喺**幾何或 opa 變更**時先重畫 PSRAM buffer（一次 scanline 直寫），其餘幀 LVGL 只做逐像素 alpha 混合。

- 格式：`LV_IMG_CF_TRUE_COLOR_ALPHA`（RGB565 + u8 alpha，466×466×3 B = 651,468 B PSRAM）。
- **唔准用 chroma-key**（非黑即透明表達唔到「半透明疊背景」；光毯係半透明體）。
- 降級路徑：PSRAM 分配失敗 ⇒ `s_fsd_cbuf == nullptr` ⇒ 返舊 DRAW_MAIN cb（保留緊，但枱架唔該走落去）。
- 已知代價：冇 AA、冇圓帽 ⇒ 斜邊 1 px 階梯（用 8×8 抖動壓色階，見下）；段間共邊唔再雙重混合。

### 4.2 圖元光柵化（全部手寫，唔碰 LVGL polygon）

`fsd_cv_poly`（凸四邊形 scanline fill，:1544）＋ `fsd_cv_line`（寬 w 嘅線 = 垂直窄四邊形＋端頭 1 px 延長近似圓帽，:1576）。光毯所有圖元（梯形底帶／邊線／標尺／箭嘴）都建模成**凸四邊形** ⇒ 避開 `lv_draw_sw_polygon` 非凸崩潰路徑，而且凸多邊形嘅外接矩形＝頂點外接矩形 ⇒ `s_fsd_geom_bb` 唔會漏像素。

`fsd_canvas_render`（:1603–1695）幀結構，順序同舊 cb 完全對齊：

| 圖元 | 寬 | 近端色 | opa 近→遠（未乘全域 fade） |
|---|---|---|---|
| 底帶：20 塊逐段凸梯形 | — | D `#00D2FF`／R `#FF1E38` | D 80→40／R 110→55 |
| 兩側霓虹邊線 ×2 | 3 px | D `#00FFFF`／R `#FF3B30` | 235→117 |
| ~~中心引導線~~ | **已刪唔畫**（`ctr=` 欄照留恆 0，「有欄但 0」先係冇圖元嘅正面證據） | — | — |
| 5 道橫向標尺 | k<3 ⇒ 2 px，else 1 px | D：`#00E5FF #38BDF8 #00B4FF #0090FF #0066CC`／R：`#FF1E38 #EF4444 #F59E0B #FBBF24 #38BDF8` | 240→120 |
| 尾部 V 箭嘴（2 條線） | 6 px | D `#7FE8FF`／R `#FF5C54` | 固定 200 |

- 遞淡一律線性 `seg_opa(near,far,i)=near−(near−far)·i/19`，**遠端 = 近端 × `FSD_FAR_PCT=50`%**（近端峰值唔郁，守住「近→遠遞淡」層次）。
- 全域淡入淡出：每段 opa 再乘 `scale_opa(base)=base·s_fsd_opa/255`。

### 4.3 Alpha 語義 ＋ 抖動（§107→§108→§117 三段拉鋸，最容易踩錯嘅地方）

`fsd_cv_px`（:1502–1539）依家存 **straight alpha**：

- **§108 曾經**把顏色 pre-multiply 落純黑＋強制 alpha=255（慳 LVGL software blend）。實車翻車：連最淡底帶都變「實色黑洞」，blit 時完全唔透背景 ⇒ 用家目視「背景唔係半透明」＋光毯「撕裂」食穿背景圖。
- **§117①② 已撤銷**，還返真 alpha，blit 由 LVGL software blend 承接。段重疊用 straight-alpha src-over：`outA = a + da·(1−a)`；`outC = (srcC·a + dstC·da·(1−a))/outA`。
- **代價係截斷色階** ⇒ 落 RGB565 之前每粒像素過 **8×8 Bayer 有序抖動**（`rgb888_dither565`，:1495；矩陣＝LVGL `lv_draw_sw_dither.c` 原版 −32 ⇒ factor ∈[−32,+31]；索引 `(y&7)<<3|(x&7)` 用真座標 ⇒ 段界打散成細噪點而唔係一格一格）。**只准喺手寫量化點用**（LVGL 原生 bg_grad 已由 `LV_DITHER_GRADIENT` 處理，唔准重複抖）。

### 4.4 局部清零（§108 Step 1）

重畫前唔再 `memset` 成個 651 KB，只清 **`s_fsd_dirty_prev ∪ s_fsd_geom_bb`**（上一幀画過 ∪ 這一幀將画，逐行 memset）。靜態幀 ≈ 61 KB（9.4%）。聯集缺任何一邊都會有殘影／新像素落唔入。弄污區同理：`navi_invalidate_fsd_carpet` 失效「prev 條帶 ＋ curr 條帶」而唔係 466×466（全屏失效 = 整屏入髒矩形 = 43 ms 推送下限）。**§129（用家直令）**：① 兩條帶唔准再合併成一個聯集提交——分兩次 `lv_obj_invalidate_area`（prev、curr 各一條），等 LVGL 自己管理兩塊細區域，避免掃舵時將兩條帶中間嘅空白區一併 blit（實測合併 bbpx 136–205 kpx＝成幀瓶頸）；② 幾何餘裕 ±6 px → **±3 px**（容 8×8 dither ＋圓端帽；箭嘴寬 6 之半＝3 恰閉合）。注意：canvas 內部清零照舊食 prev ∪ curr，拆嘅只係提交面積。
**§140b 邊界**：呢套「prev ∪ curr」局部清零只喺光毯**喺場**時成立。收毯（`s_fsd_opa==0` ⇒ HIDDEN）係呢條路徑唯一唔經 `fsd_canvas_render()` 嘅出口，所以佢必須自己把成個 `s_fsd_cbuf` 清零＋把 `s_fsd_dirty_prev` 閂成空矩形；少咗 memset 就係「清空咗書記、冇清空畫布」，舊帶以零成本潜伏 651 KB，下次進入唔會清佢（因為 prev 已空、curr 只係新帶）。呢度唔係圖元繪製邏輯，唔碰 alpha 混合，只係髒矩形書記嘅一側。

---

## 5. 節流／退避／讓幀（點解唔會把整個 HUD 拖死）

呢度每一次參數改動都有 task_wdt 或者「成畫被光毯霸住」嘅實車事故做後盾，改之前請讀註釋原文：

1. **角度死區＝噪音閘**（唔係級距）：`FSD_ANGLE_DEADBAND_DEG = 1.5°`（§108 由 3° 收，配合 22 fps 解鎖）。實車舵角感測器抖動＋整數截斷 ⇒ 死區 <1.5° 會每幀重繪 ⇒ CPU0 IDLE 餓死 ⇒ `task_wdt` 重啟（呢個係未接車驗唔到嘅路徑，因為 P 檔永不 show 光毯）。
2. **角度插值**（§130 口徑）：噪音閘 `|Δ|<1.5°` 唔郁；`|Δ|≤6°` 一步 snap；`>6°` ⇒ `step = max(5°, 0.65·|Δ|)` 高增益追趕（1–1.5 fps 物理幀率下舊 `max(3°,|Δ|/3)`／§123B 0.6–0.8 增益都收得太慢＝大階梯）。重繪用**插值角**推進，跟手而唔食級距。
3. **自適應節拍**：`FSD_MIN_UPDATE_MS_BASE=45`（~22 fps，舊 150）、`MAX=1200`、`BACKOFF_GAP=300`。壓力訊號 = `NaviUI::update` 幀距（主迴圈 16 ms，距 ≥300 ms 只可能是渲染鏈塞死）⇒ cad ×2（距 >500 ⇒ ×4）封頂；連續 32 幀 <300 ms ⇒ ÷2 還原。**紅線：BACKOFF_GAP 唔准低於光毯幾何幅自身地板成本（~245 ms）**，否則每次畫光毯都觸發退避、cad 釘死 600/1200 ⇒ 畫面半秒滯後。新進入顯示時樣本＋退避狀態一齊復位（否則高車速段積落嘅 cad 會帶落下次低車速）。
4. **讓一幀**：車速數字本幀將郁 ＋ 上幀距 ≥120 ms ⇒ 光毯幾何讓一幀，數字食 60–85 ms 細幀。`s_fsd_defer_runs < 1` 防活鎖（真車 17.9 fps 下數字可以每幀都變）。

---

## 6. 車速 Tile 快路徑互斥（**用家已拍板嘅穩定設計 — 唔准郁**）

- 車速數字有一條 4bpp glyph-mask Tile 快路徑（`s_tiles_ready`）：淨 D 檔、speed 10–99、非 HOLD、**且 `s_fsd_opa == 0`** 先用；任何前提唔啱 ⇒ 落返 label 慢路。
- 即係：**光毯同大車速 Tile 喺屏上面嘅「重疊區」互斥**，光毯在場 ⇒ 車速行 label；光毯即時歸零 ⇒ Tile 即刻翻返嚟。
- 呢個互斥關係係規格書決策（2026-10：「保留車速 Tile 快路徑與 FSD 光毯互斥嘅現有穩定設計，唔動嗰部分底層邏輯」）。任何「幫兩者共存」嘅提案都要先攞用家批准。
- 同理 §2 淡出即時歸零都係為了呢條閘；`s_kmh_label` 單位酁可見閘都含 `s_fsd_opa==0`。

---

## 7. 刷新治理紅線（§106h／§107，同光毯直接相關部分）

- `HUD_MERGED_FLUSH=1`（默認開）＋ `full_refresh=1` 唔准為削延遲而關。
- **partial-X 窗口只准由普通 LVGL 物件（label/canvas img blit）產生**；直接推屏路徑（`disp_rounder_fullwidth` 等）嘅 partial-X 窗口遇 0x3C 分塊 = CO5300 column counter 行內折返 = 黑凹口（「光毯撕裂」曾经誤歸因喺呢度，§99 已證「一幀一筆」構造上冇拼接撕裂）。
- 光毯 canvas 嘅 invalidate 走正規 LVGL 髒矩形路徑 ⇒ 安全；唔准為光毯開新一條直接推屏快路。
- 紅線：唔准為「快」而減少撕裂手段／唔畫光毯（「唔見得光毯但唔卡」係接受唔到嘅方案）。

---

## 8. 取證面（改動後點樣自證）

| 日誌行 | 內容 | 频率 |
|---|---|---|
| `[FSD86]` | `cb=` 每 2 s 重繪次數、`quad/edge/ctr/rul/arr=` 各組圖元累計 ms、`clip=` 實際画到嘅 kpx、`bb/bbpx=` 幾何外接矩形 | 2 s 窗口（讀出即清零，API：`naviui_fsd_draw_add_86/_read_86`） |
| `[FLUSH_STAT]` | `n/full/px_sum/px_max/t_sum/t_max/reg/rows/all/src=` — flush 面積同行為；光毯期 px_max 應跟 bbpx 唔該跟全屏 | 1 s |
| `[UI]` | 含 `f=`（fsd_opa）、`q=`（cad）欄 | 2 s |
| `[BOOT] task map` | §115① 排程真值（vTaskGetInfo 讀 handle，唔准用呼叫者自報） | boot 一次；捕 boot 行用 `RESET=1 python3 tools/inject_scenarios.py …`（要先 `dtr=False` 再脈衝 RTS） |

台架流程：`pio run -t upload`（或三件套 esptool）→ **等 ~22 s** → 成個 session **只開一次** serial（USB-CDC RX 好易 wedge：TX 有 log 但寫入到唔到韌體）→ `tools/inject_scenarios.py r_stress`（舵角 ±120° 掃＋車速 0..8，同時食晒光毯＋R 檔新觸發）。验收點：無 task_wdt、`cb=` 同预期節拍吻合、`t_max` 唔爆、目視跟手度。

---

## 9. 模拟器與文件鏡像（治理 §10：數值必須兩邊逐字一致）

- **Web 模拟器**：`tools/hud_web/lib/hud/sim/fsd.ts` 係光毯邏輯嘅逐行鏡像（顯示閘、fade、死區、插值、退避、讓一幀、圖元參數全部同常數；檔頭註釋直接標 `NaviUI.cpp` 行號）。`drive.ts` 透過 `fsdOpa()` 食「光毯喺唔喺屏」閘（單位錨／Tile 口徑）。SVG 用單條 path fill（canvas/SVG 支援非凸，唔使拆梯形）。
- **規格書單一事實源**：`docs/effects-by-gear.md` §5.2（數值直接抄工作區代碼）；行為規格另見 `tools/hud_web/docs/naviui-spec-behavior.md`。
- 改固件任何光毯常數 ⇒ 同一 commit 改 `fsd.ts` ＋ 兩份文檔 ＋ README §NN 證據表。

---

## 10. 已知历史包袱 / 死碼登記

- `fsd_carpet_draw_cb`（LVGL cb 降級路徑）仲喺度，參數口徑同 canvas 版完全同步（:1074–1240）；改圖元參數時**兩邊都要改**。
- 中心引導線已刪（`ctr=` 欄位故意保留恆 0）。
- 舊「段界較亮横縫」係 cb 路徑段間雙重混合嘅副產品，canvas 化後自然消失 — 唔准為「恢復層次」而引入雙重疊加。
- `s_fsd_pts_c[]` 唔准刪：箭嘴切線錨點＋`updateFsdGeometry` bbox 都食佢。

## 11. TL;DR — 比 AI 嘅改動 checklist

1. 改幾何 → 只准喺 `updateFsdGeometry`；同改 `fsd.ts`；滿舵遠端 cx 會貼邊（實測 K=55° 時 cx≈439），新圖元必須落進 `s_fsd_geom_bb` 累加。
2. 改透明度/顏色 → 近端峰值唔准郁（遞淡層次）、遠端一律 ×50%、兩條 cb/canvas 路徑同步。
3. 任何「更快」方案 → 檢查有冇撞 §7 紅線＋§6 互斥契約；用 `[FSD86]`/`[FLUSH_STAT]` 實數傾，唔好靠直覺。
4. 任何調參 → 记住 BACKOFF_GAP(300) > 地板成本(~245)、死區係噪音閘、淡出必須即時歸零。
5. 收毯出口（`s_fsd_opa==0` ⇒ HIDDEN）→ 一定要同時 `memset(s_fsd_cbuf, 0, FSD_CV_BYTES)` ＋ 閂空 `s_fsd_dirty_prev`（§140b）。新增任何「不顯示光毯」路徑都係第二個出口，唔准只加 HIDDEN 旗標。
6. 落機 → 一次 flash、22 s、一條 serial；證據齊先同用家講「done」。
