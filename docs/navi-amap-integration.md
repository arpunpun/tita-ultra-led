# 高德導航接入 TITA HUD —— 可行性分析與技術方案（v2：手機端零開發）

日期：2026-10-12 ・ 對象：用家（非程序員）・ 結論先行

**參考項目**：[zd423/AMap-（Navi-Link）](https://github.com/zd423/AMap-)、
[ktkiss/AutoNavi-broadcast-forwarding-receive](https://github.com/ktkiss/AutoNavi-broadcast-forwarding-receive)

> **v2 修訂記錄**：用家拍板「**手機端唔做任何開發**」——v1 的「改造 Navi-Link 加 BLE 橋」
> 一節整條刪除，改用「現成轉發 App ＋獨立橋接板」架構（路線 A'），並以「HUD 恢復 WiFi」
> （路線 B'）為後備選項。其餘決策（D3 紅線、限速仲裁、熄屏政策）保留。

---

## 0. 一句話結論

**仍然可行，而且手機可以一行 code 都唔寫**——但要先講死一個物理事實：

> 高德廣播（`AUTONAVI_STANDARD_BROADCAST_SEND`）係 Android **機內** Intent 廣播，
> 只能被手機上嘅 App 接聽；Android 冇任何原生功能會將佢透射出藍牙。
> ⇒ 「手機零開發」做到到；「手機零 App」做唔到。底線＝**側載現成 App，裝完即用**。

推薦架構（路線 A'）：**高德 App ＋現成轉發 App（ktkiss 現有專案，唔改碼）→ 車內 WiFi →
¥10 級 ESP32-C3 橋接板（收 TCP、轉藍牙）→ TITA HUD（純 BLE 接收）**。
HUD 本身嘅「冇 WiFi」紅線（決策 D3）**完整保留**，WiFi 壓力全部隔離喺橋接板上。

---

## 1. 兩條數據鏈嘅源頭證據（點解係呢兩個 repo）

### 1.1 Navi-Link（zd423/AMap-）——協議百科全書，**唔改佢**

高德地圖（Android，含車機版公版 APK）導航／巡航期間持續廣播系統級 Intent：

```
action = "AUTONAVI_STANDARD_BROADCAST_SEND"
```

Navi-Link 嘅 `AmapNaviReceiver.java` 按 `KEY_TYPE` 分揀，**已核實欄位**：

| KEY_TYPE | 含義 | 已核實欄位名 |
|---|---|---|
| `10001` | 導航／巡航主訊息 | `NEW_ICON`（轉向圖示）、`SEG_REMAIN_DIS_AUTO`（剩余距離）、`CUR_SPEED`、`LIMITED_SPEED`、路名（鍵名取證時確認） |
| `60073` | 紅綠燈倒數 | `redLightCountDownSeconds` |
| `13001`/`13012` | 車道線 | 前方可行車道 |
| `12110` | 区間測速 | 区間限速 |
| `13011` | TMC 路況 | 擁堵進度 |

佢自帶 `BroadcastDebugDialog.java`（廣播欄位除錯工具）——Phase 0 取證直接用。
另外佢證明咗**高德喺前景定背景都會廣播**（前台服務＋動態註冊 receiver 就食到）。

> ✅ **2026-10-12 升級**：搵到**官方協議原文**——《AmapAuto标准广播协议》2018-08-13 版
> （120 頁 PDF，已存 `docs/reference/AmapAuto标准广播协议_20180813.pdf`，
> 文字版 `amapauto_protocol_text.txt`）。以下欄位名/枚舉**全部改為官方定案，唔再靠逆向代碼**：
> - 10001 透出欄位（`GuideInfoExtraKey` 官方類）：`ICON`/`NEW_ICON`（轉向圖示）、
>   `CUR_ROAD_NAME`/`NEXT_ROAD_NAME`/`NEXT_NEXT_ROAD_NAME`（路名鍵名已定案）、
>   `SEG_REMAIN_DIS`（米）/`SEG_REMAIN_DIS_AUTO`（帶單位字符串）、`ROUTE_REMAIN_DIS/TIME`、
>   `LIMITED_SPEED`（km/h）、`CUR_SPEED`（km/h）、`CAR_DIRECTION`、`ROAD_TYPE`、
>   電子眼 `CAMERA_DIST/TYPE/SPEED`、服務區 `SAPA_*`、紅綠燈個數 `TRAFFIC_LIGHT_NUM`
> - **轉向圖示 id 全集（官方）**：1 自車、2 左轉、3 右轉、4 左前方、5 右前方、6 左後方、
>   7 右後方、8 左轉掉頭、9 直行、10 途經點、11/12 環島（連出口序号欄位）、13 服務區、
>   14 收費站、15 目的咁、16 隧道（2.x 版有增補，PDF p.55-58）
> - **車道線 id 全集（官方附錄）**：0–14 不可行駛、15–29 可行駛、30–47 複雜車道（PDF p.116-119）
> - ⚠ 2018 版 PDF **冇** 60073（紅燈倒數）——呢個係新版先加嘅欄位，仍要實車取證；
>   同理，你部高德實際版本可能比 2018 文檔新，**以實車截包為準，官方 PDF 為底**
> - 額外發現：協議有**反方向**（`AUTONAVI_STANDARD_BROADCAST_RECV`，第三方→高德）
>   76 個控制介面（發起導航/回家/搜索/日夜切換等），日後如果想由 HUD 側「一掣開始導航」，官方路已經喺度

### 1.2 ktkiss 轉發專案——「廣播→網絡」現成成品，**編一次 APK、零碼改動**

已核實（repo README／結構）：

- 兩個 Android App：`forwarding`（收高德廣播→序列化）＋ `receive`（副驾顯示）。
- **數據出口：同 WLAN 內 TCP 端口 8899 推 JSON，UDP 8898 設備發現**——任何 TCP 客戶連上就食到，唔需要佢嘅 `receive` App。
- 暴露內容：導航主訊息、紅綠燈、車道線、TMC、日夜模式。
- 前提：高德車機版喺同一部機運行中；轉發 App 前台服務常駐。
- ⚠ **冇現成 APK release**——需要用 Android Studio 將現有專案 **build 一次**（唔改一行 code）。呢步可由開發者代勞，對用家仍然係「裝咗就用」。

### 1.3 生態定位（2026-10-12 核查，詳表見附錄 A）

「高德廣播→自定義顯示硬件」方向嘅開源樣板：Navi-Link（機內悬浮窗）、ktkiss（機內→TCP）、
hudrelay（廣播→比亞迪原厂 HUD）、amap-hud-g2（Web API→BLE 眼鏡）。
**冇人有現成「高德→BLE」開源橋**——所以 v2 用 ktkiss 補「數據出機」呢一步（現成 App），
BLE 呢一步交俟 200 行橋板固件（§4.2），手機端永遠零開發。

---

## 2. TITA HUD 現狀對照（本工作區證據）

| 現狀 | 證據 | 對本案嘅意義 |
|---|---|---|
| HUD 已係 BLE **peripheral**：廣播「TITA-HUD-NAVI」，有可寫＋notify GATT 特徵（開發版） | `src/HudBleServer.cpp`、`src/BleDebug.cpp` | 橋板→HUD 嘅寫入通道骨幹已存在，加導航服務係同構擴充 |
| HUD 同時係 BLE **central**（連發射器收 76-byte 車況） | `src/TeslaSerial.cpp:633-641` | 要驗證 NimBLE **雙角色並行**穩定性（§7 風險 2） |
| WiFi／Web／OTA 已整組移除（決策 D3，建置腳本強制檢查） | `src/main.cpp:36-39`、`docs/decision-map.md` | **路線 A' 零衝突**；路線 B' 先會撞呢條紅線 |
| 決策 D4：HUD 對發射器純被動 | `docs/decision-map.md` | 本案屬「外部→HUD」寫入，需新總閘＋白名單（§5.1） |
| 曾有完整導航渲染鏈（ANCS，§71(d) 刪除） | `src/main.cpp:14-17`、`pre_car_test_backup/` | 箭嘴／路名渲染有歷史代碼可參考，唔係由零開始 |
| 限速牌食 raw76 `fusedSpeedLimit` | `src/Raw76Codec.h:49` | 高德限速同車輛限速要仲裁（§5.3） |
| 466×466 圓 AMOLED、LVGL 8.3、50ms 節流＋一幀一推 | `docs/architecture.md`、`src/main.cpp:129-152` | 導航 1Hz 更新壓力可忽略；版面要喺圓形安全區重量位 |

---

## 3. 路線圖（選 A'）

```mermaid
flowchart LR
    AMAP["高德車機版 App<br/>（車上 Android 機運行）"] -- "機內廣播" --> FWD["ktkiss forwarding App<br/>（現成專案編一次，零改碼）"]
    FWD -- "WiFi（手機熱點）<br/>TCP:8899 JSON" --> BR["ESP32-C3 橋接板<br/>JSON→緊湊幀→BLE 寫入<br/>（獨立固件 ~200 行）"]
    BR -- "BLE GATT 寫入<br/>（C3 做 central，HUD 做 peripheral）" --> HUD["TITA HUD<br/>NavRx 解析 → NaviUI 渲染"]
    TX["TITA CAN→BLE 發射器"] -- "76-byte 車況幀（照舊）" --> HUD
```

### 路線一覽

| 路線 | 內容 | 判定 |
|---|---|---|
| **A'（推薦）** | 現成轉發 App → WiFi → **C3 橋接板** → BLE → HUD（HUD 保持零 WiFi） | ✅ 手機零開發＋D3 零衝突；多一份 ¥10 硬件 |
| **B'（後備）** | 現成轉發 App → WiFi → **HUD 自己食 TCP**（恢復 WiFi 棧，只做純 TCP 客戶端、唔開任何服務） | ⚠ 可行但**違反決策 D3**，要正式改政策＋改 `check_isolation.py`；省硬件，代價係安全姿態倒退 |
| C（v1 路線，已廢） | 改造 Navi-Link 加 BLE 橋 | ❌ 用家否決：手機端唔做開發 |
| D | 借用 TITA 發射器通道 | ❌ CAN 上冇導航數據 |
| E | 商業成品儀表（FlyThings 類） | ❌ 顯示唔喺 TITA HUD |

> iPhone 用家注意：高德廣播＝Android 專屬。呢套方案需要**一部常駐車上嘅 Android 機**
> （舊機/備用機得）同時開高德＋轉發 App＋分享熱點。你日常用 iPhone 冇影響——
> 車上 Android 機開同一個高德帳號做數據源即可。

### A' vs B' 決策點（要你用家拍板）

| 維度 | A' 橋接板 | B' HUD 直接食 WiFi |
|---|---|---|
| 新硬件 | ESP32-C3 超 mini 板（¥8–15，車充供電） | 冇 |
| 手機端 | 裝現成 App（零開發） | 裝現成 App（零開發） |
| HUD 代碼量 | 只加 NavRx（BLE 接收） | 加 WiFi STA＋TCP 客戶端＋JSON 解析（大好多） |
| 決策 D3 | **不動** | **要推翻/縮窄**＋flash +~0.7MB、RAM +~50KB |
| 攻擊面 | WiFi 只喺橋板（物理隔離，拆走即冇） | WiFi 落返喺 HUD 本體 |
| 故障域 | 橋板死＝冇導航，車況照行 | WiFi 棧要對 HUD 穩定性重新壓力測 |

**提議：揀 A'。** D3 係本專案可逆性最低嘅決策（decision-map 自己寫明），
為慳一塊 ¥10 板去動佢唔抵；橋板係天然嘅物理隔離層，同專案「安全紅線」哲學一致。

---

## 4. 鏈路設計細節（路線 A'）

### 4.1 手機端（零開發部分）

1. 車上 Android 機裝兩個 App：高德地圖（車機版公版 APK）＋ ktkiss `forwarding`（現成專案編好嘅 APK）。
2. 開機流程全自動：高德開始導航 → 轉發 App 前台服務常駐 → 手機開熱點（或接車內 Router）。
3. 用家日常操作＝**零**：唯一要求係兩個 App 喺背景存活（電池優化白名單一次設定）。

### 4.2 ESP32-C3 橋接板（本方案唯一新固件，同 HUD 代碼零耦合）

| 項 | 設計 |
|---|---|
| WiFi | STA 連熱點；TCP 客戶端 → `手機IP:8899`；斷線重連＋UDP 8898 重新發現 |
| 解析 | JSON 逐條解析（一條 <2KB，C3 RAM 夠用），抽取 §1.1 欄位 |
| 編幀 | 轉成 §4.3 緊湊二進位幀（壓縮喺橋板做，HUD 端解析器保持薄） |
| BLE | NimBLE **central**：連 HUD 導航服務可寫特徵，寫完等回調再寫下一條；斷連指數退避 |
| 供電 | 車充 USB；開機自啟，冇按鈕 |
| 工作量 | 150–200 行 Arduino，1–2 個工作日（含同 ktkiss JSON 欄位對碼） |

### 4.3 傳輸幀格式（橋板→HUD；仿專案「緊湊二進位＋魔數」風格）

```
魔數 2B   版本1B  型號1B  序號1B  長度1B  payload 0-32B  CRC8 1B
0x4E 0x41 ("NA")  v1     type    seq            （type 見下表）
```

| type | 內容 | 對應高德欄位 |
|---|---|---|
| 0x01 TURN | 轉向圖示 id（1B）＋剩余距離（u16 米）＋剩餘時間（u16 秒） | `NEW_ICON`、`SEG_REMAIN_DIS_AUTO` |
| 0x02 ROAD_NAME_i | 路名 UTF-8 分塊（每塊 ≤28B，序數＋末塊標記） | `NEXT_ROAD_NAME`（官方已定案） |
| 0x03 LIMIT | 地圖限速（0=無）＋区間測速 | `LIMITED_SPEED`、12110 |
| 0x04 LIGHT | 紅燈倒數秒／綠燈狀態 | `redLightCountDownSeconds`、60073 |
| 0x05 LANE | 車道位圖（每車道 1 bit：可行） | 13012 |
| 0x06 LIFE | 心跳（3 秒無幀 HUD 自動清導航區；TCP 斷流橋板照發） | 橋板定時發 |

紀律同 `Raw76Codec` 一致：**Phase 0 未取證嘅欄位唔准入渲染**——用 Navi-Link 嘅
`BroadcastDebugDialog` 同 ktkiss JSON 互相對死一次先定案表。

### 4.4 HUD 端（本韌體改動）

| 模塊 | 改動 | 落點 |
|---|---|---|
| `NavRx.h/.cpp`（新） | 導航 GATT 服務註冊＋幀解析（純函式，PC 可測，仿 `LedLink` 分層紀律） | 掛 `HudBleServer.cpp` 現有 server |
| `HudFeatures.h` | 新總閘 `HUD_NAV_RX`（0/1），出廠預設 0 | 仿 `HUD_DEBUG_UI` 紀律 |
| `NaviUI` | 導航帶：轉向箭嘴＋剩余距離＋路名；參考 `pre_car_test_backup/` 舊 NaviArrow | 圓周頂部新帶，遵守 §51 失效歸因（新增 `NAVI_FULLINV_NAVI`） |
| `main.cpp` | 導航幀獨立深度 1 佇列，唔阻車況 25Hz 流 | 雙核編排不動 |
| 連線身份 | **橋板 MAC 白名單**（NVS；按鍵 47 長按 3 秒授權配對一次） | 見 §5.1 |

### 4.5 容量與頻寬核算

- 高德主幀約 1 條/秒（轉向前加密），紅燈倒數 1 秒/條 ⇒ 橋板→HUD ≤2 幀/秒 × ≤64B ≈ **1.3 kbps**——BLE 九牛一毛。
- WiFi（手機→橋板）房級熱點內幾十 kbps JSON，零壓力。
- 車況鏈（raw76）同導航鏈邏輯獨立，唯一共用資源係 HUD 嘅 NimBLE 控制器（§7 風險 2）。

---

## 5. 衝突點與紅線（要拍板嘅決策）

### 5.1 安全姿態：HUD 首次接受外部寫入（碰 D4 邊界）
D4 約束嘅係「HUD→發射器」方向；本案係「橋板→HUD」GATT 寫入，同開發版 BleDebug 可寫特徵同性質。
**同等待遇處理**：
- `HUD_NAV_RX` 總閘，出廠預設 0；
- 只接受配對過 MAC（橋板）寫入；配對靠**實體按鍵 47 長按**授權；
- 只收導航服務 UUID、幀帶 CRC8，錯幀即丟；
- 落 `docs/decision-map.md` 做新決策 **D5（只收導航、唔收控制）**。

### 5.2 WiFi 紅線（A' 已解決）
路線 A' 將 WiFi 隔離喺橋板，HUD 本體維持「無 WiFi 代碼」，`check_isolation.py` 照跑綠。
若改揀 B'，要**先正式修訂 D3**（建議條文：「允許純 TCP 客戶端出站，禁止任何監聽服務」）——政策改變，唔係 code 細節。

### 5.3 限速牌撞位（兩個限速來源）
| 來源 | 本質 | 優勢 | 劣勢 |
|---|---|---|---|
| raw76 `fusedSpeedLimit` | 車輛 AP 感測融合（camera＋地圖） | 實時、唔使手機 | AP 未啟用時唔可靠 |
| 高德 `LIMITED_SPEED` | 地圖數據 | 恒常可用 | 圖資滯後、隧道/臨時限速唔準 |

**建議仲裁**：AP engaged → 跟車輛源；AP off → 跟高德源；兩边相差 ≥20 → 限速牌加歎号。
規則落 `NaviArb` 層（`Raw76Codec` 以外）並對帳文檔。

### 5.4 熄屏政策互動
現有四條熄屏證據全部基於「車況流無變化」（`main.cpp:159-167`）。導航幀係第二條數據流：
**熄屏證據③「內容指紋凍結」只計車況流**；導航心跳幀唔阻熄屏（泊緊車唔應該因為導航常亮），
紅燈倒數類靜止幀同样唔計喚醒證據。條文要寫落 §66 註解同步修訂。

### 5.5 中文字體（硬成本，易被忽略）
路名係 UTF-8 中文——LVGL 現有字體若無 CJK 覆蓋，要加 3500 字 subset（約 1–2 MB）。
Flash 現 54.9%（8MB 板）放得落，但 **Phase 2 開工前必須先驗證**；唔得就砍路名元素，其餘照走。

---

## 6. 用邊啲現成件、自己做邊啲

| 組件 | 態度 | 手機有冇寫碼 |
|---|---|---|
| 高德車機版 App | 原裝用 | 冇 |
| ktkiss `forwarding` | **原專案編一次 APK，碼零改動**（升級再由我重新 build） | 冇 |
| Navi-Link | 唔改、唔裝；只做**協議參考＋取證工具**（BroadcastDebugDialog） | 冇 |
| ESP32-C3 橋板固件 | 新寫（增量一，~200 行，獨立專案） | — |
| HUD `NavRx`＋導航帶 | 新寫（增量二，600–900 行，全喺 `HUD_NAV_RX` 閘下） | — |

---

## 7. 風險登記（按嚴重度）

1. **高德廣播協議非官方**：升級可斷鏈；ktkiss 維護強度=個人項目（2★，冇 APK release）。
   紓緩：欄位取證自己做（Phase 0）；橋板 JSON 解析層獨立成檔，改欄位唔郁 BLE 層。
2. **NimBLE 雙角色並行未壓力驗證**（HUD 連發射器＋被橋板連）：台架 30 分鐘同測兩鏈；
   退路＝導航降頻／閘掉（總閘自帶）。
3. **手機常駐要求**：高德＋轉發 App 背景存活＝電池優化白名單＋前台服務；
   Android 14 後台限制收緊（ktkiss 已用前台服務規避，實測為準）。
4. **熱點依賴**：橋板連手機熱點（發熱/耗電）；替代做法＝橋板自己開 SoftAP 等手機入，二選一實測定案。
5. **中文渲染字庫**：§5.5，Phase 2 前置驗證。
6. 側載 APK 冇簽名更新渠道：升級＝重新 build＋重裝（預期行為，唔算缺陷）。

---

## 8. 分期實施計劃（每步有驗證訊號）

**Phase 0 —— 取證（唔改任何代碼，1 個工作日）**
1. 車上 Android 機裝高德車機版；將 ktkiss `forwarding` 現有專案用 Android Studio 編一次裝機（零改碼）。
2. 電腦 TCP 客戶連 8899 落 JSON 日誌；同步用 Navi-Link `BroadcastDebugDialog` 截原始廣播 extra。
3. 真車跑一趟（左轉右轉、紅燈、隧道限速）。
   驗證訊號：完整欄位清單（填死 §4.3），ktkiss JSON ↔ 幀格式映射表。
   **過閘問題**：車上有冇可常駐嘅 Android 機？冇 ⇒ 方案喺呢度停或買二手機。

**Phase 1 —— 橋板（1–2 個工作日）**
4. ESP32-C3：WiFi STA→TCP→解析→編幀→BLE 寫 nRF Connect 模擬 HUD。
   驗證訊號：nRF Connect 見符合 §4.3 幀，1Hz 穩定；拔熱點後 10 秒內自動重連。

**Phase 2 —— HUD 接收＋渲染（3–4 個工作日）**
5. 先驗證中文字體 subset（§5.5）。
6. `NavRx`＋總閘＋MAC 白名單；PC 端同純函式對撞（仿 `tests/test_led_codec_crosscheck.py` 慣例）。
7. 台架雙角色壓測：HUD 連模擬發射器＋橋板推導航 30 分鐘。
   驗證訊號：[RAW76] 日誌連續無漏、導航寫入零失敗、無 gatt disconnect。
8. 渲染：先出「轉向箭嘴＋剩餘距離」；限速仲裁下一 slice。
   驗證訊號：屏幕跟到左轉/右轉/直行，50ms 節流統計無多餘全屏失效。

**Phase 3 —— 補完（自選）**
9. 路名、車道線、紅燈倒數；`decision-map.md` 落 D5；熄屏條文修訂（§5.4）。

---

## 9. 人力與物料總結（v2）

| 項目 | 估計 |
|---|---|
| 新硬件 | ESP32-C3 橋板 ×1（¥8–15）＋車充（＋一部常駐車上嘅 Android 機） |
| 手機端 | **零開發**：裝 2 個現成 App（高德車機版＋ktkiss forwarding） |
| 橋板固件 | 新增 ~200 行 Arduino（獨立專案，同 HUD 碼零耦合） |
| HUD 韌體 | `NavRx`＋導航帶，600–900 行，全隔離喺 `HUD_NAV_RX` 旗標下 |
| 主要不確定性 | ktkiss JSON 實欄位（Phase 0）、雙角色 BLE 壓測（Phase 2）、中文字庫（§5.5） |

---

## 10. 你而家要做嘅三個決定

1. **A' 定 B'**（§3 決策點表）——提議 A'。
2. **數據源手機**：車上有邊部 Android 可常駐？型號/系統版本？（§7 風險 3）
3. 批准將 **D5（只收導航寫入）** 同熄屏修訂條文落 `docs/decision-map.md`。

若決定郁手：Download 兩個 repo 研究——
`git clone https://github.com/zd423/AMap-`（順序睇 `README.md` → `receiver/AmapNaviReceiver.java` → `view/BroadcastDebugDialog.java`）
`git clone https://github.com/ktkiss/AutoNavi-broadcast-forwarding-receive`（睇 `forwarding` 模組嘅 TCP 輸出代碼）。

---

## 附錄 A：高德導航數據外送生態對照表（2026-10-12 核查）

| 項目 | 數據來源 | 傳輸 | 顯示喺邊 | 功能 | 語言/星數 | 對本案 |
|---|---|---|---|---|---|---|
| [zd423/AMap-（Navi-Link）](https://github.com/zd423/AMap-) | 高德標準廣播 | 冇（機內悬浮窗） | 手機螢幕 | 轉向/限速/紅燈倒數/車道/TMC/区間測速 | Java 0★ | 協議參考＋取證工具，唔改 |
| [ktkiss/AutoNavi-broadcast-forwarding-receive](https://github.com/ktkiss/AutoNavi-broadcast-forwarding-receive) | 高德車機版廣播 | **局域网 TCP:8899 JSON**＋UDP:8898 | 第二部機 | 導航/紅燈/車道/TMC/日夜 | Kotlin 2★ | **v2 手機端核心件**（現成專案，編一次即用） |
| [MGxjm/hudrelay](https://github.com/MGxjm/hudrelay) | 高德/百度廣播 | 注入比亞迪原廠廣播 `com.byd.clusterdebug` | BYD 原厂 HUD | 第三方地圖上原厂 HUD，免 root | Kotlin 0★ | 「廣播→外部顯示硬件」概念驗證＋接收端心跳/超時設計參考 |
| [jiangmuran/amap-hud-g2](https://github.com/jiangmuran/amap-hud-g2) | 高德 Web 服務 API（唔係廣播） | BLE（Even Hub SDK） | G2 智能眼鏡 | 轉向/地圖/POI | TS 0★ | 高德→BLE 穿戴樣板，但 API 路唔適用 |
| [nosmartLin/Riding-helmet-navigation-app](https://github.com/nosmartLin/Riding-helmet-navigation-app) | 高德導航 SDK | BLE | 頭盔儀表 | 導航＋盔內顯示 | Java 4★ | 「App→BLE 寫幀」代碼結構參考 |
| 中科世為 FlyThings（[Bilibili demo](https://www.bilibili.com/video/BV1ru4m137yo/)） | 高德 | BLE | 商業兩輪 ESP32 儀表 | 完整導航上儀表 | 封閉 | 證明「地圖→BLE→ESP32 小屏」量產可行 |

---

## 證據索引

- **官方協議原文**：《AmapAuto标准广播协议》2018-08-13 版（120 頁）→
  `docs/reference/AmapAuto标准广播协议_20180813.pdf`＋文字版 `amapauto_protocol_text.txt`
  （來源：[GitCode a8257](https://gitcode.com/Open-source-documentation-tutorial/a8257)）
- 高德廣播欄位：`zd423/AMap-` → `app/src/main/java/com/navi/link/receiver/AmapNaviReceiver.java`、`service/AutoMapService.java`
- LAN 轉發協議：`ktkiss/AutoNavi-broadcast-forwarding-receive` README（TCP 8899／UDP 8898／JSON 欄位）
- HUD 側現況：`src/HudBleServer.cpp`（peripheral 骨幹）、`src/TeslaSerial.cpp:633-641`（雙角色現例）、`src/Raw76Codec.h:49`（fusedSpeedLimit）、`src/main.cpp:14-17,36-39`（ANCS 退役＋WiFi 移除）、`pre_car_test_backup/`（舊導航渲染參考）
- 決策紅線：`docs/decision-map.md`（D3、D4）、`src/HudFeatures.h`（總閘慣例）

## 參考連結

- [Navi-Link（zd423/AMap-）](https://github.com/zd423/AMap-)
- [AutoNavi-broadcast-forwarding-receive（ktkiss）](https://github.com/ktkiss/AutoNavi-broadcast-forwarding-receive)
- [hudrelay（MGxjm）](https://github.com/MGxjm/hudrelay)
- [高德车机版地图广播接口：AmapAuto标准广播协议](https://blog.csdn.net/gitblog_06630/article/details/142576860)
- [高德开放平台](https://lbs.amap.com/)
