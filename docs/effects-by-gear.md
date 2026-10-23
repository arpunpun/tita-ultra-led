# TITA Ultra HUD — 目前所有已實現效果規格（按檔位）

> 俾其他 AI／協作者嘅**單一事实源**。所有數值直接抄自工作區代碼（commit `d6756fd` ＋未 commit 嘅 §115／§116 工作區 diff），唔係設計意向稿。
> ⚠ **註解會講大話，代碼先係真相**。本檔已剔除只喺註釋/README 出現、實際冇渲染路徑嘅效果（集中喺 §9「死碼清單」）。
> 行參照格式：`檔:行`，全部相對 repo 根目錄。

---

## 0. 30 秒系統背景

| 項目 | 值 | 來源 |
|---|---|---|
| MCU / 面板 | ESP32-S3（8MB flash, PSRAM）＋ **466×466 圓形 CO5300 QSPI AMOLED**，行距 466，col offset 6 / row offset 0 | `src/main.cpp:69-88` |
| GUI 框架 | **LVGL 8.3.11**，`LV_COLOR_DEPTH 16`（RGB565），`LV_DISP_DEF_REFR_PERIOD 16 ms` | `src/lv_conf.h:4,147` |
| 數據源 | Tesla 發射器 → raw76 二進位 envelope（`0xA5 0xA5 0x5A` + 76 byte），608 bit 手解码 | `src/TeslaSerial.h:21,409`、`src/Raw76Codec.cpp` |
| 渲染執行緒 | §115 起：`TaskDisplay` = **Core 1, prio 4**；`taskReadSerial` = Core 1, **prio 5**（壓過渲染，保證佇列餵食點）；NimBLE host = **Core 0**（prio 21，獨佔）⇒ BLE 活動唔再 preempt 渲染。`src/main.cpp` task 建立段 | `src/main.cpp:2576-2596` |
| 動畫機制 | **完全冇 `lv_anim`／`lv_timer`** —— 全部時間行為用 `millis()/lv_tick` 手動積分喺 `NaviUI::update()` 度做 | `src/NaviUI.cpp:183-186` |
| 外部燈帶 | Zengge IOTBT BLE 燈帶，140 LED，**唔分區** | `src/LedLink.cpp` |

### 0b. §124：本檔以下數值已由 `#define` 升做 **NVS 可調**（預設＝本檔數字）

> 點解要登記喺度：呢檔係「規格事實源」，而 §124 之後規格可以俾用家經 WiFi 熱點改 ⇒ 「本檔嘅數」由**恒定值**變成**出廠預設值**。
> 表只列映射，唔抄範圍／預設以外嘅嘢：**單一真相係 `src/HudConfig.cpp` 嘅 `kCfgFields[]`**（NVS namespace `hudcfg`，`ver=1`）。
> ⚠ 生效時機＝**開機**（環 LUT／遮蔽表喺 `NaviUI::init` 一次砌好）⇒ 網頁 save 即排 2 s 重啟；枱架可用 `~CFGSET=<key>=<值>` 逐項落板＋`~RST`，板印 `[CFG] src=…` 行做對帳。

| 本檔數值（預設） | cfg key（範圍） | 使用點 |
|---|---|---|
| 白天亮度 200／夜間下限 75／早上加亮 56／夜間窗 19..6 | `br_day`／`br_night`／`br_boost`／`night_from`、`night_to`（0..255、0..23） | `main.cpp` 亮度政策段（§91①／§93 判據冇改，只將常數換成 `hudCfg()`） |
| 熄屏四條門檻 8 s／180 s／120 s／45 s | `off_idle`／`off_nopkt`／`off_frozen`／`off_egress`（秒；helper 換 ms） | `main.cpp` 證據①–④ 閘 |
| 車況套用節流 50 ms | `telem_ms`（16..500） | `main.cpp` telem _apply |
| 光毯節拍 45／封頂 1200／舵角噪音閘 1.5° | `fsd_base`／`fsd_max`／`fsd_dead`（後者單位 0.1°，15＝1.5°） | `NaviUI.cpp` §108／§123 節拍段（§123「唔准調低 deadband」紅線改由範圍守：min 0 ⇒ 用家要自己負責） |
| 充電環寬 6／外緣 232／彗星帶 40°／掃一圈基準 3000 ms | `ring_w`（2..7）／`ring_r`（200..232）／`ring_tail`（5..180）／`ring_sweep`（500..20000） | `NaviUI.cpp` 環 LUT＋canvas 彗星帶（**同一個旋钮**同控軌跡＋筆畫帶 ⇒ 唔會兩套幾何） |
| SOC 分級 綠>50／紅≤20 | `soc_green`／`soc_red`（交叉校驗：紅必須低於綠，唔就紅退回 20 或 green−1） | `NaviUI.cpp` 環色＋充電 Hero |
| LED 燈帶效果 開 | `led_on`（0/1） | `main.cpp` 燈帶閘（config mode 期間另外硬閘熄，唔使改設定） |
| （新）config mode 觸發源／碼／長按秒數 | `trig_src`（0 右滾輪／1 右鍵／2 左鍵／3 危險燈）／`trig_code`（255＝任一非零）／`trig_hold`（1..30 s） | `HudPortal.cpp` `hudPortalTriggerTick()`＋圓屏 `hudConfigScreenTick()` QR＋PIN＋倒數 |

### 0.1 圖層 z-order（由底上頂，`NaviUI::init()` 建立次序）

```
lv_scr_act:
  1  s_bg_layer          466×466 circle  全屏底色（R 紅／N 灰）        :2008
  2  s_bg_car_img        465×262 neon car 底圖 @(0,90)（淨 P 檔 show）  :2022
  3  s_aeb_layer         466×466 紅漸變（喺所有文字之下＝背景變紅）    :2031
  4  s_pedal_layer       466×233 @BOTTOM_MID 功率漸變帶               :2050
  5  s_traffic_light_circle                                             :2067
  6  s_ap_warning_box    466×140 @TOP_MID（§115② 單盒垂直漸變）        :2084
  7  rim 元件原建立次序：s_r_border_flash :2143 → s_light_arc :2157 → s_brake_ring :2161
     → s_brake_light_arc :2174 → s_arc_ap :2186 → s_bsm_arc_l/r :2204 → s_bsm_band_l/r :2221
     → s_turn_l/r_box :2225
  8  s_drive_layer       466×466 容器：光毯 canvas／s_speed_box／P 面板／R 面板 :2249
  9  s_rim_layer         466×466 容器（:2266）—— 下面 10 全部 reparent 入面，
     ⇒ 永遠蓋喺光毯之上（§101⑥），提示弧贏過充電環（用家紅線）
 10  §116① rim[] reparent 陣列順序 = **由底到頂**（:2279-2285）：
         s_r_border_flash → s_arc_ap → s_light_arc → s_brake_ring → s_brake_light_arc
         → s_bsm_arc_l/r → s_bsm_band_l/r → s_turn_l/r_box
     ⇒ AP U 弧由「蓋住車燈／煞車」降到煞車環之下；配合 `s_arc_ap` 盒 464→**458**
       （外緣 r 229），屏緣 230..233 由車燈弧／煞車環獨佔 ⇒ 結構上唔會再俾 AP 遮。
 11  TPMS ×4 膠囊（:2300-2340）；溫度膠囊 ×2 ⇒ **§180 刪除**（建檔同更新段一齊走，見 §5.14）
 12  車門弧 ×6（最後建立 ⇒ screen 子物件之中最高 z，蓋住 rim_layer）  :2811-2826
lv_layer_top:
 13  s_heading_box（車頭三角 :2484）、s_sentry_flash（:2494）、s_gear_box（檔位徽章 :2770）
```

### 0.2 通用語義（好容易擭錯，先睺呢度）

* **角度**：0° = 3 點鐘，**+90° = 6 點鐘（正下方）**，180° = 9 點，270° = 12 點，值递增＝**順時針**。`NaviUI.h:41-49`
* **弧半徑**：LVGL `radius` = **墨跡外緣**，筆畫帶 = `[radius−width, radius]`。想黐屏邊 ⇒ radius 直接 233（屏半徑）。`NaviUI.h:13-21`
* **LV_OPA 展開**：`10=26 20=51 30=77 40=102 50=127 60=153 70=178 80=204 90=229 COVER=255 TRANSP=0`
* **推送治理紅線（§106h 實證）**：所有直接推送 **X 必須鎖 0..465 全寬**，只准裁 Y；partial-X ＋ 0x3C 分塊 ⇒ CO5300 column counter 行內折返 ⇒ 弧中間出現純黑凹口。`src/main.cpp:502-504,538-540`
* **用家紅線**：任何弧/畫素唔准出 466×466 屏外，出界 ⇒ 屏邊 1px 黑線。
* **寫入紀律**：所有 style 寫入係 read-compare-write（`navi_set_arc_color` / `navi_set_text_color` / `navi_label_set_text`，`NaviUI.cpp:56-141`）；全屏物件每次寫＝一次整屏重组。

### 0.3 §116 六項微調（本次改動，全部零性能成本）

| 項 | 改咗乜 | 源碼 |
|---|---|---|
| ① | `s_arc_ap` 盒 464→**458**（外緣 r 229）＋ rim[] z 序重排 ⇒ 車燈弧／煞車環永遠唔俾 AP 弧遮 | `NaviUI.cpp:2186`, `:2273-2285` |
| ② | 車頭朝向三角 `#FF3030` → **`#00E5FF` 科技冰藍**、`border_width=0`（§136 起再改 **`#FFDC00` 純黃**） | `NaviUI.cpp:571-578` |
| ③ | 檔位徽章切檔後頭 **2000 ms** 照舊彈出＋底框，之後 `bg_opa=TRANSP`／`border=0`／`@BOTTOM_MID(0,−14)`（退底、落 30 px 騰出光毯起手位） | `NaviUI.cpp:4805-4813` |
| ④a | `CHARGE STOPPED` 狀態行改 **`#FF9500` 琥珀**（進行中／完成照舊 `#00E676` 綠），經讀回比較閘門 | `NaviUI.cpp:4496-4506` |
| ④b | 未插槍（`!isChargingNow && chargeStatusCode==0`）⇒ 收起 **64×64 閃電圖標**，改用「數字＋%」（§121）嘅墨跡寬重新置中 | `NaviUI.cpp:4255-4262` |
| ④c | 溫度膠囊喺 **P 檔常駐**（泊車＋充電中都顯示），槽位 **@CENTER(∓40, +92) ⇒ y 312..337**（車身墨帶 304 之下、狀態行墨跡 346 之上嘅純黑真空帶——§139 兩行互換後 346 位係狀態行，槽位幾何一字冇改）；D／R 照舊頂槽 y 60..86 | `NaviUI.h:103-108`, `NaviUI.cpp:3537-3601` |
| ④d | D 檔 AP 頂帶 active 時**收溫度膠囊**（唔同警示帶搶上面空間）；AP 判據上移 hoist，唔讀物件旗標（會慢一幀） | `NaviUI.cpp:3479-3492`, `:3552-3554` |
| ⑤ | D 檔**靜態暗灰「km/h」單位錨**：`s_kmh_label` 由死物件改成 ms18 `#68707C` @CENTER(0,+112)，可見閘 `gear=='D' && s_fsd_opa==0`（§173 刪走 `!isHold`） | `NaviUI.cpp:2468-2478`, `:4685-4691` |
| ⑥ | TPMS 由 P/R/N 入 **D 檔首 5000 ms** 四角膠囊全Show（資料 valid 時），之後回復「淨故障先顯示」 | `NaviUI.cpp:3922-3934`, `:3969-3971` |

### 0.4 §117 實車五項回饋（本次改動；兩項係回退 §116）

| 項 | 改咗乜 | 源碼 |
|---|---|---|
| ①② | **光毯「撕裂」＋「背景唔係半透明」同一根因**：§108 漏洞 B 將 RGB pre-multiply 落純黑＋強制 alpha=255 ⇒ 連最淡底帶都係實色黑像素，blit 時完全唔透背景圖，邊界睇落似食穿路面（§99 已證「一幀一筆」構造上冇拼接撕裂，故撕裂唔係刷新層面）。`fsd_cv_px` 改返 **straight alpha** 儲存＋LVGL software blend，§107 8×8 抖動保留壓色階；段重疊混合改 straight src-over（outA = a + da·(1−a)，主機端數值測試：40+40→74、80 上疊 235→241） | `NaviUI.cpp:1500-1536` |
| ③ | 轉向弧**恢復跟硬件閃**（回退 §101⑤）：可見判據 `turnLevel != 0` → `car.isTurn*`（淨亮拍 ==2，同車身 100% 同相位）；琥珀→綠 400 ms 會話計時唔變 | `NaviUI.cpp:3851-3879` |
| ④ | **D 檔一律收起溫度膠囊**（回退 §116④d  AP 帶閘——D 檔恆收後佢已無意義）；P 常駐、R／N 頂槽唔變 | `NaviUI.cpp:3542-3556` |
| ⑤ | **檔位徽章恢復常駐外框**（回退 §116③）：刪「2 秒後退底＋落 y−14」塊，恆 bg_opa 80／border 1／@BOTTOM_MID(0,−44)；150 ms 彈出動畫保留 | `NaviUI.cpp:4792-4816` |
| ⑥ | **BSM L1 改回橙 `255,165,0`**（撤 §100 鮮黃 `255,230,0`）：弧 init／runtime 寫色、漸變帶 cb 三個點同步；L2／hazard 紅唔變 | `NaviUI.cpp:1260-1262,2199-2201,3825-3840` |
| ⑦ | **羅盤三角左右反轉修正**：實車「左變右右變左」⇒ raw76 `vehicleHeading` 係**逆時針**（90=西）；位置＋三角頂點角度一律取負（水平鏡像） | `NaviUI.cpp:593,652` |

### 0.5 §118–§122＋§124–§125＋§129–§130 交通燈閃爍凍結＋全元素一致性審計收尾＋告別動畫連續掃描＋綠燈減亮＋光毯 ±5° 閘退場 3 秒窗口＋BSM 弧加長＋溫度膠囊加長＋光毯髒矩形拆分／餘裕 ±3＋光毯降取樣 12／動態追趕插值

| 項 | 改咗乜 | 源碼 |
|---|---|---|
| §118 | **交通燈圈「成個圈同時閃」**：紅→綠 1200 ms 閃爍窗口內凍結 §94⑧ 尺寸跟隨器（唔步進、唔寫 set_size；舊版閃爍期照樣每 60 ms 縮尺寸，幾何縮細＋opa 閃重疊＝用家睇到「唔係同時閃」）。閃完續接連續收細、跟隨器狀態冇清。拍長抽 `TL_FLASH_PERIOD_MS=600` 單一常量（凍結窗=閃爍窗=×2）；新增注入場景 `traffic_light`（紅→綠起步同閃爍窗口重疊，5 s 一輪）；web sim `overlay.ts` 同步 | `NaviUI.cpp:3378-3418` |
| §119① | **R 檔速度 font 寫入補讀回閘**：`lv_obj_set_style_text_font` → `navi_set_text_font`（舊版倒車期間每幀 refresh_style＋layout dirty，係紅線①「寫只變更」最明確嘅破口；同段 letter_space 早有閘、唯 font 漏網） | `NaviUI.cpp:4590-4594` |
| §119② | **heading `move_foreground` 收做入 D 邊沿一次**（舊版 D 檔每幀改 child order；docs §5.13 一直宣稱邊沿制） | `NaviUI.cpp:4638-4644` |
| §119③ | **溫度膠囊補 `LV_DITHER_ORDERED`**：§107b 教過 dither 係 per-object style、默認 NONE——§114 新加嘅 72px 橫漸變當時漏設（現行四個套用點：aeb／pedal／ap 頂帶／膠囊） | `NaviUI.cpp:2380-2383` |
| §119④ | **heading 定位改經 `navi_set_pos`**（讀回 x/y 先寫；撤走繞過 helper 嘅裸 set_pos＋無條件 invalidate） | `NaviUI.cpp:654-658` |
| §119⑤ | **`s_arc_ap` 納入 `ring_band_arc_visible()`**：佢唔入 `s_band_box_pool`（直接 lv_arc_create）⇒「提示贏過充電環」紅線嘅漏網物件；458 框最寬檔帶 [215,229] 同充電環 [226,232] 重疊 226..229，行車期靠 gear 閘（AP=D／充電=P）結構性迴避，但佢唔入 pool ⇒ **冇逐像素遮蔽位可登記**（§130 起連開機假訊號自檢都冇咗，呢度唔再靠「boot 期唔食 gear 閘」做理據）。判據照 pool 口徑（HIDDEN＋MAIN arc_opa 兩個都食），culprit=-3 | `NaviUI.cpp:2142-2151` |
| §119⑥ | init/drift 收支：交通燈圈 init `(255,0,0)`→`(255,30,30)` 抄 runtime 紅；R 盒 init 「0.5」/「METERS」→「0」/「km/h」；`src/lv_conf.h` 抖動註釋刪 ERR_DIFF 殘留教學、改列 ORDERED 四點＋§108 禁令 | `NaviUI.cpp:2079,2753,2760`, `src/lv_conf.h:12-26` |
| §120v2 | **告別動畫 v2＝連續掃描**（用家：v1「24 段×15° 逐段啪」好卡 ⇒「吾用 24 段嘅方法～參考充電動畫」）：① 填滿邊緣由 `sweep_end=270°+el×360°/5000` 逐 tick 推進（16 ms ⇒ ~1.15°/幀），**5000 ms 填滿即熄屏**；24 段改 **72 片×5° 純色相分片**，每片加可變 `live_end`，每幺淨髒「頭片」細框、其餘零寫入；空切片早退（LVGL start==end＝整圈陷阱）。② `hudFarewellActive()` 加入 `anim_must_be_smooth` 16 ms 豁免（告別期 park_idle 恆真，唔加就 50 ms 檔每步 ~11°）。③ 圖片 1 秒 `img_opa` 16 級漸入保留。枱架：掃描段 `n=48–63/s`（v1 5–7）、`t_max` ≤4.8 ms。熄屏判定／一次性／取消語義一字冇改 | `main.cpp:334-372,1330-1560,2386-2396` |
| §121 | **交通燈綠燈減亮**（用家「綠燈嘅顏色暗少少」）：`(30,255,80)` → `(22,184,58)`＝`#16B83A`（一次性 ×0.72，§109② `PW_COL_*` 同款手法）；抽成 `TL_COL_GREEN` 常量，常態綠＋紅→綠閃爍第二下共用；web sim `overlay.ts` 同步 | `NaviUI.cpp:1043-1044,3590-3593` |
| §122 | **光毯退場 3 秒窗口（顯示閘照舊 ±5°）**（用家「±5 邊沿閃來閃去～消失要 delay 3 秒；3秒唔係5秒」；**修訂重申**：「3 秒內在 ±5 範圍內維持顯示～但不是停止，只是超過 3 秒沒有加大轉向角度就隱藏」）：① 顯示閘 `|舵角|>5`（曾改 ±3——實車「好卡」（±3–5 低舵角時段重繪頻率上升）＋「古怪」（±3 變成新閃爍界）⇒ **已改返 ±5**）；② `FSD_EXIT_HOLD_MS=3000`：唯一退場原因係舵角退回 ±5° 內（D 檔 ≤25、而家顯示緊）⇒ 俾 3 秒窗口，**窗口內光毯照跟實時舵角郁（唔凍幀唔凍色）**；③ 窗口內再跨出 ±5°（＝「加大轉向角度」）⇒ 取消倒數無縫續命；④ 3 秒完冇再跨過 ⇒ 即時隱藏；速度跨 25／轉檔離開 D ⇒ 即硬切唔拖；⑤ web sim `fsd.ts` 同步（`FSD_SHOW_DEADBAND_DEG=5`＋同款 pending 狀態機） | `NaviUI.cpp:4405-4431` |
| §124 | **BSM 弧加長（左右各端 +15°）**（用家「加長BSM顯示長度～因為會比方向燈擋住。左側右邊」）：BSM 同方向燈弧同半徑 233、同 r-band ⇒ 方向燈（L 145..215／R 325..395，w13）閃住時整段蓋住 BSM。改建立角：L `130..230`→`115..245`、R `310..410`→`295..425`（end>360 照舊 LVGL wrap）⇒ 方向燈閃住時每邊仍剩 ~30° 可見；框由 `arc_band_calc_box` 按最寬 32px 自算，runtime 寬度/顏色/顯隱邏輯一字冇改；web sim `rims.ts` 同步 | `NaviUI.cpp:2354-2361` |
| §125 | **溫度膠囊加長 72→88 px**（用家「溫度顯示加長」，AskUserQuestion 揀「每粒膠囊變闊」）：`TEMP_PILL_W` 72→88、新增 `TEMP_PILL_X_OFF` 48（舊 ∓40 寫死喺 init＋runtime 兩處）⇒ 中心距 96 保持中縫 8 px，左粒 141..229／右粒 237..325；圖標（fan 20／sun 18）＋「22°C」（ms16 ~37 px）之間縫 ~4→~20 px。副作用：頂槽左／右緣開始壓 FL/FR 胎壓膠囊角 ~18 px，但 y 只重疊 81..85 五行圓角外緣。槽位 y／色帶／write-only-on-change 語義冇改；web sim `drive.ts` 同步 | `NaviUI.h:105-110`, `NaviUI.cpp:2517-2560,3736-3742` |
| §129 | **光毯髒矩形拆分＋餘裕 6→3**（用家直令，針對 blit 瓶頸 `bbpx 136–205 kpx`）：① `navi_invalidate_fsd_carpet` 唔再將 `s_fsd_dirty_prev ∪ s_fsd_geom_bb` 合併成一條大聯集提交，改**分兩次 `lv_obj_invalidate_area`**（prev 一條＋curr 一條，各自 clamp），等 LVGL 管理兩塊細髒區——掃舵時中間空白帶唔再俾 alpha blit；② `updateFsdGeometry` 幾何外扩 **±6 px→±3 px**（容 8×8 dither＋圓端帽；箭嘴 w6 之半＝3 恰閉合）。紅線照守：canvas 內部 memset 清零**照舊食 prev ∪ curr**（拆嘅只係提交面積）；圖元繪製／alpha 混合／標尺箭嘴一字冇改；`full_refresh=1` 唔動。web sim 冇 blit 層唔使同步。**A/B 實測（2026-10-13 同枱架清場四輪，baseline dd49639 vs §129）**：gap 142–158 ms／fps 0.5–1.5／ms/cb 13–17 **兩邊完全等價**、冇回歸；bbpx 只微降（~125–148→~122–147）。判詞：本環境瓶頸唔係聯集提交——兩條帶本身跨 y 0..465（全高）＋ `HUD_MERGED_FLUSH` 將任何髒區合併成同一條全寬 push ⇒ 拆聯集喺結構上換唔到 fps（「空白區 blit」假設被推翻；舊捕 3.8–6.9 fps 係污染數）。改動保留（較窄餘裕＝零成本、無視覺風險），但真正嘅槓桿返去做 canvas 內 quad 段（ms/cb 內 ~2/3）或 push 寬度結構 | `NaviUI.cpp:1592,1940-1975` |
| §130 | **光毯降取樣 20→12＋動態追趕插值**（用家直令，承接 §129 判詞：瓶頸係全寬 push，canvas 內唯一有份嘅係底帶 quad）：① `FSD_SAMPLES` 20→**12** ⇒ 12 個梯形（每段弧長 1/12，55° 滿舵段距 ~4.6° 視覺仍連貫），削 ~4 ms/幀；**標尺硬編碼索引 `{3,7,11,15,18}` 係 20 樣手挑位、12 下出界** ⇒ 改自適應公式 `idx = 3 + k·(SAMPLES−1−3)/4`（D {3,5,7,9,11}／R 倒轉，同渲染端比例式同源）；箭嘴回溯／opa 渐变／渲染端標尺索引本来已食 `FSD_SAMPLES` 表達式 ⇒ 自適應；② 插值改「死區 1.5°（噪音閘照守）／`|Δ|≤6°` 一步 snap／`>6°` `step=max(5°, 0.65|Δ|)` 高增益追趕」——1–1.5 fps 下舊 0.6/0.8 增益 40–60° 急舵要 2–3 幀 ≈1.5–3 s＝大階梯來源，新口徑 60° 3 幀收、下限 5° 每步睇到郁；③ 紅線照守：唔碰 blit/push 結構、標尺／箭嘴圖元全留。web sim `fsd.ts` 三處同步（SAMPLES／CROSS_IDX 公式／step）；`tsc --noEmit` clean。**枱架實測（2026-10-13 清場兩輪 vs §129 基線）**：零 crash、零回歸（ms/cb 14、gap 142–156 ms、bbpx 131–146 兩邊等價），但 **quad 9–10 ms 冇落（預測嘅 ~4 ms 無實現）**——判詞：`fsd_cv_poly_wo` 成本綁總面積唔綁段數（12 段每段 bbox 變大，fill 總量不變），降取樣慳唔到 canvas 時間；本批真正嘅行為改變係插值追趕（60° 3 幀收＋5° 步長下限），流暢度屬**用家對眼验收**項目 | `NaviUI.cpp:676-682,1509-1521,4560-4573` |

---

### 0.6 §180 P 檔兩層＋射頻讓路（本次改動；用家「不要問我，按你推薦去做」⇒ 四條拍板全部我自己落，下面逐條登記）

| 項 | 內容 | 來源 |
|---|---|---|
| ① | **P 檔由三層降兩層**（用家「P檔取消時間顯示／取消温度顯示／取消中間的電量顯示」）：刪除時鐘（頂帶 `CHG_Y_CLOCK`）、中央電量 hero（`CHG_Y_SOC`＋uni_80 數字＋64 閃電＋「%」）、溫度膠囊（**全檔位**，含建立段＋更新段＋`TEMP_PILL_*` 五粒常數＋`s_temp_*` 閂）；頂帶得返功率副行「⚡ NNN kW」，底帶續航＋剩餘時間一字冇改 | `NaviUI.cpp:216-217, 2996, 3297, 3332, 4293, 5328, 5637`、`NaviUI.h:106-121` |
| ② | **拍板 1：電量語意由邊個承託 ⇒ 保留 §106 充電環做唯一載體**（唔再補數字）。理由：環帶＋`chg_limit` 刻記已經係「度幾多／限幾多」嘅雙可視通道，補返數字就係把 §180 刪走嘅嘢搬返嚟；`car.batteryLevel` 照解碼、照落 `[Tesla]` 取證行，只係冇渲染消費者 | `NaviUI.h:102-105`、§2.1 |
| ③ | **拍板 2：`CHG_Y_POWER` 84 唔重新排版**（唔把功率副行搬上時鐘嗰格）。理由：84..108 條位係 §106 環帶＋頂帶互唔遮嘅實測結果，搬一格就要重做整條遮蔽論證；留空頂帶第 1 行零成本 | `NaviUI.h:119` |
| ④ | **拍板 3：溫度全檔位刪除**（唔係淨 P 檔）——用家句無限定語境；連 `HUD_PILL_SLOT_MS`／`hudAnimPillY()` 一齊退場（唯一消費者就係膠囊），滑動白名單縮到「檔位徽章縮放」一處 | `NaviUI.cpp:1047-1050` |
| ⑤ | **拍板 4：圖標／字形 `.c` 檔留倉**（`lv_ic_fan`／`lv_ic_sun`／`lv_icon_lightning_64`／`lv_font_uni_80` 只刪 `#include`）⇒ 由 `--gc-sections` 決定唔上出貨映像；刪檔會動到 `tools/` 對帳面，收益只係 repo 整潔，本批唔做。**合併後跟手**：`lv_font_uni_105.h`（§173 HOLD 退場）＋`lv_font_uni_80.h`（本批 hero／時鐘退場）兩粒 include 一齊拆 ⇒ 全倉渲染層零消費者 | `NaviUI.cpp:16-21` |
| ⑥ | **射頻讓路（用家「P→D 有時卡 20 秒，會唔係 P 檔藍牙掃描」）⇒ 根因確認係燈帶 10 s 掃描窗＋重連引擎 EALREADY 空轉，唔係雷達**。改動五檔齊落，完整根因鏈／三層閘／實數見 **§7.2** | `TeslaSerial.cpp:102-111, 695, 860-895, 951-1019`、`LedLink.cpp:217-224, 240-243, 274-277, 531-556, 587-590, 622-625, 765-773`、`main.cpp:1451-1455` |
| ⑦ | **新增兩條取證行**：`[RADIO]`（1 Hz，判「呢輪有冇真攞到掃描窗」）＋`[GEARLAG]`（檔位邊沿，判「延遲落喺射頻定渲染」）。⚠ `[LED]` 狀態行**格式一字冇改**：`tools/hud_simulator.py` 嘅 `LED_SNAPSHOT_RE` 逐欄正則（錨 `$`）食緊佢，工具註解亦明講「錨點用函數名、唔寫行號」⇒ 呢度照同一口徑 | `TeslaSerial.cpp:963-971, 995`、`main.cpp:2472-2498`、§8 |
| ⑧ | **未收口（唔准當已收口）**：(a) **未燒未枱架** ⇒ §7.2 嗰條根因鏈係代碼＋庫源碼實證，板上 `gap=` 實數要重燒先攞到；(b) `tools/hud_web` TS 鏡像仲食舊三層同 `CHG_Y_CLOCK/SOC=44/92`、`drive.ts` 仲畫緊溫度膠囊 ⇒ **未跟本批**；(c) `tools/charge_field_host.sh` 本 shell 冇 `clang++`／`g++` ⇒ 呢條 host 閘**本批未跑**（唔當通過）；(d) 3 s／60 s 兩粒時序數字未同實車對帳 | — |
| ⑨ | **合併帳（rebase 到 `origin/master`，上游十格 §172–§179 全部先於本批落地）**：本批原本寫喺 `fafb6b0` 之上，標籤 §171／§172 已被隔籬 session 用咗（§171＝退充電向心場核心呼吸環、§172＝姿態環 AeroGyro 取代賽博粒子流）⇒ 全部改號 **§180／§181**，代碼註解、本檔同兩條工具文案一齊跟手，並**逐行辨來源**（腳本只改「上游檔入面冇呢一行」嘅段落，上游自己嘅 §171／§172 引用一律原樣保留，40 格 KEEP 全部核過）。四檔語義衝突逐條合併：① `TeslaSerial.cpp`——上游 §178 熄屏退避（`TESLA_SCAN_GAP_MS()`／`TESLA_BACKOFF_RESET()`）同本批「唔食戳」共存，**起掃入口嗰道節流由寫死 2000 改食 `TESLA_SCAN_GAP_MS()`**（上游註解已釘「只改一邊＝第二份真相」，合併後退避先至真係有效）；② `BleGalaxyRadar.cpp`／`TeslaSerial.{h,cpp}`——上游 §173 收嘅係「離開 P 嗰一刻嘅**觀察窗尾**」（`releaseObservedScanWindow()`），本批收嘅係「燈帶成個 10 s 窗＋重連 EALREADY 空轉」，**兩條唔同賬**，合併後 P→D 交棒有三重保險；③ `NaviUI.cpp` include 段——兩邊各刪一粒字形（本批 `uni_80`／上游 `uni_105`）⇒ 兩粒一齊拆；④ `LedLink.cpp` `~LED`——上游加 `ring=`／`gap=` 簿記、本批加「格式唔准改」警告 ⇒ 兩段都留，`[LED]` 欄序一字冇郁 | `TeslaSerial.cpp:974-980`、`BleGalaxyRadar.cpp:810-818`、`NaviUI.cpp:16-18`、`LedLink.cpp:810-813` |
| ⑩ | **合併後完整性核對（全部 byte-level 實測，唔係「應該冇事」）**：① 全倉 `src/`＋`tools/`＋`docs/`＋`platformio.ini` 掃 `^<<<<<<<`／`^>>>>>>>`／`^=======$` ⇒ **0 檔有殘留衝突標記**；② 兩粒字形 `lv_font_uni_80`／`lv_font_uni_105` 喺 `src/` 得返 `NaviUI.cpp:16-17` 兩行註解 ⇒ 渲染層零消費者（`.c` 檔照留倉，靠 `--gc-sections`，見 ⑤）；③ 刪走嘅符號回潮計數＝`TEMP_PILL_*`／`s_temp_pill_in`／`s_last_burst_ms`／`HUD_PILL_SLOT_MS` **全部 0**，`CHG_Y_CLOCK`／`CHG_Y_SOC`／`hudAnimPillY` 得返三行註解；④ 上游 §173 條 `releaseObservedScanWindow()` 喺 `BleGalaxyRadar.cpp:810-818`＋`TeslaSerial.cpp:1061`＋`TeslaSerial.h` 三邊接線照在，本批冇覆寫；⑤ `BG_BURST_PERIOD_MS` C 側零消費者但 `tools/inject_scenarios.py:985,1116` 照讀 ⇒ 依「工具刮 src 符號」條規留倉；⑥ `[LED]` 欄序一字冇郁（V1 嗰格 `LED_SNAPSHOT_RE` 對帳實綠 `keys=[] ev=[1,1,1]`）；⑦ 四條 env 全部 SUCCESS ＋ 三條 selfcheck 真 rc（見 §7.2 末段） | 本節各格 ＋ §7.2 |

---

### 0.7 §181 P 檔「紅色發射框」＝脈衝衝擊波，自動排程停運（本次改動）

| 項 | 內容 | 來源 |
|---|---|---|
| ① | 用家「P 檔掃描的紅色發射框取消」。判邊粒：**P 檔全場唯一紅色載體**就係 §157／§168 嗰條血紅脈衝環（`BG_LUT_BURST` 六級 `0xF800→0x1800`，波前由 r=65 推到 r=225）；波前到 r≈225 時貼住圓幕邊 ⇒ 目視形態正正係「一個紅色框由中心發射出去」。其余 P 檔色全部核過冇紅：掃描扇青系 `BG_LUT_SWEEP`／分帶環 `0x0A84`／五個品牌 LUT／DC `0x05FF`／AC `0x017F`／限速刻記 `0xE0FAFA` | `BleGalaxyRadar.cpp:42-45, 58-66`、`NaviUI.h:127-131` |
| ② | 改法：**只停扣扳機，唔郁幾何亦唔郁簿記**——刪走 `due` 自動分支＋`s_last_burst_ms` 成粒狀態，`~BLE=burst` 手動入口照留。半徑推進、self-erase 憑證（`s_pb_*`）、`[BG] burst=/r=` 兩欄、激發耦合、脈衝期間推送提速（`BG_PUSH_MIN_MS+17`）全部一字冇改 | `BleGalaxyRadar.cpp:438-454, 708-714, 785` |
| ③ | 點解唔連手動一齊刪：`~BLE=burst` 係 §168 枱架劇本 `radar_demo` 第 ② 格唯一「掃描場同脈衝同台」「粒子永遠壓喺扇上」嘅入口，連劇本一齊拆就係自殘取證面（`tools/inject_scenarios.py` 嘅 `_s168_radar_demo_seq()` 照跑） | `inject_scenarios.py:1059-1120`、`BleGalaxyRadar.h:289-291` |
| ④ | `BG_BURST_PERIOD_MS` 由今 **C 側零消費者但唔准删**：`tools/inject_scenarios.py:985,1116`（`_bg_consts_168()` 現讀呢粒常數）砌劇本預期值（「工具刮 src 符號」條規，口徑同 §115 素材留倉）；兩條工具文案已跟新口徑改口（V2 判讀表／inject `radar_demo` 預期行），唔留第二份真相 | `BleGalaxyRadar.h:164-167` |
| ⑤ | 實數（唔接 pipe 攞真 rc）。**合併後重砌**（見 §7.2 張表）：`-blegalaxy` SUCCESS RAM **149,736**／Flash **2,388,361**；`-charge` SUCCESS RAM **151,268**／Flash **2,397,005**；出貨 `esp32-s3-devkitc-1` 因 `HUD_BLEGALAXY=0` 構造上食唔到本節 ⇒ 照重砌核過 RAM **145,728**／Flash **2,376,801**，同 §180 完成態**逐字一樣**（零增量證據，唔係推論）。合併前嗰輪量嘅淨項（`-blegalaxy` −64 B／`-charge` −56 B Flash、RAM 一字冇差）基準隔住上游 §172／§173 兩輪字形改動 ⇒ **只留口徑、唔當合併後淨項** | §7.2、沙箱重砌日誌（一次性取證、未入倉） |
| ⑥ | ⚠ **上一輪自己踩咗管線 rc 地雷，呢度糾正**：§180 報「`hud_simulator_v2 --selfcheck` rc=0」嗰次係接住 `tail`，攞到嘅係 `tail` 嘅 rc ⇒ **該聲無效**。本輪唔接 pipe 重量：**rc=1**，唯一紅格＝「SIGTERM 唔理嘅子工都要收口」（佢 spawn `/bin/sh -c "trap '' TERM; sleep 10"`，Windows 冇呢條路）；再用 `git checkout-index -a --prefix` 起**嚴格 HEAD 樹沙箱**（HEAD 版工具＋HEAD 版 src）跑同一條 selfcheck ⇒ 攞到**逐字一樣**嘅 `done=True rc=-1 alive=True`，其餘每格照綠 ⇒ 呢格係**環境性既有失效**，唔係 §180／§181 造成。`tools/hud_simulator.py`（V1）＋`tools/inject_scenarios.py` 兩條係唔接 pipe 實測 **rc=0** | `hud_simulator_v2.py:2537-2560` |
| ⑦ | ⚠ **未收口**：(a) 未燒未枱架 ⇒ 「紅色發射框＝脈衝環」係由「P 檔唯一紅色載體」反推，實車目視待用家確認；若佢其實指緊低電量（SOC ≤20）嗰圈**紅色充電環**，正解係翻 `CHARGE_RING_SOC_RED_ABOVE` 分級（`NaviUI.cpp:296-300`）而唔係本節；(b) 手動 `~BLE=burst` 有冇一齊取消未拍板——要取消就係連 §168 劇本第 ② 格一齊收；(c) 呢部機冇 host `clang++`／`g++` ⇒ `tools/charge_field_host.sh` **本批都跑唔到**（唔當通過）；(d) `pio` 唔喺 Git-Bash PATH，取證要用 `~/.platformio/penv/Scripts/pio.exe` | — |

---

### 0.8 §182 光毯斜邊抗鋸齒（段數加密＋Q8 掃描線＋邊線羽化；未燒未枱架）

| 項 | 內容 | 來源 |
|---|---|---|
| ① | 用家直令「消除 FSD 光毯斜邊同彎道折角嘅鋸齒感」。病因有**兩條、互相獨立**：**(a) 幾何折角**——光毯由 `FSD_SAMPLES` 段凸梯形拼接，邊界喺頂點處有硬折角，折角幅度 = `halfW·Δθ`，Δθ = K/N ⇒ 滿舵 55°/12 = 4.58°、外緣甩 `80·sin4.58° ≈ 6.4 px`（肉眼即「多邊形折角」）；**(b) 光柵鋸齒**——舊路徑有**兩層整數量化**（頂點喺 `updateFsdGeometry` 先 `roundf` 落整格、掃描線跨欄再 ceil/floor 一次）⇒ 3 px 霓虹邊線嘅斜邊逐格 1 px 階梯 | `NaviUI.cpp:802-814,1810-1830,2142-2146` |
| ② | **修法 1：`FSD_SAMPLES` 12→24**（折角 6.4→3.2 px）。呢度屬**幾何**彈藥、唔係性能彈藥：§130 已實證底帶成本綁總 fill 面積唔綁段數（quad 9–10 ms 冇落），呢條結論本批一字冇改。連帶兩格魔法常數做**常量歸一**（語義由「第 3 格」正名做「弧長 25%」）：標尺起點 `FSD_X_IDX_FIRST = FSD_SAMPLES/4`（24 樣下 D={6,10,14,18,23}，物理位置同舊 {3,5,7,9,11} 逐格對齊）、箭嘴回溯下限 `FSD_ARROW_MIN_IDX = FSD_SAMPLES/4` ⇒ 段數再加密都唔會把標尺推向車尾屏緣切點／箭嘴滑到近端 | `NaviUI.cpp:814,1838-1848,1874-1878` |
| ③ | **修法 2：Q8（1/256 px）掃描線**。新常數陣 `s_fsd_edge_q8[2][FSD_SAMPLES+1][2]`（左／右帶緣，+400 B .bss）同 `fsd_cv_span()`（全整數交會，溢出帳已計：乘積 ≤3.06e7，int32 夠、唔使 int64）。跨欄規則**一字冇改**（像素中心 y+0.5 半開）⇒ 底帶／標尺／箭嘴揀到嘅像素集合同舊口徑一致；`fsd_cv_poly`／`fsd_cv_poly_wo`／`fsd_cv_line` 三粒全部由 `fsd_cv_poly_q8`／`fsd_cv_band_q8`／`fsd_cv_line_q8` 取代（**改名唔改語義**，舊檔名已無消費者）。整數 `s_fsd_pts_c/l/r[]` **照留照填**：標尺端點、箭嘴錨點、`s_fsd_geom_bb` 全部仲食佢哋 | `NaviUI.cpp:826-833,2147-2290` |
| ④ | **修法 3：邊線 2 px 預乘實色羽化**（用家指定「主色 → 60% → 25% → 黑」）。只加喺**兩條 3 px 霓虹邊線**（opa 235，眼睛真正食住嘅載體）；底帶 opa 80/110、且永遠畀邊線蓋住，唔加羽化 ⇒ 留返一條「圖元口徑冇郁」嘅對帳線。規則：`pen`＝幾何邊界越過「跨欄最外一格像素中心」幾多，`pen ≥ 2/3` 落 60%＋25% 兩格、`≥ 1/3` 落 25% 一格 ⇒ 帶體寬度跟亞像素連續變化，唔係固定厚度假邊框。標尺／箭嘴以 `f60=f25=nullptr` 呼叫（`fsd_q8_of()` 只換形、唔換口徑） | `NaviUI.cpp:2186-2216,2361-2383,2396-2422` |
| ⑤ | ⚠ **直寫模組咬合契約（本次最要命嘅一條）**：`BleGalaxyRadar.cpp:521`／`ChargeEnergyField.cpp:243` 全部係（⚠ §184：呢條契約当年有**三粒**直寫模組，第三粒 `AeroGyro.cpp:136` 已連檔拆走 ⇒ 現行得返兩粒，契約本身一字冇改） `if (*px == 0) *px = col;`，而複寫次序（`main.cpp:1071-1094`）係 **LVGL 先複寫、直寫模組後落筆** ⇒ 羽化任何一格只要喺 draw buffer 量化返 `0x0000`，光毯斜邊就會俾底層粒子啃走一格。故 `fsd_feather_lut()` 出**預乘 RGB565 實色**、`fsd_cv_px_solid()` 以 **alpha=255** 直寫（唔讀 dst、唔靠全屏 RMW），全零時把最強通道 LSB 抬返 1。⚠ 取捨要登記：呢 2 px 外環係**實色遮罩**而唔係真透射——背景亮時佢睇落係「暗一圈」而唔係「半透明」，屬用家明文指定嘅口徑（換取嘅係唔撞 §7 紅線＋直寫閘穩定性） | `NaviUI.cpp:2109-2140`、`docs/fsd-carpet-tech-brief.md` §4.3 |
| ⑥ | **髒矩形連帳**：`FSD_BB_PAD` 3→**5**（§129 嘅 3 ＋ 羽化 taps 2）。呢 2 px **必須**落進局部清零／弄污區，否則 ①LVGL 唔會 blit 佢哋（睇落邊線收邊唔齊）②canvas 裡嘅舊 taps 唔會被局部清零 ⇒ 正正係 §140b「清咗書記、冇清畫布」嗰類殘影；同時佢係底帶直寫快路 `fsd_cv_band_q8` 結構前提②「像素覆蓋 ⊂ 頂點矩形 ⊂ clear 區」嘅唯一新增量（前提被改就要廢快路）。`fsd_bbox_sim` 實測 A/B（12/pad3 → 24/pad5）：最壞幀 **147,256 → 148,188 px（67.8% → 68.2% 全屏）**，即 **+932 px／+0.6%**；而 24/pad3 同 12/pad3 **逐字相同** ⇒ 增量 100% 來自 PAD、段數加密對 blit 面積零成本 | `NaviUI.cpp:834-837,1923-1939,2432-2440`、`tools/fsd_bbox_sim.py` |
| ⑦ | 幀時影響（**估算、未量**）：底帶 +0 ms（成本綁面積，§130 已證）／邊線呼叫 24→48 條自帶 `sqrtf` ＋每段重建一對羽化 LUT（2×64 格）≈ +0.2~0.5 ms／Q8 交會 ≈ +0.05~0.1 ms／羽化像素 ≈ +0.05~0.1 ms／混色路徑 ≈ +0.1~0.4 ms ⇒ 淨 **＋0.5~1.5 ms／典型、最壞 ~3 ms**，只作用喺「光柵化呢一步」，唔改 push 結構。⚠ 收數一定要睇 `[FSD86] edge=`／`clip=`／`bbpx` 同 `[UI] p=`，唔准用呢個估算當實測 | `NaviUI.cpp:2361-2366` |
| ⑧ | 體積（`pio run -e esp32-s3-devkitc-1` 實跑 **SUCCESS**）：RAM **146,280 B／44.6%**、Flash **2,377,605 B／64.8%**；同 §180＋§181 合併態基線（145,728／2,376,801）對帳 ⇒ 淨 **+552 B DRAM**（Q8 陣 400 B .bss ＋對齊）／**+804 B Flash**。工具鏈：`fsd_bbox_sim` 跑通、V1 selfcheck rc=0（**27** 格）、V2 rc=0（**115** 格）、inject rc=0（scenarios=49／states=5034／silent_ticks=657／fields_known=**128**，三個數同 §179 逐字一致）、`npx tsc --noEmit` clean。⚠ V1/V2 計數由 24／112 變 27／115 唔係本批造成：本倉工作樹嘅 `tools/hud_simulator.py` 帶住**另一粒 session 未收口**嘅 3 條新閘（§7 常量歸一嗰批已登記呢格構造性出入）；本批冇郁過任何工具檔嘅閘度。⚠ **環境帳**：本倉 `/opt/homebrew/bin/python3` 已漂到 3.15（冇 `_tkinter`）⇒ 三套 selfcheck 要用 `/opt/homebrew/bin/python3.14` 跑（3.15 直接 rc=1「需要 tkinter」，屬環境唔屬代碼） | `docs/env` 帳、本輪日誌 |
| ⑧b | **AA 與段數嘅體積拆分（兩條 env 實跑，2026-10-22）**：`esp32-s3-devkitc-1`（AA 開、24 段）RAM **146,280 B／44.6%**、Flash **2,377,657 B／64.8%**；`esp32-s3-devkitc-1-fsd-noaa`（AA 熄、24 段）RAM **145,872**、Flash **2,377,013**；同 §180＋§181 合併態基線（AA 熄、12 段：145,728／2,376,801）三方對帳 ⇒ **AA 一代 = +408 B DRAM／+644 B Flash**（408 B 逐字等如 `s_fsd_edge_q8` 份緩衝＋對齊，結構前提證到）、**段數 12→24 一代 = +144 B DRAM／+212 B Flash**。兩條 env 全部 SUCCESS、無新增 unused warning；⑧ 嗰格 2,377,605 屬 flag 化之前嘅同一份 AA 代碼，本次把三份 `#if` 落進去之後 +52 B ⇒ 屬本行改動、唔屬 §182 首批 | `pio run -e esp32-s3-devkitc-1 -e esp32-s3-devkitc-1-fsd-noaa`（/tmp/fsd_aa_ab_build.log，一次性取證、唔入倉） |
| ⑨ | ⚠ **未收口**：(a) **未燒未枱架** ⇒ 「鋸齒冇咗」目前只有算式根據、冇目視證據，效果判詞按用家口徑要落實車**一格一停**（舵角 0／30／90／180／260／360 逐格睇斜邊同折角）；(b) Edge Glow Rail（最外 3 px 提亮、毯身壓暗一档，用家列為可選）本批**未做**，等羽化目視收口後再決定有冇必要；(c) `fsd.ts` 鏡像只同步到幾何／索引常數——佢用 SVG path fill（原生 AA），**構造上睇唔到固件嗰 1 px 階梯**，所以模擬器綠唔等于實機綠，呢條要寫死喺心入面；(d) 降級路徑 `fsd_carpet_draw_cb`（PSRAM 攪唔掂先走）本批只跟到段數，**冇** Q8／羽化（佢食 LVGL polygon，本身有 AA） | `NaviUI.cpp:3181-3193` |
| ⑩ | **零 AA 對照格**（用家拍板「先做零 AA 對照格」，2026-10-22）：`HUD_FSD_AA` 編譯期旋鈕＋具名 env `-fsd-noaa`（`-DHUD_FSD_AA=0`，同 default 得**一個**變數）。佢拿走嘅**只有**光柵化邊嗰三份：① `s_fsd_edge_q8[]` 整份 Q8 緩衝連 400 B .bss ＋ `updateFsdGeometry` 每段 4 次 `lroundf` 填表（改由整數頂點 ×256 供）② 兩條邊線每段一對羽化 LUT＋三次預乘除法（呼叫端傳 `nullptr` ⇒ `fsd_cv_poly_q8` 行到 `if (f60 == nullptr) continue` 即刻收筆，跨欄以外一格都唔落筆）③ `FSD_BB_PAD` 5→3。**照留**：`FSD_SAMPLES` **仍係 24**、死區／插值／節流／讓幀／標尺／箭嘴一個 bit 冇改 ⇒ 兩條映像**幾何折角完全一樣**，變數淨返 AA。判詞：對照格已唔見折角但斜邊仍有 1 px 階梯 ⇒ 階梯屬光柵、收益喺 AA 嗰一半；兩格斜邊一樣靚 ⇒ 折角先係主因、羽化屬多付成本（連 PAD 退回 3）。⚠ **呢條旗標係計量儀器唔係功能開關**：A/B 收完就要連 env 一齊拆走，唔准留做「出貨可選 AA」——兩條光柵化路徑留倉就係第二份真相（§179 常量歸一紀律）。落刀點全部集中喺 `fsd_edge_get()` 一粒 getter ＋呼叫端兩處 `#if`，唔准開第三份口徑 | `NaviUI.cpp:827-853,1838-1849,2281-2294,2375-2419`、`platformio.ini` §182 段 |

---

### 0.9 §185／§185b／§185c P 檔中央電量（數字返場；充電中只顯示電量；P 同數字同字級；P 走位修；已燒已枱架）

| 項 | 內容 | 來源 |
|---|---|---|
| ① | 用家直令「充電介面中間顯示番電量」＝§180 拍板 1（電量由環獨力承託）嘅**局部反轉**：返「數字＋%」兩員，刪 64 閃電、唔再獨立佔正中心；同 §183 主字 P 並排成組（P 左、數右），光學中心同喺 y≈226。時鐘／溫度兩項**照舊刪除**，唔屬本節。⚠ 充電中嘅例外（P 隱藏、電量單獨置中）見 ⑨／§185b | `NaviUI.h:115-123`、§2.2 |
| ② | 幾何四粒常數（§185c 後）：`CHG_Y_P_MAIN 188`（P 物件頂，同電量數字同一 baseline）、`CHG_P_ADV 60`（uni_105 'P' adv）、`CHG_SOC_GAP 14`、`CHG_Y_SOC 188`。成組按 advance 置中：60＋14＋數字(61/122/183)＋2＋「%」23 ⇒ 最闊 **282 px（x 92..374）**，墨跡最遠點半徑 ≈144 < 218 環內緣 ✓；P 只喺 9→10／99→100 平移 ~30 px | `NaviUI.h:128-139` |
| ③ | 寫入紀律：`s_charge_soc_shown` 讀回閘＋快取 ⇒ 只喺 SOC 值變更時改字同重算 x，逐幀零計算；1/2/3 位數字寬度用 `lv_txt_get_width` 即時量（唔寫死 advance）。數字同環**共用同一個 `soc_pct` 夾位**（update 段只一條 clamp 0..100），唔開第二份口徑 | `NaviUI.cpp:5460-5481`、`:5519` |
| ④ | 體積（**受控沙箱 A/B**：同一份 `.pio` 快取，只換 `NaviUI.{cpp,h}` 兩粒，四跑全部 SUCCESS rc=0）：出貨 `esp32-s3-devkitc-1` RAM **146,280→146,296（+16 B）**、Flash **2,377,677→2,419,321（+41,644 B）**；`-charge` RAM **151,556→151,572（+16 B）**、Flash **2,392,957→2,434,601（+41,644 B）**。⚠ 兩條 env 嘅 Flash 增量**逐字相同**（+41,644）⇒ 屬共用字形資產（`lv_font_uni_105`；`.o` 70,244 B）而唔係 env 旗標嘅 code；RAM +16 B ＝ 兩個 label 指標＋快取 int 嘅靜態增量。基線＝HEAD（固件同 `532a738`；`ebd7e76` 只改工具／文書，`src/` 零改） | `/tmp/h185_base_{default,charge}.log`、`/tmp/h185_new_{default,charge}.log`（一次性取證、唔入倉） |
| ⑤ | 枱架實證（板＝`-charge` 映像）：注入 `uSOE` 78→100→9，串口逐級見到 `[Tesla] SOC: 78%` → `[UI] ... soc=78%`，之後 `soc=100%`、`soc=9%`；每次 SOC 變更 `flush` 40→41 遞增（＝真有一次刷新），全程冇 `rst:`／Guru／重啟。**§185b 燒錄後**（2026-10-22 15:52 `-charge` upload、Hash verified）：`[BOOT]` 累計開機 120 次（＝新映像）＋注入 `chargeStatus=2／uSOE=64` ⇒ `[Tesla] ... SOC: 64%` → `[UI] ... soc=64% ... linked=1`、`rg=47/452`（環有推送）；P 隱藏屬渲染可見性，目視判詞待用家 | `/tmp/restyle185*.log`、`/tmp/p64c.py`（一次性） |
| ⑥ | ⚠ 枱架揭發**取證通道**三個獨立缺陷（唔屬渲染層，本批未修）：(a) 單筆 79 B `ser.write()` 喺呢對 USB-CDC 上會掉字節 ⇒ 分 16 B 小塊、隔 ~8 ms 寫就穩定；(b) 信封內**任何一個** 0x7E 字節（唔止 `timeStamp` 低 8 位；76 B payload 逐格都有機會）都會俾 `teslaHandleCommandChar()` 當命令頭，吞走後續字節直到 CR/LF——佢喺信封狀態機**之前**執行（`src/TeslaSerial.cpp:615`）⇒ 帧路徑卡死；送 `~\n` 可即時解卡（`[TeslaSerial] cmd: unknown '~'`），腳本側就要**逐格檢查成個 79 B 包**再落；硬化建議（**未落**，等用家拍板）：`if (m_streamState == 0 && teslaHandleCommandChar(c)) return;`；(c) 板側 `taskReadSerial`（core1 pri5）會俾燈帶 `led_connect` **阻塞足 30 s**（實測 `[BLEBLOCK] led_connect=30001152us`、`[RXSTALL] iter=30001ms ... led=30001ms`、`[LED] 狀態 CONNECTING → BACKOFF`）⇒ 呢 30 s 窗內所有注入帧**全數丟失**（`tx=` 有數、`linked=0`、零 `[Tesla]`），要等 `BACKOFF` 空窗先落得帧 | `src/TeslaSerial.cpp:359,615,480`、`tools/inject_scenarios.py` |
| ⑦ | ⚠ 未收口：(a) 目視判詞屬用家（P＋% 間距／9→10% 同 99→100% 位數跳嘅平移／100% 最闊格；§185b 充電中 P 消失），本批只證到數值落屏＋刷新；(b) `tools/hud_web/lib/hud/sim/charge.ts` 仍然係 §139/§141 前嘅舊三層，未跟 §185（同 §180 未收口同一條）；(c) ⑥ 三條屬取證面，唔影響行車功能，但會令「注入冇反應」嘅判詞失真，收口前要修工具（分塊寫／整包避 0x7E／等 BACKOFF） | 同 §180 ⑦、§182 ⑨ |
| ⑧ | 工具閘（HEAD `ebd7e76`，真 rc）：V1 `--selfcheck` rc=0（27 條 OK）／V2 rc=0／inject rc=0（scenarios=**47** states=**4885** silent_ticks=657 fields_known=**128**）。⚠ 同 §182 ⑧ 記錄嘅 49／5034 差兩格唔係本批造成：`ebd7e76` §184b 拆走 AeroGyro 兩條場景 ⇒ 場景／狀態數結構性下調，`fields_known` 一字冇郁 | `/tmp/v1_h185.log`、`/tmp/sc_v2.log`、`/tmp/sc_inject.log` |
| ⑨ | **§185b（用家「P檔如果充電時中間顯示電量，不顯示P」）**：`charging_view`（＝`charge_view_active`：`isChargingNow` 或 `chargeStatusCode 1..5`）期間中央帶**只顯示電量數字＋「%」**、`s_p_gear_label` 隱藏，成組按「數字＋2＋%」單獨置中（100% 最闊 208 ⇒ x 129..337；y 恆 188，切模式唔跳垂直位）；非充電 P 維持「P＋電量」成組。模式／SOC 變更才重算（`s_charge_soc_only` 快取），逐幀只做互斥 show/hide。副產物：充電環夾位歸一到同一個 `soc_pct`（舊 `soc_ring` 第二份 clamp 退場）。體積（同一受控沙箱 A/B，四跑 SUCCESS rc=0）：出貨 **+0 B RAM／+120 B Flash**、`-charge` **+0 B RAM／+116 B Flash**（vs §185 完成態；兩 env 差 4 B 屬連結版面）。⚠ 未收口：目視判詞（充電中 P 消失時電量組是否夠正中／拔槍後 P 返場有冇跳位）屬用家 | `NaviUI.cpp:231,3599,5460-5492,5519`、`NaviUI.h:120-137`、`/tmp/h185b_{default,charge}.log` |
| ⑩ | **§185c（用家「P檔 字好似電量咁大」）**：主字 P 由 `uni_280`（box 157×198、adv 157、物件頂 124）改用 `uni_105`（box 60×74、adv 60、物件頂 188）⇒ 同電量數字**同一字級／同一 baseline**（y+75），光學中心同喺 226（P 墨跡 189..262、數字 188..264）。成組最闊由 379 收窄到 282（x 92..374），環內緣 218 餘裕更大；模式切換仍只平移、不跳垂直位。字體資產零新增：`uni_105` §185 已經連結，`uni_280` 亦唔准拆（D 檔主速數仲食緊）⇒ 呢刀純換指標＋常數。體積（`pio run -e esp32-s3-devkitc-1 -e esp32-s3-devkitc-1-charge` 兩 env SUCCESS rc=0）：出貨 RAM **146,296**／Flash **2,419,169**、`-charge` **151,716／2,434,617**；同 §185b 完成態早前 worktree 數（2,419,441／2,434,905）比 RAM 逐 B 相同、Flash −272／−288——⚠ 該對照跨住 §186 定稿，**唔可以逐 B 歸因本刀**；可簽嘅只有「兩份字體都仍被連結、無新資產」＋上列實跑總數。⚠ 目視判詞（P 同數字高度是否順眼／縫 14 px 要唔要縮／「P＋電量」成組重心）屬用家 | `NaviUI.cpp:3561-3579,5472-5478`、`NaviUI.h:128-139`、`/tmp/h185c_build.log` |
| ⑪ | **P 字走位修（用家「P檔沒有充電時P字走位」）**：枱架揭發兩個**獨立**缺陷——(a) init 段用 `lv_obj_align(LV_ALIGN_TOP_MID)`，`style_align` 留喺物件度，update 段 `navi_set_pos` 嘅 x 只當 offset 疊上去 ⇒ 最終 x＝**203＋x0**，P 成粒飛到數字右邊（修前讀數 `act_p`＝325／355）；改成 init 只寫一次 `lv_obj_set_pos((466−CHG_P_ADV)/2, CHG_Y_P_MAIN)`，唔留 align。(b) 非充電時嗰個 `else` 分支把電量數字＋「%」一齊隱藏，P 單獨停喺成組左緣（x0 已按實際位數預留）⇒ 睇落就係「P 走位」；改成**只喺充電中隱藏 P**，電量組兩個模式都 `navi_show`（§185b ⑨／§185c ⑩ 規格）。`[PUI]` 加 `act_*` 讀數：`lv_obj_get_x` 喺 layout 前讀 ⇒ **滯後一個狀態**（證據＝今次 act 對得上上次 tgt，唔係 +203）。**板上實證**（提交樹 `9dd415f`＋本批重砌 `-charge`；`pio run -t upload` rc=0／`Hash of data verified`；`~RST` ⇒ `[BOOT] 累計開機 213 次｜本次判定：正常開機`）：注入 63→64→9→10→99→100（非充電）／chargeStatus=2·SOC65／還原 0·64；`[PUI]` tgt_p/soc/pct＝64% **122/196/320**、9% **152/226/289**、10%／99% **122/196/320**、100% **91/165/350**；充電 65% `soc_only=1`、P 隱藏、組 **159/159/283**；拔槍返 64% 組回 122/196/320。P 同數字縫恆 14 px、`%` 跟位數走；全程冇 `rst:`／Guru。體積（`9dd415f` 上 `pio run -e esp32-s3-devkitc-1 -e esp32-s3-devkitc-1-charge`，兩 env SUCCESS rc=0）：出貨 RAM **146,296**／Flash **2,419,501**、`-charge` **151,716／2,434,921**；對 `9dd415f` commit 記錄（146,280／2,377,825、151,556／2,393,085）＝ default **+16 B／+41,676 B**、`-charge` **+160 B／+41,836 B**（整批 §185／185b／185c／§187／走位修，含 `uni_105` 資產 41,644 B；唔逐 B 切割）。warnings 4 條（default；`-charge` 同款）全部既有：`src/Tita_CO5300.h` 3 條 `macro redefined`＋framework `esp32-hal-uart.c` 1 條，**本批 0 條**。⚠ 目視判詞（縫 14 px 順眼度／成組重心）仍屬用家 | `NaviUI.cpp:3497-3500,5254-5307`、`/tmp/wt185c_pui_probe.log`（一次性、唔入倉） |

---

## 1. 刷新率檔位（時間軸本身都有檔位）

| 檔 | tick_ms | apply_ms | 條件 | 來源 |
|---|---|---|---|---|
| 行車 | **16 ms (62.5 fps)** | 50 ms | 非 park_idle | `main.cpp:366-367,2242` |
| P idle | 50 ms | 400 ms | P＋車速 0 | `main.cpp:368-369,2252` |
| **P 充電中** | **16 ms**（§106 用家指令取消 33 ms 檔） | 150 ms | `isChargingNow` 或 `chargeStatusCode 1..5` | `main.cpp:370-371,2246-2250` |
| 熄屏 | 100 ms | 1000 ms | `targetBrightness==0` | `main.cpp:372-373` |

* **豁免（AnimationMustRunFast）**：seam 探針 active／哨兵閃動 active／**充電環彗星帶掃緊**／**§120v2 告別彩框掃緊**（`hudFarewellActive()`；告別期 park_idle 恆真，冇豁免就跌入 50 ms 檔）⇒ 強制 16/50 檔，唔准降頻。`main.cpp:2386-2396`
* 事件欄位（檔位、HOLD、link、turn L/R、BSM、corner radar、AP、6 門、errorCode、telemStale、speeding）**永遠 bypass 節流**；speed/radar/steering/SOC 先受 apply_ms 限制。`main.cpp:1468-1502`
* **§128 翻相口徑（全域統一，見 §5.6／5.7／5.11／5.12／§3／§6 各節）**：屏上**所有**明暗交替——R 邊框慢閃、AP 環（§127 Exp-B）、AP 頂帶脈動、AEB 紅底、交通燈雙閃、TPMS 低壓、哨兵三下——一率食同一個最小保持狀態機 `blink_hold_step()`（`NaviUI.cpp:751`；web sim 鏡像 `lib/hud/sim/geom.ts` 嘅 `BlinkHold`／`blinkHoldStep`，單一來源、唔准各檔自己複製）。口徑：進入閃爍或換週期 ⇒ 重錨定、**第一拍必亮**；之後淨 `now − 上次實際翻相 ≥ toggle_ms` 先翻相，翻相時刻錨喺**真上屏**嗰一刻。動機：舊 `(now/period)%2`／`el%cycle<on` 係牆鐘相位推算，格週期實測 143–300 ms 之下暗拍會**整段消失**（告警睇落變長亮）、週期 ≈2× 半週期時整拍漏閃。**代價／取向**：狀態機只容得對稱半週期 ⇒ 哨兵 160/140 收斂成 **150/150**；總時長由「固定 wall 窗口」變做「按實際成幀計」（幀越慢告警拖越耐）——呢個係正確取向，告警要真睇得夠拍數。翻相頻率結構上 ≤ 舊版 ⇒ §7 紅線 2（466×466 物件唔准逐幀動畫）唔會食多一次失效。
* **§128／§128b 幀預算閘（`HUD_FRAME_GOVERNOR`，baked 預設 **0**）**：壓力訊號 = `NaviUI::update()` 兩次呼叫嘅間距（`gov_tick()` 喺 update() 開頭跑一次，唔另起計時器；`GOV_GAP_MS=120`）。**入閘要兩個條件同時成立**：gap ≥120 ms（本幀注定塞死）**同** 高優先級動態層仲喺度（上一幀口徑：光毯未收 `s_fsd_opa != 0`，或車速大數字 500 ms 內寫過 `s_speed_digit_ms`）。放閘＝`GOV_CALM_FRAMES=8` 拍唔超閘、**或者**高優先級層收咗（即刻放）。降檔期間低優先級寫入被壓到 `GOV_LOWPRIO_MS=200` 網格（≤5 Hz），而且唔會兩層喺同一幀輪流撑大 bbox。**合約＝「凍幾何唔凍色」**：只閘會放大脏區嘅**幾何寫入**（功率帶 `set_height`＋`align`、交通燈 `set_size`），**色、opa、安全脈動（AP 閃藍／AEB 急閃／哨兵）、同所有「歸零／收場」寫入一概唔閘**（`target_h==0` 即時放行）。TPMS 低壓閃喺實裝時**刻意由閘移除**（佢係告警，唔係低優先級装饰）。五條既有 env（default／lean／mf／sd／navi）旗標全 0 ⇒ `s_gov_slot` 恆 true，行為一個 bit 冇改；A/B 對照用 `[env:esp32-s3-devkitc-1-gov]`（同 mf 只差 `HUD_FRAME_GOVERNOR` 一條），判詞喺 `[UI] … gov=<降檔幀>/<壓住寫入數> gap=<ms>`（`naviui_gov_stat_128()`，需 `HUD_DEBUG_UI`）。
  * **§128b 定標（2026-10-13 枱架）**：門檻由推測值 **300 ms 改成 120 ms**——`-gov` 跑 `traffic_light`／`carpet_sweep_d`／`ap_attention` 三條，`gap=` 實測 **70–148 ms**，300 ms **從未觸發**（等于沒改）。120 ms 有物理意義：全幀渲染實測 ~116 ms ⇒ gap ≥120 即「呢幀食咗一成 fullscreen pass」。
  * **§128b 量測面修正**：舊 `gov=` 印嘅係**印行嗰一刻**嘅 instantaneous 旗標 ⇒ 光毯段即使成窗食咗幾十幀降檔，只要鬆手嗰下喺 0，喺 `[UI]` 就永遠睇到 `gov=0`（三條場景全部咁樣假死）。改印**窗口累計**：`gov=<降檔幀數>/<被壓住嘅幾何寫入數>`，印完即清（同 `rg=`／`pu=` 口徑）。
  * **對測結果（單變數 `-mf` vs `-gov`，同一輪枱架）**：`carpet_sweep_d`（壓力最長，`gap_avg=145 gap_max=147`）⇒ `-gov` 有 `gov=122/0`（122 幀降檔），但 `pushes=18`、`px/push=217156`、`fps_avg=1.4/1.5` 兩邊一致 ⇒ **閘門有咬住、場景內無低優先級寫入可挡**；`traffic_light`（`gap_max=111`）⇒ `gov=0/0`，永遠唔入閘；`ap_attention`（`gap_max=146` 只喺開頭一窗）⇒ `gov=8/0`。⇒ 「有壓力」同「有低優先級寫入」兩件事舊場景冇重疊過，所以新增 `carpet_pedal_stress`（D 檔 `speed=8` 令光毯常駐＋三角波慢扭跨 3° 死區每拍重繪＝壓力源，同時跑功率帶行程＝被擋嘅低優先級寫入）：`-gov` 實測 `gov=18/15`，同窗 `-mf` `pushes=200 / t/push=9.1 ms` vs `-gov` `pushes=199 / t/push=9.1 ms` ⇒ 目前證據只證明**唔傷**（未見收益），「閘低優先級幾何可以換返幾多 fps」仍未被證實。

### 1.1 推送模式（`~RG=0..3`，baked 預設 = **3**）

| 模式 | 行為 | 枱架實測 |
|---|---|---|
| 0 off | 環唔直寫，只靠整屏 composite（~2 fps） | A/B 探針用 |
| 1 bbox | 舊路：包圍盒視窗（**黑凹口源頭**，已淘汰） | — |
| 2 全幀漸進 | rect 擴成整屏，行-major 一筆 `writePixels` | **pu 27.5 ms ≈ 25 Hz，零凹口** |
| **3 全寬 Y-band（出貨預設）** | X 鎖 0..465；y0 向下取偶／y1 向上取奇；fb 行距==寬 ⇒ 內存段直接指過去唔使 staging | **62.5 Hz，pu 5.5–5.8 ms（~92 行帶）** |

`main.cpp:532-542,666-763`。渲染路徑：`HUD_MERGED_FLUSH=1`（預設）＋ `rounder_cb` 鎖全寬 ＋ 一幀一筆合併推送；`full_refresh` 只係 shadow 攞唔起 434 KB 時嘅降級路。`main.cpp:193-195,2489`

---

## 2. 【P 檔】充電版面

**進入條件**：`gear=='P'` 且 `isChargingNow || chargeStatusCode∈[1..5]` ⇒ `s_p_charging_box`；从未 link 過 ⇒ `s_p_loading_box`。`NaviUI.cpp:368,4205-4222`
**檔位徽章**：48×44 粒小徽章 P 檔**照舊全程隱藏**；§183 用家「P 檔加番 P 字。好似速度字咁大」⇒ 檔位改由**中央主字**承載（見 §2.2「主字 P」行）。`NaviUI.cpp` `gear_badge_hide` 嗰條閘一字冇郁

### 2.1 充電環（本專案最反覆迭代嘅效果）

| 參數 | 值 | 備註 |
|---|---|---|
| 環寬 `CHARGE_RING_W` | **6 px** | 18→16→14→10→8→6，一個旋钮同控 MAIN 軌跡＋canvas 彗星帶 |
| 墨跡外緣 / 內緣 | **r_out 232 / r_in 226** | 外緣黐屏半徑，郁嘅只有內緣 |
| 0% 起點 `CHARGE_RING_ROT` | **270°＝12 點鐘** | 順時針掃到 SOC% |
| LUT 點亮像素 | **~8630 px**（14324→11456→~8630） | boot 印 `[CHGRING] w= r= px=` |
| 彗星帶長度 | **40°**（TAIL_Q4 = 160，1/4° 單位） | §110④，用家話 20° 太短 |
| 掃一圈基準 | **3000 ms** | |
| **掃速食充電功率** | `f = clamp(1 + kW/10, 4×)` ⇒ 週期 `3000/f`，**750 ms 封頂（≥30 kW）** | §111②；用**相位累積** `s_ring_phase_deg`，唔係 `now % SWEEP`（一改 modulo 就跳相）；dt 鉗 250 ms |
| 漸變公式 | `dist=(head−deg) mod 1440`；`a=(160−dist)·255/160`；`lv_color_mix(tier, track, a)` | 帶後**全部清空**返軌跡色（「掃過清走」） |
| 靜態模式（未充電/完成/停止） | `deg < soc·1440/100` ⇒ 實色分級弧，其餘軌跡 | 呢先係承載「進度到 SOC%」嘅形態 |
| 帶後行為 | **連續循環，冇停頓冇 blackout** | §105 冇 wrap ⇒ 「去 180° 就停再全部熄黑」係 bug，唔係設計 |

**分級色（tier）＋ 未點亮軌跡色（track）—— 環色就係唯一嘅分級語意載體**：

| SOC | tier（點亮／彗星頭） | track（未點亮軌跡） |
|---|---|---|
| > 50 | `#00E676` 綠（0,230,118） | `#0B3A27` 暗綠（11,58,39） |
| 21–50（50 歸橙） | `rgb(255,149,10)` 琥珀 | `#3A2208` 暗橙 |
| 0–20 | `rgb(255,30,56)` 紅 | `#3A0D18` 暗紅 |

`NaviUI.cpp:266-279`、`NaviUI.h:55-82`。§110② track 跟 tier ⇒ 橙/紅 tier 嘅尾唔再撚入暗綠变燭色。

**性能/優先閂（§122 弧遮蔽表）**：外環帶弧（車門/BSM/轉向/大燈/煞車底弧）可見 ⇒ **唔再一票退回 canvas**——`ring_occ_rebuild()` 每幀將各弧墨跡帶 `[ARC_BAND_R−w, 233]` 換算入 `s_ring_occ[360]`（LUT 徑向欄 cls `(int)r−226`），充電環直寫喺遮蔽角度**逐像素让位**（repaint／composite／探針三處同食 `cls < occ`），其餘角度照舊 60 fps 直寫 ⇒ 用家「充電加開門就卡」嘅 116 ms 整屏重組路徑根除；提示弧永遠贏過充電環（用家紅線，語意不變）。**硬閘保留退回 canvas**：半透明弧（opa<COVER，如煞車環 110/190 檔）、`s_ap_warning_box`、`s_arc_ap`（§119 雙判據）。±1° 裕量食 lv_draw_arc AA 羽化。枱架證（`charge_door` 場景）：開門段 `[RGBOX]` 推送 ~54 筆/s 唔塌、`dh` 恒 5–8°、trunk 段 `[RGBTM]` `buf_stale==fb_stale`（40° 尾未出探針窗口時同步非零屬正常）。直寫 bbox 每邊外擴 2 px 抹平梳齒。`NaviUI.cpp:1877-1990,4109-4251`

### 2.2 P 檔文字列（中軸，全部寫先過 compare）——§180 兩層＋§185 中央帶兩員

| 行 | y | 內容／字體／色 |
|---|---|---|
| 功率副行 | `CHG_Y_POWER 84`（§170，行盒 84..108） | `⚡ NNN kW`：`lv_icon_lightning_16`（墨跡 x=4..11，成組按**墨跡**置中）＋ ms_22，食 accent＝AC `#00E676`／DC `#00E5FF`（閾值 `HUD_DC_PROXY_KW=25`，同背景場同一粒） |
| 續航 | `CHG_Y_RANGE 332`（§170：382→332） | 數字 montserrat_**48** 白 ＋「km」ms28 食 accent，gap 6 px，組合置中；行盒 332..384 ⇒ 極值角 r≈162 ✓ |
| 剩餘時間 | `CHG_Y_TIME 392`（§170 新增行） | ms_22：`CHARGE COMPLETE`／`CHARGE STOPPED`／`%d min remaining`／`%d hr %d min remaining`；行盒 392..416，最長 ≈205 寬 ⇒ 極值角 r≈209 ✓（呢條界就係本行唔准用 ms_28 嘅理由） |
| 電量數字＋「%」 | `CHG_Y_SOC 188`（行盒 188..264；`CHG_Y_P_MAIN 188`） | **§185 用家「充電介面中間顯示番電量」返場**：`car.batterySoc` 夾 0..100 後以 `lv_font_uni_105` 恆白數字＋「%」ms_28 顯示，同主字 P 並排成組（P 左、電量右），兩者光學中心同喺 y≈226。成組按 1/2/3 位數 advance 置中（**§185c 後**：P 60＋縫 14＋數字 61/122/183＋2＋「%」23 ⇒ 最闊 282，x 92..374；墨跡最遠點半徑 ≈144 < 218 環內緣 ✓）；P 只喺 9→10%／99→100% 平移 ~30 px，縫恆 14 px。只在 SOC 值變更時寫（讀回閘＋快取），逐幀零計算。⚠ 數字係**第二載體**：SOC 進度環照舊（§2.1），兩者共用同一個 `soc_pct` 夾位（update 段只一條 clamp）。**§185b**：`charging_view`（＝`charge_view_active`）期間 P 隱藏，呢組改按「數字＋2＋%」**單獨置中**（100% 最闊 208 ⇒ x 129..337；y 恆 188）；非充電維持上面「P＋電量」成組。 |
| **主字 P**（§183／§185c） | 物件頂 `CHG_Y_P_MAIN 188` ⇒ 墨跡 **y 189..262**（高 74，同數字同 baseline）；x 由 update 段成組計（1/2/3 位數 ⇒ 墨跡左緣 92／122／153） | 單字 `P`，**§185c 起** `lv_font_uni_105` 恆白——用家「P檔 字好似電量咁大」⇒ 同電量數字同一字級，中央帶兩員同一把尺。'P' 係 uni_105 現成字面（cmap `range_start=32`＋`unicode_list` 有 `0x30` ⇒ U+0050，glyph id 19：box 60×74、adv 60 px）⇒ 唔使重採樣。物件 `s_p_gear_label` 掛喺 `s_p_charging_box` ⇒ 可見性由**現有成組閘**（「P 檔 ∧ 有車況資料」）決定，未連線 Loading 階段唔知檔位所以唔印；字串喺建立時寫死一次，update 段只喺模式／SOC 變更時經讀回閘改 x。**§185b**：`charging_view` 期間整粒隱藏（用家「P檔如果充電時中間顯示電量，不顯示P」）⇒ 中央帶只剩電量組。⚠ 唔准把佢搬入 `s_speed_box`：嗰邊有 tile／label 交還狀態機（`speed_tiles_release()`）＋滾動器 `changed()` 閘，多一個非數字字面就會帶出「P→D 留底字」同「盒一展現就连住舊數字上屏」兩類病（N 檔嗰手 `resync()` 補釘正係呢條命嘅先例） |
| ~~時鐘~~ | ~~`CHG_Y_CLOCK 30`~~ | **§180 刪除**（用家「P檔取消時間顯示」）。`car.hour/minute` 照解碼，仍然只俾夜間政策（`main.cpp` `night_start_hour`）同 `[Tesla] Time:` 取證行食 |
| ~~SOC Hero~~ | ~~`CHG_Y_SOC 191`~~ | **§180 刪除**（uni_80 數字＋64×64 閃電＋ms_28「%」三粒成組）；**§185 部分返場**：保留「數字＋%」，刪 64 閃電、唔再獨立佔正中心（新幾何見上表「電量數字＋%」行），`CHG_Y_SOC` 由 191 改 188 |
| ~~車身底圖~~ | ~~@ (0,90)~~ | 已喺 2026-10-19（§115→刪除）拆走，P 檔背景恆純黑 |
| ~~溫度膠囊~~ | ~~頂槽 −160／P 槽 +82~~ | **§180 全檔位刪除**（見 §5.14） |

⚠ §180 未跟嘅鏡像：`tools/hud_web/lib/hud/sim/charge.ts`（仲畫緊 `CHG_Y_CLOCK=44`／`CHG_Y_SOC=92`，本嚟已經企咗喺 §139/§141 之前）＋ `tools/hud_web/docs/naviui-spec-behavior.md`；`docs` 本檔以上係**固件真相**。
**§110①**：SOC 文字**永久白**（低電量跳色已取消）；分級語意由環色獨力承載。
**§111③（未 commit）**：充電功率唔再有右側獨立標籤，**併入狀態行** ⇒「`7.2kW 2H50M LEFT`」；>99 kW 轉整數；`kW ≤ 0.05` 唔拼；COMPLETE/STOPPED 時功率已歸零 ⇒ 最長組合 ~198px < 底帶可用寬 221px。`NaviUI.cpp:4287-4330`
**§174（用家兩條口徑）**：①**底帶剩餘時間唔再寫 `remaining`**——`"%d min remaining"`／`"%d hr %d min remaining"` 改成 `"%d min"`／`"%d hr %d min"`（`CHARGE COMPLETE`／`CHARGE STOPPED` 兩格照守，佢哋係狀態唔係冗詞）。呢一行由 §170 起用 ms_22、line box 392..416，最長字串由 20 字變 11 字 ⇒ 半寬由 ~103 px 縮到 ~57 px，極值角 r≈192<233（**advance 估算，唔係墨跡實測**；上表「狀態行 ms16／`2H50M LEFT`」屬 §111 年代版面，已被 §170 三層排版取代）。②**充電環 80% 嗰粒點（徑向刻記）退場**：`charge_ring_repaint` 刪咗 `tick_deg`／`tick_col` 同「刻記壓過彗星色」嗰條覆寫，`NaviUI.h` 連 `CHG_LIMIT_RGB`（#E0FAFA）一齊退 ⇒ 環帶（218..224）構造上得返彗星／進度／暗軌跡三色，§168 跨模組色值零重疊帳少一格。口徑照 §173 HOLD：NVS 欄 `chg_limit`（預設 80）＋`[CFG] chg=` **保留做數據＋取證**，渲染層零消費者 ⇒ 而家改嗰粒閾值唔會改畫面；config 頁個名仍係「充電上限刻記」，改字屬用家可見文案，未擅改。
**§175（用家「充電上限刻記 刪除」）**：唔留冇消費者嘅旋鈕 ⇒ §174 嗰個「保留做取證」嘅取捨**作廢**，連欄位一齊拆——`HudConfig` 表嗰行、`HudConfig.charge_limit_pct`、`[CFG] chg=` 全部退場，`kCfgVersion` **2→3**（照檔頭紅線「欄位清單一改就升版」）。副產物：舊枱架 NVS（含孤兒 key `chg_limit`）整表回預設 ⇒ §170 未收口嗰條「板上 NVS 舊 `ring_r_out=232` 唔會自己改口」**自動解決，唔使再跑 `tools/bench_reset.sh`**；⚠ 代价係亮度／`telem_ms`／`led_on` 等一律回預設，同舊板對照前要重校。`tools/hud_simulator.py` 嗰份**未提交**（屬 §170／LED 批）嘅鏡像仍寫 `chg=%d`＋`cfg_line_mirror_vs_firmware()`，呢檔唔屬本批檔案集、亦唔准拆 hunk ⇒ 欄位帳留返該批收口（用已入倉版本對住新固件 `--selfcheck` rc=0，已實證）。

### 2.3 充電功率點樣嚟（無純量欄位 ⇒ 累計差分）

`chargingPowerKw = ΔkwhChargeTotal(Wh)/Δt`：窗口 **≥8 s** 先重算、EMA **α=0.5**、**300 kW 鉗位**、counter 倒退即歸零重起錨、未插/完成/停止归零＋拆錨點。實車證據：2026-10-10 capture 9 s ⇒ +24 Wh ≈ 9.6 kW（實測 9.3 kW）。 ⇒ **插線後第一個讀數要等 ~8 s**（設計如此，唔係 bug）。`src/Raw76Codec.cpp`

### 2.4 Loading（从未 link）

環 464×464：MAIN w8 `(20,30,45)` ＋ INDICATOR w8 `#00E676` 0..360 全環呼吸；「CONNECTING」ms28 白 @CENTER(0,−128)；「WAITING FOR VEHICLE」ms16 `(140,170,205)` @ (0,−100)。`NaviUI.cpp:2439-2474`

---

## 3. 【R 檔】倒車

⚠ **前置事实**：raw76 全 608 bit **冇泊車測距欄位** ⇒ `car.radarValid` **恆 false**、`radarDistanceM` 恆 2.5、`cornerRadarLeft/Right` **冇寫入點**。§115③④ 已把**視覺**改接有訊號嘅欄位（倒車車速／舵角），雷達路徑保留俾日後硬件商補數。`src/TeslaSerial.h:259-266`

| 效果 | 而家實際表現（無資料時） | 有資料時嘅規格 |
|---|---|---|
| 全屏紅底 `s_bg_layer` | `d=2.5 ⇒ k=0` ⇒ 恆 `(80,0,0)`、`LV_OPA_60(153)` | `k=(2.5−clamp(d,0.2,2.5))/2.3`；r=`80+150k`(→230)、b=`12k`(→12)；opa=`153+102k`(→COVER)。量化：r `&~0x1F`(32 級)、b `&~0x07`(8 級)、opa `&~0x1F`；微調最快 **200 ms** 一次（換檔即時）。`NaviUI.cpp:2979-2991,3046-3093` |
| **邊框慢閃** `s_r_border_flash` | §115③：**倒車車速 ≥ 6 km/h ⇒ 慢閃**（無雷達 ⇒ d 恆 2.5 ⇒ period≈**1426 ms**，50% duty）；**§128 翻相改食 `blink_hold_step(s_border_hold, period/2)`** ⇒ 亮／暗各自 713 ms 且**錨喺真上屏嗰幀**（牆鐘 `(now/period)%2` 已淘汰；幀距 143–300 ms 之下暗拍會整段消失＝睇落長亮）；`s_border_hold` 係 update() 層 static，三條分支（R 閃／R 停閃／非 R）共用，後兩條歸 `was_active=false` 下次入場重錨定；<6 km/h 熄＋跟蹤器歸 −1（重入即時重寫樣式）。sim 鏡像 `drive.ts` | 雷達有數且 `d ≤ 2.0 m` 照觸發，`period = 120 + ((d−0.2)/1.8)^1.3 · 950` ms，**floor 240 ms**（d=0.2⇒240 ms、d=2.0⇒~1070 ms），越近越快；on＝border w4 `LV_OPA_COVER`、off＝w2 `LV_OPA_20`，色 `#FF1E38` |
| 角落障礙箭嘴（實心三角） | §115④：**食舵角**——`\|θ\|>90°` 入、`<75°` 出（遲滯）；θ>0 ⇒ 光毯朝 +x ⇒ 右指（同 `updateFsdGeometry` 同向）。cur 狀態直接讀物件 HIDDEN flag ⇒ P/D/N 每幀隱藏自然入帳。**§140 改載體**：舊 `lv_label`「◀／▶」兩粒字形（U+25C0／U+25B6）從來唔喺 montserrat_22 覆蓋範圍 ⇒ LVGL `LV_USE_FONT_PLACEHOLDER` 用文字色畫 1px 空心方＝用家 R 檔相片「左右兩個方型」。現為自繪實心三角（`r_corner_arrow_draw_cb`＋`create_r_corner_arrow`），觸發／遲滯／顯隱一字冇改 | 盒 21×23 @LEFT_MID(25,0)／RIGHT_MID(−25,0) ⇒ 左 x 25..45、右 x 420..440（LVGL 右緣＝466−1−25）；尖端朝外距盒緣 3 px、底邊 y 233±11；`#FF9500` 不變。sim 鏡像 `drive.ts` §115④（舊註「近似」現升做同一份幾何）；日後角雷達有數可再並閘 |
| R 檔主數字 | **車速**（用 speed，唔係雷達米數） | `uni_280` 2 位／`uni_270`＋letter-space −10、x−12 3 位，@CENTER(0,−7) 白；「km/h」ms18 letter-space 2、`(200,210,220)` @CENTER(0,+112) |
| 光毯 | R 檔**恆顯示**，紅色系（見 §5.2） | 方向翻轉：segment 0 永遠係近端 |
| 檔位徽章 | 可見 | bg `#320A0F`、border `#FF1E38`、字 `#FF6478`，bg_opa `LV_OPA_80` |

---

## 4. 【N 檔】

* 主數字顯示文字 **「N」**，`uni_270`（§173 核對：呢檔由始至终冇食過 `uni_105`——§137「H」用 `uni_280`、§144①「HOLD」先係 `uni_105` 唯一消費者；HOLD 顯示全面取消之後，`lv_font_uni_105` 喺成個 repo **零渲染引用**，得返 `src/lv_font_uni_105.{c,h}` 兩粒檔未刪），`s_speed_box` 可見。`NaviUI.cpp` N 檔段（`else { // 'N'`）
* 全屏底：靜態灰 **`(65,70,80)`** premul、`cur_opa = LV_OPA_70(178)`，同一套量化＋200 ms 節流。`NaviUI.cpp:3020-3022,3094-3097`
* 檔位徽章：bg `#281905`、border `#FF9500`、字 `#FFB432`。
* 光毯、AP、踏板帶、TPMS、轉向以外嘅駕駛元素：**全部唔 show**（`show_fsd` 只 R/D）。

---

## 5. 【D 檔】行車（效果最多）

### 5.1 車速數字

| 項 | 規格 |
|---|---|
| 字體 | 2 位 `uni_280`；≥100 ⇒ `uni_270` ＋ letter-space −10、x 偏移 −12；@CENTER(0,−7)，白 |
| 滾動插值 | `s_speed_roll.init(max=200, step_delay=24 ms, step=1)`；**|Δ| > 6 ⇒ 直接 jumpTo**（逐位跳會每次 40–130 ms 重繪大數字） |
| **Tile 快路徑** | 淨 D 檔、speed 10–99、`s_fsd_opa==0`（§173：「非 HOLD」呢半條閘已連住 HOLD 顯示一齊退場）⇒ 用 `uni_280` 嘅 4bpp glyph mask 喺 PSRAM 拼條，16 格 LUT `lv_color_mix(white,black,n·17)`，當 chroma-key TRUE_COLOR img 上屏。任何前提唔啱 ⇒ 落返 label 慢路 |
| HOLD | **§173（用家「HOLD 介面全面取消」）＝渲染層零消費者**：`isHold` 由「點位換字」退到「完全唔渲染」——§137 巨型「H」→ §144① 一律 `uni_105`「HOLD」→ 本批連 `if (car.isHold)` 成條分支、`s_kmh_label`／tile／加減速回饋／光毯讓幀 四條 `!isHold` 閘一齊刪，D 檔 HOLD 態照普通 D 檔畫實時速數（roll 只食 `gear` 邊沿 resync，唔再食 HOLD 邊沿）。`isHold` 本身**保留**喺數據模型＋取證（`Raw76Codec` 解码、`telemEventKey` bit8 直通、`[UI] hold=`／`[RAW76] hold=`），唔准日後為咗睇 HOLD 而喺任何渲染閘門翻食呢粒旗。⚠ 副產物：`lv_font_uni_105` 構造上再冇渲染層引用 ⇒ 鏈接器 gc-sections 把成粒 bitmap（`glyph_bitmap` 40,856 B）退出映像 ⇒ `-charge` 實測 Flash 2,465,785→2,424,841（**−40,944 B**；基準＝同一棵樹加返 §173 之前嘅形頭，逐字量過兩遍），default 出貨映像 2,444,289→2,403,181（−41,108 B），RAM 兩粒 env 各 **+8 B**（`[SWITCH]` 碼表 statics）；`nm` 確認 `lv_font_uni_105` 符號已唔喺 post-§173 elf、pre-§173 elf 有（`3c14ab18 D`），`uni_270`／`uni_280` 照在；檔未刪（`src/lv_font_uni_105.{c,h}` 留返用家決定）。⚠ web sim `drive.ts`／`naviui-spec-behavior.md` 鏡像**未跟**（呢批未碰 hud_web） |
| 單位 | 永不顯示 MPH；`s_kmh_label` = D 檔靜態暗灰「km/h」單位錨（§116⑤，ms18 `#68707C` @CENTER(0,+112)，可見閘 `gear=='D' && !isHold && s_fsd_opa==0`） |
| **§128 壓力訊號** | 每次 `s_speed_roll.changed()` 真寫入 ⇒ 蓋 `s_speed_digit_ms = now`；`gov_tick()` 將「500 ms 內寫過大數字」連同「光毯未收」當**高優先級动态層喺度**嘅證據（呢兩項正係本幀注定貴嘅來源）⇒ 佢哺喺度同幀距塞死同時成立先降檔。見 §1 末條 |

`NaviUI.cpp:369-551,4422-4512`

### 5.2 FSD 光毯（carpet）

**顯示閘**：`gear=='R'` 恆 show；`gear=='D' && speed ≤ 25 km/h && |steeringAngle| > 5°`（**§122 修訂：顯示閘照舊 ±5°**——曾改 ±3 令細舵角時段重繪上升「好卡」、又將閃爍界去咗 ±3「古怪」，已回退）。**§122 退場 3 秒窗口**：D 檔 ≤25 且光毯顯示緊，若 show 翻 false 嘅唯一原因係舵角退回 ±5° 內 ⇒ 唔即刻收，俾 `FSD_EXIT_HOLD_MS 3000`（3 秒，唔係 5 秒），**窗口內照跟實時舵角渲染（用家：「不是停止」）**；再跨出 ±5° ⇒ 取消倒數無縫續命；倒數完 ⇒ 即時隱藏；速度跨 25／離開 D／R ⇒ 照舊即時硬切。P/N 永不。`NaviUI.cpp:4405-4431`

**幾何**：`halfW = 80`（總寬 **160 px**，66→80 加寬）；`maxHeadingRad = 55°`（40→55，實車話彎度唔夠）；`K = (angle/260)·55°`——**§138：260 而家只做斜率分母，唔再做 clamp**，舵角範圍放返去 **±360°**（實測 lock-to-lock −355…+356）。§132 把 clamp 同分母釘同一個 260 ⇒ 260..355 係**真死區 0.000 px/°**（用家實測回報「270..360 光毯冇郁」正係呢段）；§138 拆開兩件事之後同式再量（圓幕可見域質心、arc-length 加權）：0..260 0.217 px/°（**一格冇變**，§132 成果保留）｜260..360 **0.153 px/°、淨移 15.3 px、逐档單調**｜360 處彎度 76.2°（⇒ `maxHeadingRad` 語義係「260° 處彎度」，唔再係「滿舵最大彎」）。⚠ 代價：360 處中心線遠端 x=−33.7 出圓幕，但帶緣 39 取樣點仍有 30 個可見、可見 bbox 全喺屏內；`fsd_bbox_sim` 實測最壞幀反而**冇變差**（D 240° 147,256 px／67.8% 全屏，D 300° 142,516、D 360° 133,036——遠端出界令髒區縮細）⇒ 冇新增 push 成本。兩處 clamp（`updateFsdGeometry` 輸入＋`update()` 插值目標 `raw_angle`）**必須同值**，否則死區由幾何側搬去回舵側。`FSD_SAMPLES = 24`（§182，舊 §130＝12、更早 20——段數屬**幾何**彈藥：邊界折角 = `halfW·Δθ`，Δθ=K/N，12 樣滿舵時外緣甩 ~6.4 px、24 樣收到 ~3.2 px；性能帳照舊：底帶成本綁總 fill 面積唔綁段數，§130 實測 quad 9–10 ms 冇落）⇒ 25 個取樣點，等曲率弧 `dx=(1−cos Kt)/K·466`、`dy=sin Kt/K·466`。⚠ §182 掃描線改食**未 snap 嘅 Q8 邊界**（`s_fsd_edge_q8`），整數 `s_fsd_pts_l/r[]` 仍然照填俾標尺／箭嘴／bbox 食；`fsd_bbox_sim` 最壞幀隨 `FSD_BB_PAD` 3→5 變做 **148,188 px／68.2%**（+0.6%，增量全部來自 PAD，段數加密本身對 blit 面積零成本）。
**淡入淡出**：`s_fsd_opa` 每 60 ms 步 **+85**（≈3 步 ≈180 ms 到 255）；**淡出＝即時归 0**（§108 特意取消 fade，因為任何非零 opa 會逐幀弄污光毯、擋死速度 tile 快路徑）。
**畫布**：canvas 466×466 `TRUE_COLOR_ALPHA`，PSRAM **651,468 B**；清屏改逐行 memset，只清 `dirty_prev ∪ geom_bb`（靜態幀 ~61 KB / 9.4%）；弄污區 = 幾何外接矩形 **±`FSD_BB_PAD` px**（§129：舊 ±6→±3；**§182：±3→±5 ＝ 3 ＋ 邊線羽化 taps 2**），且 prev／curr 兩條帶**分兩次 `lv_obj_invalidate_area` 提交、唔合併聯集**（等 LVGL 管理兩塊細髒區，杜絕掃舵時 blit 中間空白帶）。⚠ §182 紅線：羽化那 2 px 一定要喺 clear／invalidate 區之內，少咗就係 §140b「清咗書記、冇清畫布」嗰類殘影。

| 圖元 | 寬 | 近端色 | 遠端色 | opa 近→遠 |
|---|---|---|---|---|
| 底帶（**24** 塊凸四邊形，§182 舊 20→12→24） | — | D `#00D2FF`／R `#FF1E38` | 同色 | D 80→40／**R 110→55** |
| 邊線 ×2 | **3 px** ＋ **§182 外側 2 px 預乘實色羽化帶** | D `#00FFFF`／R `#FF3B30` | 同色 | 235→**117** |
| 中線 | **已删，唔畫**（`ctr=` 恆 0） | — | — | — |
| 5 條橫標尺 | k<3 ⇒ 2 px，else 1 px | 見下 | | 240→120 |
| 尾部方向箭嘴 | **6 px**，2 條線 | D `#7FE8FF`／R `#FF5C54` | — | 固定 **200**（只乘全域 fade） |

* 遠端一律 = 近端 × **`FSD_FAR_PCT = 50`%**；線性 `seg_opa(near,far,i)=near−(near−far)·i/(FSD_SAMPLES−1)`（§182＝/23）。
* 標尺位置 sample index **§130 自適應公式** `idx = FIRST + k·(LAST−FIRST)/4`，**§182 常量歸一 `FIRST = FSD_SAMPLES/4`**（舊寫死 3 嘅語義係「弧長 25%」唔係「第 3 格」）⇒ 24 樣下 `{6,10,14,18,23}`，R 檔反轉，物理位置同舊 12 樣 `{3,5,7,9,11}` 逐格對齊；舊硬編碼 `{3,7,11,15,18}` 係 20 樣手挑位；**D 色阶** `#00E5FF #38BDF8 #00B4FF #0090FF #0066CC`；**R 色阶** `#FF1E38 #EF4444 #F59E0B #FBBF24 #38BDF8`。
* 箭嘴：tip 沿切線往回 **6 px**（§153，舊 14＝「唔貼邊」根源之一），翼長 `back 42 px`、張角 `spread 30 px`；由遠端往回**逐格 8 子格連續回溯**（§153）到搜索下限 **`FSD_ARROW_MIN_IDX = FSD_SAMPLES/4`**（§182 常量歸一，舊寫死 3 同一語義），要求 3 點全部 `r ≤ 226 px`（233 屏半徑 − 7 px 筆畫/AA 餘裕）。
* **§182 抗鋸齒三件事**：① 段數 12→24（消「多邊形折角」：折角幅度 `halfW·Δθ`，Δθ=K/N，6.4→3.2 px）；② 掃描線頂點改食 **Q8（1/256 px）**（`s_fsd_edge_q8` ＋ `fsd_cv_span()` 全整數交會；跨欄規則一字冇改 ⇒ 底帶／標尺／箭嘴像素集合同舊口徑一致，消咗「頂點 snap ＋跨欄 ceil/floor」兩層量化中嘅第一層）；③ 兩條霓虹邊線外側 **2 px 羽化**：`主色 → 60% → 25% → 黑`，`pen`（幾何邊界越過最外一格像素中心嘅亞像素量）≥2/3 落兩格、≥1/3 落一格 ⇒ 帶體寬度跟亞像素連續變化。⚠ 羽化用 `fsd_feather_lut()` 出嘅**預乘 RGB565 實色**＋`fsd_cv_px_solid()`（alpha 恆 255、唔讀 dst、唔靠全屏 RMW），并且全零時把最強通道 LSB 抬返 1——呢條唔係美觀選擇，係**直寫模組咬合契約**：`BleGalaxyRadar`／`ChargeEnergyField` 嘅複寫全係（§184 之前第三粒係 `AeroGyro`，已連檔拆走） `if (*px == 0) *px = col;`，而次序係 LVGL 先複寫、直寫後落筆，羽化只要量化返 `0x0000` 就會俾粒子啃走一格。⚠ 取捨：呢 2 px 外環係實色遮罩、唔係真透射（背景亮時睇落係「暗一圈」）。代價：每段重建一對 LUT（2×64 格）＋邊線呼叫 24→48 條自帶 `sqrtf` ⇒ 估算 +0.5~1.5 ms／次光柵化（**未量**，收數睇 `[FSD86] edge=`）。
* **像素寫入**：`fsd_cv_px` 存 **straight alpha**（§117①② 撤銷 §108「pre-multiply 落純黑＋alpha 恆 255」——佢令半透明底帶變實色黑洞，實車睇落＝背景唔透＋光毯「撕裂」食穿背景圖）；blit 由 LVGL software blend 承接，色階由 **8×8 Bayer 有序抖動**（值 = LVGL 矩陣 − 32 ⇒ ∈[−32,+31]，索引 `(y&7)<<3|(x&7)`）壓住；段重疊走 straight-alpha src-over（outA = a + da·(1−a)）。**§123A**：底帶凸四邊形改**純寫入 scanline 快路**（§182 改名 `fsd_cv_band_q8`，舊 `fsd_cv_poly_wo`；構造上 da 恆 0 ⇒ 唔使讀 PSRAM；每幀預建 64 相位 dither LUT `dither_lut[((y&7)<<3)|(x&7)]`，逐像素查表免逐像素算）；src-over 慢路（邊線/標尺/箭嘴）`/255` 改 `fsd_div255`、`/outA` 改 `recip4096` 定點乘（誤差 <1 LSB，淹唔喺 ±31 抖動窗入面）。
* **節流**：`FSD_MIN_UPDATE_MS_BASE = 45 ms`（~22 fps，舊 150）、`MAX 1200`、`BACKOFF_GAP 300`；Update 幀距 ≥300 ms ⇒ cad ×2（>500 ⇒ ×4）封頂 1200，**§123C：連續 8 幀（舊 32）平靜 ⇒ ÷2 回落**；角度噪音閘 `FSD_ANGLE_DEADBAND_DEG = 1.5°`（舊 3°，唔准調低）；角度插值 **§130（取代 §123B）：`|Δ|≤6°` 直接 snap，`>6°` 推進 `max(5°, 0.65|Δ|)`**（清場實測物理幀率 ~1–1.5 fps，舊 `6–25°×0.6／>25°×0.8` 下 40–60° 急舵要 2–3 幀 ≈1.5–3 s 先收＝「一格一格」大階梯來源；新口徑 60° 3 幀收、下限 5° 保證每步睇到郁）；速度數字將郁＋幀距 ≥120 ms ⇒ 光毯幾何**讓一幀**（最長讓 1 幀），**§123D：`|Δ|>15°`（快速打舵中）豁免讓幀**——泊位減速時數字每幀都郁，舊寫法「畫一幀讓一幀」會將光毯 fps 直接砍半。

`NaviUI.cpp:646-692,1051-1217,1276-1437,1457-1521,1585-1677,3821-4020`

### 5.3 轉向指示弧

* 局部盒 **72×280 @ y93**（L x=0／R x=394）——消除 442×442 全屏重繪。弧中心 (233,233)、**radius 233**（筆畫帶 220..233，外緣黐屏）、**width 13**、唔 round。
* 左弧 **145°→215°**、右弧 **325°→395°**。外框黑底弧已刪（§100①）。
* **閃動＝跟硬件相位**（§117③，取代 §101⑤「恆亮唔閃」）：單邊／雙閃一律 `isTurnLeft/Right`（淨亮拍，raw76 indicator==2）判可見 ⇒ 同車身方向燈 100% 同節奏（≈1.43 Hz）。
* **恆綠 `#00FF66`**：**§187（用家「方向燈和雙閃燈第一次會閃橙色」＋揗咗「全程綠色」）**撤 §144②「新會話第一閃琥珀」窗口——第一閃同之後每一閃都係綠，顏色同閃爍相位脫鈎。可見性照食 `car.isTurn*`（`indicator==2`，唔加軟體時鐘）；原本嗰組「會話邊沿＋亮拍邊沿」狀態機連 `TURN_AMBER` 常量一併刪走，`navi_set_arc_color` 讀回閘令逐幀同色零寫入。

### 5.4 車門弧（6 區＋前備箱／後備箱）

`ARC_BAND_R = 233`，每區一对：黑底弧 **w16** ＋ 紅芯 **`(255,30,56)` w11**，margin 2 px，池最大 24 節點。

| 區 | 角度 | 觸發 |
|---|---|---|
| 前備箱 Frunk | **250–290**（頂） | `frunkOpen` |
| 前左（車門） | **190–240** | `doorDriverOpen` |
| 前右 | **300–350** | `doorPassOpen` |
| 後左 | **120–170** | `doorRearLeftOpen` |
| 後右 | **10–60** | `doorRearRightOpen` |
| 後備箱 Trunk | **70–110**（底） | `trunkOpen` |

車門弧最後建立 ⇒ 蓋住 rim_layer 所有其他指示弧（用家「提示唔准被遮」）。

### 5.5 BSM 盲點（兩層：弧 ＋ 漸變帶）

| 層 | L1 | L2／hazard 併發 |
|---|---|---|
| 邊弧（§124 加長：L **115–245°**／R **295–425°**，舊 130–230／310–410；方向燈 145..215／325..395 同徑遮擋 ⇒ 每端 +15°） | **橙 `#FFA500`（255,165,0，§117⑥ 撤 §100 鮮黃）、w 12** | **紅 `#FF1E38`、w 32** |
| 漸變帶 72×280 | **6 條豎帶 × 12 px**，由屏邊向內遞淡 `v·(6−i)/6`；橙 | 紅 |

* 驅動值：hazard（同側打燈＋盲點）⇒ 弧跟硬件閃、帶 `v=255` 亮拍／`80` 暗拍，lvl 2；純盲點 ⇒ 帶 `v=205`(L2)／`120`(L1)。
* 重繪閘：`|Δv| ≥ 25`（且同零/非零類）或 lvl 變。閃爍性能下限 note：half-cycle 500 ms。

### 5.6 AP / Autopilot（環 ＋ 頂帶，兩層同時）

**`s_arc_ap`**（464×464、135→405° U 弧、底部開口）：

| 級別 | 條件 | 色 | 閃週期 | 寬 |
|---|---|---|---|---|
| Take over | `apStateCode==14` FAULT 或 `apMainState==7` | `#FF1E38` 紅 | **250 ms** | **14** |
| Quit soon | `apHandsOnCode ≥5` 或 `apStateCode==8` 或 `apMainState==6` | `#FF9500` 琥珀 | **400 ms** | **12** |
| Attention | `apHandsOnCode 3–4` 或 `apMainState 3–5` | `#00A8FF` 藍 | **500 ms** | **12** |
| ACC only | `apSteeringState==1` | `#4F4F4F` 灰 | 恆亮 | 7 |
| AP engaged | — | `#00A8FF` 藍 | 恆亮 | 8 |

閃 = **§127 Exp-B「最小保持狀態機」**（舊 `(now/period)%2==0` 相位推算已淘汰）：進入閃爍或換週期即重新錨定（第一拍必亮），之後淨係當 `now − 上次實際翻相 ≥ period` 先翻相、翻相時刻錨喺真實格時。動機：格週期 ≈2×半週期時 modulo 口徑會整拍漏閃（aliasing）＋最遲慢一幀先翻相；新口徑翻相頻率結構上 ≤ 舊版（唔會多過一半推送）。用 HIDDEN flag 切 ⇒ 最多半個週期一次整屏弄污。需要 `gear=='D'`。`250/400/500` 係**自訂視覺參數，未實車校準**。**§128：呢個口徑已由 AP 環一處提升成全域共用件 `blink_hold_step()`（`NaviUI.cpp:751`，見 §1 末兩條），AP 頂帶／AEB／交通燈雙閃／TPMS／R 邊框／哨兵全部改食佢。**

**`s_ap_warning_box`**（466×140 @TOP_MID）：§115② 起為**單盒垂直漸變**（舊 10 條 466×14 sub-band＋`AP_BAND_FADE` 已刪）：頂=`端色`、底=`端色×16/255`、`LV_DITHER_ORDERED`，整盒 `bg_opa = base`。黑底上同舊逐帶 alpha 階梯像素等價；已知代價＝底段近黑薄紗會蓋重疊區（枱架觀察項）。
* Take over：紅 `#FF1E38`，base **250 ms pulse `LV_OPA_90 ↔ LV_OPA_40`**（§128：`blink_hold_step(s_apband_hold, 250)`，翻相錨喺真上屏；舊 `(now/250)%2` 已淘汰）。
* Quit soon：琥珀 `#FF9500`，base **`LV_OPA_50` 恆**。
* 帶內方向盤圖形：36×36 @TOP_MID(0,20)；ring 30×30 border 4 px `#FF1E38`、hub 12×12、3 條輻條 10×3／3×10。純裝飾。

### 5.7 AEB（全屏紅底，喺所有字之下）

* 訊號：`car.fcwWarning`（raw76 2-bit @bit224，0..3）。
* **0/1 ⇒ 隱藏**（level 1＝「偵測到但風險未成立」，特意唔顯示）；**2 ⇒ 恆 `LV_OPA_40(102)`**；**3 ⇒ 300 ms pulse `LV_OPA_40 ↔ LV_OPA_90`**（§128：`blink_hold_step(s_aeb_hold, 300)`；**級別跨越時重錨定**——st 2↔3 切換會清 `was_active`，所以每次入 3 級第一拍必係亮）。
* 層：466×466 circle，**豎向漸變 `#FF1E38`(頂) → `#180004`(底)** 全 466 px 長，`bg_dither_mode = LV_OPA…` ⇒ **LV_DITHER_ORDERED**（唔係 ERR_DIFF，代碼為準；ERR_DIFF 會動態分配、heap 緊時**靜默 fallback 冇抖動**）。冇 fade-out， opa 只喺級別跨越或相位翻轉時寫。

### 5.8 踏板／功率漸變帶 `s_pedal_layer`

* 載體係**功率** `car.powerKw`（= battV×current，＋輸出／−回收），唔係踏板角。
* 層：466×233 @BOTTOM_MID，**黑（頂＝屏中）→ 端色（底）豎向漸變**，`bg_opa = LV_OPA_COVER` 恆（漸淡靠黑端），`LV_DITHER_ORDERED`。
* **端色（§109② 已 ×0.72 抽暗）**：輸出 `PW_COL_OUTPUT = rgb(184,107,7) #B86B07`；回收 `PW_COL_REGEN = rgb(4,151,86) #049756`。
* **長度 §115② 連續高度**（舊 `pw_h` 8 級階梯已刪）：`h = |kW|·233/full`，`full = 135 kW`（輸出）／**81 kW**（回收）；門檻 `|kW| ≥ 1.0`；**下限 40 px**（圓幕底部和弦太窄，~29 px 睇唔到）、上限 233；**2px 偶數對齊**＋**EMA α=0.45** 平滑（新輪首幀直接對齊、唔由 0 爬；熄燈即時歸零）。
* **端色恆全飽和——功率只由「高度」表達**（深度階喺 §94④ 被否決）。
* 節流：寫入最快 **60 ms** 一次（舊 120）；**歸 0 即時**；改高度後必須重新 `align(BOTTOM_MID,0,0)`，否則向下長出屏。淨 D 檔。
* **§128 負載閘（`HUD_FRAME_GOVERNOR=1` 先生效）**：呢度係被閘嘅兩個低優先級**幾何**寫入之一——`gov_block_geo = !gov_lowprio_due() && target_h != 0`（`NaviUI.cpp:3576`）⇒ 光毯／車速數字正攞住幀預算時，高度步進壓到 200 ms 網格；**鬆腳／歸零同顏色（端色、opa）照樣即時**，contract 見 §1。旗標 0（全部出貨 env）時 `gov_lowprio_due()` 恆 true ⇒ 一個 bit 冇改。
* 加速/回收背景估測器（EMA 0.3、dt 鉗 50–2000 ms、進入 |a|≥0.8 m/s²／離開 <0.4、3 s 無速變 ⇒ 衰到 0、狀態穩定 ≥800 ms 先影響背景）：淨 D（§173：「非 HOLD」半條閘已連住 HOLD 顯示退場，HOLD 態照食實速差分）。

### 5.9 煞車

* **`s_brake_ring`**（466×466 circle，border `(255,59,48)`）：協議冇煞車壓力 ⇒ 用**車速斜率代理**，每 **300 ms** 取樣：`kphps ≥ 8.0` ⇒ **w14/opa255**；`≥3.0`（≈0.83 m/s²）⇒ **w10/opa190**；else **w6/opa110**。只喺 band 桶變先寫。（§加粗：用家「半透明紅色框加粗」⇒ 三檔粗細由 3/6/9 上調 6/10/14；opa 分級冇郁。）
* **`s_brake_light_arc`**：底部 90° 弧 **45–135°**、w3、`(255,59,48)`；`brakeLightOn` 翻 MAIN `arc_opa COVER ↔ TRANSP`（物件常駐，唔用 HIDDEN）。

### 5.10 大燈弧 `s_light_arc`

* 頂部 90° 弧 **225–315°**、w3。**高燈 ⇒ `#0A84FF` 藍**；**低燈 ⇒ `#C7C7CC` 銀**；熄 ⇒ HIDDEN。
* pack = hi·4 + lo·2 + fog；霧燈文字路徑**永久隱藏**；高燈「HIGH BEAM」文字**刻意唔畫**（b26 bit4 語義未解，自動遠光常 1）。

### 5.11 交通燈圈 `s_traffic_light_circle`（D 檔低速）

* 閘：`gear D && speed ≤ 25 && distance < 254 && state∈{1,2}`（raw76 `tcControlLightState/Distance`）。
* **尺寸 = 距離反比**：0 m ⇒ **419 px**（90% 屏）、≥100 m ⇒ **100 px**，線性 `100+319·(100−d)/100`；跟隨器限速 **`TL_GROW_PX_PER_S = 150 px/s`**（100→419 ≈ **2.1 s**），寫入最快 60 ms 一次，鉗 100..419。車速 0 ⇒ 直接跳 419。**§128**：呢度係第二個被負載閘管住嘅低優先級**幾何**寫入——`set_size` 多加一個 `gov_lowprio_due()` 閂（`NaviUI.cpp:3786`），降檔期最快 200 ms 先改一次大細；**色／opa 唔經閘**（照樣按閃爍節拍寫）。
* 色：紅 `#FF1E1E` `LV_OPA_60`（暗拍 20）；黃 `#FFDC00` `LV_OPA_90/30`；綠 **`#16B83A`**（§121 用家「暗少少」＝原 `#1EFF50` ×0.72，`TL_COL_GREEN` 常量；常態＋閃爍第二下同色）`LV_OPA_90/30`。
* **紅→綠邊沿 ⇒ 闪 2 下**：600 ms 一拍（300 on + 300 off），**第 1 下黃、第 2 下綠**，理想 wall 全程 1200 ms。**§128 改最小保持＋按「真上屏亮拍數」收口**：`blink_hold_step(s_tl_hold, TL_FLASH_ON_MS=300)` 翻相、`s_tl_flash_count` 只喺「亮拍真係上咗屏（`flash_visible && !s_tl_prev_on`）」嗰一刻先減 ⇒ 黃、綠**兩下都画過先散會**（舊版喺 1200 ms wall 窗口下，慢幀會令第二下（綠）根本未上屏就收工，用家只見到黃）；收工條件 = `count==0 && !flash_visible`（第二下暗拍完成）。**兜底**：超過 `TL_FLASH_PERIOD_MS*8`（= 4800 ms）仍未收工 ⇒ 強制散會＋`was_active`／`s_tl_prev_on` 复位，唔容許尺寸凍結窗口被拖成無限。翻相頻率 ≤ 舊版 ⇒ 紅線 2 唔食多失效。sim 鏡像 `overlay.ts`（`sTlFlashRun`／`sTlHold`／`sTlPrevOn`）。
* **§118 閃爍凍結＋§127 Exp-C 光毯退避**：凍結條件 `tl_flash_active || s_fsd_opa > 0`——(a) 雙閃未散会（**§128：判詞由「wall 1200 ms 窗口」改成狀態機旗標 `s_tl_flash_run`**，即「還有拍未真上屏」，跟雙閃实际壽命一致）、或 (b) **光毯喺屏（淡入中／淡出中／全開都算）**期間，**尺寸跟隨器唔步進、唔寫 set_size** ⇒ 成個圈定大細純粹黃/綠閃；窗口過咗先續接連續收細（跟隨器狀態冇清）。**(b) 動機**：交通燈圓係 466×466 全幅物件，set_size ⇒ 整屏失效；光毯條帶本身已經每幀弄污全寬，閃爍期再疊「每 60 ms 縮尺寸」＝脏區放大而冇新資訊。**凍尺寸唔凍色**（色／opa 照寫）。舊版喺閃爍期照樣每 60 ms 縮尺寸（變綠起步 ⇒ 目標由 419 跌返距離值），幾何縮細＋opa 閃重疊 ⇒ 用家見「成個圈唔係同時閃」。驗證場景 `inject_scenarios.py traffic_light`（5 s 一輪、紅→綠起步同閃爍窗口重疊，30 s 內觸發 6 次）。web sim 鏡像 `overlay.ts`（`TL_FLASH_PERIOD_MS`；§127 起凍結讀 `fsdOpa()>0`，因 render 次序慢一幀 ≤16 ms，對判詞無影響）。

### 5.12 TPMS 四角膠囊

* 82×28、radius 14，@CENTER **dx ±115**、**dy −138（前）／+125（後）**；代碼 FL/FR/RL/RR ms12 `#8A93A0` ＋數值 ms18 白＋「PSI」ms12。
* 換算：Bar = raw·0.025；**PSI = round(Bar × 14.503774)**。有效閘 `tpmsReceived && v>0.0 && v≤5.0`；無資料 ⇒ **膠囊隱藏，永不顯示佔位符**。
* 閾值：**低 < 2.5 Bar（≈36 PSI）** 或 warning flag ⇒ band1；**高 > 3.2 Bar（≈46 PSI）** ⇒ band2。
* 樣式：band1 bg `(120,8,16)`／border `#FF1E38`／白字；band2 border `#FF9500`／字 `#FFBE5A`；normal bg `(12,14,18)`／border `(58,64,74)`。
* **低壓兩段硬閃**（§119 正字：舊稱「呼吸」易同已取消嘅充電環呼吸混淆——佢係 500 ms 拍**兩級跳**唔係漸變）：4 輪共用同一個 `BlinkHold`（**§128 `blink_hold_step(s_tpms_hold, 500)`**，舊 `(now/500)%2` 牆鐘相位已淘汰；每拍 500 ms 且錨喺真上屏），bg_opa **215 ↔ 70**（正常恆 180）。高壓＝琥珀恆亮唔閃。**淨 D 檔、且淨故障時先可見**。⚠ **§128 負載閘明確豁免呢度**（`HUD_FRAME_GOVERNOR=1` 都唔閘）：佢係胎壓告警，唔係低優先級装饰——閘咗等於慢幀之下收咗一次警告。

### 5.13 車頭朝向三角（導航用）

`lv_layer_top`，盒 40×40，位置 = 中心 (233,233) 半徑 **213** 上 `cx=233−213·sin(h)`、`cy=233−213·cos(h)`（§117⑦：實車證 raw76 heading 係**逆時針**（90=西），角度取負做水平鏡像，舊「90=東右」口徑反轉）；三角高 **20 px**、底 **16 px**、兩翼 ±120°；色 §136 純黃 `#FFDC00`（§116② 冰藍 `#00E5FF` 已被用家推翻）。只喺 `vehicleHeading` 變先更新；每次入 D ⇒ `move_foreground`。

### 5.14 溫度膠囊（§114 藍/橙雙粒）——**§180 全檔位刪除**

⚠ **§180（2026-10-21，用家「取消温度顯示」）：呢粒已經由固件移除**——建檔段＋每幀更新段＋`TEMP_PILL_*` 五粒常數＋`s_temp_in_last`/`s_temp_out_last`／`s_temp_grp_hidden` 全部唔喺 `NaviUI.{h,cpp}` 裏面；`lv_ic_fan`／`lv_ic_sun` 兩張圖都唔再俾本模組引用（`.c` 檔留倉，`--gc-sections` 唔計落出貨映像）。下面嗰段係**刪除前規格**，保留只為對帳 §112／§114／§116／§117／§119／§125／§145 嘅歷史判詞，唔准再當現行。

車內粒**藍漸變** `#2A6EA6→#0E2E45`（邊框 `#8CC6F0`、風扇圖標）、車外粒**橙漸變** `#4A2A08→#B96A16`（邊框 `#F0B267`、太陽圖標），膠囊 **88×26（§125 加長，舊 72）**；數字**恆白**（§145 用家「取消温度變色顯示logic」⇒ §112 色帶 >25 紅 `#E85C5C`／<18 冰藍 `#6FB6FF` 已廢止，`temp_band_color()` 刪走；膠囊底色係唯一色語意）。槽位：**P 檔常駐** @CENTER(**∓48**,+92)（y 312..337）；**R／N 頂槽** y 60..86；**D 檔一律隱藏**（§117④，取代 §116④d「AP 頂帶 active 先收」——用家：行車中無意義）。write-only-on-change：整數 °C 冇變 ⇒ 零寫入；成組顯隱記於 `s_temp_grp_hidden`。`NaviUI.cpp:2352-2392,3545-3608`
**限速牌**：`ms16 @CENTER(0,−158)`，超_speed 閃 `250 ms 紅 #FF3038 ↔ 白` 嘅碼保留但**硬 disabled（`lim=-1`）** ⇒ 而家唔會上屏。

---

### 5.15 【§S3】動態 G 值球（Sport Chrono 式靶心）——**§184c 連檔拆走（2026-10-22）**

> **本節已成墓碑，唔係規格書**：用家直令「全面刪除 g force 效果」⇒ §148 撤回之後留低嘅代碼本體
> （`HUD_GMETER` 四段 `#if`／`GM_*` 常數／sim `gmeter.ts`）本次一併拆走。本倉固件同 sim
> 兩邊構造上零 G 載體；`[GM]` 取證行唔會再吐（「冇 `[GM]`」係事實，唔係取證面壞）。
> 復舊（唯一正路）：`git show 532a738^:src/NaviUI.cpp`／`:src/NaviUI.h`／`:src/HudFeatures.h`／
> `:tools/hud_web/lib/hud/sim/gmeter.ts`。⚠ 唔准用「G 球」「靶心」等名義重開；
> `car.accelLongitudinal/accelLateral` 照屬 raw76 協議帳，但唔准拿佢哋砌第二份 G 視覺。

## 6. 跨檔位／全屏效果

| 效果 | 規格 | 觸發 |
|---|---|---|
| **檔位徽章彈跳** | 每次切檔 **150 ms**：0–75 ms `transform_zoom 256→320`、75–150 ms `320→256`；盒 48×44、radius 12、border 1、@BOTTOM_MID(0,−44)，字 ms22。色：D `#00E676`/bg `#052814`；R `#FF6478`/bg `#320A0F`/border `#FF1E38`；N `#FFB432`/bg `#281905`/border `#FF9500`；P（死碼，徽章隱藏）`#40A0FF`/bg `#0A193C`/border `#0070FF`；全部 `bg_opa LV_OPA_80` | `NaviUI.cpp:2694-2705,4550-4596` |
| **哨兵全屏閃** | `lv_layer_top` 466×466 circle `#FF1E38`；**§128：150 ms 亮 + 150 ms 熄 ×3 ⇒ 全程 ≥900 ms（按實際成幀計，幀越慢拖越耐）**；舊「160 on/140 off ＝ 壁鐘固定 900 ms」已淘汰——狀態機只容對稱半週期，且收場改由「**暗拍累計滿 3 下**」（`s_sentry_offs >= SENTRY_BLINKS`）判定，唔再靠 `el >= SENTRY_TOTAL_MS`（慢幀之下舊版 wall 窗口會閃唔夠三下）；亮 `LV_OPA_80(204)`／熄 `LV_OPA_10(26)`；只喺相位翻轉寫（≤8 次全屏推送）；active 期間豁免降頻＋阻熄屏 | **淨 `~SENT` 台架**；`sentryModeState`(3u@bit104) 已解碼但**渲染閘 deliberately 未接**（實測只證得 0=關閉/行車、1=武裝待命；「被觸發」係邊一格未實證）。sim 鏡像 `overlay.ts`（`SENTRY_TOGGLE_MS`／`sSentryHold`／`sSentryOffs`） |
| **落車告別圖 §96→§120v2** | 熄屏「決定」（4 證據＋`displayOn`）一字冇改，只將 `0x51=0`＋`0x28` **延後 `HUD_FAREWELL_MS 5000`**；top layer 擺純黑 466×466 `LV_OPA_COVER`（即刻慳電＋掩蓋凍幀）＋ `lv_bg_farewell` **430×325** RGB565（279,500 B flash，§118 換圖：neon 側視車身，近黑地板壓純黑）@ **(18,78)**；**§120v2 動畫（用家：「24 段好卡～參考充電動畫」⇒ 改連續掃）**：① **彩色外框＝連續掃描**——`sweep_end = 270° + el×360°/5000 ms`（四捨五入），16 ms tick 每幀 ~1.15°（r232 上 ~4.7 px 步），**5000 ms 填滿＝倒數到期即熄屏**；色相由 **72 片×5°** 切片分擔（HSV 0→255 循環一圈，5° 色阶肉眼冇格），每片「只佔自身外接矩形」嘅自繪 box＋DRAW_MAIN `lv_draw_arc(start..live_end)`（`create_arc_helper` 同款）：每幺只淨得「頭片」`live_end` 變 ⇒ 只髒佢嘅細框，其餘 71 片零寫入；**空切片（live_end≤start）必須早退**（LVGL 8 把 start==end 當整圈畫）；外緣 r=232、筆畫帶 [224,232]（同充電環 R_OUT 黐邊）；② **中間圖片 1 秒漸入**：`img_opa` TRANSP→COVER 分 16 級（~62 ms/級、寫只變更）；③ **節拍豁免**：告別期 park_idle 恆真 ⇒ `hudFarewellActive()` 加入 `anim_must_be_smooth`，冇佢就跌入 P 檔 50 ms 檔（每步 ~11°＝v1 鬧卡元兇之一）。枱架證：掃描中段 `n=48–63 推送/s`（v1 得 5–7）、`px_max` 17k–36k、`t_max` ≤4.8 ms。一次「亮→熄」只 show 一次；任何喚醒證據即時 `hudFarewellStop()`；行車中結構上睇唔到 | `main.cpp:334-372,1330-1560,2386-2396`；`~BYE` 枱架預覽 |
| **日夜亮度** | 夜間判據＝大燈 ON **或** lightSwitch ∈{ON,PARKING} **或** 車機深色主題（`isDarkMode`, bit66）；`0x51 = displayBrightness(0–127, bit67)×2`，夜間 floor **75**、日間 ×2 **+56** floor **200**，cap **254**；`HUD_BRIGHT_DAY 200 / NIGHT 75 / DAY_BOOST 56`；夜間時窗 19..06（車機唔在時先 fallback） | `main.cpp:310-325,1718-1763` |
| **熄屏 4 證據** | ev1 link 靜默 ≥**8 s** ＋ P＋0；ev2 零封包 ≥**180 s**；ev3 內容指紋凍結 ≥**120 s** ＋ P idle；ev4「全門關」邊沿後 ≥**45 s** 無重開；＋ raw76 `displayOn==0`（單向，=1 永不喚醒）。**行車中永不熄屏**（硬紅線）；任何門開＋新封包＝硬喚醒 | `main.cpp:297-325,1560-1696` |
| **喚醒次序 §97** | off→on 邊沿：先壓住 `0x29`，invalidate 整屏，等**真·新幀入咗 GRAM** 先 `0x29`（否則見到瞓前凍幀）；逾時 `HUD_WAKE_FRAME_MAX_MS 500` 照熄燈補救（log `wake=NNNt`） | `main.cpp:362-364,1779-1818` |
| **Boot 藍屏** | 面板先於一切：`gfx->begin(80MHz)`→`displayOn()`→`setBrightness(0x80)`→**`fillScreen(BLUE)`**（黑＝分唔清死咗定熄屏；藍屏＝活咗但卡住）。`setup()` 入面**絕唔 BLE connect**（最壞 12.7 s block ⇒ 13.7 s 黑屏似死機） | `main.cpp:2285-2306,2532-2545` |
| **開機自測（§130 已取消）** | 用家指令：「開機畫面全部外框都顯示幾秒」呢條要求撤回 ⇒ **調試版都唔跑**假訊號自檢。舊行為（`HUD_DEBUG_UI=1` 首 1500 ms 將所有指示弧／轉向／BSM／TPMS 全部著一輪＋1500→1800 ms `fade_k` 逐幀 ±20 淡出）連同 `in_self_test`／`fade_k`／`s_boot_time` 一齊由 `NaviUI.cpp` 刪除 ⇒ 屏上任何指示只由真實 raw76 訊號驅動；`apply_indicator` 得返「即時 COVER↔TRANSP」一條路徑（行車階段本來就冇逐幀 fade）。web sim 同步（`overlay.ts` 冇 `IN_SELF_TEST`） | `NaviUI.cpp:3236-3241,4050-4082` |
| **撕裂探針 `~SEAM`** | top layer 466×6 純白 `LV_OPA_COVER`，**每 40 ms 落 8 px**（≈2.3 s 一圈），背黑 `LV_OPA_90`；預設 **20 s**、上限 60 s；**非 P 檔或車速 ≠ 0 即時自動退出**；正常見「一條」線，寫入途中俾掃描 cross ⇒ 斷成「兩條」 | `main.cpp:1192-1302` |
| **掃描線閘 `~SL`/`~SLF`（判死）** | 原意：推 rect 前讀 CO5300 `0x45` 掃描行，等佢離開 `[y0−24, y1+24]` 先開窗，封頂 **34 ms** 強推。**21 組 framing 實證面板永不驅動 MISO ⇒ Route A dead，預設 OFF**，碼變死碼 | `main.cpp:562-657` |

---

## 7. 外部 LED 燈帶（Zengge IOTBT）

⚠ **兩件必讀前提**（唔睺呢兩條就會寫錯規格）：
1. **冇分區／冇逐 LED 地址**。`3B A1` 將**全條 140 LED 設同一色**；`ZONE_LEFT/RIGHT` 同 `sideOnly` 只係 reject 閘＋TL$ 舊代碼兼容，`encodeEffectPreset` 從來唔將 zone 編入 bytes。`LedLink.h:56-60`
2. **所有效果已退化為靜態色**：`mode`／`timingMs` 欄位**從未上線**（死 metadata）。原因：`E1 03`（Segment HSV）會被 controller 自身 effect mode 循環覆蓋（實測「黑白紅循環」），`3B A1` 先避得開；動態時序要反推 `E1 01` 場景命令，**仍未破解**。`LedLink.h:27`、`LedLink.cpp:168-181`、`ZENGGE_VERIFICATION_REPORT.md:83-89`

### 7.1 優先級仲裁（單贏家 `consider` 樹，數字越小越贏；`<` 嚴格 ⇒ 平手時先考慮者贏）

| 名次 | 效果 | prio | 色（RGB → wire HSV） | 觸發 | 原意（死）|
|---|---|---|---|---|---|
| 1 | **FX_AEB** | 15 | OrangeRed `#FF4000` → `07 64 64` | `fcwWarning==1 \|\| 2`（雷達項死碼） | FLASH 120 ms |
| 2 | FX_HARD_BRAKE | 20 | Red `#FF0000` → `00 64 64` | `moving && (decel300ms ≥8 \|\| (brake && decel1200ms ≥3))` | FLASH 50 ms |
| 3 | FX_BSM_STRONG | 45 | Red | `blindSpot && 同側 turn` 或 `level==2` | FLASH 350 ms |
| 4 | FX_BSM_WARN | 50 | Orange `#FF8000` → `0F 64 64` | `blindSpotLeft\|\|Right` | FLASH 500 ms |
| 5 | FX_DOOR_OPEN | 52 | Yellow `#FFFF00` → `1E 64 64` | 任何門/前備箱/後備箱 | FLASH 120 ms |
| 6 | FX_TURN_L / R | 55 | Green `#00FF00` → `3C 64 64` | `isTurn && !bothTurn` | FLASH 500 ms |
| 7 | FX_HAZARD | 58 | Yellow | `isHazardActive \|\| bothTurn` | BREATH 1000 ms |
| 8 | FX_AP_EXIT | 64 | Red | `apStateCode 8\|\|9` | SOLID |
| 9 | FX_AP_WEAK | 65 | Blue `#0060FF` → `95 64 64` | `apEngaged && apAttention` | FLASH 500 ms |
| 10 | FX_AP_CRUISE | 70 | Blue | `apEngaged` | RAINBOW 3000 ms |
| 10= | FX_CHARGE_FLOW | 70 | `chargeColor(SOC)`：≤8% 紅／≤20% 黃／>20% 綠 | `isChargingNow` | FLOW 1000 ms |
| — | 基礎態 Ambient | 最低 | 車燈著 ⇒ 淨白 `#FFFFFF`（`ambientLightColor` 恆 0xFFFF ⇒ 實際永远白）| `isHeadlightOn` | SOLID |
| — | Stop | — | 熄 | 無效果＋無車燈 ⇒ `3B 24` | — |

**從未觸發嘅 4 個 enum**：`FX_WELCOME`(5)、`FX_AP_STRONG`(12)、`FX_OTA_PROGRESS`(15)、`FX_CRUISE_STEADY`(16)。
**其他時序**：仲裁每 **100 ms** 最多評一次；只有變化先發送（`want != lastFx || zone != lastZone || rgbChanged`）；**冇 fade、冇 hold、冇 hysteresis**（硬切色）。煞車檢測用 8 格 speed ring、每 ≥100 ms 一格。亮度跟隨 `bri = displayBrightness×100/127`（0..0x64），**`|Δbri| ≥ 8` 先重發**；效果幟亮度**硬寫 0x32（50%）**。
**BLE 時序**：~~scan on 10 s／off 20 s~~ ⇒ **§180：`LED_SCAN_ON_MS` 10 s→3 s**（本進程得返一份 `NimBLEScan` 單例，10 s 窗正正係 P→D 卡 20 秒嘅元兇——詳見 §7.2）／off 20 s／connect throttle 30 s／backoff 5→60 s／keepalive 每 **5 s** 發一幀黑色靜態（防 controller 瞓）；boot 發一次 `3B 23` bri 0x32；**必須先 subscribe FF02 notify** 先肯收命令；發 `displayOn==false` 邊沿 ⇒ `3B 24`。
**§180 射頻擁有權（車況優先，三層讓路閘）**：`ledScanYieldRequired()` 依序判 ① `scan->isScanning()`＝物理上有人掃緊 ⇒ 硬讓（唔食任何節拍戳）；② 車況鏈 `carLinkWantsRadio()` 而家要射頻 ⇒ 唔准起燈帶掃描；③ 讓路逾時放行：一般 `LED_SCAN_YIELD_MAX_MS`，車況鏈搶緊時改用 **`LED_CAR_PRIORITY_MAX_MS` 60 s** 上限（=「唔准構造性餓死任何一方」嘅兜底，實車斷線 60 s 仲未連返，燈帶先至攞返一窗）。`LED_SCANNING` 之中俾車況打斷 ⇒ 即刻 `stopScan` 返 `LED_REST`；`LED_CONNECTING` 俾車況 priority ⇒ **喺食 30 s 節拍戳之前** break。
**線格式**：`00 seq 80 00 00 (len−1) len 0A <payload> ck`，靜態色 payload `3B A1 h s v 00 00 00 00 00 00 bri`＝全幀 **21 bytes**。

### 7.2 射頻擁有權：P→D「卡 20 秒」根因與 §180 三層讓路（本批）

用家判詞：「P 檔轉 D 檔有時會卡 20 秒左右～會唔會係因為 P 檔有藍牙掃描？令到原來接收訊號有 delay，請優化」。

**答：係藍牙掃描，但唔係 P 檔嗰個星系雷達。** 出貨 env 根本冇編 `HUD_BLEGALAXY`；而且 `requestObservedScanWindow()` 構造上要先有連線（佢食車況鏈**自己嗰份** scan callback），未連嘅時候起唔到窗 ⇒ 雷達霸唔到重連。真兇係**燈帶舊版嗰條 10 秒掃描窗**食住 `NimBLEScan` 單例，再夾埋重連引擎下面呢啲失效模式：

| 步 | 失效 | 位置 | §180 正解 |
|---|---|---|---|
| ① | `NimBLEScan` 係**進程級單例、一個 callback slot**：車況重連／燈帶掃描／§151 觀測窗全部搶同一份射頻 | `TeslaSerial.cpp:951`、`LedLink.cpp:566-584` | 擁有權判詞只准一份 ⇒ 新 `TeslaSerial::carLinkWantsRadio()`（`:1005-1019`），燈帶讓路閘、`[GEARLAG]` 取證、重連 watchdog **三個消費者食同一個答案**（§25⑦：第二份「好似射頻閒置」嘅條件就係分岔） |
| ② | `NimBLEScan::start()` 俾人搶緊時返回 `BLE_HS_EALREADY` **但照回 true、亦唔重新 arm duration**（庫源碼 `NimBLEScan.cpp:361-364, 386-389` 實證）⇒ 重連引擎以為成功，實際成個窗都冇掃過 | `TeslaSerial.cpp:860-868, 994-995` | `startNimBleFallbackScan()` 改回 `bool`：失敗即回滚 `m_lastReconnectAttemptMs = 0`（落返 10 ms 就可以再試，唔使等完整退避）；watchdog 入面「Reconnect attempt」印行節流到 1 Hz |
| ③ | 舊版喺**拒絕之前**就已經落 `s_lastNimbleScanMs = now`、又搶走 scan callback ⇒ **最長 ~10 s 空轉**（每 2 s 假試一次，次次冇窗） | `TeslaSerial.cpp:963-980` | 第一層 `pScan->isScanning()` 即刻 return false：**唔食節拍戳、唔改 callback**，戳只喺「而家真起掃」先落（`§25⑤` 未輪到 ≠ 用咗）；另加 1 Hz `[RADIO] ref=/ever=/pktgap=` 講明「呢輪冇窗」 |
| ④ | 燈帶讓路閘舊版判「車機**策略**話自己忙」，而 `car.isLinked` 斷線之後要 **12 s** 無封包先翻 false ⇒ 嗰 12 秒喺舊閘眼中等價於「唔使讓」，燈帶**正正喺車況鏈最要命嗰十幾秒**起掃 | `LedLink.cpp:539-556` | 判據改「**GATT 連線態** ＋ 封包靜默 ≥ `CAR_RX_STALE_MS` **3000 ms**」（`TeslaSerial.cpp:111, 1005-1019`）；`s_hasEverLinked`（`:107, 695, 1021`）做**枱架逃生口**：本開機從未收過 raw76 ⇒ 車況鏈構造上冇嘢要連，唔准霸住射頻（2026-10-12「串口一行 `[LED]` 都出唔到」死鎖嘅教訓） |
| ⑤ | `connectNimBleTarget()` 入面 `connect(2500)` 係**阻塞呼叫**，行喺 `taskReadSerial`（Core 1、10 ms、唯一 `xQueueOverwrite` 餵料者）⇒ 連線期釘住遙測主鏈，畫面包落「卡咗先至郁」 | `main.cpp:1451-1455` | 本批**唔改阻塞 connect**（要另起連線 task，風險大過收益）；改收「唔准喺車況鏈要射頻時俾燈帶插隊」：`LED_SCANNING` 中途俾 `s_carPriority` 打斷 ⇒ 即刻 `stopScan` 返 `LED_REST`（`LedLink.cpp:587-592`）；`LED_CONNECTING` 俾 priority ⇒ 喺**食 30 s 連線節拍戳之前** break（`:622-625`） |
| ⑥ | **上游 §173 已经收咗另一條尾**：`radioTick()` 離開 P 之後，**已經喺飛**嘅 1 s 觀察窗照掃完 ⇒ `releaseObservedScanWindow()`（`BleGalaxyRadar.cpp:810-818`、`TeslaSerial.cpp:1061`）。呢條同本表 ①—⑤ **唔係同一單账**：①—⑤ 係「燈帶霸成個 10 s 窗＋重連空轉」，§173 係「雷達自己嗰 1 s 窗尾」 | `BleGalaxyRadar.cpp:810-818` | 兩條合併落船，P→D 交棒由「雷達窗尾＋燈帶窗長＋EALREADY 空轉＋阻塞 connect 插隊」四段各自收口；本批**唔重複**亦**唔覆寫** §173 嗰條 |

**三層閘**（`ledScanYieldRequired()`，`LedLink.cpp:539-556`）：⓪ 車況鏈要射頻（`s_carPriority`）→ 讓；① `scan->isScanning()` 物理佔用 → **硬讓**（`s_yieldSinceMs` 歸零，唔計飢餓時長）；② 只係車機策略層忙 → 讓，但逾 `LED_SCAN_YIELD_MAX_MS` 放行**一窗**，而且 `d.scanHit`（車機已經搵到 TITA 要連）⇒ 讓路照守、`s_yieldSinceMs` 重新起錨。⓪ 嘅飢餓上限另用 **`LED_CAR_PRIORITY_MAX_MS` 60000**（`:243`）——比②長，因為「行車優先」係紅線，但唔准把燈帶結構性餓死；放行時印 `[LED] 車鏈優先逾 N ms 未讓完 → 放行燈帶掃描一窗`，每次放行重新計時（一窗一窗，唔係永久霸佔）。`s_carPriority` 由 `taskReadSerial` 每 10 ms 餵（`main.cpp:1455`、`LedLink.cpp:770-774`）。

**時序代價**：`LED_SCAN_ON_MS` 10 s→**3 s**（`LedLink.cpp:217-224`）⇒ 燈帶掃描佔空比 10/(10+20)≈33% 落到 3/(3+20)≈13%。燈帶唔靠呢條窗先連到——`ledLinkNoteAdvertised()` 嘅「順風車」路徑（車機將**每一條** scan result 轉交過嚟判 name／FFFF 服務）一字冇改。

**Flash／RAM 實數**（全部 `pio run` SUCCESS，非 map 推算；**合併後重砌**，兩邊都喺嚴格樹沙箱量：本批＝`git checkout-index -a --prefix`（staged 樹），基線＝`git archive origin/master | tar -x` ⇒ 兩份數同工具鏈、同 `.pio` 冷啓動，唔係跨輪拼接）：

| env / 版本 | RAM | Flash |
|---|---|---|
| `esp32-s3-devkitc-1` **origin/master 基線**（上游 HEAD，未食本批） | 145,752 B / 44.5% | 2,404,205 B / 65.5% |
| 同上＋**本批 §180＋§181 完成態**（＝出貨映像） | **145,728 / −24** | **2,376,801 / −27,404** |
| ~~`esp32-s3-devkitc-1-gyro`~~（姿態環枱架，上游 §172 新檔、`-cs` 已 upstream 刪；**§184 連 env 一齊拆走** ⇒ 呢行只係年代記，而家 `pio run -e esp32-s3-devkitc-1-gyro` 直接 unknown environment） | 148,040 / 45.2% | 2,383,865 / 65.0% |
| `esp32-s3-devkitc-1-blegalaxy`（雷達枱架） | 149,736 / 45.7% | 2,388,361 / 65.1% |
| `esp32-s3-devkitc-1-charge`（§170 向心場枱架） | 151,268 / 46.2% | 2,397,005 / 65.3% |

⇒ 合併後出貨映像嘅**淨账＝−24 B DRAM／−27,404 B Flash**：§2.2 三項刪除（時鐘／hero／溫度膠囊）返還嘅 LVGL 物件＋字形，食剩射頻治理嗰份加價之後仍係負數。合併前量過嘅**拆解**口徑照留（基準係 `fafb6b0`，隔住上游 §172／§173 兩輪字形改動，**唔當合併後淨項**）：版面三項刪除 −56 B／−29,184 B、射頻治理在其上再 **+16 B／+912 B**。⚠ 後三條係枱架 env，**唔係出貨映像**，且基線只量咗 default ⇒ 枱架行只報絕對數，唔報淨項。

**合併後工具面實數**（唔接 pipe 攞真 rc）：`tools/hud_simulator.py --selfcheck` **rc=0**、`tools/inject_scenarios.py --selfcheck` **rc=0**（scenarios=49 states=5034 silent_ticks=657 fields_known=128）、`tools/hud_simulator_v2.py --selfcheck` **rc=1**＝唯一紅格「SIGTERM 唔理嘅子工都要收口」。**呢格唔係本批造成**：同一棵樹嘅 A/B——`origin/master` 原版（完全未食本批）喺同一部機跑同一條 selfcheck，攞到**逐字一樣**嘅 `done=True rc=-1 alive=True`（`hud_simulator_v2.py:2537-2560` 嗰格 spawn `/bin/sh -c "trap '' TERM; sleep 10"`，Windows 構造上冇呢條路）⇒ 環境性既有失效；兩邊計數都係 **OK 111 格／MISMATCH 1 格**（逐字一樣，包括嗰條 `done=True rc=-1 alive=True`），其餘全綠，含上游 §178 四格結構閘（`ladder=[2000,4000,8000,10000]`、`reset=3 step=1`、`gap_ms` 逐字錨）全部照過。

⚠ **未收口**：① **未燒未枱架** ⇒ 「20 秒」係代碼鏈＋庫源碼實證**推**出嘅根因，板上延遲到底喺射頻定渲染，要 `[GEARLAG] gap=/radio=` 重燒先證到；② `CAR_RX_STALE_MS` 3 s／`LED_CAR_PRIORITY_MAX_MS` 60 s 兩粒數字未同實車對帳（我按「斷線一分鐘仲未連返就要俾燈帶一條活路」拍板）；③ 阻塞 `connect(2500)` 原樣保留——若重燒後 `[GEARLAG]` 仲見 `gap=` 大，下一先至係「連線搬離 `taskReadSerial`」。

---

## 8. 調試／注入面（呢啲都係「已實現」嘅東西）

* `~R` 立即重連｜`~D` 一次性 BLE 診斷｜`~L` dump FlightLog｜`~C` 清 log｜`~F[=GO]` report/format｜`~SEAM[=sec|OFF]`｜`~RG=0..3`｜`~SL=0/1`｜`~SLF=<hex>,<0..6>,<0..16>[,<dcs>]`｜`~SENT`｜`~BYE`。全部 `#if HUD_DEBUG_UI`，23 字行緩衝、CR/LF 結尾、大小寫归一。`TeslaSerial.cpp:262-398`
* 数据注入：`0xA5 0xA5 0x5A` + 76 byte raw76（`tools/inject_scenarios.py`，含 `charge`／`charge_door` preset 自動 11 kW、`pedal_ramp` 用真功率全行程 0→135→−81→0）。
* 取證行：`[UI]`（2 s，含 `rg=`/`pu=`/`slg=`/`f=`/`q=`/`lag=`）、`[FLUSH_STAT]`（1 s，`n/full/px_sum/t_max/reg/rows/all/src=bg,show,flash,arc`）、`[FR_FRAME]`（`r/push/px/bus/gap_max`，merged 模式下 `gap_max` 必須恆 0 = 無撕裂正证据）、`[FSD86]`（`quad/edge/ctr/rul/arr/clip` ＋ `bb/bbpx`）、`[DISP]`、`[FREEZE]`、`[RXSTALL]`、`[MEM]`、`[CHGRING]`（環 LUT 幾何自校）、`[SEAM]`、`[FAREWELL]`、`[SLGATE]`/`[SLRD]`、**§180 `[RADIO]`**（1 Hz，`car-scan 讓路：射頻被佔 ref= ever= pktgap=` ⇒ 判「重連引擎呢一輪有冇真攞到掃描窗」，`ref=` 係累計拒數、`ever=` 係本開機有冇連過發射器＝枱架逃生口判據）、**§180 `[GEARLAG]`**（檔位邊沿先出：`%c>%c gap= link= ever= radio= st= soff= why= spd=` ⇒ 判「P→D 嗰陣延遲落在射頻邊唔係渲染邊」，`gap=` 用 `car.lastUpdateMs` 現算、`radio=` 直接讀 `carLinkWantsRadio()` 同一份真相）。⚠ `[LED]` 狀態行格式**唔准改**（`tools/hud_simulator.py` 嘅 `LED_SNAPSHOT_RE` 逐欄正則食佢，加欄＝工具盲咗；照本檔紅線：錨點用符號名唔寫行號）⇒ 車況 priority 嘅證據一律放 `[GEARLAG]`。
* 編譯閘：預設 env `HUD_DEBUG_UI=1`、**`HUD_AUX_BADGES=0`**（能耗條＋C/S 徽章唔建立）、`HUD_MERGED_FLUSH=1`、`HUD_FULL_REFRESH=1`（降級路）、`HUD_INV_VERIFY=0`、**FLIGHTLOG 未定義** ⇒ flash 取證 historically 冇 mount。量測 env：`-lean`（debug 面全關）、`-mf`（顯式 merged）。`platformio.ini:18-152`、`HudFeatures.h:36-42`

---

## 9. 死碼／無資料來源清單（**提案前必須先睺呢節**）

| 項 | 狀態 |
|---|---|
| R 檔泊車測距（`radarValid`／`radarDistanceM`） | **raw76 全 608 bit 無載體 ⇒ 恆 false/2.5**。紅底強度照行「無資料」分支；邊框閃 §115③ 已改由**倒車車速**觸發（雷達 `d≤2.0m` 路徑保留俾日後補數）；需發射器硬體商改韌體攔 CAN `PARK_status2` 寫入 `_reserved15` |
| `cornerRadarLeft/Right`（R 檔角落箭嘴） | **唔再消費**：欄位仍無寫入點；箭嘴喺 §115④ 改由 `steeringAngle` 驅動（>90° 入／75° 出），§140 載體由「◀ ▶ label」換做自繪實心三角（嗰兩粒 glyph 從來唔喺 montserrat_22 度數表內） |
| `ambientLightColor`（燈帶氛圍色） | 恆 `0xFFFF`，`ApplyTo` 永不寫 ⇒ 實際恆白 |
| 哨兵閃動觸發閘 | 視覺就緒，`sentryModeState` 已解碼但**未接渲染**（語義未實證） |
| `laneDepWarning`（車道偏離） | 已解碼，**冇渲染器** |
| 限速牌 / speed limit sign | 渲染碼喺度，`lim=-1` **硬關** |
| 霧燈文字、HIGH BEAM 文字 | 永久隱藏（前者）／語義未解唔畫（後者） |
| `s_charge_power_lbl`（功率右側獨立標籤） | §111③ **已撤**，kW 併入狀態行 |
| 掃描線閘 `~SL`／`~SLF`、`hudRingScanGate*` | Route A 判死（面板永不驅動 MISO）⇒ 預設 OFF，碼＝死碼 |
| `~RG=0/1/2` 三路 | 保留作 A/B 用；出貨預設 3 |
| 充電環「12 粒流水點」、`CHARGE_RING_FILL_*` 三段、540° 掃法、GAP | §103–§105 全部淘汰（`NaviUI.cpp:309` 仲有一處殘留符號引用） |
| 踏板帶「深度階」 | §94④ 否決：端色恆全飽和，功率只用高度 |
| SOC 低電量跳色／白↔灰 500 ms 脈動 | §101②／§110① 已取消，**淨環色承載分級** |
| 转向弧黑框外底弧 | §100① 已删（佢留咗 6 px 黑框） |
| LVGL 原生 `lv_anim`／`lv_timer` | 项目完全冇用，全部手動積分 |

---

## 10. 同步責任（治理規則）

* 每一項固件充電/版面改動必須鏡像入 `tools/hud_web/lib/hud/sim/*.ts`（紅線：「所有數值／色值／字串照抄源碼，唔准憑感覺調」）＋ `tools/hud_simulator.py`。§111③ 已同步（`charge.ts:133-143`）。
* 燈帶字节必須三邊一致：固件 `LedLink.cpp` ＝ `tools/hud_simulator.py:104-259` ＝ `tools/hud_web/lib/hud/zengge/{encode,mapping}.ts`（`test_zengge_consistency.py` 係閂）。
* 已知三方唔一致：`tools/test_3ba1_colors.py`／`test_all_effects_v2.py` 用 BLUE `0xAA`（純藍），固件/網頁用 `0x95`（色相 217°）⇒ **以固件為準**。
