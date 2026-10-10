# 繪圖成本／功耗路線分析（§96–§99）

> 目的：回答「功能越嚟越多，有冇條件用更好嘅方法減低功耗？繪圖可唔可以用 `lv_canvas` 或者其他組件？」
> 方法：先將「一幀」拆成可計數嘅幾筆開銷，再將每個選項放落去計。
> ⚠ 邊個數係**實測**、邊個係**按規格推算**、邊個**未驗**，下面逐條註明。未驗嘅數唔准當結論。

---

## 0. 一句結論

1. **`lv_canvas` 已經用咗**（光毯、充電環），所以「改用 canvas」唔係下一刀；下一刀係**收細 canvas 面積**同**唔使每幀混合成張 466×466**。
2. 真正嘅地板成本唔係「物件太多」，而係 `full_refresh=1` 令**任何一個像素變動＝整屏渲染＋整屏 434 KB 推送**；而每幀 PSRAM 往返（≈1.5 MB）**接近 OPI PSRAM 實用帶寬**，呢個先係 27 ms 變 166 ms 嘅耦合項。
3. 已經落地、槓桿最大嘅係 §97 節拍分檔（P 怠速 50/400 ms、熄屏 100/1000 ms）⇒ 每秒渲染幀數上限由 ~20 落到 ≤2.5。
4. ESP32-S3 **冇 2D GPU**，而 Arduino 預建 SDK **冇開 `CONFIG_PM_ENABLE`** ⇒ 冇硬件加速、亦冇 DFS／light-sleep。省電只剩兩條路：**少做嘢（少幀、少面積）** 同 **熄屏／減亮度**。
5. 「卡屏／黑屏」同「繪圖」係兩件事：現時最合理嘅嫌疑人係 **Core 1 阻塞式 BLE `connect()`**（扫描風暴 3 s／2 s）＋ **`nimble_host` 喺 Core 0 pri 21 壓住渲染任務**。呢兩條都唔係畫得慢，係**等唔到 CPU／唔到餵料**。取證行已加好（§98）。
6. §99 將「唔 full refresh 就花屏」拆成**兩個獨立故障**，兩個都有定點解法（见 §3 D）：撕裂＝一幀多筆 ⇒ 合併成一筆；碎塊／雜色＝屏底透明 ⇒ `lv_scr_act()` 改 `bg_opa=LV_OPA_COVER`。但合併推送**本身唔慳**：佢慳推送、賠抄檔，本板兩截同量級 ⇒ 呢家係「結構正確」唔係「省電」，所以 `HUD_MERGED_FLUSH` 預設 0，只喺 `-mf` 映像量數。

---

## 1. 一幀嘅錢花喺邊度（成本模型）

面板 466×466、`LV_COLOR_DEPTH 16` ⇒ 一幀像素 = **433,756 B**。

| 環節 | 邊度做 | 每幀流量 | 時序（實測／推算） | 來源 |
|---|---|---|---|---|
| ① 渲染（LVGL 軟體） | Core 0 CPU＋PSRAM 寫 | 寫 434 KB（＋背景圖由 flash 讀 432 KB） | 靜態幀 **60–85 ms**；含光毯變更幀 **143–227 ms** | `NaviUI.cpp:558`、`main.cpp:1513-1514` |
| ② 背景圖 blit | flash `.rodata`（mmap）→ PSRAM | `lv_bg_neon_car` 465×465 TRUE_COLOR＝432,450 B | 推算 18–25 ms（flash 順序讀 ~20 MB/s） | `src/lv_bg_neon_car.c:36061-36067` |
| ③ 光毯 canvas 混合 | PSRAM 讀 → draw buffer 逐像素 blend | **651,468 B**（466×466×3，`TRUE_COLOR_ALPHA`） | 推算 11–16 ms；blend 面積可讀 `[FSD86] clip=` | `NaviUI.cpp:540-542`、`1908-1928` |
| ④ 充電環 canvas | PSRAM 讀（CHROMA_KEYED＝逐像素比對，唔係混合） | 433,756 B RGB565 | 未單量 | `NaviUI.cpp:2070-2118` |
| ⑤ QSPI 推送 | `draw16bitRGBBitmap` → 每 **1024 像素**（2 KB）一筆 SPI 交易 | 434 KB = **213 筆交易** | **27 ms**（最好）↔ **166–170 ms**（最差） | `main.cpp:284-291`、`326-328`；`Arduino_ESP32QSPI.h:8-12`（1024 px／80 MHz） |
| ⑥ 推送時嘅 PSRAM 讀 | PSRAM→內部 DMA bounce buffer | 讀 434 KB | 與 ①②③ 搶同一條 OPI 帶寬 | 規格推算 |

**加總（推算）**：一行車速數字變動 ⇒ 每幀 ≈ **1.5 MB PSRAM 往返 ＋ 0.43 MB flash 讀 ＋ 0.43 MB QSPI 寫**。
OPI PSRAM 80 MHz 理論 80 MB/s、實用 ~40–60 MB/s ⇒ 1.5 MB ≈ 25–38 ms 純帶寬；再夾埋 CPU blend／掩碼運算，同 ① 嘅 60–227 ms 量級吻合。

**判詞要點**：②③④⑤ 全都由 `full_refresh=1` 驅動——佢哋唔係「画得多」，係「**每幀都要重新画晒**」。所以削面積（選項 C/D）先係根治，削物件數（選項 G）係唔痛不癢。

推送嘅硬地板（規格推算）：433,756 B ÷（80 MHz × 4 line = 40 MB/s）≈ **10.9 ms**，加 213 筆交易嘅驅動程式开销 ⇒ 15–25 ms。實測 27 ms 最好情況，即係已經貼地；要再低只能**推少啲**，唔係推快啲。

---

## 2. `lv_canvas` 真相：用咗喺度，但用得太「大」

- 光毯：`s_fsd_cbuf = heap_caps_malloc(466*466*3)` ⇒ PSRAM 651 KB，`LV_IMG_CF_TRUE_COLOR_ALPHA`，物件 466×466 鋪滿圓幕（`NaviUI.cpp:1911-1915`）。攞唔到 651 KB 會降返做 `DRAW_MAIN` cb 舊路（`1916-1922`），開機 `[UI] fsd carpet path=canvas|cb-fallback` 會講明行咗邊條。
- 充電環：`s_ring_buf` 466×466 RGB565（`2078`）＋ `s_ring_px` 帶像素 LUT（~2.5 萬條，`2095-2110`）。佢揀咗 `CHROMA_KEYED`（逐像素同 0x0000 比對 ⇒ 唔混合），呢個係正確取捨。
- 兩者都係**整幅 466×466**，因此喺 `full_refresh` 之下：**只要佢 visible，每幀就係一筆 434–651 KB 嘅 PSRAM 讀＋全像素處理**，即使內容冇變。

=> canvas 慳咗「向量圖元逐條 raster」嘅錢（以前 12 段弧每 tick 令 12×466×466 bbox 失效，`NaviUI.cpp:201-204`），但冇慳「每幀整幅處理」嘅錢。**下一刀應該削嘅係幅面，唔係換組件。**

---

## 3. 選項清單（按「每單位風險換到幾多」排序）

### A. 節拍分檔（§97，已做）
- 做咗：行車 16/50 ms、P 充電 33/150、P 怠速 50/400、熄屏 100/1000（`main.cpp:206-214`、`921-927`、`anim_must_be_smooth` 例外）；熄屏／告別期跳過 `g_NaviUI.update()`。
- 收益：渲染＋推送幀數 ÷8（20→≤2.5 fps）。**唯一真正嘅能量槓桿**，因為佢直接減少 ①–⑥ 全部發生次數。
- 風險：低（事件欄位——檔位／車門／轉向／AEB——唔經節流，安全語義不變）。
- 驗證：`[UI]` 嘅 `fps=`、`c=`（目前節拍）同 `p=`（幀距）。

### B. 兩張全幅 canvas 共用一塊 buffer ＋ 收細到實際外接矩形 — **§99-B 攞數已就緒，呢先係省電主路**
- 光毯（驾驶）與充電環（P 充電）**狀態互斥** ⇒ 651 KB 同 434 KB 可以係**同一塊 PSRAM**（要連 `lv_canvas_set_buffer` 一齊換）。
- **實測幾何（`tools/fsd_bbox_sim.py`，照 `updateFsdGeometry` 1:1 復刻，唔係猜）**：光毯條帶 **y 恒 0..465（全高）**，x1 固定 147，x2 隨舵角由 319 漲到 465 ⇒ 寬 173→319、面積 80,618→148,654 px，即 **37.1%–68.5% 全屏**。
  - ⇒ 「收細」收嘅係**寬度**（466→最壞 319），唔係收成一细塊；期望每幀處理量 **−31%（最壞角）～ −63%（最斜角）**。
  - ⇒ 同時解釋咗 D 點解而家唔慳：**「全高 × 窄」係逐行推送最蝕底嘅形狀**（466 行 × 每行一次 CS），所以單區要細過半屏先贏得过全刷。
- 舊假設「`clip` ≈ 40–70 kpx ⇒ canvas 收到 ~300×300，每幀 651→234 KB（−64%）」作废；改用上面嘅 `bb=` 實數，上車前要俾 `[FSD86] bb=/bbw=/bbpx=` 同枱架預測對帳。
- 成本：中（要處理「幾何變更時 bbox 移動」＋新舊條帶聯集，`s_fsd_dirty_prev` 已有概念但喺 full_refresh 之下被攤平）。
- 風險：中（圓幕邊角殘影）；有 `HUD_INV_VERIFY` 影子面板可以驗證「面板實際內容 vs 應該嘅內容」。⚠ 收細之後 `bg_opa=COVER` 呢條前提**更加重要**：canvas 唔再蓋住成幅，髒區一定出現「冇物件嘅像素」。
- 驗證：改前改後各跑一次，比較 `[FSD86] ms/cb`、`[FLUSH_STAT] t_sum`、`[UI] p=`。

### C. 異步 DMA 推送（渲染／推送重疊）
- 現況 `my_disp_flush` 同步阻塞 TaskDisplay **27–170 ms**；改做「`spi_device_queue_trans` 起步 → 即刻返回 → 完成時先 `lv_disp_flush_ready()`」。LVGL 8.3 支援喺其他上下文呼叫 `flush_ready`，兩塊整屏緩衝已存在 ⇒ 結構上可行。
- 收益：**流暢度**（有效 fps ↑、卡感 ↓）；**功耗唔會減**（做嘢總量相同，只係唔再串行）。要同用家講清楚，避免誤當省電招。
- 風險：中高——PSRAM 來源要 bounce buffer、緩衝生命週期（渲染下一幀唔准改緊推送嗰塊）、同 B/§4 一齊改會互相掩蓋。
- 先決條件：B 或 D 至少有一項落地後先值得做，否則只係將同一筆 434 KB 換個時間擺。

### D. 推少啲面積：受控 dirty-rect（`HUD_FULL_REFRESH=0` ＋ 合併外接矩形）— **§99 已落地成 `-mf` 映像，但未算省電招**
- 呢個先係唯一能削 ⑤ 434 KB 推送嘅路。
- 已知代價（枱架實測）：逐區推送時同一幀「A 新 B 舊」撕裂窗口**中位 22–23 ms、最大 492 ms**；`lv_refr_join_area` 只合併**互相重疊**嘅區 ⇒ 唔重疊就分幾筆推（量到 1.28 筆/幀）。⇒ 「直接關 0」唔接受。
- **§99 做法**（唔改 LVGL 源碼，全部喺 `my_disp_flush` 內）：每區照舊渲染落 draw buffer，flush_cb 原樣抄入 PSRAM 全幅**陰影圖**，同時將該區併入本幀外接矩形；只有 `lv_disp_flush_is_last()` 嗰次先真係推**一筆** ⇒ 結構上唔可能拼接。
- ⚠ 「唔 full refresh 就花屏」要拆開睇，因為佢哋係兩件事、兩個解法：
  - **撕裂／拼接** ＝ 一幀多筆 ⇒ 上面合併推送（一幀一筆）解。
  - **碎塊／雜色噪點（用家所見）** ＝ 局部髒區內冇物件覆蓋嘅像素，讀到 buffer 入面「上一區留低喺同一塊緩衝、但對應唔同螢幕位置」嘅舊像素。根因係**屏底透明** ⇒ 解法係 `NaviUI::init()` 顯式 `lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0)`（每幀渲染先畫屏底再畫物件 ⇒ 任何髒區都由零可重建）。`full_refresh=1` 之所以「睜眼睇住都冇事」，係因為佢每幀都重建成幅畫面，掩蓋咗呢類依賴舊像素嘅 bug。呢行**唔准改返 TRANSP**。
- **推送形態有硬約束**（CO5300 像素指標自增，陰影行距 466 ⇒ x 窄嘅 bbox 喺記憶體唔連貫）：
  - A 全寬（`w==466`）：一條 `draw16bitRGBBitmap(0,y1,466,bh)` 一筆過。
  - B 索性全屏：成本模型話逐行唔抵時推成個屏。
  - C 逐行：`startWrite`＋**一次** `writeAddrWindow`＋每行 `writePixels(bw)`。⚠ 唔准逐行重發視窗——RAMWR 會重設指標，會疊成一條橫帶。
  - 判 A/B/C 用 µs 成本模型（`HUD_MERGED_BUS_BYTES_PER_US`／`HUD_MERGED_ROW_XACT_US`），唔係用「面積 > 幾多 %」；改模型要同時改 `tools/fsd_bbox_sim.py`（兩邊同判據）。
- ⚠ **合併唔等於慳**（誠實計數）：抄檔係 PSRAM→PSRAM，讀＋寫 = **2×位元組**行車喺同一條 OPI 總線上；以 ~20 MB/s 計，最斜一幀（實測 173×466＝80,618 px）抄檔 ~16 ms ＋推送 ~15 ms ≈ **31 ms**，而今日 full_refresh 只係推送 ~21.7 ms ⇒ **反而貴**。300°/360°（68.5%）模型直接判 B 推全屏，更貴。
- ⇒ 所以 `HUD_MERGED_FLUSH` **預設 0**，呢條路嘅數只能喺 `[env:esp32-s3-devkitc-1-mf]` 一條映像度攞。佢而家真正嘅價值兩條：
  - (a) 令 `full_refresh=0` 都**構造上唔會拼接** ⇒ 撕裂同花屏分家，用數而不是用肉眼判定有冇修好；
  - (b) 提供「陰影 == 面板」呢個不變量，日後要落地面板局部更新（真省電）就一定要有。
- 對帳欄（`reg=` 嘅**計數**而家所有模式都跑，但輸出通道唔同，見 §5 第 1 條）：
  - `[FLUSH_STAT] reg=/regmax=` 本幀區數、`rows=` 逐行推送行數、`all=` 「索性全屏」幀數、`n=/px_sum=` 真推送筆數／位元組。
  - `[FR_FRAME] push=1 gap_max=0` ⇒ gap_max 恒 0 就係冇區間等待（冇撕裂）嘅正面證據；合併映像為避 flood，`[FR_FRAME]` 改 1 s 節流並加 `n2=`。
  - `[FSD86] bb=/bbw=/bbpx=` 光毯實際幾何外接矩形 ⇒ 俾 §99-B 攞實數，同 `python3 tools/fsd_bbox_sim.py` 對數。
- ⚠ 冇靜默降格：攞唔到陰影（PSRAM 唔夠）⇒ 印 `[SHADOW] WARNING` 後照舊行 full_refresh；`-DHUD_FULL_REFRESH=0` 掣仍然喺度，`s_full_buf_ok` 會擋住「緩衝唔夠一屏仲要 full_refresh」嘅寫穿毀損路徑。
- ⚠ 呢條 env 從來未上車，只做枱架量數，唔准當出貨映像。

### E. 削大字号文字嘅每幀混合
- 車速用 168 px／HOLD 108 px 級大字（`lv_font_uni_166/226/270/280/297`）。`full_refresh` 之下，即使數字冇變都要每幀重新 mask-blend。
- 兩條路：(1) 靠 B/D 減少「每幀必画」嘅嘢；(2) 將常用數字烘焙成 RGB565 bitmap 做 blit（`tools/png_to_lvgl565.py` 已經喺度，P 背景就係咁嚟）。
- 評估：(2) 屬中等收益、低風險，但會加 flash（每級字幾十 KB）；而家 flash 74.5%／8 MB app 分区，仲有 ~800 KB 空間，唔再做太多。
- 驗證：`[UI] frames=` 同 `[FLUSH_STAT] px_sum` 唔變、`t_sum` 唔變 ⇒ 證明慳咗 ① 而唔係 ⑤。

### F. 面板側（AMOLED 先係耗電大頭）
- AMOLED 發光功率 = **亮點面積 × 亮度**，同 LVGL 結構無關。已做：黑底、`premul_bg` 避免整屏透明混合（`NaviUI.cpp:2605-2620`）、0x51 亮度分早晚、0x28 熄屏、§96 告別圖 5 s 後至熄。
- 未做、且係最抵嘅一手：**熄屏期間把 BLE 都收細**。而家未連結時每 2 s 起一輪 3 s 主動掃描（active／interval 100 ms／window 50 ms，`TeslaSerial.cpp:651`、`664-666`）⇒ 射頻几乎常開。建議喺熄屏狀態改做節流退避（2/5/10/30 s）或被動掃描，保留喚醒能力。
- ⚠ 唔好指望 CPU 側：預建 Arduino SDK **冇 `CONFIG_PM_ENABLE`**（查 `tools/sdk/esp32s3/qio_opi/include/sdkconfig.h`）⇒ 冇頻率階降／light-sleep，idle 只係唔做嘢，唔係瞓低。

### G. 唔建議做嘅方向（避免行冤枉路）
- 「減少 LVGL 物件數」：init 建立 62 處，全部一次過；`update()`（`NaviUI.cpp:2371` 之後）**冇任何 create** ⇒ 冇每幀 alloc／遍歷壓力。削物件數換唔到可測收益。
- 「換 LVGL 9／換渲染器」：`lv_conf.h` 按 8.3 寫，9.x 嘅 `lv_display_t`／draw unit 架構要重寫 flush 同 canvas 路徑；屬推倒重寫級別（同 `docs/decision-map.md` D1 相反）。
- 「用硬件 GPU」：S3 只有 LCD_CAM＋GDMA，冇 PPA／2D 引擎（P4 先有）。
- 「升 QSPI 時鐘」：80 MHz 已係 CO5300 線路安全區內嘅高段，再升只換到可靠性風險。

---

## 4. 「卡屏／黑屏」同功耗嘅交匯點（§98 取證對應）

| 嫌疑 | 證據 | 现有取證行 |
|---|---|---|
| Core 1 阻塞式 `connect()`（timeout 6 s）卡住唯一餵料任務 | `s_titaNimbleClient->connect(targetAddr, false)`＝**同步**重載（`NimBLEClient.h:42`，第二參數係 `deleteAttributes` 而唔係 async）；呼叫點 `TeslaSerial.cpp:691` | `[RXSTALL] core1 iter/upd/led`（`main.cpp:436-470`） |
| 扫描風暴（3 s 窗／2 s 節流 ≈ 常開） | `TeslaSerial.cpp:651,666`；`pScan->start(3, nullptr, false)` 係**非阻塞**重載（`NimBLEScan.cpp:310`），所以卡嘅唔係掃描本身，係射頻＋回調 | `[RXSTALL]`＋`[UI] linked=` |
| `nimble_host` 喺 Core 0 pri 21 壓住 TaskDisplay（pri 4） | `nimble_port_freertos.c:67`＝`configMAX_PRIORITIES-4`（`FreeRTOSConfig.h:81`＝25）⇒ 21；`nimconfig.h:170` 默認 PINNED_TO_CORE=0 | `[BOOT] task map: ... nimble_host core0 pri21`（`main.cpp` setup 末）＋`[FREEZE] nh= self=` |
| USB／BLE 日誌反壓渲染路徑 | 同一筆 466×466 flush 量到 27 ms 與 166 ms 交替（`main.cpp:326-328`） | `[FREEZE] idle=`（未歸因時間）vs `policy/upd/refr` |
| **flash 日誌由開機就冇掛** | `FLIGHTLOG_ENABLE` 全 repo 冇定義 ⇒ `flightLogBegin()` 唔入映像（`nm` 查證，default env 冇呢個符號，lean env 有）⇒ `[FLUSH_STAT]`／`[PERF]`／`fev=` 一直寫落空 | 用 `env:esp32-s3-devkitc-1-lean`（`-DFLIGHTLOG_ENABLE=1`）先攞到 `fev=` |

**判讀次序（唔靠討論，靠兩條映像 A/B）**：先睇 `[BOOT] task map` 確認優先級假設成立 → 睇 `[RXSTALL]` 有冇 `upd=` 大 → 再睇 `[FREEZE]` 嘅 `idle=` 定 `refr=`。細節同判詞寫喺 `platformio.ini` §98 註解。

---

## 5. 建議執行順序（每步都要能量到）

1. **已完成**：§97 節拍分檔、§96 告別圖、`[FREEZE]`／`[RXSTALL]`／`[DISP] why= wake=`／`[BOOT] task map`、lean env A/B 映像。§99：屏底 `bg_opa=COVER`（碎塊根因）、一幀一筆合併推送＋三形態成本模型（`-mf` 映像）、`reg=/rows=/all=/bb=` 取數欄（`reg=` 計數已係**全模式通用**，但輸出通道唔同：`-mf` 直接印 USB；lean 入 flash 環、要 `~L` 匯出；default 因 `FLIGHTLOG_ENABLE` 未定義而係死碼，睇唔到——見 §4 尾行）。
2. **取證一轮**：default 與 lean 各跑同一份實車流程（泊車落車→再上車→反復敲檔），回收 `fps=／c=／p=／clip=／t_sum／idle=／upd=`。呢一步唔改代碼。
   - 同一輪順手喺 `-mf` 讀 `reg=`（本幀幾多區）、`gap_max`（應該恒 0）、`[FSD86] bb=`（同 `python3 tools/fsd_bbox_sim.py` 對數）⇒ 一次過答晒「有冇嘢可合併」「合併值唔值」「canvas 收到幾寬」三條問題。
3. **B（canvas 收細＋共用 buffer）**：唯一「改少、量得多」嘅繪圖招，而且 §99-B 已經俾咗實數範圍（466→最壞 319 寬）。
4. **F 後半（熄屏時 BLE 退避）**：省電同削掃描風暴一次解決。
5. 若 2 顯示 `idle=` 大而 `refr=` 細 ⇒ 先處理 BLE 優先級／阻塞（`-DCONFIG_BT_NIMBLE_PINNED_TO_CORE=1` 一行實驗），唔好動繪圖。
6. **C（異步推送）**：為流暢度，唔為省電。
7. **D（合併推送）**：結構版已喺 `-mf` 落地；要唔要轉做預設，判據只有一條——`reg/幀` 係咪真係 >1（唔使合併就冇撕裂），同 bbox 係咪 <50% 全屏（大過就賠抄檔）。兩者其中一条唔成立，`HUD_MERGED_FLUSH` 就留返 0，用 B 收面積。

---

## 6. 邊個數未驗（誠實清單）

- ②③⑤ 嘅 ms 級拆分（18–25／11–16／10.9）係按 80 MHz flash、OPI PSRAM 40–60 MB/s、QSPI 40 MB/s **推算**，未用邏輯分析儀或 `HUD_RENDER_DIAG=1` 逐檔對過。
- B 舊嘅「−64%」假設已作废，改由 `tools/fsd_bbox_sim.py` 嘅 37.1%–68.5% 取代；但**枱架預測未同板仔實數對過** ⇒ 上車前要用 `[FSD86] bb=` 校（尤其 PAD／箭嘴極端點同圓幕裁剪）。
- D 嘅成本模型兩個旋鈕——`HUD_MERGED_BUS_BYTES_PER_US=20`（PSRAM 實際複製吞吐）、`HUD_MERGED_ROW_XACT_US=15`（一行 CS＋指標自增嘅驅動開銷）——**全部未量**：佢哋只決定 A/B/C 點分路，唔影響正確性。要用 `-mf` 嘅 `t_sum`／`rows=`／`all=` 反推校準，校完先可以講「合併慳定賠」。
- 屏底 `COVER` 修花屏：邏輯已推（LVGL `refr_obj` 先畫屏底再畫物件，髒區因而可独立重建），但**未喺板仔用 `full_refresh=0` 跑過肉眼對帳**；要同 `HUD_INV_VERIFY` 影子面板一起驗。
- C／D 嘅撕裂與 DMA 行為未喺呢块板試過。
- 所有功耗百分比：手上冇電流表，全部只係「发生次數／流量」比例推算，唔係毫安培量測。要落地數字需要在外供電路串電流表，或者用可量測嘅供電板。
