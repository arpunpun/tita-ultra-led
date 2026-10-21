# 休眠模式（關屏超低功率）分析報告（§178 提案）

> 目的：回答「新增休眠模式，關屏時超低功率運作，可以點做」。
> 口徑：同 `docs/rendering-power-analysis.md`——逐條註明**實測／規格推算／未驗**；未驗嘅數唔准當結論。
> 狀態：本檔只係分析＋建議執行順序，**未寫一行固件**。

---

## 0. 一句結論

1. 今日「關屏」＝**面板級熄屏 ＋ 節拍放輕**，SoC 同射頻照做全額工：`src/main.cpp:2595-2604` 只發 0x51=0 ＋ 0x28（Display OFF），CPU／BLE／UART 全部照跑。真·休眠要解決嘅係**後三項**，唔係面板。
2. 最大嘅電同最大嘅阻都喺 Build 系統：預建 Arduino SDK（`~/.platformio/.../esp32s3/qio_opi/include/sdkconfig.h`）實證 **冇 `CONFIG_PM_ENABLE`、冇 `FREERTOS_USE_TICKLESS_IDLE`、`CONFIG_BT_CTRL_SLEEP_MODE_EFF 0`** ⇒ light-sleep／modem sleep／DFS 一條都唔開得。呢條同 `rendering-power-analysis.md` §0.4、§F 嗰句係同一單账。
3. 建議分四級（S0 已做 → S1 熄屏 BLE 退避 → S2 light-sleep ＋ modem sleep → S3 deep-sleep 定點甦醒），**唔准一上場就跳去 S3**：S1 零 build 改動、槓桿最大（射頻扫描風暴）；S2/S3 要先答「用邊個喚醒源」呢條結構問題（見 §3）。
4. 手上**冇電流表**（同 `rendering-power-analysis.md` §6 尾條同口徑）⇒ 本檔所有毫安培全部係規格推算；落地第一粒實數必須係供電路串表量 S0/S1/S2 三檔，先至有 A/B 可言。

---

## 1. 現況基線（關屏時每粒消耗者做緊乜，全部有檔可覆核）

| 消耗者 | 熄屏期間狀態 | 證據 |
|---|---|---|
| CO5300 面板 | 0x51=0 ＋ 0x28 掃描停止；**冇發 0x10（Enter Sleep Mode）**，全倉 0x10 命中 0 | `src/Tita_CO5300.cpp:75-92`（displayOn/Off/setBrightness），grep `0x10` 無 |
| TaskDisplay（Core 1，pri 4） | 節拍放輕：tick 100 ms／apply 1000 ms，`update()` 停 | `src/main.cpp:472-479`、`3184-3210`（§97 節拍分檔） |
| taskReadSerial（Core 1，pri 5） | **唔放輕**：`g_TeslaSerial.update()`＋`ledLinkTick()`＋`BleGalaxyRadar::radioTick()` 照每輪跑 | `src/main.cpp:1399-1467` |
| 車據鏈射頻（NimBLE client） | 未連結时每 2 s 起一輪 3 s **主動掃描**（active／interval 100 ms／window 50 ms）⇒ 射頻近乎常開 | `src/TeslaSerial.cpp:651,664-666`、`TeslaSerial.h:93` |
| 燈帶鏈射頻（LedLink client） | 自帶 scan／connect 狀態機，同場照跑 | `src/main.cpp:1473`（註解自述）、`src/LedLink.cpp` |
| 除錯 GATT server | `HUD_BLE_NAME` 廣告照開（default env） | `src/HudBleServer.cpp:56-59,67`（`HUD_DEBUG_UI=0` 先關） |
| PSRAM 陰影 fb＋各 buffer | 常供電、內容照住（shadow-direct／merged flush 嘅本錢） | `src/main.cpp:806-834,1093` |
| USB-CDC | 插住就照枚舉（台架取證路徑） | `src/BleDebug.h:8-9` |

**判詞要點**：熄屏判據本身已经有四條證據（`ev1_link`／`ev2_nopkt`／`ev3_frozen`／`ev4_egress`＋raw76 `displayOn`，`src/main.cpp:2402-2464`），「幾時瞓」呢條政策**唔使新寫**；休眠模式要答嘅淨係「瞓低之後邊粒仲企喺度聽、用咩喚醒」。

---

## 2. 硬約束（逐條有出處，唔係擔心出來的）

1. **SDK 冇 PM**：`sdkconfig.h` 逐條查實（2026-10-21 grep 覆核）：`CONFIG_PM_ENABLE` 命中 **0**、`FREERTOS_USE_TICKLESS_IDLE` 命中 **0**、`CONFIG_BT_CTRL_SLEEP_MODE_EFF 0`（無 modem sleep）；有嘅淨係 `CONFIG_ESP_SLEEP_*_LEAKAGE_WORKAROUND`（`esp_light_sleep_start()` 本身可用）＋`CONFIG_ESP32S3_DEEP_SLEEP_WAKEUP_DELAY 2000`（deep-sleep 喚醒延遲 ≈2 ms，規格數）。⇒ light-sleep 只能手動 `esp_light_sleep_start()`（唔使改 SDK），但「FreeRTOS 瞓＋modem sleep 自動協同」要自編 SDK 或換 sdkconfig，属**推倒重建級**風險（會動到晒三條 env 嘅基數，§176「同樹重建 A/B」嗰套對帳要全部重做）。
2. **喚醒源只有定點結構可用**：車據係 CH9141 **BLE 透傳落 UART2**（`src/main.cpp:10`），S3 deep-sleep 唔支援 UART 喚醒 ⇒ 得 `ext0`(GPIO)／`ext1`(MAC)／timer。RX 腳（GPIO5）靜態係高，透傳模組內部反相／空閒態**未量**⇒ ext0 線邊沿唤醒屬**未驗假設**；定時器輪喚（每 N 秒甦醒起一輪短掃描）係構造上唯一講得通嘅 deep-sleep 喚醒路。
3. **PSRAM**：deep-sleep 落 PSRAM 斷電 ⇒ 陰影 fb、LUT、全部緩衝歸零，甦醒＝重 init＋重畫；而 shadow-direct 嘅「板上影像是面板」不變量（§127）要重新建立先准 `displayOn()`，否則 0x28 留低嘅瞓前舊幀會flash一啖。呢條同 §98 已經處理過嘅「先推一幀、後 0x29」次序（`main.cpp:2577-2612`）係同一單账，**呢段機制要繼承，唔准當舊事**。
4. **task_wdt**：台架已立過案底（`main.cpp:3198-3201`、`src/NaviUI.cpp:52`）⇒ tickless／睡眠循環要喂狗或喺瞓前 disable、瞓醒 re-enable，寫錯就係 boot-loop。
5. **NVS／boot reason  machinery 已齊**：`esp_sleep_get_wakeup_cause()` 已 include（`main.cpp:1541,1570`）、reset-reason 全鏈日誌已有（`1544-1622`）⇒ 休眠甦醒嘅取證欄唔使从零起。
6. **安全語義窗口**：車門／檔位／充電槍喚醒（`main.cpp:2405-2434,3167-3170`）而家靠持續扫描；S2 靠 connection interval（百 ms 級，規格推算）；S3 靠定時器 N 秒 ⇒ **N 就係「上車到屏亮」嘅最壞延遲**，呢個要寫落規格再用家拍板，唔准工程側私自當「應該冇人介意」。

---

## 3. 等級設計（S0→S3，逐級可獨立收口）

### S0（已落地，本檔基線）
熄屏＝0x28＋節拍 100/1000 ms。射頻唔郁。——即「唔做嘢，唔瞓低」（§96-99 原口徑）。

### S1「熄屏射頻退避」——提議第一刀，零 build 改動
- **做乜**：`screen_off` 持續 N 秒後——
  - ① `TeslaSerial` 掃描節流退避 2/5/10/30 s（`rendering-power-analysis.md` §F 後半早已立咗案，一直未執行）；連結中則拉長 connection interval／改被動。
  - ② `LedLink` 熄屏期暂停重連（燈帶物理上黑車入面睇唔到，語義零損失）。
  - ③ `BleGalaxyRadar` 被動模式照跑（佢食掃描風暴嘅順風車，退避後自動跟細）。
  - ④ `HudBleServer` 廣告：default env 照留（除錯路徑）、`-lean` 構造上已無。
- **代價**：喚醒延遲由「≈掃描窗內」退化到「≤退避上限」。判詞：用家拍板 30 s 可唔可以接受。
- **收益（推算）**：未連結掃描風暴係「射頻幾乎常開」→ 占空 ~50% → 退避 30 s 档占空 <10%。無實數，因為冇電流表。
- **驗證**：新取證欄（§4）`[SLEEP] rf=` 讀退避档；枱架 `inject_scenarios` 得出一版「熄屏 2 分鐘 → 重連 → 屏亮」行程。

### S2「light-sleep ＋ modem sleep」——要 build 改動，第二刀
- **做乜**：`CONFIG_PM_ENABLE`＋`FREERTOS_USE_TICKLESS_IDLE`＋NimBLE sleep ⇒ 熄屏期 FreeRTOS idle 自動入 light-sleep，BLE 連結用 connection event 喚醒 CPU（車據照到、延遲 ≈ 數個 connection interval）。
- **結構問題要先答**：`taskReadSerial` 入面嗰粒**阻塞 `connect()`（timeout 6 s）**（§98 案底：`TeslaSerial.cpp:691`）同 tickless idle 疊埋會產生「瞓住等 socket」嘅怪態 ⇒ 需先將 connect 改非阻塞或喺 connect 期 `esp_sleep_disable_wakeup_source` 兜底。呢條係 S2 真正嘅風險項，唔係 sleep 本身。
- **面板側順手**：熄屏時補發 0x10（Enter Sleep）、喚醒行 0x11（Sleep Out）→ displayOn 前。規格推算 CO5300 OFF＋sleep 待機 ~µA–mA 級，AMOLED 熄咗本就冇發光功耗，呢刀小，但係**全倉唯一未做嘅面板側手勢**。
- **代價**：自編／換 sdkconfig ⇒ 三條 env 建置基數作廢重量（§176 沙箱對帳全套重跑）；USB-CDC 喺 light-sleep 斷開（台架取證會見到「虛擬串口消失」）⇒ 取證行要在甦醒邊沿補印。

### S3「deep-sleep 定點甦醒」——只當 S1＋S2 嘅數證明唔夠先考慮
- **做乜**：熄屏 M 分鐘＋`long_dead`（車睡）⇒ `esp_deep_sleep_start()`；喚醒源＝RTC 定時器每 N 秒，甦醒後短掃描（窗口收紧到 1 s）再瞓。
- **後果帳**：甦醒＝全 boot 鏈（LVGL／NVS／面板 re-init），「上車到屏亮」要加 boot 時間；瞓前 state 要落 NVS（`HudConfig.cpp:127,153` 機制已有）。USB 插住台架時**唔准入 deep-sleep**（否則每次取證都當死機），判據照 `BleDebug.h` 嗰兩條注入路徑分家。
- **定位**：本專案係車載常供電（acc 供電帳由車側管），S3 嘅主要價值係「泊車隔夜」場景；除非用家明確要隔夜毫安帳，否則**唔建議做**——佢把 §98 建立返嘅全部取證連根拔（每 N 秒一次冷 boot 日誌）。

### 唔建議做嘅方向
- 「關屏＝斷面板電」：無 power-gating 硬件（只有 rst 腳 `Tita_CO5300.cpp:14-23`），用 GPIO 硬斷 QSPI 供電屬改板級。
- 「用 `esp_timer` 換晒所有 vTaskDelay」：得個 form，慳唔到一粒 mA。
- 「一次過 S1–S3 齊落」：違反本倉 A/B 逐刀口徑（`feedback-evidence-driven` 同 §176 方法），S2 未量之前 S3 就係空談。

---

## 4. 取證欄設計（照 `[DISP]` 口徑：一次轉換一行、USB＋FlightLog 兩路同一格式字串）

提議新行 `[SLEEP]`（欄位預算照 §98 手藝，字串只寫一次）：

```
[SLEEP] st=S1 rf=backoff/30s link=0 wake=<ms> why=<trigger> cause=<esp_sleepcause>
```

- `st=` 当前休眠档（S0/S1/S2/S3，編譯期上限＋運行期狀態）；
- `rf=` 射頻退避階段（S1 唯一新行為，必須有實數可对帳）；
- `link=` 車據連結態（喚醒能力嘅直接旁證）；
- `wake=` 由熄屏到甦醒邊沿實際等咗幾耐（同 `[DISP] wake=` 手藝對稱）；
- `why=` 甦醒判據（沿用 ev1–ev4／door／charge／gear 語義，唔另起爐灶）；
- `cause=` `esp_sleep_get_wakeup_cause()`（S2/S3 先有意義；`ESP_RST_DEEPSLEEP` case 已喺 `main.cpp:1554`）。

工具鏈跟手：`hud_simulator_v2 --selfcheck` 加休眠档預期欄鏡像、`inject_scenarios.py` 加 `sleep_demo` 劇本（泊車→熄屏→退避各档→注入喚醒→`wake=` 對帳）。呢兩條屬 §172b 式「工具＋文書」改動，唔使重燒攞唔到板級數 ⇒ **S1 落地必須連劇本一齊交**，唔准得固件。

---

## 5. 建議執行順序（每步都要能量到先走下一步）

1. **量基線**：供電路串電流表（或可量測供電板），記 S0 熄屏檔 mA。冇呢粒數，後面全部級都係玄學（§0.4）。
2. **S1 射頻退避**：代碼級改動、零 build 系統風險、預期係熄屏功耗嘅最大單條（掃描風暴案已由 §98 取證坐實）。收口判詞：熄屏 2 分鐘後重連車據，`[SLEEP] wake=` ≤ 退避档 ＋屏亮次序照 §98「先推幀後 0x29」冇破。
3. **S2 前置 experiment**（一行檔，唔改代碼）：`-DCONFIG_BT_NIMBLE_PINNED_TO_CORE=1` 嗰粒 §99-5 提過嘅實驗順帶檢查 nimble 同 sleep 協同嘅優先級形態。
4. **S2 light-sleep**：要先決答 §3-S2 條「阻塞 connect()」結構問題；sdkconfig 一換 ⇒ 三條 env 建置數全部重量（§176 沙箱 A/B 全套）。
5. **面板 0x10**：可掛喺 S2 一齊落（同一條熄屏邊沿），唔使獨立排刀。
6. **S3**：除非 1–4 嘅數證明「泊車隔夜」仍唔達標，否則唔做。

---

## 6. 未驗清單（誠實帳）

- 全部 mA 數：規格推算，未量（無電流表）。
- CH9141 UART 空閒態與 ext0 喚醒可行性：未量。
- NimBLE connection interval 熄屏實際 negotiate 到嘅值（決定 S2 延遲）：未讀檔確認，`TeslaSerial.cpp` 未見顯式設定 ⇒ 大概率默认（推算 30–50 ms 級）。
- CO5300 datasheet 嘅 sleep-in 曲線：無檔，0x10 效果屬「命令集標準行為」推算。
- USB-CDC 喺 light-sleep 嘅具體行態（斷開定列舉保留）：未板測。
- 「退避 30 s 可唔可以接受」：用家拍板項，唔屬技術帳。

---

## 7. 一句收尾

「超低功率」呢單嘅大頭唔喺面板（0x28 已熄咗），喺**射頻扫描風暴**同**SoC 從未真正瞓過**：前者 S1 零風險可收，後者要自編 SDK 先攞到路權。建議批 S1＋量基線呢兩刀先落，S2 待數。

---

## 8. §178 落板帳（S1 已寫，**未燒未枱架**；2026-10-21）

用家判詞「先幫我做安全的改動～不要燒錄」⇒ 本批只做 S1 嘅**閘後**版本：預設 0 ⇒ 出貨映像構造上冇呢條路，枱架用 `-sleep` env 一條映像攞數。

### 8.1 改咗乜（五檔）

| 檔 | 改動 |
|---|---|
| `src/HudFeatures.h` | 新閘 `HUD_SLEEP_BACKOFF`（預設 **0**）＋`HUD_SLEEP_BACKOFF_MAX_MS 10000`（台階上限） |
| `src/TeslaSerial.cpp` | 階梯狀態（2→4→8→10 s）＋兩道節流閘改食同一粒 `TESLA_SCAN_GAP_MS()`（原來自面 2000 兩处全部退場）；`[SLEEP]` 取證行只喺邊沿印一行；歸零三條：食到一幀／`~R`／退避解除；升格只喺**真起一輪掃描**之後 |
| `src/TeslaSerial.h` | `teslaSetRadioBackoff()`／`teslaScanGapMs()` 宣告（宣告唔閘、定義閘 1 ⇒ gate 0 冇符號） |
| `src/main.cpp` | 喺 `panel_off_request`（[main.cpp:2485](file:///Users/arpunpun/Project/tita_ultra_led/src/main.cpp#L2485)）餵一條邊沿旗俾車況鏈；**唔准** TeslaSerial 自己再判一次「而家係咪瞇緊」（§25⑦ 第二份真相口徑）；刻意食 `panel_off_request` 而唔係 `screen_off` ⇒ 告別圖嗰 5 s 唔收慢射頻 |
| `platformio.ini` | 新 `[env:esp32-s3-devkitc-1-sleep]`（extends default，唯一變數＝閘 1）；全倉 env **16→17** |

**刻意冇做**：掃描射頻參數（active／`setInterval(160)`／`setWindow(80)`／3 s 窗）一行冇改——改呢度就係用「掃得淺」換「瞓得耐」，兩單账會混做一體；面板 0x10、LedLink／debug 廣告退避、`CONFIG_PM` 全部留返後面逐刀。

### 8.2 本批實證（全部沙箱 `/tmp/box178`＋基準 `/tmp/box178base`（`git archive HEAD`），工作樹 `.pio` 冇郁）

- 三條建置 rc=0：基準 default／改動 default／`-sleep`。
- **閘 0 零 footprint 已實證（唔係口頭聲明）**：改動樹 default 對基準樹 default ⇒ RAM **145,752 B／44.5%**、Flash **2,404,293 B／65.5%** **逐字相同**，且同 §172 記錄嗰兩個數一致；`nm` 全檔符號表 `diff` **0 行**；`firmware.bin` 差 **65 B**，全部喺 offset 176–183（建置時間戳）＋尾端摘要位 ⇒ 同 §177 講嗰條「同樹兩次重建本来就有 65 B 差」嘅形態吻合。
- 閘 1 代價：`-sleep` 對同樹 default ＝ **RAM 145,752 B（零增）／Flash 2,404,725 B（+432 B）**；`nm` 查證 `main.cpp.o` 喺 `-sleep` 引用咗 `teslaSetRadioBackoff`、喺 default **0 引用** ⇒ 「忘記帶 -D 就假綠」呢條陷阱本次係反過嚟用做證據。
- 工具：`hud_simulator_v2 --selfcheck` rc=0、**MISMATCH 0**，新增 **7 條 §178 結構錨閘**（閘預設 0／兩道節流食同一粒／射頻參數冇被拖細／閘 0 展開成常數／階梯**現讀固件**且首格==2000 單調不減尾格<=上限／歸零三條齊＋升格唯一處／餵方喺 `panel_off_request` 且全倉只呼叫一次）；`hud_simulator.py`、`inject_scenarios.py` 各 rc=0（scenarios=48 states=4955 fields_known=128 照 §172b 冇變）；`AG compared=52`／`cfg=13`／`fwv=43`／`LED=84` 全部冇郁。
- ⚠ 本批**未燒板** ⇒ 板上零行 `[SLEEP]`；上面全部係「代碼結構＋建置數」嘅證據，**唔算功耗證據**，亦唔算「退避有效」。

### 8.3 燒板之前要先講定嘅三條（用家拍板項）

1. **喚醒延遲上限**：本批台階收喺 **10 s**（分析報告原提案 30 s）。判詞格＝熄屏＋未連線 2 分鐘後重新餵料，`[DISP] wake=` 嘅增量就係要用家忍唔忍嘅數；10 s 嫌慢 ⇒ 砍台階尾格，嫌唔夠省 ⇒ 抬到 20/30 s（改 `kBackoffLadderMs`＋`HUD_SLEEP_BACKOFF_MAX_MS`，兩处要同時改，selfcheck 嗰條「尾格<=上限」會釘住）。
2. **量基線先**：冇電流表 ⇒ 「退避慳幾多」呢單账今日仍然只能講佔空比（3 s 窗 ÷ gap：2 s→~100%、4 s→75%、8 s→37.5%、10 s→30%），**唔准引用毫安數**。
3. **`[SLEEP]` 要唔要落出货 env**：預設 0 ⇒ 交付版唔會有呢條行。若要用家用車上收「瞓咗幾耐先連返」嘅實數，就要唔使整條 env 轉預設 1（屬政策改動，唔属取證）。

### 8.4 收口判詞（`-sleep` 上枱架先至攞到嘅數）

- `[SLEEP] st=backoff step=` 必須見到 0→1→2→3 遞增而 `gap=` 跟住 2000→4000→8000→10000；`step=0` 恆零 ⇒ 兩道節流其中一道冇食新數（結構錯，非調參問題）。
- 屏亮期間構造上唔准出現 `st=backoff` ⇒ 見到即判死（政策越界）。
- 熄屏後重新餵料 ⇒ `[SLEEP] st=active` ＋ `[DISP] … wake=` 兩行一起對帳；`wake=` 破 15 s ⇒ 台階太深，退回一格。
- `~R` 一定要即刻由 2 s 嗰格起步（`requestReconnect()` 已歸零）⇒ 枱架「叫得醒但慢半拍」屬缺陷。
- 已連線時射頻本嚟就唔起掃 ⇒ 退避喺呢段構造上零作用，**唔准當「連結後收慢料」**，亦唔准拿連結態嘅功耗差去歸因俾本批。

