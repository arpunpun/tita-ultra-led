# TITA Ultra HUD — 全面技術報告（AI 可重實施工裝）

> 目的：任何 AI / 工程師拿到呢份文件＋本倉代碼，可以**重實作同一套功能設計、邏輯同訊號**，
> 唔需要靠口傳。所有數都係 2026-10-21 喺 `feature/abyss-rings`（tip `6840125`）同
> 本地 `master`（`a35442b`，含 §180＋§181 合流）實測／核數得嚟；標「未收口」者只能靠實車／上板答。
>
> 閱讀順序建議：§1 架構 → §2 訊號鏈 → §3 feature flag／env 矩陣（**呢節解釋成組功能「消失」**）
> → §4 AeroGyro 全規格 → §6 host 鉗方法學 → §9 未收口帳。

---

## 1. 系統架構總覽

- 硬件：ESP32-S3（`esp32-s3-devkitc-1`）＋ 466×466 圓形 AMOLED（圓心座標 233，0..465 制）。
- 軟件棧：PlatformIO + Arduino + LVGL（`src/`），**無浮點、無 malloc、無 LVGL 物件**係直寫像素模組（AeroGyro／ChargeEnergyField／BleGalaxyRadar）嘅三大鐵律；LVGL 層（NaviUI）本身有用 float，兩層唔好混。
- 數據流（唯一主鏈）：

```
TITA CAN 發射器（微信小程序 V1.70 協議，地面真相 = wx_毛豆_TITA/）
   │  BLE：服務 4fafc201-1fb5-459e-8fcc-c5c9c331914b
   │       特徵 beb5483e-…（76-byte raw76 幀嘅正牌載體）；MTU 512（76B 必要條件）
   ▼
TeslaSerial（NimBLE client＋重連引擎）            src/TeslaSerial.{cpp,h}
   ▼
Raw76Codec（128 欄位 bit-exact 解碼 → s_car）      src/Raw76Codec.cpp
   ▼
TaskDisplay 佇列 → NaviUI::update()（LVGL 渲染＋各直寫模組調度）  src/NaviUI.cpp
   ▼
flush 掛鉤 composite() / 閒置 present() → hudRingFb → push_rect(X 恆 0..465 全寬) → 面板
```

- 旁鏈：`LedLink`（LED 燈帶 BLE）、`BleGalaxyRadar`（被動廣告觀察＝「星系雷達」）、`HudPortal`（config mode captive portal）、`ANCS`（iOS 通知）。
- 直寫像素模組全部共用同一個 framebuffer（`hudRingFb`）＋同一推送回調（`hudRingPushRect`），靠**擁有權／黑像素閘**共存，唔靠層疊。

## 2. 訊號鏈規格（重實作必須逐粒對齊）

### 2.1 raw76 幀
- 76 bytes／幀，V1.70 協議；完整 128 欄位表喺 `docs/raw76_signal_table.md`（位序唯一真相，工具側 `tools/hud_simulator.py` 有鏡像帳 `fields_known=128`）。
- 關鍵欄位（位序／寬度）：

| 欄位 | 位@寬 | 語義／換算 |
|---|---|---|
| `distanceUnits` | 20@1u | 代碼口徑 **1=mph**；⚠ 官方 DBC `DI_uiSpeedUnits` 1=KPH 衝突**未收口**（見 §9） |
| `uiSpeed` | 128@9u | 0–510；511=SNA |
| `gear` | （見 codec） | raw 0/5/6/7→'P'；救援：`g=='P' && speed>0 ⇒ 'D'`（`Raw76Codec.cpp:347`） |
| `accelLongitudinal`/`accelLateral` | int8 tic | **÷30≈G**（同 `AG_ACCEL_NUM_Q8=128 / AG_ACCEL_DEN=15`，即 raw·128/15 = Q8 G） |
| `steeringAngle` | 137@14u | 官方 0.1°/tic＋offset −819.2；渲染層 1°/tic、中心 8192，**刻度未收口** |
| `vehicleHeading` | 114@9u | 水平羅盤 0=北（實車證逆時針，90=西）；**唔係傾角** |
| `tcControlLightState` | 240@3u | 0=無／1=紅／2=綠 |
| `tcControlDistance` | 243@8u | 距停止線米；254/255=SNA ⇒ **保留舊值**（防閃爍） |
| `BMS_uiChargeStatus` | （codec :455） | 0–5；`isChargingNow = status≥2`；`isChargingPlugged` 冇總線載體＝恆 false |
| 溫度 `tempIdx` | 多工 | 0=車內 raw/10−40、1=車外 raw/2−40、2/3=電池包、6=冷氣壓縮機；raw==0/2047 無效保留舊值 |
| 限速 `fusedSpeedLimit` | — | 牌面 = fused×5 km/h；超速 = speed ≥ floor(1.1×牌) 且 ≥60 |

- 車速換算（`Raw76Codec.cpp:318`）：`car.speed = distanceUnits ? round(uiSpeed×1.609344) : uiSpeed`。
- 續航：`uiRange` 恆英里，**無條件** ×1.609344 轉 km（同上面嘅條件式換算係兩條唔同路，唔好合并）。

### 2.2 取證口徑（板上 1 Hz 行，判詞用）
- `[AG] lon= lat= lvl= act= rl= rr= el= er= vx= vy= fam= rows= px=`（AeroGyro；`rl/rr`=總線 raw tic，`el/er`=仲裁**之後**、EMA**之前**嘅目標 Q8）。
- `[CF] lvl= rows= tail= vr= vt= dc= pend=`（充電向心場；**判詞唔准只睇 lvl=，pend>0 即留渣**）。
- `[BG] win=/refuse=/ing=`、`~RD` 快照 `on=`、`~BLE win_en=/p=`（雷達窗口）。
- `[CFG] === config mode ===`、`[RADIO] ref=`、`[SLEEP] st=/step=/gap=`（portal／射頻／退避）。

### 2.3 訊號來源仲裁（§149＋§159，所有 G 模組通用契約）
- 「**raw76 真值優先＋推算兜底**」：呼叫端每幀喺 `updateTelemetry` **之前**叫一次 `set_g_fallback(fb_lon, fb_lat)`（單位同 raw tic）；仲裁寫死喺模組內部，一次取大：
  `use_raw = (|raw_q8| ≥ FB_MIN_Q8) || (|fb_q8| ≤ |raw_q8|)`，否則食 fb。**唔准相加／平均／喺呼叫端自己判**。
- `AG_FB_MIN_Q8=8`（≈0.03 G）；`AG_FB_MIN_SPEED_KMH=20`（車速<20 ⇒ 橫向兜底餵 0；唔准設 30，判詞③要嘅就係 20–30 km/h 彎道）。

## 3. Feature flag／env 矩陣（功能「消失」嘅結構真相）

`src/HudFeatures.h` 全部預設 **0**（出貨零 footprint 政策；隔離證據：`nm firmware.elf | grep -c <Module>` 喺 default=0）。開閘只准喺 `platformio.ini` build_flags，**唔准喺代碼度默開**：

| 模組 | flag | 開喺邊啲 env |
|---|---|---|
| AeroGyro（D 檔 G 視覺） | `HUD_AERO_GYRO` | `-gyro`、`-gyro-rdiag`、`-bgalaxy-rdiag`、`-charge`、`-charge-rdiag` |
| P 檔藍牙星系雷達 | `HUD_BLEGALAXY` | `-blegalaxy`、`-bgalaxy-rdiag`、`-charge`、`-charge-rdiag` |
| 充電能量向心場（粒子） | `HUD_CHARGE_FIELD` | `-charge`、`-charge-rdiag` |
| 熄屏射頻退避 | `HUD_SLEEP_BACKOFF` | `-sleep` |

- **要重現「之前全部功能」＝燒 `esp32-s3-devkitc-1-charge`**（三粒 flag 刻意齊開，唔准拆開燒——核心判詞全部係「檔位／狀態交替」形態判，見 `platformio.ini:558-563`）。
- 2026-10-21 Mac 實測：default SUCCESS RAM 145,752 B／Flash 2,404,489 B（含 portal 修復 +284 B）；`-charge` 三模組符號 48 粒、default 0 粒。
- ⚠ 兩條平行線：**`feature/abyss-rings` 冇 §181「射頻擁有權三層讓路」**（P→D 20 秒卡頓嘅修復喺 master）；反之 master 嗰邊 §180 編號指舊「姿態環」，**深淵階梯 rings 只喺 branch**。上機前要先揀線或者合併。

## 4. AeroGyro 全規格（§180「深淵階梯色塊同心圓」，D 檔 G 前景層）

源：`src/AeroGyro.{cpp,h}`；規格源本＝`esp32_466x466_hud.html` 嘅 `drawMode1SteppedWells()`＋`getLayerGeometry()`（所有常數逐條對住抄，唔准凭印象）。

### 4.1 形態模型
- 五塊實心圓盤，`r_i = 224 − 27·i`（i=0 最外；233−224=9 px 留邊）；越中心越暗（`wellSteps()` 反轉色階）。
- 四張調色盤（fam）：0=青／1=綠（回收）／2=紫（重電）／3=紅金（高 G）；**每張 5 層 ⇒ 全模組恰好 20 色＋純黑 0 用**（查表即色，冇 alpha、冇混合）。
- 輸入只有四粒純函數參數：`(vx, vy, fam, level)`——**車速構造上唔係輸入**，無旋轉、無隨機、無粒子池。
- 視差 Q8 表 `par = 29/74/128/189/256`（= `((i+1)/5)^1.35 × 256`，HTML 逐字計出）：每層圓心 = `233 + mul_odd(v, par_i)`，內層行得過外層（偽景深）。

### 4.2 兩段式徑向增益（用家拍板）
- `S(g) = 140·g`（g ≤ 0.25 G）；`S = 55·g + 21.25 px`（g > 0.25）；Q8 常數：`AG_GAIN_SEAM_Q8=64`、`AG_GAIN_HI_BIAS_Q8=5440`。
- **C0 連續恒等式（host 閘⑥c 釘死）**：`140·64 = 55·64 + 5440 = 8960` ⇒ 接縫構造上冇跳位，唔使遲滞。
- `g = |gMag| = isqrt(lon_q8² + lat_q8²)`——**S 只食合成 G，唔准逐軸各計**（對角超位移會破嵌套）。
- **嵌套閘（決定 S 上限，唔係审美）**：相鄰層圓心距 = Δpar·S ≤ (256−189)·103>>8 = 26 px < 半徑距 27 px ⇒ `AG_WELL_SHIFT_CAP_PX=103`。S 過 104 內層會戳穿外盤＝色帶翻轉。
- 顯示鉗 `AG_DISP_CEIL_Q8=384`（±1.5 G，HTML 滑桿範圍，唔係總線鉗位）；總線鉗 `AG_G_CEIL_Q8=768`（±3.0 G）。
- 位移符號：`vy = +lon`、`vx = −AG_LAT_SIGN·lat`（HTML `lx = cx − gX·…`）。`AG_LAT_SIGN` 係**未收口 A/B 旋鈕**——任何驗收判據必須符號中立。

### 4.3 EMA／翻色
- 一階整數 EMA：`α_q8 = 256·dt/(dt+τ)`，`τ=90 ms`（AG_TAU_LON/LAT）；`step==0 && target!=cur ⇒ 微步 ±1`（唔准停喺差 1 tic）。**後果（本次量出）**：目標 < 接縫（0.25 G 以下）時 EMA 增益 <1 tic ⇒ 成日跌入微步路徑，收歛上限 ~1 tic/幀；而 90 幀@33 ms 只夠由 0 行到 90 ⇒ **低 G 探針喺建場時窗內構造上到唔到解析值**（寫鉗者必讀）。
- dt 鉗 [8,250] ms ⇒ 幀距脫鈐（同 (rl,rr) 用唔同 dt/幀數跑，穩定形態必相同＝閘⑥）。
- 翻色閘（平方比較 Q16，鐵律 2）：`g_lon ≤ −77 (−0.30 G) ⇒ 綠`（優先序最高）；`g² > 55483 (0.92 G) ⇒ 紅金`，退紅金要 `g² < 50623 (0.88 G)`（唯一需要遲滞嘅位）；`g_lon ≥ 141 (0.55 G) ⇒ 紫`；其余青。次序照 HTML：綠→紅金→紫→青。
- 翻色＝**全場五格一齊換色** ⇒ 一次性全場重畫（成本帳見 host；未收口：代價要上板量）。

### 4.4 寫入閘／增量重畫／self-erase（重實作最容易錯嘅三粒）
- **擁有權閘**：每格先算 `cn = col_new(x,y)`（新幾何）同 `cp = col_prev(x,y)`（凭證幾何還原），只有 `*px==0 || *px==cp` 先落筆；`cn==cp` 早退唔 touch。前景墨構造上覆蓋唔到；入場第一幀 `cp=0` 退化做「黑像素先寫」。
- **增量變更區包絡**（圓周界掃描，全整數無除法）：某層圓心 c_old→c_new(Δ)：
  - `new\old ⊆ {舊圓周界前向半邊 p 嘅線段 p→p+Δ}`，前向判據 `(p−c_old)·Δ > 0`；
  - `old\new ⊆ {新圓周界前向半邊 p 嘅線段 p→p−Δ}`；
  - 圓心冇郁 ⇒ 零格；成本 ≈ 4πr·|Δ|，唔係常數開銷。八對稱點＋Bresenham w=1 掃線。
- **同幀 fresh 閘**（`s_prev.drawn && s_prev.fid==frame_id ⇒ 即刻早退`）：冇呢條，present＋flush 同幀雙叫會把凭證吹大成全屏 ⇒ 之後每幀恆推（增量設計構造上死）。
- **半途 slice 只擦唔畫新**（擦必喺待處理帶之內）；帶外一格都唔准郁。
- **退場 self-erase**：擦唔係「還原做黑」係「重畫返外層色／黑」，食同一個 `ag_well_px()`（new/prev 對調）；成件結清先減 `drawn`；退 D 照推多一次把殘影清清。
- **分幀建場**：16 級 × 30 行窗（480≥466 ⇒ 第 16 級必然起晒尾行）；8 級/秒 ⇒ 入退場各 2 s；唔係淡入色階（鐵律 4 冇 alpha）。

### 4.5 推送治理
- `present()`：帶 =「待擦 ∪ 待畫」（`ag_band_of` 唯一真相）；靜止幀帶空 ⇒ **零推送**；節流 `AG_PUSH_MIN_MS=33u`；X 恆 0..465 全寬，只准 Y 收窄（§106g 紅線）。
- `composite(buf, y_first, y_last)` 俾 LVGL flush 三掛鉤；舊版姿態環恆推 413 行 ≈24.8 ms 係反面教材。
- 接線口徑：`main.cpp` init/attach 一次＋flush 掛鉤；**NaviUI.cpp 係全檔唯一 `set_g_fallback → updateTelemetry → present` 呼叫點，唔准第二處、唔准呼叫端自己 EMA**（EMA 做兩次＝τ 翻倍）。

### 4.6 公認帳（已知代價／坑）
- 逐格零開根號，只准逐幀一次 `ag_isqrt_u32`（bit 起手 2^30；鐵律 2 禁嘅係逐格，唔係整檔）。
- DRAM 池實量 174 B（host ⓪ 報）；本模組零三角函數 ⇒ `HudSincos` 2 KB 弦表構造上唔入帳（砌返入去＝假 DRAM 帳）。

## 5. 其他前景模組速寫

### 5.1 ChargeEnergyField（充電粒子＝「能量向心匯聚場」，`HUD_CHARGE_FIELD`）
- 觸發：`cf_on = (gear=='P' && charge_view_active)`；`charge_view_active = isChargingNow || 1≤chargeStatusCode≤5`（`NaviUI.cpp:398`）；kw 來源＝電壓×电流（同小程序公式）＋ cumulative-delta。
- 幾何：40 粒 × 28 B；帶閘 `90² ≤ r² ≤ 216²`（內緣=核心吸收、外緣同 SOC 環 218 留 2 px 縫）；重生帶 r 195..214。
- 速度律（真碼 `ChargeEnergyField.cpp:198-201`，kw_q8 鉗 `CF_KW_CEIL_Q8`）：
  `v_r = 2560 + kw·7/32`、`v_t = 5120 + kw·3/8`（Q8 px/s）、`tail = 10 + kw·9/32000` 鉗 28；抖動 `vk ∈ [200,312] Q8`。
- 色：r 推色階 `li=(216−r)>>3`（0..15）；AC/DC 由代理線 `CF_DC_KW_Q8=25 kW` 一刀揀表（總線冇載體，唔准當車嘅事實）；**kW 唔准推第二條顏色路**。
- 黑像素先寫閘＋self-erase；`[CF] pend>` 判詞同 AeroGyro 一條理。

### 5.2 BleGalaxyRadar（P 檔「星系粒子流＋脈衝衝擊波」＋被動雷達，`HUD_BLEGALAXY`）
- 數據來源＝**被動廣告觀察**（唔連線）；廣告內容當狀態塊讀；`rssi` 映射 `-95..-35`。
- 禁區：`r²<60²` 唔寫（中央留 P 檔大字）；硬邊 226，數據上限 222；`BG_R_DATA_MIN=65`（§157：中點圓徑向誤差會令 r=60 成片彈走——host 實量 344 粒彈 120，留 5 px 餘裕後彈 0）。
- 拖尾＝弧長取樣 `dθ = 3px·10430/r`（Q16 角每弧度，全整數冇三角函數）；2 px 會塌返同一格（0.09%），3 px 重合 0.00%。
- 節拍：`BG_WINDOW_MS=1000`、窗口每 8 s 一輪；`radioTick()` 由 `main.cpp` 餵。

### 5.3 射頻擁有權狀態機（四把閘，重實作必讀）
- 唯一開掃者＝`taskReadSerial` 10 ms 環入面嘅重連引擎 `startNimBleFallbackScan()`（active scan、interval 160/window 80、3 s 窗、最快每 2 s 一輪 `TESLA_SCAN_GAP_MS`；回調用檔內靜態單例——舊寫法每輪 new ⇒ 每 2 秒漏一粒）。
- 四把閘全部食 `s_radioPaused`：`TeslaSerial.cpp:818/918/964/983`。
- LED 讓路：`ledScanYieldRequired()`（`scan->isScanning()` 即硬讓；自己窗口 `LED_SCAN_ON_MS`；上限 12 s）；§181（master 線）先至加咗三層讓路（雷達尾巴／`ledLinkSetCarRadioPriority`／重連 `isScanning()` 拒絕但唔食印章）。
- **latch 案底（本次修復，`6840125`）**：`HudPortal::portalEnterNow()` 喺 `teslaSetRadioPaused(true)+deinit` 之後，WebServer 冇 heap／portal task 開唔到兩條 FATAL 早退路**冇還返閘** ⇒ BLE 死到重啟。修法：兩條路各補 `teslaSetRadioPaused(false)`＋`WiFi.softAPdisconnect(true)`（softAP 失敗嗰條本来就有還，係唯一正例）。**教訓：任何攞走射頻嘅路徑，每一條早退都要還。**
- HudPortal 順序紅線：`bleDebugInvalidate → teslaSetRadioPaused(true) → NimBLEDevice::deinit(true)`（反咗會喺 diag／渲染路徑碰到已釋放特徵物件）。
- §178 退避（`-sleep`）：熄屏掃描台階 2→4→8→10 s；判詞要求睇到 `step=` 遞增，`step=0` 恆零＝閘冇食新數。

### 5.4 交通燈（LVGL 層，NaviUI）
- 有效閘（全鏈唯一速度閘，`NaviUI.cpp:4075`）：`tl_valid = gear=='D' && speed≤25 && dist<254 && state∈{1,2}`；**冇任何 15 km/h 常數存在**。
- `!tl_valid` ⇒ 全隱＋**狀態機歸零**（尺寸跟隨器／閃爍／hold 重來）；速 0 附近檔位抖 P 會令呢條重置反復觸發（「低速少顯示」候選②）。
- 尺寸：目標=dist 映射（`speed==0`或`dist≤0`→419 px、`dist≥100`→100 px、中間線性）；跟隨器 ≤150 px/s；凍結條件 `s_tl_flash_run || s_fsd_opa>0`（光毯行緊唔准改大細）。
- 紅燈閃爍 600 ms 週期（300 亮/300 暗）、4800 ms 保底退；綠燈色 `22,184,58`，透明度 90/30。
- 同帶覆蓋衝突候選：FSD 光毯閘同食 `D && speed≤25`（＋|steer|>5），且光毯層後建 ⇒ 壓喺 TL 之上。
- ⚠ `speed` 食 §2.1 極性未收口嘅 `distanceUnits` 旗：**若車輛以 mph 上報，speed≤25 嘅實際门槛 ≈15.5 km/h**——同用家口述「15 以下少顯示」吻合，係頭號嫌疑（定案要實車擷取，見 §9）。

## 6. Host 真碼鉗方法學（§180 十條閘）

- 运行：`bash tools/gyro_ring_host.sh`（編 `src/AeroGyro.cpp` 檔本體＋`tools/gyro_ring_host.cpp`，`-std=gnu++17 -Wall -Wextra -Werror`；`tools/host_stubs/esp_attr.h` 只清 `DRAM_ATTR`，`-Itools/host_stubs` 排喺 `-Isrc` 前面）。
- rc 語義：0=十閘全過；1=有紅（列名）；2=冇任何編譯器；**3=只過交叉鏈 `-fsyntax-only`（語法閘唔證行為，唔准冒充跑過）**。
- 十條閘：⓪ 色賬（20 色零撞黑零撞前景）① 包絡（偏心後郁格必喺 r≤237）② 前景墨逐幀 hash ③ 單幀色數≤10 ④ 推送治理（X 全寬＋郁行必俾帶覆蓋）⑤ 收歛（六條形態路 residue=0、pending=0）⑥/⑥b/⑥c 口徑分工／§159 仲裁五判詞／常數恒等 ⑦ 嵌套（11 段回文五層齊亮度跌入中心）⑧ 確定性（同劇本兩跑逐幀 hash 相同）⑨ 有嘢畫（全幀路 peak≥120,000、細 slice 路≥3,000——**兩档下限唔同有原因：同幀 fresh 閘令細 slice 每幀只有第一格 window 落筆，要求佢哋鋪满成場係出假題**）⑩ 增量成本（穩態每幀落筆 0 格、`present` 0 推、isqrt≤1/幀）。
- 判據鐵律：期望值一律由 `AeroGyro.h` 具名常數派生；唔准抄死、唔准 `-D` 覆蓋物理常數、唔准翻 `AG_LAT_SIGN`。
- **2026-10-21 Mac（macOS 27.2／Apple clang 21／arm64）首次實數：rc=1、FAIL 5**——⑤⑨（residue 54282/54282/47332/0/0/53221）、⑧（hash 4d698567 兩跑相同，純掛 `&&residue==0`）、⑩（落筆 0/isqrt 1 都啱，但 `present()` 60/60 幀回 true）、①②③④（得單幀色數 15>10）、⑥b（raw 優先兩格 vy=32≠48）。探針歸因見 §9；**Windows 機往時只能出 rc=3，呢批紅係歷史上首次被見到**。
- 探針方法學（可复用）：喺 /tmp 起只讀 `main`，`#include "AeroGyro.h"`、同一檔 `.cpp` 直接砌（唔抄本），逐幀 print `level/fam/g_lon/eff/vx/vy/present()/pendingDrawn()` ＋自砌 fb `ink()` 計數——用嚟分辨「固件錯／鉗出題錯／環境差異」。實證：退場 180 幀 `lvl=0` 後盤上墨凍結喺 72,122 格而 `pend=0` 照報清白。

## 7. 工具鏈與取證面（重建環境）

- `tools/hud_simulator.py`（V1，Tk 面板）、`hud_simulator_v2.py`（V2，委託 V1）、`inject_scenarios.py`（49 劇本/5034 狀態）——三套 `--selfcheck` 係回歸基線（24/112/49·5034·657·128）。用 **brew python**（Tk）。
- 常量歸一紀律（§179）：魔法數要收做具名真相（`STEER_CENTER_RAW`、`INJECT_HZ_MIN/MAX=1/20` 喺 `run()` 層都 clamp，防止脚本直接改 `s.rate` 繞過 GUI）、劇本時長要現讀常數（抄死 2 s ⇒ 固件改 fade 速率時出假紅案）。
- Tk 輪詢鏈一律經 `_arm(ms, fn, label)`：異常食住＋留痕 `poll_err`＋恰好一次補排（`root.after` 排鏈尾冇保護＝拋錯即永久靜默而顶欄照寫正常）。
- 串口坑：每次 open 會 reset 板；RX wedge ⇒ esptool re-init；simulator 食 COM 0x3A。
- ⚠ 工具唔准為咗綠而抄死期望值；面板話自己講假話嗰啲案底照留帳。

## 8. 工程紀律（呢倉嘅「假綠」定義）

1. 未收口嘅物理假設只能靠實車／上板答，唔准憑空加第二條訊號來源。
2. 判「砌得起」要逐 env 真砌；交叉鏈語法閘唔代簽行為；push 唔等於上板。
3. 唔准 snapshot 另一粒 session 未收口嘅改動；合流要用 `git merge-tree` 先計树。
4. `git log`／commit message 係帳本：每批要寫實數（RAM/Flash/selfcheck 計數/md5），唔准只講「通過」。
5. 效果類驗證＝實機注入回放＋目視，一格一停問判詞；連續運動改用有開關嘅 GUI。

## 9. 未收口帳（下一次上機前 must-read）

| # | 事項 | 狀態 | 收口方法 |
|---|---|---|---|
| 1 | **AeroGyro 收歛死鎖**：翻色遇半途結清 ⇒ 盤上墨同凭證模型分岔，擁有權閘永遠收唔返（退場留渣 72k 格＋穩態 `present()` 每幀恆推）；⑤⑧⑩③四條紅同一根因 | 已量到、未修 | 環主改 band/cred 結清語義後重跑 host 鉗（Mac 兩分鐘出十條數） |
| 2 | ⑥b 兩格：`fb_lat=45` 推 gMag 到鉗位 ⇒ vy=32，閘期望純縱向 48——「S 只食 gMag 保嵌套」同「兜底形態=raw 直接餵」兩條契約打架 | 口徑衝突 | 環主／用家拍板邊條契約讓 |
| 3 | EMA 微步令 <0.25 G 目標收歛慢（~1 tic/幀）；host 90 幀探針量唔到解析值 | 設計後果已量 | 若嫌拖慢可調 α／提前量，需拍板 |
| 4 | `distanceUnits` 極性（1=mph 定 KPH）＋由此引致 TL「≤15 km/h 少顯示」頭號嫌疑 | 未收口 | 實車切 mph 擷取一段低速 raw76 定案 |
| 5 | `AG_LAT_SIGN`（橫 G 符號）A/B | 未收口 | 上板目視，判據符號中立 |
| 6 | `steeringAngle` 刻度（0.1°/tic vs 1°/tic） | 未收口 | 實車方向盤對數 |
| 7 | 斜路／坡道資訊：總線只有 heading＋steering，無 pitch/roll；`accelLongitudinal` 係咪 body-frame specific force（含重力）未證 | 未量 | 靜態兩格對照：平地入 D 煞住讀 `rl=`、斜路讀穩定值；含重力 ⇒ θ≈asin(rl/30)，1 tic≈1.9°，且 `AG_FB_MIN_Q8` 會俾坡道帳吃掉 |
| 8 | 兩條線未合流：rings 只喺 `feature/abyss-rings`；§181 射頻讓路只喺 master；AC/DC 代理線 25 kW；充電完成语义 | 結構債 | 合併拍板＋三 env 沙箱重砌先講得成 |
| 9 | 翻色全場重畫實際代價；`[CF] rows=` 板上對帳 host 183–189 行 | 未量 | 上板 `[FRAMESTAT]`／`[AG] rows=` 收數 |

---

## 附 A：重實作 check-list（照做就係同一套功能）

1. 讀 `docs/raw76_signal_table.md` 位序表 → 逐欄解碼，SNA 語義（保留舊值 vs 歸零）照 §2.1。
2. BLE：MTU 512 先連；只認 4fafc201 服務／beb5483e 特徵／已知名稱／已知 MAC 四選一命中（唔好單食 FFE0，街外手機都廣播）。
3. 每個直寫模組：Port{fb(), push_rect()} 注入、init/attach 一次、全檔唯一 update 呼叫點；擁有權閘＋band_of 唯一真相＋present 治理照 §4.4/§4.5 寫；逐格零 sqrt、Q8/Q16 定點。
4. Feature flag 預設 0、枱架 env 開；燒機要功能就 `-charge`；上板判詞用 §2.2 嗰幾條 1 Hz 行，**residue 判詞唔准只看 lvl=**。
5. 常數只准喺 `.h` 具名一处定義；工具／鉗期望值一律由常數派生；新劇本先問「呢個下限係咪出假題」。
6. 改完：`bash tools/gyro_ring_host.sh`（有 host 鏈）＋三套 `--selfcheck` ＋逐 env `pio run`，實數入 commit message。
