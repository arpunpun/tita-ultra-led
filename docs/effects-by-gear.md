# TITA Ultra HUD — 目前所有已實現效果規格（按檔位）

> 俾其他 AI／協作者嘅**單一事实源**。所有數值直接抄自工作區代碼（commit `d6756fd` ＋未 commit 嘅 §115／§116 工作區 diff），唔係設計意向稿。
> ⚠ **註解會講大話，代碼先係真相**。本檔已剔除只喺註釋/README 出現、實際冇渲染路徑嘅效果（集中喺 §9「死碼清單」）。
> 行參照格式：`檔:行`，全部相對 repo 根目錄。

---

## 0. 30 秒系統背景

| 項目 | 值 | 來源 |
|---|---|---|
| MCU / 面板 | ESP32-S3（8MB flash, PSRAM）＋ **466×466 圓形 CO5300 QSPI AMOLED**，行距 466，col offset 6 / row offset 0 | `src/main.cpp:69-88` |
| GUI 框架 | **LVGL 8.3.11**，`LV_COLOR_DEPTH 16`（RGB565），`LV_DISP_DEF_REFR_PERIOD` §143#3 起 **5 ms**（舊 16 ms 同 `HUD_TICK_DRIVE_MS 16` 同頻 ⇒ 節拍撞齒；真正幀率上限仍係任務 tick） | `src/lv_conf.h:4,213`、`src/main.cpp:475` |
| 數據源 | Tesla 發射器 → raw76 二進位 envelope（`0xA5 0xA5 0x5A` + 76 byte），608 bit 手解码 | `src/TeslaSerial.h:21,409`、`src/Raw76Codec.cpp` |
| 渲染執行緒 | §115 起：`TaskDisplay` = **Core 1, prio 4**；`taskReadSerial` = Core 1, **prio 5**（壓過渲染，保證佇列餵食點）；NimBLE host = **Core 0**（prio 21，獨佔）⇒ BLE 活動唔再 preempt 渲染。`src/main.cpp` task 建立段 | `src/main.cpp:2576-2596` |
| 動畫機制 | 除 **§143#8 白名單兩項**（檔位徽章 zoom、溫度膠囊換槽 Y 位移）之外**冇 `lv_anim`／`lv_timer`** —— 其餘時間行為用 `millis()/lv_tick` 手動積分喺 `NaviUI::update()` 度做；白名單由 `hudAnimAdmit()` 用**實際尺寸做啟動前硬閘**（`HUD_ANIM_MAX_SIDE 128`，超格即回 false ⇒ 呼叫端退回一次性寫入） | `src/NaviUI.cpp:1091-1123`（閘＋啟動）、`:4665`（膠囊）、`:6444`（徽章） |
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
     └ §S 新物件全部喺 drive 層**之內**，建立次序＝z 序（後建者蓋前）：
        s_gm_box :3239（72×72 靶心，子 s_gm_dot :3248）→ s_media_pill :3265（170×22，子 label :3277）
        → s_vinyl_disc :3289（136×136，子 s_vinyl_arc :3298／s_vinyl_dot :3316）
        → s_vinyl_title :3330 → s_vinyl_artist :3341 → s_brief_card :3358（280×72，子 :3374/:3385）
        ⇒ 簡報卡天然蓋喺最上（優先序「簡報 > 黑膠 > 膠囊」由 z 序＋旗標雙重成立）；
          ⚠ §S5/§S6 全部只喺 `HUD_NAV_ANCS=1` 建立 ⇒ 出貨映像無呢批節點。
  9  s_rim_layer         466×466 容器（:2266）—— 下面 10 全部 reparent 入面，
     ⇒ 永遠蓋喺光毯之上（§101⑥），提示弧贏過充電環（用家紅線）
 10  §116① rim[] reparent 陣列順序 = **由底到頂**（:2279-2285）：
         s_r_border_flash → s_arc_ap → s_light_arc → s_brake_ring → s_brake_light_arc
         → s_bsm_arc_l/r → s_bsm_band_l/r → s_turn_l/r_box
     ⇒ AP U 弧由「蓋住車燈／煞車」降到煞車環之下；配合 `s_arc_ap` 盒 464→**458**
       （外緣 r 229），屏緣 230..233 由車燈弧／煞車環獨佔 ⇒ 結構上唔會再俾 AP 遮。
 11  TPMS ×4 膠囊（:2300-2340）、溫度膠囊 ×2（:2362-2397，直接 screen 子物件 ⇒ 喺 drive 層之上）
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
| ⑤ | D 檔**靜態暗灰「km/h」單位錨**：`s_kmh_label` 由死物件改成 ms18 `#68707C` @CENTER(0,+112)，可見閘 `gear=='D' && !isHold && s_fsd_opa==0` | `NaviUI.cpp:2468-2478`, `:4685-4691` |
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
**檔位徽章**：P 檔**全程隱藏**（充電版面就係 P 嘅介面）。`NaviUI.cpp:4745-4750`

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

### 2.2 P 檔文字列（中軸，全部寫先過 compare）

| 行 | y | 內容／字體／色 |
|---|---|---|
| 時鐘 | `CHG_Y_CLOCK 44` | `HH:MM`，montserrat_28，白，幾何置中 |
| SOC Hero | `CHG_Y_SOC 92` | 數字 `lv_font_uni_80` **恆白**；**§121：64×64 閃電圖標喺數字前面**（icon_pad_x 13、icon_gap 2），右尾「%」`montserrat_28` 細字（pct_gap 2、基線對齊：uni80 59−1 vs ms28 30−5）；成組按墨跡寬置中 |
| 車身底圖 | @ (0,90) | `lv_bg_neon_car` 465×262（§115 側視 neon Model Y 16:9 黑底原樣焗，車身墨帶 y166..304） |
| 續航 | `CHG_Y_RANGE 382`（§139：346→402 同狀態行互換；§141：402→382 用家「P 擋公里數向上 20px」） | 數字 montserrat_**48** 白 ＋「km」ms28 白，gap 6 px，組合置中；ms_48 行盒 52 ⇒ 墨 382..434，極值角 r=√(65²+201²)≈211<233 ✓（3 位數；4 位會咬圓幕邊）；同狀態行（墨 346..366）留 16 px 縫 |
| 狀態行 | `CHG_Y_STATUS 346`（§139：402→346） | ms16、letter-space 2、**`#00E676` 綠**；`""`／`CHARGE COMPLETE`／`CHARGE STOPPED`／`2H50M LEFT`（§111③ kW 併本行） |

**§110①**：SOC 文字**永久白**（低電量跳色已取消）；分級語意由環色獨力承載。
**§111③（未 commit）**：充電功率唔再有右側獨立標籤，**併入狀態行** ⇒「`7.2kW 2H50M LEFT`」；>99 kW 轉整數；`kW ≤ 0.05` 唔拼；COMPLETE/STOPPED 時功率已歸零 ⇒ 最長組合 ~198px < 底帶可用寬 221px。`NaviUI.cpp:4287-4330`

### 2.3 充電功率點樣嚟（無純量欄位 ⇒ 累計差分）

`chargingPowerKw = ΔkwhChargeTotal(Wh)/Δt`：窗口 **≥8 s** 先重算、EMA **α=0.5**、**300 kW 鉗位**、counter 倒退即歸零重起錨、未插/完成/停止归零＋拆錨點。實車證據：2026-10-10 capture 9 s ⇒ +24 Wh ≈ 9.6 kW（實測 9.3 kW）。 ⇒ **插線後第一個讀數要等 ~8 s**（設計如此，唔係 bug）。`src/Raw76Codec.cpp`

### 2.4 Loading（从未 link）

環 464×464：MAIN w8 `(20,30,45)` ＋ INDICATOR w8 `#00E676` 0..360 全環呼吸；「CONNECTING」ms28 白 @CENTER(0,−128)；「WAITING FOR VEHICLE」ms16 `(140,170,205)` @ (0,−100)。`NaviUI.cpp:2439-2474`

### 2.5 【§S5】P 檔黑膠唱片（有歌就上盤，**取代車身底圖**）

⚠ **存在前提**：本節全部物件只喺 `HUD_NAV_ANCS=1`（`-navi` env）編入；出廠預設 0 ⇒ 呢度嘅嘢喺出貨映像入面**一個符號都冇**（`nm` 實測，見 README §23）。數據源＝`naviAmsLast()` 靜態快照（Core 0 的 BLE 回調寫、Core 1 讀，冇 queue、冇新任務）。`NaviANCS.cpp:306+`、`NaviUI.cpp:1511-1540`

| 件 | 幾何 | 寫入／成本口徑 |
|---|---|---|
| 碟面 `s_vinyl_disc` | **136×136** @CENTER(0, +2) ⇒ 盒 x165..301／y167..303（正正坐喺 §115 車身剪影墨帶 y166..304），盤心 (233,235)；`vinyl_draw_cb` 一次 `DRAW_MAIN` 畫完碟面＋3 條溝紋＋r26 圓標（§121 純黃 `LV_OPA_20`）＋r3 中心孔 | **純靜態**：換歌唔會重畫碟面 ⇒ 失效只嚟自顯隱邊沿；136 px 唔入 466 級黑名單，但 **>128 ⇒ `hudAnimAdmit()` 構造上唔准 `lv_anim`**（紅線 2），整盤亦唔准旋轉（逐幀轉＝整區重繪） |
| 進度弧 `s_vinyl_arc` | 盒 **130**、`VINYL_ARC_W 6` ⇒ 筆畫帶 [59,65] 喺盤盒之內；`VINYL_ROT_DEG 270` ⇒ 0% 起點 12 點鐘（同充電環 `CHARGE_RING_ROT` 一個口徑） | 角度＝`elapsed/duration` 千分比 ×360；duration 冇資料（−1）⇒ 當 **0%，唔准猜** |
| 唱針點 `s_vinyl_dot` | 8×8，軌道半徑 `VINYL_NEEDLE_R 62` ＝弧筆畫中心線；圓心一律食 `VINYL_DISC_C = VINYL_BOX_SIZE/2` ⇒ `vinyl_draw_cb` 嘅 `cx`（136/2＝68）同 `lv_arc.c:777-790 get_center()`（弧置中後 x1＝盒內+3，3+65＝**68**）**同一個點**，針頭永遠黐住弧尾 | 同弧共用**進度 key**（`s_vinyl_prog_done`）⇒ 一行資料最多一次 `lv_arc_set_angles`＋一次 `navi_set_pos`；入場 `= -1` 強制重寫一次（唔准帶住上程歌嘅進度）。⚠ 舊寫法食 67 ⇒ 針同弧中心線差 1 px，枱架睇到係「針冇插喺弧嗰度」 |
| 歌名 `s_vinyl_title` | 200×19 @CENTER(0, **+82**) ⇒ 盒 x133..333／y305..323，**`lv_font_cjk_16`**（§S7 千字庫，自帶 ASCII＋tabular 數字 ⇒「26°C 多雲」混排唔使鏈字體） | `navi_label_set_text` 讀回比較；`vinyl_put_text()` 由 **seq 邊沿**驅動（`:5399-5402`），唔靠「有冇新 Progress」猜 ⇒ 泊車切歌盤冇收過都要換字，唔會留陳舊歌名 |
| 歌手 `s_vinyl_artist` | 200×15 @CENTER(0, **+101**) ⇒ y326..340，`lv_font_cjk_12` | 空欄 ⇒ 空字串＋HIDDEN（`brief_put_line`），唔准留一粒空 label 佔失效面積 |
| 暫停態 | `md.status==2` ⇒ 弧 `arc_opa`＋點 `bg_opa` 一次寫 **`LV_OPA_40`**，恢復 `LV_OPA_COVER` | bool 快取住邊沿 ⇒ 唔係逐幀寫 |
| 優先序 | **簡報卡 > 黑膠 > 車身底圖**（三者食同一條 y 帶 ⇒ `s_brief_card_on`／`s_vinyl_on` 任一為真即 `bg_car_on=false`） | `:5763`（`bg_car_on` 一段必須喺媒體段**之後**，佢食本幀算出嘅兩個旗標）；無 ANCS 環境時兩旗標恆 false ⇒ 逐位等舊行為 |
| 成本上限 | 1 Hz 一次 130×130 失效 ≈ 全屏 **3.8%** ⇒ 屬既有 TPMS/胎壓膠囊同級事件成本，**唔准升做逐幀**（iOS 側本來就 1 Hz 推 Progress，冇推就一個 bit 都冇寫） | `:5319-5445` |

**讓路（紅線 1）**：黑膠同車身剪影同區互斥 ⇒ 結構上唔可能疊字；車速／光毯路徑一字冇改。

### 2.6 【§S6】P 檔車主簡報卡（上車自動報天氣／行程）

* 卡 **280×72** @CENTER(0, +2) ⇒ x93..372／y199..270，圓心帶；兩行本地 y `BRIEF_LINE1_Y 10`（天氣）／`BRIEF_LINE2_Y 36`（行程），一律 `lv_font_cjk_16`，內文字闊 `BRIEF_TEXT_W 256`。
* 視窗 `BRIEF_HOLD_MS **12000**`；倒數錨點＝`naviAncsBriefUpdateMs()`（Core 0 **落信箱嗰一刻**嘅 millis），UI 唔准自己攞「第一次睺到」嘅時間 ⇒ 跨檔位重入時唔會報舊聞。
* 冇「檔位邊沿」旗標：可見性由「視窗 ∧ 當前檔位」每幀重算 ⇒ P→D 換檔卡自動退、單行自動入（多一份狀態就多一份會漂的可能）。
* 優先序：**簡報 > 黑膠/膠囊 > 車圖**，加上「AP 頂帶／安全提示贏」同 §S5 膠囊一條規；280>128 ⇒ **唔准 `lv_anim`**，收起即整卡 HIDDEN，唔准「淡出半成品」。
* 成本：12 s 視窗只係整數比較 ⇒ 穩態（冇新報）每幀成本＝零。
* 數據源＝`naviAncsBrief()` mailbox＋`naviAncsBriefSeq()`／`naviAncsBriefUpdateMs()`；解析器 `NaviText.h:199-274`（`【HUD】`／`[HUD]` 前綴、天氣／行程兩段，任一段缺 ⇒ 只寫有嘅嗰段）。
* 取證行（`HUD_DEBUG_UI`）：`[BRIEF] seq= age= card= line= weather="…" schedule="…"`，只喺 seq 邊沿印。
`NaviUI.cpp:794-806`（`brief_put_line`）、`:3352-3395`（建立）、`:5240-5317`（update）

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

* 主數字顯示文字 **「N」**，`uni_105`（HOLD 蠕行態同檔；§137 起 HOLD@速0 改用 `uni_280`「H」），`s_speed_box` 可見。`NaviUI.cpp:4422-4428`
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
| **Tile 快路徑** | 淨 D 檔、speed 10–99、`s_fsd_opa==0`、非 HOLD ⇒ 用 `uni_280` 嘅 4bpp glyph mask 喺 PSRAM 拼條，16 格 LUT `lv_color_mix(white,black,n·17)`，當 chroma-key TRUE_COLOR img 上屏。任何前提唔啱 ⇒ 落返 label 慢路 |
| HOLD | **§137（用家直令）**：**HOLD 狀態下先至「0 變 H」**——`isHold ∧ 車速 0` ⇒ 0 嘅显示位換做巨型「**H**」`uni_280` @CENTER(0,−7)（同普通兩位數時速同款字體、同對齊）；**唔係「H＝0」符號等價**——非 HOLD 泊定照行數字路徑顯示「0」。`isHold ∧ 車速 >0`（蠕行中）照舊「HOLD」`uni_105` @CENTER(0,−5)；兩分支進入時 roll 一律 resync；`s_kmh_label` 兩種 HOLD 子態都收起（可見閘 `!isHold` 冇改）。web sim `drive.ts` 同步 |
| 單位 | 永不顯示 MPH；`s_kmh_label` = D 檔靜態暗灰「km/h」單位錨（§116⑤，ms18 `#68707C` @CENTER(0,+112)，可見閘 `gear=='D' && !isHold && s_fsd_opa==0`） |
| **§128 壓力訊號** | 每次 `s_speed_roll.changed()` 真寫入 ⇒ 蓋 `s_speed_digit_ms = now`；`gov_tick()` 將「500 ms 內寫過大數字」連同「光毯未收」當**高優先級动态層喺度**嘅證據（呢兩項正係本幀注定貴嘅來源）⇒ 佢哺喺度同幀距塞死同時成立先降檔。見 §1 末條 |

`NaviUI.cpp:369-551,4422-4512`

### 5.2 FSD 光毯（carpet）

**顯示閘**：`gear=='R'` 恆 show；`gear=='D' && speed ≤ 25 km/h && |steeringAngle| > 5°`（**§122 修訂：顯示閘照舊 ±5°**——曾改 ±3 令細舵角時段重繪上升「好卡」、又將閃爍界去咗 ±3「古怪」，已回退）。**§122 退場 3 秒窗口**：D 檔 ≤25 且光毯顯示緊，若 show 翻 false 嘅唯一原因係舵角退回 ±5° 內 ⇒ 唔即刻收，俾 `FSD_EXIT_HOLD_MS 3000`（3 秒，唔係 5 秒），**窗口內照跟實時舵角渲染（用家：「不是停止」）**；再跨出 ±5° ⇒ 取消倒數無縫續命；倒數完 ⇒ 即時隱藏；速度跨 25／離開 D／R ⇒ 照舊即時硬切。P/N 永不。`NaviUI.cpp:4405-4431`

**幾何**：`halfW = 80`（總寬 **160 px**，66→80 加寬）；`maxHeadingRad = 55°`（40→55，實車話彎度唔夠）；`K = (angle/260)·55°`——**§138：260 而家只做斜率分母，唔再做 clamp**，舵角範圍放返去 **±360°**（實測 lock-to-lock −355…+356）。§132 把 clamp 同分母釘同一個 260 ⇒ 260..355 係**真死區 0.000 px/°**（用家實測回報「270..360 光毯冇郁」正係呢段）；§138 拆開兩件事之後同式再量（圓幕可見域質心、arc-length 加權）：0..260 0.217 px/°（**一格冇變**，§132 成果保留）｜260..360 **0.153 px/°、淨移 15.3 px、逐档單調**｜360 處彎度 76.2°（⇒ `maxHeadingRad` 語義係「260° 處彎度」，唔再係「滿舵最大彎」）。⚠ 代價：360 處中心線遠端 x=−33.7 出圓幕，但帶緣 39 取樣點仍有 30 個可見、可見 bbox 全喺屏內；`fsd_bbox_sim` 實測最壞幀反而**冇變差**（D 240° 147,256 px／67.8% 全屏，D 300° 142,516、D 360° 133,036——遠端出界令髒區縮細）⇒ 冇新增 push 成本。兩處 clamp（`updateFsdGeometry` 輸入＋`update()` 插值目標 `raw_angle`）**必須同值**，否則死區由幾何側搬去回舵側。`FSD_SAMPLES = 12`（§130，舊 20——段數削 40% 後 quad 9–10 ms 實測冇落：`fsd_cv_poly_wo` 成本綁總面積唔綁段數；12 保留屬行為／視覺口徑）⇒ 13 個取樣點，等曲率弧 `dx=(1−cos Kt)/K·466`、`dy=sin Kt/K·466`。
**淡入淡出**：`s_fsd_opa` 每 60 ms 步 **+85**（≈3 步 ≈180 ms 到 255）；**淡出＝即時归 0**（§108 特意取消 fade，因為任何非零 opa 會逐幀弄污光毯、擋死速度 tile 快路徑）。
**畫布**：canvas 466×466 `TRUE_COLOR_ALPHA`，PSRAM **651,468 B**；清屏改逐行 memset，只清 `dirty_prev ∪ geom_bb`（靜態幀 ~61 KB / 9.4%）；弄污區 = 幾何外接矩形 **±3 px**（§129：舊 ±6），且 prev／curr 兩條帶**分兩次 `lv_obj_invalidate_area` 提交、唔合併聯集**（等 LVGL 管理兩塊細髒區，杜絕掃舵時 blit 中間空白帶）。

| 圖元 | 寬 | 近端色 | 遠端色 | opa 近→遠 |
|---|---|---|---|---|
| 底帶（20 塊凸四邊形） | — | D `#00D2FF`／R `#FF1E38` | 同色 | D 80→40／**R 110→55** |
| 邊線 ×2 | **3 px**，round cap | D `#00FFFF`／R `#FF3B30` | 同色 | 235→**117** |
| 中線 | **已删，唔畫**（`ctr=` 恆 0） | — | — | — |
| 5 條橫標尺 | k<3 ⇒ 2 px，else 1 px | 見下 | | 240→120 |
| 尾部方向箭嘴 | **6 px**，2 條線 | D `#7FE8FF`／R `#FF5C54` | — | 固定 **200**（只乘全域 fade） |

* 遠端一律 = 近端 × **`FSD_FAR_PCT = 50`%**；線性 `seg_opa(near,far,i)=near−(near−far)·i/19`。
* 標尺位置 sample index **§130 自適應公式** `idx = 3 + k·(FSD_SAMPLES−1−3)/4`（12 樣下 `{3,5,7,9,11}`，R 檔反轉；舊硬編碼 `{3,7,11,15,18}` 係 20 樣手挑位，12 下出界）；**D 色阶** `#00E5FF #38BDF8 #00B4FF #0090FF #0066CC`；**R 色阶** `#FF1E38 #EF4444 #F59E0B #FBBF24 #38BDF8`。
* 箭嘴：tip 沿切線往回 **14 px**，翼長 `back 42 px`、張角 `spread 30 px`；由遠端往回搵 idx=20→3，要求 3 點全部 `r ≤ 226 px`（233 屏半徑 − 7 px 筆畫/AA 餘裕）。
* **像素寫入**：`fsd_cv_px` 存 **straight alpha**（§117①② 撤銷 §108「pre-multiply 落純黑＋alpha 恆 255」——佢令半透明底帶變實色黑洞，實車睇落＝背景唔透＋光毯「撕裂」食穿背景圖）；blit 由 LVGL software blend 承接，色階由 **8×8 Bayer 有序抖動**（值 = LVGL 矩陣 − 32 ⇒ ∈[−32,+31]，索引 `(y&7)<<3|(x&7)`）壓住；段重疊走 straight-alpha src-over（outA = a + da·(1−a)）。**§123A**：底帶 20 塊凸四邊形改 `fsd_cv_poly_wo` **純寫入 scanline 快路**（構造上 da 恆 0 ⇒ 唔使讀 PSRAM；每幀預建 64 相位 dither LUT `dither_lut[((y&7)<<3)|(x&7)]`，逐像素查表免逐像素算）；src-over 慢路（邊線/標尺/箭嘴）`/255` 改 `fsd_div255`、`/outA` 改 `recip4096` 定點乘（誤差 <1 LSB，淹唔喺 ±31 抖動窗入面）。
* **節流**：`FSD_MIN_UPDATE_MS_BASE = 45 ms`（~22 fps，舊 150）、`MAX 1200`、`BACKOFF_GAP 300`；Update 幀距 ≥300 ms ⇒ cad ×2（>500 ⇒ ×4）封頂 1200，**§123C：連續 8 幀（舊 32）平靜 ⇒ ÷2 回落**；角度噪音閘 `FSD_ANGLE_DEADBAND_DEG = 1.5°`（舊 3°，唔准調低）；角度插值 **§130（取代 §123B）：`|Δ|≤6°` 直接 snap，`>6°` 推進 `max(5°, 0.65|Δ|)`**（清場實測物理幀率 ~1–1.5 fps，舊 `6–25°×0.6／>25°×0.8` 下 40–60° 急舵要 2–3 幀 ≈1.5–3 s 先收＝「一格一格」大階梯來源；新口徑 60° 3 幀收、下限 5° 保證每步睇到郁）；速度數字將郁＋幀距 ≥120 ms ⇒ 光毯幾何**讓一幀**（最長讓 1 幀），**§123D：`|Δ|>15°`（快速打舵中）豁免讓幀**——泊位減速時數字每幀都郁，舊寫法「畫一幀讓一幀」會將光毯 fps 直接砍半。

`NaviUI.cpp:646-692,1051-1217,1276-1437,1457-1521,1585-1677,3821-4020`

### 5.3 轉向指示弧

* 局部盒 **72×280 @ y93**（L x=0／R x=394）——消除 442×442 全屏重繪。弧中心 (233,233)、**radius 233**（筆畫帶 220..233，外緣黐屏）、**width 13**、唔 round。
* 左弧 **145°→215°**、右弧 **325°→395°**。外框黑底弧已刪（§100①）。
* **閃動＝跟硬件相位**（§117③，取代 §101⑤「恆亮唔閃」）：單邊／雙閃一律 `isTurnLeft/Right`（淨亮拍，raw76 indicator==2）判可見 ⇒ 同車身方向燈 100% 同節奏（≈1.43 Hz）。
* **琥珀→綠**：新會話邊沿（`turnLevel` 0→非0，含暗拍）先 **`TURN_AMBER_MS = 400 ms` 琥珀 `#FF9500`**，窗口過完轉**綠 `#00FF66`**。計時用**會話邊沿**唔係閃爍邊沿 ⇒ 閃爍下唔會每拍重計。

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
* 加速/回收背景估測器（EMA 0.3、dt 鉗 50–2000 ms、進入 |a|≥0.8 m/s²／離開 <0.4、3 s 無速變 ⇒ 衰到 0、狀態穩定 ≥800 ms 先影響背景）：淨 D、非 HOLD。

### 5.9 煞車

* **`s_brake_ring`**（466×466 circle，border `(255,59,48)`）：協議冇煞車壓力 ⇒ 用**車速斜率代理**，每 **300 ms** 取樣：`kphps ≥ 8.0` ⇒ **w9/opa255**；`≥3.0`（≈0.83 m/s²）⇒ **w6/opa190**；else **w3/opa110**。只喺 band 桶變先寫。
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

### 5.14 溫度膠囊（§114 藍/橙雙粒）

車內粒**藍漸變** `#2A6EA6→#0E2E45`（邊框 `#8CC6F0`、風扇圖標）、車外粒**橙漸變** `#4A2A08→#B96A16`（邊框 `#F0B267`、太陽圖標），膠囊 **88×26（§125 加長，舊 72）**；數字色帶照 §112（>25 柔和紅 `#E85C5C`／18..25 白／<18 冰藍 `#6FB6FF`）。槽位：**P 檔常駐** @CENTER(**∓48**,+92)（y 312..337）；**R／N 頂槽** y 60..86；**D 檔一律隱藏**（§117④，取代 §116④d「AP 頂帶 active 先收」——用家：行車中無意義）。write-only-on-change：整數 °C 冇變 ⇒ 零寫入；成組顯隱記於 `s_temp_grp_hidden`。`NaviUI.cpp:2352-2392,3545-3608`
**限速牌**：`ms16 @CENTER(0,−158)`，超_speed 閃 `250 ms 紅 #FF3038 ↔ 白` 嘅碼保留但**硬 disabled（`lim=-1`）** ⇒ 而家唔會上屏。

### 5.15 【§S3】動態 G 值球（Sport Chrono 式靶心，`HUD_GMETER=1` **預設開**）

* 盒 **72×72** @CENTER(**−101**, **+119**)（= 圓幕左下 C 位，壓喺 pedal 漸變帶之上）；`gmeter_draw_cb` 一次 `DRAW_MAIN` 畫完兩圈＋十字 ⇒ 失效面積恆 72×72，**唔碰 466 級物件／唔開 `lv_arc`／唔食 `lv_anim`**；閒時整粒 HIDDEN ⇒ 零繪製成本。`NaviUI.cpp:661-720`、`:3234-3257`
* 動態物件得返一粒 **8×8** 點（`s_gm_dot`），`GM_RING_PX 28` ⇒ 1.0 G ↔ 28 px（28+4=32 < 36 ⇒ 點構造上永遠唔出圈）；1.0/0.5 圈係**純刻度唔係數據**。
* 數據口徑（**全部由 raw76 推導，冇 IMU、冇 0–100 計時器**——用家明文）：
  * 縱向 `G_lon = Δv(m/s) / (Δt · 9.81)`：v 係**整數 km/h** ⇒ 導數天生係階梯，所以一次樣本只當「衝量」，新鮮期 `GM_SAMPLE_HOLD_MS 400` 之後 target 歸零，點返唔返到中由 `HudFollow` 半衰期（`GM_LON_HALF_MS 400`）決定，**同幀距無關**（§143 #6 口徑）。
  * Δt 取「見到整數車速變化嘅拍」做 timestamp，鉗 `GM_MIN_DT_MS 50 .. GM_MAX_DT_MS 500`：低於 50 算唔到導數、高於 500 係熄屏／長停頓嘅陳舊對 ⇒ **歸零當冇數據，唔造一個假 G**。
  * 橫向 `G_lat = v²·tan(δ_front)/(L·9.81)`，`δ_front = 舵角/GM_STEER_RATIO 10.3`、`GM_WHEELBASE_M 2.875`（Model 3/Y）；連續量、每幀算、半衰期 250 ms 跟手。舵角上限**複用 `FSD_STEER_CEIL_DEG`**（同一條訊號衛生規矩，唔砌第二份），唔碰光毯幾何本體。
  * 合成：`|G|>1` 時**整條向量等比縮落圓上**（鉗分量會畫出「斜但唔減速」嘅假角）；`gy = −G_lon` ⇒ 加速畫面上方。
* 閘門（紅線 1「唔准遮車速／光毯」）：`gear=='D'` ∧ `speed>25` ∧ `s_fsd_opa==0` ∧ 左後胎壓膠囊 `s_tpms_cap[2]`（x77..159／y344..372）隱藏。⚠ `s_fsd_opa` 呢度食嘅係**上一幀**值（光毯淡出段喺本段之後先跑），同 `gov_tick()` 同一個口徑 ⇒ 淡出尾巴最多慢一幀讓位，唔係永久重疊。
* 寫入紀律（紅線 2）：除唯讀運算外，本段唯一可能嘅寫入＝點嘅**整數**位置；`px/py` 未跨整數格 ⇒ 一個 bit 都冇寫 ⇒ 穩態行車唔增加失效來源。
* ⚠ **兩條未收口**：① 舵角**刻度**（1°/tic）未同實車對帳；② **符號口徑待實車對調**——枱架只能證「舵角＋ ⇒ 點向右」，實車先至證 raw76 舵角符號係咪同駕駛員視角一致（§117⑦ 羅盤就係呢類翻轉取證）。
* 取證行（`HUD_DEBUG_UI`）：1 Hz `[GM] glon= glat= px= py= steer= v= dt=` ⇒ 判「球郁唔郁／方向啱唔啱」唔靠眼。`:5226-5235`

### 5.16 【§S5／§S6】D／N 一行膠囊：歌名 5 s 全收起、簡報借同一格

⚠ 只喺 `HUD_NAV_ANCS=1` 存在（同 §2.5／§2.6）。`NaviUI.cpp:1511-1551`、`:3259-3351`、`:5319-5445`

* 膠囊 **170×22** @BOTTOM_MID(**+30**, **−88**) ⇒ 盒 x178..348／y356..377，內文字闊 `MEDIA_PILL_TEXT_W 154`（170−兩側 pad 8），`lv_font_cjk_16`。⚠ **對拍板稿嘅公開偏離**：拍板時嘅 224×22 @ (0,−88)（x121..345）同 §5.15 G 球（x96..167／y316..387）**重疊 47×22**——嗰份座標寫喺「G 球 54×54 側翼」方案仲存活嘅時候，用家拍板③改 C 位之後冇人重量過；本批揀「**縮膠囊、唔郁球**」（球係行車動態主資訊，膠囊 5 s 自動收起屬次要資訊，代價由後者付）。帶表：344..372 下排胎壓／361..377 能耗條死位／378..422 檔位徽章 ⇒ 膠囊企能耗條死位、下緣距徽章 1 px；圓幕右下角 (115,144) r≈184 <213 ✓。
* 觸發＝**變號先露面**（`mseq != s_pill_seq_last` ∧ D/N ∧ 有曲 ∧ AP 頂帶唔活躍 ∧ 簡報冇借位），`MEDIA_PILL_HOLD_MS 5000` 後**全收起**（拍板④：唔准縮細、唔准留半成品）。170>128 ⇒ 唔准 `lv_anim`。
* ⚠ 「變咗號但唔准露面」照記號數（`:5359-5363`）：冇呢一行會造出「返到車道先彈出半舊嘅歌」——舊內容唔應該有露面權。
* 簡報 D/N 單行**借同一格**（底＋label 都共用，唔起第三個物件）：`天氣 · 行程`（`BRIEF_JOIN " · "` 係 ASCII ⇒ 唔食 CJK 字庫），超 154 px 由 `LV_LABEL_LONG_DOT` 截（唔准縮字級、唔准自砌第二條帶）；`s_brief_line_on` 喺度 ＝「呢個帶已經俾人借走」⇒ §S5 只准記號數、唔准寫字唔准露面。

---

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
**BLE 時序**：scan on 10 s／off 20 s／connect throttle 30 s／backoff 5→60 s／keepalive 每 **5 s** 發一幀黑色靜態（防 controller 瞓）；boot 發一次 `3B 23` bri 0x32；**必須先 subscribe FF02 notify** 先肯收命令；發 `displayOn==false` 邊沿 ⇒ `3B 24`。
**線格式**：`00 seq 80 00 00 (len−1) len 0A <payload> ck`，靜態色 payload `3B A1 h s v 00 00 00 00 00 00 bri`＝全幀 **21 bytes**。

---

## 8. 調試／注入面（呢啲都係「已實現」嘅東西）

* `~R` 立即重連｜`~D` 一次性 BLE 診斷｜`~L` dump FlightLog｜`~C` 清 log｜`~F[=GO]` report/format｜`~SEAM[=sec|OFF]`｜`~RG=0..3`｜`~SL=0/1`｜`~SLF=<hex>,<0..6>,<0..16>[,<dcs>]`｜`~SENT`｜`~BYE`。全部 `#if HUD_DEBUG_UI`，23 字行緩衝、CR/LF 結尾、大小寫归一。`TeslaSerial.cpp:262-398`
* 数据注入：`0xA5 0xA5 0x5A` + 76 byte raw76（`tools/inject_scenarios.py`，含 `charge`／`charge_door` preset 自動 11 kW、`pedal_ramp` 用真功率全行程 0→135→−81→0）。
* 【§S】ANCS／AMS 注入（**只喺 `-navi` env 存在**，`#if HUD_NAV_ANCS` ⇒ 出廠鏈零符號）：`~NAVA=<通知文本>`（導航信箱）、`~HUDB=[HUD] 26°C 多雲 | 15:30 專案會議`（天氣／行程簡報）、`~MEDIA=<歌名>|<歌手>|<時長秒>|<狀態 0..3>[|<已播秒>]`。⚠ 三條都食 `s_cmdRaw`（toupper **前**副本）⇒ 歌名大細寫唔會俾砌爆；⚠ `~MEDIA=` 五欄**一律** `|` 分隔（`naviAmsInjectTest` 只逐 `|` 切，寫 `,` 會連歌名尾一齊變 status 欄）；⚠ **偏移**：`~HUDB=` 連 `~` 6 字節、`~MEDIA=` 連 `~` **7** 字節（`TeslaSerial.cpp:420,423-431`）；行長 >95 B 成條丟掉（`TeslaSerial.cpp:570`「too long, discarded」，唔係截短）⇒ 緩衝係 `#if HUD_NAV_ANCS ? 96 : 32`（`:290-294`），日常映像照食 32，唔憑白多 64 B。
* 取證行：`[UI]`（2 s，含 `rg=`/`pu=`/`slg=`/`f=`/`q=`/`lag=`）、`[FLUSH_STAT]`（1 s，`n/full/px_sum/t_max/reg/rows/all/src=bg,show,flash,arc`）、`[FR_FRAME]`（`r/push/px/bus/gap_max`，merged 模式下 `gap_max` 必須恆 0 = 無撕裂正證據）、`[FSD86]`（`quad/edge/ctr/rul/arr/clip` ＋ `bb/bbpx`）、`[DISP]`、`[FREEZE]`、`[RXSTALL]`、`[MEM]`、`[CHGRING]`（環 LUT 幾何自校）、`[SEAM]`、`[FAREWELL]`、`[SLGATE]`/`[SLRD]`；【§S】新增 `[GM]`（1 Hz，`glon= glat= px= py= steer= v= dt=`）、`[MEDIA]`（seq 邊沿，`st= rate= el= du= cut= pill= vinyl= title= artist=`）、`[BRIEF]`（seq 邊沿，`seq= age= card= line= weather= schedule=`）、`[ANCS]`／`[AMS]`／`[AMS?]`（解析唔到嘅 payload 印前 32 B hex 後**原樣返回**，快照一個 bit 冇改）。
* 編譯閘：預設 env `HUD_DEBUG_UI=1`、**`HUD_AUX_BADGES=0`**（能耗條＋C/S 徽章唔建立）、`HUD_MERGED_FLUSH=1`、`HUD_FULL_REFRESH=1`（降級路）、`HUD_INV_VERIFY=0`、**FLIGHTLOG 未定義** ⇒ flash 取證 historically 冇 mount。量測 env：`-lean`（debug 面全關）、`-mf`（顯式 merged）。`platformio.ini:18-152`、`HudFeatures.h:36-42`
* 【§S】功能閘：**`HUD_NAV_ANCS` 出廠 0**（`HudFeatures.h:108-110`）⇒ §2.5／§2.6／§5.16 全部（黑膠＋膠囊＋簡報卡＋`lv_font_cjk_*`＋`NaviANCS.cpp` AMS 段＋三條注入命令）喺出貨映像**零符號**；只有 `[env:esp32-s3-devkitc-1-navi]`（`platformio.ini:439`）用 `-DHUD_NAV_ANCS=1` 開。⚠ 反觀 **`HUD_GMETER` 出廠 1**（`HudFeatures.h:122-124`）⇒ §5.15 個球係出貨功能，default 映像 RAM 由 §143 嘅 145,736 變 **145,808**（+72 B）屬預期，唔係回歸。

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
| LVGL 原生 `lv_anim`／`lv_timer` | §143#8 起得返**白名單兩項**（檔位徽章＋溫度膠囊，`hudAnimAdmit()` ≤128 px 硬閘）；其餘一律手動積分。⚠ §S 三件新元素（膠囊 170／卡 280／盤 136）全部超格 ⇒ **構造上唔准接 `lv_anim`**，失敗方向係退回一次性寫入 |

---

## 10. 同步責任（治理規則）

* 每一項固件充電/版面改動必須鏡像入 `tools/hud_web/lib/hud/sim/*.ts`（紅線：「所有數值／色值／字串照抄源碼，唔准憑感覺調」）＋ `tools/hud_simulator.py`。§111③ 已同步（`charge.ts:133-143`）。
* 燈帶字节必須三邊一致：固件 `LedLink.cpp` ＝ `tools/hud_simulator.py:104-259` ＝ `tools/hud_web/lib/hud/zengge/{encode,mapping}.ts`（`test_zengge_consistency.py` 係閂）。
* 已知三方唔一致：`tools/test_3ba1_colors.py`／`test_all_effects_v2.py` 用 BLUE `0xAA`（純藍），固件/網頁用 `0x95`（色相 217°）⇒ **以固件為準**。
* 【§S】**字庫三份源必須同步**（順序唔可逆，反方向就係假字庫）：`tools/build_cjk_set.py`（DOMAIN_WORDS＋本倉語料高頻榜 ⇒ 唯一輸入）→ `tools/cjk_chars.txt`（1317 字清單）→ `tools/gen_font_universal.py` 烘焙 `src/lv_font_cjk_16.c`／`_12.c`（**兩粒 .c 檔頭有 `Opts:` 逐字記低烘焙指令**，含 `--gate-macro HUD_NAV_ANCS`）→ 枱架兩端：`tools/hud_web/lib/hud/sim/lvfont.ts`（**同一份 LVGL glyph bitmap**，唔係另砌一份度量表）＋ `tools/hud_web/components/hud/display/DisplayTab.tsx` 面板讀 `src/lv_font_cjk_16.c` actual glyphCount。改字集＝要重跑烘焙＋`tools/check_lv_font_cjk.py` 覆核（嚴升序／gid 連續／bitmap 唔越界），淨改 .c 唔改清單＝下一批烘焙會覆寫返。
* 【§S】缺字（fallback）口徑：**未入庫嘅 CJK ⇒ LVGL 用文字色畫 1 px 空心方**（`LV_USE_FONT_PLACEHOLDER` 默認 1，§140 已實名過呢個地雷）⇒ 歌名／歌手／天氣／行程任何專有名詞都可能食方框；判詞面＝面板列「未命中碼位清單」（`check_lv_font_cjk.py` 輸出），唔准靠「睇落怪怪」收口。已知殘留缺字示例：孤(U+5B64)／勇(U+52C7)／奕／迅（人名用字，語料冇）。
* 【§S】三件新元素嘅 sim 鏡像：`sim/gmeter.ts`（靶心幾何＋`gmeterOn()` 四條閘逐位抄 `NaviUI.cpp:5143-5145`）、`sim/media.ts`（膠囊 5 s／黑膠進度 key／seq 邊沿）、`sim/brief.ts`（12 s 窗＋借位）；常量**逐粒落喺自己嗰檔**（`GM_BOX_DX -101`＝gmeter.ts:14、`MEDIA_PILL_W 170`／`VINYL_BOX_SIZE 136`／`VINYL_DISC_C`＝media.ts:14/21/23、`BRIEF_CARD_W 280`＝brief.ts:12），每條都註明源頭 `NaviUI.h L###` ⇒ 改固件常數要逐處跟，唔使改 `geom.ts`；⚠ 呢三粒只喺 `HUD_NAV_ANCS`／`HUD_GMETER` 對應面渲染，出貨 env 面本檔 §0.1 已註明無 §S 節點。
