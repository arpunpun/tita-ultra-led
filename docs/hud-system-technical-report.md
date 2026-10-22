# TITA Ultra HUD — 全面技術報告（AI 可重實施工裝）

> 目的：任何 AI / 工程師拿到呢份文件＋本倉代碼，可以**重實作同一套功能設計、邏輯同訊號**，
> 唔需要靠口傳。所有數都係 2026-10-21 喺 `feature/abyss-rings`（tip `6840125`）同
> 本地 `master`（`a35442b`，含 §180＋§181 合流）實測／核數得嚟；標「未收口」者只能靠實車／上板答。
> ⚠ **2026-10-22 §184 更新**（本地 master `532a738`）：G 視覺（AeroGyro）由固件到工具到文書**連檔拆走**
> ⇒ 本文件 §2.3／§3／§4／§6／§9 涉及 G 嘅段落已改做**退場墓碑**（舊數照留做年代記，唔準再抄做現況）；
> 工具面三套 selfcheck 嘅基線數亦跟手改（見 §7）。
> ⚠ **2026-10-22 §184c 更新**：第二粒 G 載體 §S3「G 值球」（`HUD_GMETER`；§148 已撤回預設 0）亦連代碼拆走
> ⇒ 本倉固件＋sim 構造上**零 G 載體**；`[GM]` 取證行、`GM_*` 常數、`gmeter.ts` 全部退場（見 §4 末兩條）。
>
> 閱讀順序建議：§1 架構 → §2 訊號鏈 → §3 feature flag／env 矩陣（**呢節解釋成組功能「消失」**）
> → §4（§184 退場墓碑）→ §6 host 鉗方法學 → §9 未收口帳。

---

## 1. 系統架構總覽

- 硬件：ESP32-S3（`esp32-s3-devkitc-1`）＋ 466×466 圓形 AMOLED（圓心座標 233，0..465 制）。
- 軟件棧：PlatformIO + Arduino + LVGL（`src/`），**無浮點、無 malloc、無 LVGL 物件**係直寫像素模組（ChargeEnergyField／BleGalaxyRadar；§184 之前仲有第三粒 AeroGyro，已連檔拆走）嘅三大鐵律；LVGL 層（NaviUI）本身有用 float，兩層唔好混。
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
| `accelLongitudinal`/`accelLateral` | int8 tic | **÷30≈G**（協議帳照留）；⚠ §184 起固件**冇任何 G 載體**：舊換算鏡像 `AG_ACCEL_NUM_Q8=128 / AG_ACCEL_DEN=15` 已連 `AeroGyro.h` 拆走，呢兩欄而家只俾信令層測試，唔準當「屏上有嘢」嘅依拠 |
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
- ⚠ §184 起冇 `[AG]` 行：AeroGyro 條 printf 連檔拆走（舊欄序 `lon= lat= lvl= act= rl= rr= el= er= vx= vy= fam= rows= px=` 只准當紀錄）。
- `[CF] lvl= rows= tail= vr= vt= dc= pend=`（充電向心場；**判詞唔准只睇 lvl=，pend>0 即留渣**）。
- `[BG] win=/refuse=/ing=`、`~RD` 快照 `on=`、`~BLE win_en=/p=`（雷達窗口）。
- `[CFG] === config mode ===`、`[RADIO] ref=`、`[SLEEP] st=/step=/gap=`（portal／射頻／退避）。

### 2.3 （§184 退場）訊號來源仲裁契約——「raw76 真值優先＋推算兜底」
- 呢條契約当年只有一個消費者（AeroGyro）；模組連檔拆走之後，`src/` 已冇 `set_g_fallback()`／`FB_MIN_Q8`／
  `AG_FB_MIN_SPEED_KMH` 任何載體（grep 零命中）⇒ **本節只講方法學，唔講現行常數**：
- 「真值優先＋推算兜底」＝喺**模組內部**一次取大（`use_raw = (|raw| ≥ 下限) || (|fb| ≤ |raw|)`），
  呼叫端只負責每幀餵兩份同單位樣本；**唔准相加／平均／喺呼叫端自己判**。呢條設計係為咗答「總線耳背嗰陣
  屏上有冇嘢」，任何第二個兜底路徑都會變成第二份真相。
- ⚠ 要落回呢條契約，先要有新載體＋新常數（由用家拍板），唔准喺工具度凭空鏡像。

## 3. Feature flag／env 矩陣（功能「消失」嘅結構真相）

`src/HudFeatures.h` 全部預設 **0**（出貨零 footprint 政策；隔離證據：`nm firmware.elf | grep -c <Module>` 喺 default=0）。開閘只准喺 `platformio.ini` build_flags，**唔准喺代碼度默開**：

| 模組 | flag | 開喺邊啲 env |
|---|---|---|
| P 檔藍牙星系雷達 | `HUD_BLEGALAXY` | `-blegalaxy`、`-bgalaxy-rdiag`、`-charge`、`-charge-rdiag` |
| 充電能量向心場（粒子） | `HUD_CHARGE_FIELD` | `-charge`、`-charge-rdiag` |
| 熄屏射頻退避 | `HUD_SLEEP_BACKOFF` | `-sleep` |

- ⚠ `HUD_AERO_GYRO` 一行已喺 §184 由本表刪走（`-gyro`／`-gyro-rdiag` 兩條 env 移除 ⇒ 18→16 條 env）。
- **要重現「現時全部前景功能」＝燒 `esp32-s3-devkitc-1-charge`**（`HUD_BLEGALAXY`＋`HUD_CHARGE_FIELD` 兩粒刻意齊開，唔准拆開燒——核心判詞全部係「檔位／狀態交替」形態判，見 `platformio.ini:558-563`）。
- 2026-10-21 Mac 實測：default SUCCESS RAM 145,752 B／Flash 2,404,489 B（含 portal 修復 +284 B）；`-charge` 三模組符號 48 粒、default 0 粒。
- ⚠ 兩條平行線：**`feature/abyss-rings` 冇 §181「射頻擁有權三層讓路」**（P→D 20 秒卡頓嘅修復喺 master）；反之 master 嗰邊 §180 編號指舊「姿態環」，**深淵階梯 rings 只喺 branch**。上機前要先揀線或者合併。

## 4. （§184 退場墓碑）G 視覺全鏈——AeroGyro／姿態環已連檔拆走

⚠ 本節原本係 AeroGyro（D 檔 G 前景層）全規格。**2026-10-22 用家直令「全面刪除 g force 效果」**
⇒ 下面講嘅嘢已经唔喺樹上，只准當「當年點樣砌」嘅紀錄，唔准當重實施依拠：

- 固件：`src/AeroGyro.{cpp,h}`（543／198 行）刪除；`main.cpp` 三處 `#if HUD_AERO_GYRO` composite
  掛鉤＋init/attach＋`s_sw_ag` 開關、`NaviUI.cpp` 姿態環 tick（原 5016–5102）同 §159 推算兜底
  （`set_g_fallback()`／`GM_*`／`FB_LON_TIC_PER_MS`／`AG_FB_MIN_Q8`）全部拆走 ⇒ 而家 `src/` 逐檔
  grep 得返墓標。
- env：`-gyro`／`-gyro-rdiag` 兩條移除（18 → 16 條）；`src/HudFeatures.h` 嘅 `HUD_AERO_GYRO`
  留墓標恆 0，**唔准當「還返 G force」嘅後門**。
- 取證／工具：`[AG]` printf、host 真碼鉗 `tools/gyro_ring_host.{cpp,sh}`、V2 嘅 G 鏡像引擎＋
  「姿態環劇本」GUI tab＋`AG_*` 常數副本、`inject_scenarios.py` 兩條 G 劇本
  （`g_force_steps`／`gyro_demo`）全部拆走；`accelLongitudinal/accelLateral` 兩粒 slider 只做
  信令層注入（面板已標明「冇載體、唔上屏」）。
- 文書：`docs/aero-gyro-tech-brief.md`（597 行）刪除。
- 要重讀舊規格（唯一正路）：`git show 532a738^:src/AeroGyro.h`（常數逐條）、
  `git show 532a738^:src/AeroGyro.cpp`（整數路徑）、
  `git show 532a738^:docs/aero-gyro-tech-brief.md`（全規格）。
- ⚠ 唔准拿本節舊常數去改工具閘或「就閘改數」：還原效果要由用家重新落指令＋重砌固件＋重燒，
  唔係工具側可以自證嘅嘢。
- **§184c（同日）第二粒 G 載體一併退場**：§S3「D 檔動態 G 值球」（`HUD_GMETER`；§148 已撤回、
  預設 0，代碼一直留喺 `#if` 之後）⇒ `NaviUI.cpp` 四段 `#if`／`NaviUI.h` 成組 `GM_*`／
  sim `tools/hud_web/lib/hud/sim/gmeter.ts`／1 Hz `[GM]` 取證行全部拆走，`HUD_GMETER` 名已冇定義
  ⇒ 任何 `-DHUD_GMETER=1` 都唔會生返粒球。本倉固件＋sim 而家**構造上零 G 載體**；
  復舊指针同上（`git show 532a738^:…`）。
## 5. 其他前景模組速寫

### 5.1 ChargeEnergyField（充電粒子＝「能量向心匯聚場」，`HUD_CHARGE_FIELD`）
- 觸發：`cf_on = (gear=='P' && charge_view_active)`；`charge_view_active = isChargingNow || 1≤chargeStatusCode≤5`（`NaviUI.cpp:398`）；kw 來源＝電壓×电流（同小程序公式）＋ cumulative-delta。
- 幾何：40 粒 × 28 B；帶閘 `90² ≤ r² ≤ 216²`（內緣=核心吸收、外緣同 SOC 環 218 留 2 px 縫）；重生帶 r 195..214。
- 速度律（真碼 `ChargeEnergyField.cpp:198-201`，kw_q8 鉗 `CF_KW_CEIL_Q8`）：
  `v_r = 2560 + kw·7/32`、`v_t = 5120 + kw·3/8`（Q8 px/s）、`tail = 10 + kw·9/32000` 鉗 28；抖動 `vk ∈ [200,312] Q8`。
- 色：r 推色階 `li=(216−r)>>3`（0..15）；AC/DC 由代理線 `CF_DC_KW_Q8=25 kW` 一刀揀表（總線冇載體，唔准當車嘅事實）；**kW 唔准推第二條顏色路**。
- 黑像素先寫閘＋self-erase；`[CF] pend>` 判詞嘅道理同 §5.2 雷達嗰邊一樣：**簿記話清淨唔等於盤上冇渣**。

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

## 6. Host 真碼鉗方法學（喺 Mac 度砌**固件檔本體**嚟收口）

- 現行只有一条：`bash tools/charge_field_host.sh`——編 `src/ChargeEnergyField.cpp`＋`src/HudSincos.cpp`
  嗰**兩檔本體**（唔係抄本）＋`tools/charge_field_host.cpp`，`-std=gnu++17 -O1 -Wall -Wextra -Werror`、
  `-DHUD_CHARGE_FIELD=1` 只開閘；`-Itools/host_stubs` 排喺 `-Isrc` 前面 ⇒ `esp_attr.h` 食替身（只清
  `DRAM_ATTR`）。⚠ 呢度唔准加任何 `-D` 改物理常數。exit 0 = 七條閘全過。
- rc 語義（全部 host 鏈通用，唔准混）：0=全過；1=有紅（列名）；2=冇任何編譯器；
  **3=只過交叉鏈 `-fsyntax-only` ⇒ 語法閘唔證行為，唔准冒充「跑過」**（案底：Windows 機往時只能出 rc=3，
  「綠色」喺嗰邊構造上唔代表 anything）。
- 判據鐵律：期望值一律由固件 `.h` 具名常數派生；唔准喺鉗度抄死、唔准放寬閘值、唔准 `-D` 覆蓋物理／幾何常數。
- 探針方法學（可复用）：喺 /tmp 起只讀 `main`，`#include` 固件頭、同一檔 `.cpp` 直接砌（唔抄本），
  逐幀 print 內部狀態 ＋自砌 fb 數「落筆格」——用嚟分辨「固件錯／鉗出題錯／環境差異」。
- ⚠ §184 之前第二條 host 鏈係 `tools/gyro_ring_host.sh`（十條閘，`src/AeroGyro.cpp` 本體）。佢連同
  2026-10-21 Mac 首次實數（rc=1、FAIL 5：⑤⑨ 收歛 residue、⑧ hash、⑩ `present()` 60/60、①②③④ 單幀色數
  15>10、⑥b raw 優先 vy=32≠48）一齊退場 ⇒ **嗰五條紅唔係「修好咗」，係連載體一齊拆走**；
  成組帳目同閘設計嘅詳細口徑喺 `git show 532a738^:docs/aero-gyro-tech-brief.md`（§8b）＋
  `git show 532a738^:tools/gyro_ring_host.cpp`。方法學（上面四條）照留，因為佢同 ChargeField 嗰條鏈一樣用。
## 7. 工具鏈與取證面（重建環境）

- `tools/hud_simulator.py`（V1，Tk 面板）、`hud_simulator_v2.py`（V2，委託 V1）、`inject_scenarios.py`（劇本／狀態簿記）——三套 `--selfcheck` 係回歸基線。**§184 拆走 G 之後嘅現行基線（2026-10-22 實測）**：V1 rc=0／27 格、V2 rc=0／41 格 `[v2]`＋委托 V1、`inject_scenarios` rc=0／scenarios=47 states=4885 silent_ticks=657 fields_known=128（拆之前 49／5034，差額就係 `g_force_steps`＋`gyro_demo` 兩條 G 劇本）。
- ⚠ 頭less 自檢用 `/usr/bin/python3`（PATH 嗰粒 brew 3.15 冇 `_tkinter` ⇒ 假紅）；GUI 先要 brew python（Tk）。三套 selfcheck **唔准接 pipe**（`| head` 會 SIGPIPE 出假 rc）。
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
| 1 | ~~AeroGyro 收歛死鎖~~（退場留渣 72k 格＋穩態恆推；⑤⑧⑩③四條紅同一根因） | **§184 連檔拆走 ⇒ 帳關咗，但唔係「修好」**：載體冇咗，五條紅隨住消失 | 要還原 G 先要有新模組＋新 host 鉗，再由用家落指令 |
| 2 | ⑥b 兩格（`fb_lat=45` 推 gMag 到鉗位 ⇒ vy=32 vs 閘期望 48）：兩條契約打架 | **隨 §184 退場**（仲裁契約本身嘅教訓已收返去 §2.3） | 同 #1 |
| 3 | EMA 微步令低 G 收歛慢（~1 tic/幀） | **隨 §184 退場**（方法學：探針窗短過收歛時延 ⇒ 量唔到解析值，寫鉗者必讀） | 同 #1 |
| 4 | `distanceUnits` 極性（1=mph 定 KPH）＋由此引致 TL「≤15 km/h 少顯示」頭號嫌疑 | 未收口 | 實車切 mph 擷取一段低速 raw76 定案 |
| 5 | ~~`AG_LAT_SIGN`（橫 G 符號）A/B~~ | **§184 連檔拆走 ⇒ 冇旋鈕可 A/B** | 要翻符號要先有模組 |
| 6 | `steeringAngle` 刻度（0.1°/tic vs 1°/tic） | 未收口 | 實車方向盤對數 |
| 7 | 斜路／坡道資訊：總線只有 heading＋steering，無 pitch/roll；`accelLongitudinal` 係咪 body-frame specific force（含重力）**仍未證** | 未量（⚠ §184 之後**板上冇 `rl=` 可讀**：要量只能靠工具側擷取 raw76，或者另起載體） | 靜態兩格對照：平地煞住 vs 斜路讀同一欄穩定值；含重力 ⇒ θ≈asin(rl/30)，1 tic≈1.9° |
| 8 | 兩條線未合流：rings 只喺 `feature/abyss-rings`；§181 射頻讓路只喺 master；AC/DC 代理線 25 kW；充電完成语义 | 結構債 | 合併拍板＋三 env 沙箱重砌先講得成 |
| 9 | 翻色全場重畫實際代價；`[CF] rows=` 板上對帳 host 183–189 行 | 未量 | 上板 `[FRAMESTAT]`／`[CF] rows=` 收數（`[AG]` 已喺 §184 退場） |

---

## 附 A：重實作 check-list（照做就係同一套功能）

1. 讀 `docs/raw76_signal_table.md` 位序表 → 逐欄解碼，SNA 語義（保留舊值 vs 歸零）照 §2.1。
2. BLE：MTU 512 先連；只認 4fafc201 服務／beb5483e 特徵／已知名稱／已知 MAC 四選一命中（唔好單食 FFE0，街外手機都廣播）。
3. 每個直寫模組：Port{fb(), push_rect()} 注入、init/attach 一次、全檔唯一 update 呼叫點；擁有權閘／`band_of` 唯一真相／present 治理照 §5.1（ChargeEnergyField）＋§5.2（BleGalaxyRadar）現行碼寫；逐格零 sqrt、Q8/Q16 定點。
4. Feature flag 預設 0、枱架 env 開；燒機要功能就 `-charge`；上板判詞用 §2.2 嗰幾條 1 Hz 行，**residue 判詞唔准只看 lvl=**。
5. 常數只准喺 `.h` 具名一处定義；工具／鉗期望值一律由常數派生；新劇本先問「呢個下限係咪出假題」。
6. 改完：`bash tools/charge_field_host.sh`（§184 起呢條係唯一 host 鏈）＋三套 `--selfcheck` ＋逐 env `pio run`，實數入 commit message。
