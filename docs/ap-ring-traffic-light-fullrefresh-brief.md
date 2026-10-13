# AP 提示外框閃藍 × 交通燈 × 「點解全屏刷新會卡」— 外部分析交接文檔

> 目的：將**AP 圓環（含扶手藍閃）**同**交通燈圓**嘅顯示邏輯完整寫死喺呢度，
> 再將本專案「全屏刷新成本模型」嘅**全部實測數字同結構事實**俾齊，
> 等另一個 AI 可以直接做 frame-budget 分析，**唔使返查代碼**。
> 口徑：呢份文檔入面所有數字都係由代碼或者枱架實測抄出嚟，來源行號附後
> （⚠ 行號係 2026-10-12 呢刻嘅樹，併發 session 會移動，對帳用符號名唔好用人數行）。
> 姊妹篇：`docs/fsd-carpet-tech-brief.md`（光毯）、`docs/effects-by-gear.md` §5（全效果表）。

---

## 0. 問題嘅一句話版本

呢塊板 **任何一個物件失效 ⇒ 成個 466×466 屏要重新渲染＋重新推送**（或被 rounder 放大成全寬帶）。
AP 環閃藍（500ms 半週期）同交通燈擴張（60ms 寫一次尺寸）各自都只係「幾十字元嘅視覺變化」，
但佢哋每次觸發嘅係**整幀 217k 像素嘅渲染（~116 ms）＋ 434 KB QSPI 推送（27–170 ms）**。
我要你分析嘅係：**呢 143–300 ms/幀嘅開銷究竟分咗去邊度、邊一截係結構必付、邊一截係可以削**，
以及削咗之後要點樣唔撞落下面 §7 嘅紅線。

---

## 1. 硬件與軟件棧（全部釘死，唔係假設）

| 項 | 事實 |
|---|---|
| MCU | ESP32-S3（双核 ESP32 @240 MHz），OPI PSRAM |
| 面板 | CO5300 466×466 AMOLED，QSPI 4-line @80 MHz，**無 TE（vsync）訊號** |
| RGB565 | 全屏 framebuffer = 466×466×2 B = **433,928 B ≈ 434 KB** |
| GUI | LVGL 8.3/8.4（PlatformIO 組件內源碼，行號引用以 `.pio/libdeps/.../lvgl/src/` 為準） |
| 渲染任務 | TaskDisplay @ **Core 1**（§115 移咗過去；Core 0 專俾 NimBLE host pri21） |
| Tick | 行車 16 ms tick / 50 ms apply（§97 分檔：P 靜止 50/400、P 充電 33/150、熄屏 100/1000） |
| USB-CDC | `Serial.setTxTimeoutMs(0)` ⇒ 環滿丟行唔 stall（日誌取證嘅已知盲區） |

### 面板硬限制（唔知就提錯方案）
- CO5300 收到 `0x2C`（RAMWR）之後，GRAM 指標由視窗左上**逐像素自動遞增**，行尾直接落去下一行同一個 x。
  ⇒ 「一個視窗 ＋ 一段連續記憶體」先係真正一筆推送。
- **partial-X 窗口（窄過全寬）係黑凹口源頭**：0x3C 分塊時 column counter 行內折返
  （§106h 用家實證：「綠色亮帶中間嘅黑凹口」，Phase A A/B 已證係 rect 寫同面板掃描赛跑）。
  ⇒ 治理規則：**所有直接推送必須 X=0..465 全寬，只准裁 Y**。
- PSRAM 實際複製吞吐 ~20 MB/s（保守值）；全屏推送實測 27–170 ms（遠大於 10.9 ms 嘅匯流排硬下限，
  因為俾 PSRAM 讀＋每 1024 px 一次 DMA 釘死）。

---

## 2. 刷新架構：三條路徑嘅成本模型（main.cpp §99/§107 註解塊，:120–269）

### 2.1 而家產線行邊條
`platformio.ini` default env 係 `HUD_MERGED_FLUSH=1` ⇒ 實際行**第 3 條**：

| 路徑 | 開關 | 行為 | 狀態 |
|---|---|---|---|
| ① 逐區直推（partial） | `full_refresh=0`、無合併 | LVGL 渲染完一區即刻推一區；`lv_refr_join_area` **只合併重疊區** ⇒ 1.28 筆/幀、「A 新 B 舊」撕裂窗口 22–492 ms | 已棄（結構性撕裂） |
| ② full_refresh=1 | `HUD_FULL_REFRESH=1` | 任何失效都升格成整屏重繪＋整屏推送；緩衝內容永遠完整 ⇒ 構造上冇撕裂、掩蓋花屏 bug | **保留作降級路徑**（陰影攞唔到時自動落呢度） |
| ③ 合併推送＋全寬鎖（§99＋§107，**產線**） | `HUD_MERGED_FLUSH=1` | flush_cb 將每區抄落 434 KB PSRAM **陰影圖**、併入本幀 bbox；`lv_disp_flush_is_last()` 時先推**一筆** bbox；`rounder_cb` 將每個髒區**鎖死 X=0..465、Y 向外扩到偶數界**（`disp_rounder_fullwidth`，main.cpp:526） | 產線 |

### 2.2 rounder 全寬鎖嘅含義（你分析嘅核心）
§107 之後，**任何物件失效 => 佢嘅髒區即刻被放大成全寬 466 × h 行**：
- AP 環（458×458）、底色層、 pedal 層等接近全幅嘅物件 ⇒ 放大後 ≈ **整屏 466×466**；
- 交通燈圈（100..419 居中）⇒ 全寬帶高度 ≈ 佢嘅邊界框高度（最斜 100 行、最壞 419 行）；
- 推送形態 ≡ Y-band（陰影行距 466 == 區寬 ⇒ 記憶體天然連續、免逐行 writePixels）；
- `mf_push_bbox()` 有第三條出路：bbox 面積 > 全屏 60% 就索性推成個屏。

### 2.3 一幀嘅錢（實測/模型，main.cpp 註解 ⑤＋§107 段）
| 項 | 數字 | 性質 |
|---|---|---|
| 整屏渲染（217k px，所有物件重畫） | **~116 ms** | 枱架實測 |
| 整屏推送（434 KB QSPI） | 硬下限 10.9 ms；**實測 21.7–27 ms，尾到 170 ms** | 枱架實測 |
| 陰影抄檔（每區 memcpy 2×bytes 落 PSRAM） | 全屏 ~43 ms | 模型（20 MB/s），`t_sum` 校緊 |
| 逐行推送開銷 | 每行 CS+cmd/addr ~15 µs（估）、匯流排 20 B/µs（估） | `HUD_MERGED_ROW_XACT_US`/`_BUS_BYTES_PER_US`，係**起手 estimate 唔係實測** |
| 行車 tick | 16 ms | 紅線 |

⇒ **單幀成本 143–300 ms >> tick 16 ms**。呢個唔係「卡唔卡」嘅玄學問題：
一次失效就係 ~9–19 個 tick 冇辦法推新幀；期間所有輸入（舵角、速度、燈號）堆喺 apply 队列後面。
枱架基線（§123 取證）：光毯場景 fps 5.6–5.7；歷史 BSM 假時鐘時代 fps **1.7–2.2**。

---

## 3. LVGL 層嘅四條「失效陷阱」（全部有源碼依據，唔係推測）

呢四條决定咗 §4/§5 兩個效果點解「睇落只係閃一下」但「實際係成屏重繪」：

1. **HIDDEN 旗標四格真值表**（NaviUI.cpp:40–57 註解）：
   - `add_flag(HIDDEN)` 已隱藏 → 唔失效 ✅ 免費
   - `add_flag(HIDDEN)` 可見 → 失效一次 ✅ 正確用途
   - `clear_flag(HIDDEN)` 隱藏 → 失效一次 ✅ 正確用途（呢個必須經 `navi_show()`）
   - `clear_flag(HIDDEN)` **已可見 → 每幀失效整個物件面積** ❌
     （LVGL 源碼註解自證："We must invalidate the area occupied by the object **before we hide it** as calls to invalidate hidden objects are ignored"）
   - 血案：舊版無條件 clear_flag 喺 466×466 物件 ⇒ `lv_timer_handler` 遠超 16 ms ⇒ IDLE 排唔到 ⇒ **task_wdt 重啟**。
2. **樣式寫入冇變更偵測**（lv_obj_style.c）：`lv_obj_set_style_*` 唔會因為新值==舊值提早返回
   ⇒ `lv_obj_refresh_style` = invalidate×2 + 全 screen layout dirty + `LV_EVENT_STYLE_CHANGED`（label 仲會重測巨型字型）。
   ⇒ 專案自造守則：**write-only-on-change**（先讀回、比較、先寫；`navi_show`/`navi_set_arc_color` 包裝，NaviUI.cpp:96–107）。
3. **`lv_obj_align` = 三個 style 寫入**（ALIGN+TRANSLATE_X+TRANSLATE_Y，全部 LAYOUT_REFR）。
4. **物件「已可見時改 opa/size 都會真失效」** ⇒ 466×466 弧禁止**逐幀**動畫係鐵律；
   所有閃爍一律「相位反相先寫一次」，將整屏失效次數壓到波長下限。

---

## 4. AP 提示外框（圓環閃藍）— 完整顯示邏輯

### 4.1 物件幾何（NaviUI.cpp:2359–2365）
```
s_arc_ap = lv_arc_create(lv_scr_act())          // 458×458（§116①：464→458 俾位 230..233 車燈專用道）
lv_arc_set_angles(135, 405)                    // 下方開口 90°，環覆蓋其餘 270°
lv_obj_set_style_arc_width(8) 初始、arc_color #00A8FF、arc_rounded=false
外緣 229、中心 (233,233)；最寬 14 時筆畫帶 [215,229]
```
物件本身 458×458 ⇒ **失效一次 ≈ 弄污成屏**（rounder 後即全寬 466×~458 行，`mf_push_bbox` 判 >60% ⇒ 成個屏）。

### 4.2 分級判據（NaviUI.cpp:3689–3693；DBC 官方列舉，raw76 直通）
```cpp
ap_attention_need = (apHandsOnCode 3..4) || (apMainState 3..5)   // REQD_VISUAL / CHIME_1 → 扶手請求
ap_quit_soon      = (apHandsOnCode >=5)  || (apStateCode == 8) || (apMainState == 6)  // CHIME_2/REQD_SLOWING/ABORTING
ap_take_over      = (apStateCode == 14)  || (apMainState == 7)   // FAULT → 立即接管
```
（car.apHandsOnCode = `DAS_autopilotHandsOnState`，car.apStateCode = `DAS_autopilotState`。）

### 4.3 顏色／粗細／節奏（NaviUI.cpp:3967–3989）
| 級 | 色 | 半週期 | 環寬 |
|---|---|---|---|
| 接管 `ap_take_over` | 紅 `255,30,56` | **250 ms 閃** | 14 px |
| 即退出 `ap_quit_soon` | 琥珀 `255,149,0` | **400 ms 閃** | 12 px |
| 扶手 `ap_attention_need`（你見到嘅「閃藍」） | 藍 `0x00A8FF` | **500 ms 閃** | 12 px |
| ACC（apSteeringState==1） | 灰 `0x4F4F4F` | 常亮 | 7 px |
| AP 啟用 | 藍 `0x00A8FF` | 常亮 | 8 px |

```cpp
navi_set_arc_color(s_arc_ap, ap_col);                    // 寫色前有變更偵測
if (ring_width != s_ap_ring_w) { ... set_style_arc_width }  // 寫寬前有變更偵測
ring_on = (apDisplayGate || apSteeringState==1 || ap_quit_soon || ap_take_over) && gear=='D';
if (ring_on && flash_period) ring_on = ((now / flash_period) % 2) == 0;  // 亮相位先可見
apply_indicator(s_arc_ap, ring_on);
```
- ⚠ 250/400/500 ms 節奏係**自創**（觸發條件有 DBC 根據，節奏待實車同原廠比對）。
- 閃動唔係逐幀 opa 動畫：`apply_indicator`（NaviUI.cpp:3893–3931）行車階段只喺
  HIDDEN 旗標翻轉＋arc_opa COVER↔TRANSP **各寫一次** ⇒ 250 ms 級 = **每秒 4 次整屏失效**（紅線註解 :3961–3963）。

### 4.4 apply_indicator 路徑（§130 起得返一條）
- ① ~~自檢/開機淡入：arc_opa ±20/幀漸變~~ —— **§130 已刪**（用家撤回「開機全部外框亮幾秒」
  呢條要求，連 `HUD_DEBUG_UI` 都唔再跑假訊號自檢）。
- ② 行車階段：**即時切換**——show 走 `navi_show`（有變更偵測），hide 行 `set_style_arc_opa(TRANSP)` 一次 + `add_flag(HIDDEN)` 一次。
  舊版呢度係 12 幀漸變 ×「開一次門 6 條弧 12 個物件」⇒ 連續 ~1.8 s 全幀卡頓（已修，註解 :3885–3892）。

---

## 5. 交通燈圓（D 檔專屬）— 完整顯示邏輯

### 5.1 物件（NaviUI.cpp:2240–2248）
```
s_traffic_light_circle = lv_obj_create(lv_scr_act())   // 100×100 初始
radius=CIRCLE、border 0、bg #FF1E1E 系(255,30,30)、bg_opa=OPA_50、lv_obj_center、初始 HIDDEN
z 序：s_pedal_layer 之後 ⇒ 功率漸變之上；唔在 外框警示層（R 層，§101④）
```

### 5.2 顯示閘（:3494）
```cpp
tl_valid = gear=='D' && speed<=25 && trafficLightDistance<254 && trafficLightState∈{1,2}
```
（254/255 = SNA 哨兵值；高速唔顯示。）

### 5.3 距離→尺寸映射（:3534–3545）
- `speed==0` 或 `dist<=0` ⇒ **419 px**（90% 屏，直接最大）
- `dist>=100` ⇒ 100 px
- 否則線性：`size = 100 + 319·(100−dist)/100`

### 5.4 §94⑧ 平滑跟隨器（:3506–3579）
- 數據源係**整數公尺** ⇒ 舊版直接换算 = 每跨 1 m 跳 ~3.2 px（「一格一格咁變大，感覺好卡」）。
- 跟隨器：限速 `TL_GROW_PX_PER_S = 150 px/s`（100→419 約 2.1 s），每幀步進 `≤150·dt`，構造上唔會衝過頭。
- 進場（`s_tl_size_cur<=0`）**直接對齊目標**，唔好慢慢爬。
- **最短寫入間隔 60 ms**（:3621）：`shown_size != last && now-apply >= 60ms` 先 `lv_obj_set_size`。
  註解原文（:3560–3562）：*「full_refresh=1 之下任何失效都係一次全屏推送，舊版跳級同樣推全屏；
  差別只係分攤到幾多幀」* ⇒ 60 ms 閘係為「平滑唔好反手多開渲染窗口」（150 px/s ÷ 16 fps ≈ 2.4 px/幀，
  60 ms 窗口 ≈ 每次寫 9 px，肉眼仍連續）。

### 5.5 紅→綠雙閃（:3513–3516, 3552–3598, 3604–3616）
- 邊沿偵測：`state 1→2` ⇒ `flash_count=2`，起點記 `flash_start_ms`。
- 節奏：`TL_FLASH_PERIOD_MS=600`（300 亮＋300 暗）×2 下 = **1,200 ms**；第一下**黃 `255,220,0`**、第二下**綠 `TL_COL_GREEN = (22,184,58)`**（§121 由 (30,255,80)×0.72）。
- opa：閃亮拍 `OPA_90`／暗拍 `OPA_30`（紅燈常態 `OPA_60`／暗 `OPA_20`）。
- **§118 尺寸凍結**：`tl_flash_active`（1,200 ms 窗口）內跟隨器**唔步進**（:3568），
  只容許顏色/opa 寫入 ⇒ 成個圈同時閃（舊版閃爍期間正加速收細 ⇒「边缘逐幀郁＋opa 閃」視覺錯位）。
- 閃完跟隨器狀態唔清，自然續接收細。

### 5.6 寫入節律（成本視角）
所有三條寫入都 write-only-on-change：
| 寫入 | 觸發頻率（最壞） | 失效面積（rounder 後） |
|---|---|---|
| `set_size` | ~16.7 次/s（60 ms 閘；跟隨中） | 舊框∪新框 ⇒ 全寬 × h 帶（h = 最大 419＋對齊餘量） |
| `bg_color` | 燈號/閃爍邊沿（雙閃窗口 3.3 次/s） | 全框 |
| `bg_opa` | 同上 | 全框 |

即：一台 70→0 m 減速接近嘅交通燈，可以**連續 ~2 s 每秒開 16 次全寬 419 行渲染幀**；
加埋期間嘅速度數字更新、AP 狀態、油門漸變 ⇒ 渲染任務成日排唔切。

---

## 6. 量測口（分析請用呢啲數，唔好憑感覺）

### 6.1 `[FLUSH_STAT]`（main.cpp:918/927，1 Hz 讀完清零）
```
n=        真推出去嘅筆數（合併模式＝幀數；唔係 flush_cb 呼叫數）
full=     push_px==466×466 嘅幀數（判據用面積）
px_sum/px_max   推送像素量
t_sum/t_max us  推送耗時
reg/regmax      本幀髒區數（reg/幀≈1 ⇒ 合併推送買唔到嘢；>1 先有撕裂窗口）
rows/all        逐行推送行數／「>60% 索性推全屏」幀數
src=bgN,showN,flashN,arcN   整屏失效歸因計數器（g_navi_fullinv，NaviUI.h:135–142）
```
- `bg`＝底色層套用；`show`＝navi_show 真清 HIDDEN 且物件滿屏；`flash`＝466×466 翻色（R 邊框/哨兵）；`arc`＝指示弧 arc_opa 變更（AP 環喺呢度）。
- ⚠ 兩條映像口徑：default/lean env **冇定義 `FLIGHTLOG_ENABLE`** ⇒ 呢行預設走 flash 環（USB 睇唔到）；
  mf env 有 `HUD_FLUSH_STAT_SERIAL`（預設跟 `HUD_MERGED_FLUSH`）鏡像落 Serial。
- 另有 `-DHUD_DRAW_STATS=1`：逐物件 `LV_EVENT_DRAW_MAIN` 累加 `clip_area` ⇒ 「呢啲畫素係邊個畫嘅」，同 px_sum 同源對帳。
- `[FREEZE]`：渲染迭代 >300 ms 印分段耗時＋`nh_prio/nh_core`；`[UI]` 行每秒帶 fps。

### 6.2 已知基線（§123 取證，r_stress 光毯場景）
ms/cb=32（quad 27）、fps 5.6–5.7、p=202–205、c=45 ⇒ **光毯場景下 AP/燈圈都未加，幀已食 60%+ 預算**。

---

## 7. 紅線（任何方案唔准撞，撞咗即否決）

1. **唔准為減延遲關閉 `full_refresh` 语义或 §99 一幀一筆構造**；partial 推送**只准全寬 Y-band**（§106g/h 治理規則，CO5300 partial-X 黑凹口已實證）。
2. 466×466（或接近全幅）物件**禁止逐幀動畫**——閃爍只能「相位反相先寫」，寫入一律 write-only-on-change。
3. AP 環同車燈弧嘅**230..233 專用道**（§116①）唔准返轉；指示弧提示唔准被遮（頂層紀律）。
4. 光毯 canvas 必須 `TRUE_COLOR_ALPHA`＋8×8 Bayer 有序抖動；唔准 chroma-key／pre-multiply 黑底（§117 血案）。
5. 屏底 bg_opa 必須 COVER（§99 前提②：TRANSP ⇒ 花屏）。
6. 車速 Tile 快路徑互斥、`FSD_ANGLE_DEADBAND_DEG=1.5°`、行車 16 ms tick 全部唔准郁。
7. 日誌口徑：唔准為睇數喺 default env 補 `-DFLIGHTLOG_ENABLE=1`（flash 寫入係卡屏嫌疑人，毁咗 A/B）。
8. 雙端同步紀律：改數要同時改 `tools/hud_web/lib/hud/sim/*.ts`＋`docs/effects-by-gear.md`＋`tools/hud_web/docs/naviui-spec-behavior.md`。

---

## 8. 請你（另一個 AI）分析嘅問題

1. **幀預算分解**：一幀「全寬 466×466」= 渲染 116 ms ＋抄檔 ~43 ms ＋推送 21.7–27 ms（尾 170 ms）。
   喺 AP 藍閃（每秒 2–4 次失效）＋交通燈跟隨（每秒 ≤16 次 419 行帶）疊加時，
   用 `reg`、`px_sum`、`src=arc,bg` 推一組 worst-case 每秒渲染像素量，同 240 MHz 雙核嘅像素填充率對帳——**邊一截先至係主犯：物件重畫（z 序全層掃描）、抄檔、定推送？**
2. **陰影抄檔值唔值**：§99 註解 ⑤ 已判「合併推送而家唔係省電招，係結構招」（抄檔 2×bytes 同推送同量級）。
   有冇第三条路：例如「只有全寬幀先抄檔」「陰影改 16-bit indexed」之類，而唔撞 §7 紅線 1/5？
3. **閃爍嘅感知延遲**：`((now/flash_period)%2)==0` 係 wall-clock 相位；幀期 143–300 ms 時實際反相時刻会被推後最多一幀 ⇒ 250 ms 節奏可變 250→~400 ms 抖動。應唔應該改「邊沿觸發＋補幀」定維持 wall-clock？代價點計？
4. **§99-B 槓桿**：真正嘅省電/提速方向已登記係「唔好弄污全幅物件」（光毯 canvas 收到實際幾何：y 恒全高、x 147..319 ⇒ 466→173/319）。
   AP 環 458×458 有冇同等嘅「收到實際筆畫帶」做法（局部自繪 box 代替全幅 lv_arc 物件，口徑參考 §120 告別彩框 72 片切片）？
5. **交通燈帶高度**：居中圓嘅髒區經 rounder 後係全寬×h。若將圓改成「只有筆畫／只有可見半徑」嘅自繪物件，或者同底色合併進同一幀（攒 band），實測上可唔可以將 419 行帶壓落 100 行級？

### 交付期望
- 用 §6 嘅欄位名講數（`src=arc4` 呢類），唔准憑空發明的計數。
- 每個建議附「撞唔撞 §7 邊條紅線」自查。
- 若要 A/B：本專案慣例係編譯期旗標＋default/lean/mf 三條 env 對照（`platformio.ini`），唔准改 LVGL 源碼。

---

## 9. 事實來源速查（符號名 > 行號）

| 事實 | 位置 |
|---|---|
| §99/§107 合併推送架構＋成本模型全文 | `src/main.cpp` 頂部註解塊（`HUD_MERGED_FLUSH` 定義前） |
| 全寬 rounder | `disp_rounder_fullwidth`（main.cpp） |
| HIDDEN 四格真值表＋navi_show | `src/NaviUI.cpp` 頭部註解＋`navi_show()` |
| 樣式寫入無變更偵測 | NaviUI.cpp 註解（引 lv_obj_style.c） |
| AP 判據/環/apply_indicator | `ap_attention_need`／`s_arc_ap` 段／`apply_indicator` lambda |
| 交通燈全部邏輯 | NaviUI.cpp「交通燈號誌背景圓」段＋`TL_GROW_PX_PER_S`／`TL_FLASH_PERIOD_MS`／`TL_COL_GREEN` |
| §97 節拍分檔＋成本模型一句 | main.cpp `HUD_TICK_DRIVE_MS` 段 |
| FLUSH_STAT 欄位語義 | main.cpp flush 統計段＋`NaviFullInvSrc`（NaviUI.h） |
| 實測基線 | README §123（`## 1s`）、§106/§99 各節證據表 |
