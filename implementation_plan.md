# TITA HUD ESP32 韌體全面優化與重寫計劃

本計劃參考已完成並在 Tesla Model Y 上實車驗證通過的微信小程序 `wx_毛豆_TITA`（地面真相 Ground Truth），全面修復並重寫 `src` 目錄下的 ESP32 韌體，解決藍牙連線不穩定、CAN 訊號欄位讀錯/漏讀、以及儀表顯示未完成的問題。

---

## 1. 微信小程序 (`wx_毛豆_TITA`) 逆向地面真相對照

經深入分析 `wx_毛豆_TITA/packageA/app-service.js`（`formatData` 函式）及儀表組件，藍牙發射器採用 **76-byte 二進位 CAN 封包**，精確欄位規範如下：

| 欄位名稱 | 位元組偏移 / 遮罩公式 | 微信小程序地面真相邏輯 | 目前韌體問題與修復對策 |
|---|---|---|---|
| **BLE 連線與服務發現** | Service UUID: `4fafc201-1fb5-459e-8fcc-c5c9c331914b`<br>Char UUID: `beb5483e-36e1-4688-b7f5-ea07361b26a8`<br>MTU: 512 | 小程序直接以廣播服務 UUID 匹配設備，交換 MTU 512，直接訂閱 notify 特徵。 | **修復**：改為優先直接掃描匹配該 UUID，移除無效的 FFE1/FFF1 查詢，連線時立即協商 MTU 512，連線失敗重試間隔由 15s 縮短至 2s。 |
| **車速 (uiSpeed)** | Byte 16: `uint32[0..8]`<br>Byte 2: `uint16 bit 4` (距離單位) | 若 Byte 2 bit 4 為 1 (英里)，則 `speed = round(1.609344 * raw)` 轉為 km/h；為 0 則直接為 km/h。 | **修復**：目前未正確依照單位旗標處理，且舊代碼有混亂的 mph 判斷，現統一對齊小程序。 |
| **檔位 (gear)** | Byte 12: `uint32[0..2]` | `2=R`, `3=N`, `4=D`, 其餘皆為 `P`。 | **修復**：移除非法的 `if (isHold) gear = 'D'` 錯誤覆寫邏輯，還原真實檔位。 |
| **煞車與 Auto-HOLD** | Byte 16: `uint32 bit 31` (腳煞)<br>Byte 20: `uint16 bit 0..2` (手煞)<br>Byte 20: `uint16 bit 3` (Auto-HOLD) | `f = bit 3` 為 1 時為 Auto-HOLD 啟動 (`v=2`)；`g = bit 0..2` 為 1 時為手煞 (`v=1`)。 | **修復**：精確判定 Auto-HOLD (108px HOLD 大字) 與煞車狀態。 |
| **轉向燈與雙閃 (Turn / Hazard)** | Byte 22: `uint16`:<br>`p = bit 0..1` (左燈)<br>`m = bit 2..3` (右燈)<br>`D = bit 4..7` (雙閃)<br>`S = bit 8..9` (左盲區)<br>`I = bit 10..11` (右盲區) | `p`/`m` 中 **2 代表燈亮階段，1 代表暗階段**。<br>`2 == p ? x = 1`。<br>若 `D > 0` (雙閃)，`2 == p ? x = 99`，左右同時閃。<br>若 `S > 0` / `I > 0` (盲區)，對應側進入警示狀態 (琥珀色)。 | **重大修復**：目前代碼把 `1` 和 `2` 都當作燈亮，再用自己 500ms 的假計時器閃爍，導致永遠不同步且常亮。**直接使用 `p == 2` 即可與車身原廠方向燈 100% 同步硬體閃爍**！ |
| **燈光 (大燈 / 遠光 / 霧燈)** | Byte 24: `uint16`:<br>`C = bit 0..3` (燈光)<br>`y = bit 10..11` (遠光)<br>`T = bit 12` (霧燈) | `4 == C`：近光燈開<br>`1 == y`：遠光燈開<br>`1 == T`：前霧燈開 | **補完新增**：目前韌體完全沒有在 HUD 渲染燈光狀態，現加入車燈指示圖標。 |
| **Autopilot 與方向盤提示** | Byte 26: `uint16`:<br>`N = bit 0..3` (AP 態)<br>`R = bit 4..7` (握方向盤)<br>`k = bit 8..12` (限速) | `N=2`：ACC 巡航 (灰色方向盤)<br>`N>=3`：AP 自動輔助駕駛 (藍色/彩虹)<br>`R in {3,4,5}`：提示「請輕轉方向盤」<br>限速 `limit = k * 5` km/h<br>超速判定：`speed >= floor(1.1 * limit) && speed >= 60` | **修復與補完**：支援 ACC / AP 分級圖標、限速牌與超速紅白閃爍、輕轉方向盤橫幅警示。 |
| **真功率 (驅動 / 動能回收條)** | Byte 36: `uint16` (電壓 rawV /100)<br>Byte 38: `int16` (電流 rawA /10, 有符號) | `kW = rawV * rawA / 1,000,000`<br>正值：驅動功率條 (滿格 108kW 或 135kW)<br>負值：動能回收綠色條 (滿格 81kW)<br>死區：≤3px 歸零。 | **修復**：全面取代過去「加速度推估假數」，顯示真實電池功率條。 |
| **電量 (SOC) 與續航** | Byte 40: `uint32`:<br>`tt = bit 10..16` (SOC %)<br>`te = bit 0..9` (續航英里) | `uSOE = tt` (0..100%)<br>`rangeKm = round(1.609344 * te)` | **修復**：精確解析 SOC 與公里續航。 |
| **充電狀態與剩餘時間** | Byte 44: `uint32`:<br>`tr = bit 2..4` (充電狀態)<br>`ta = bit 5..16` (剩餘分鐘) | `tr >= 2` 即為充電中。<br>SOC >= 100% 顯示「已充滿」；否則顯示剩餘「X 小時 Y 分鐘」。 | **修復**：更正充電欄位單位為分鐘，修正充電介面切換條件與倒數時間顯示。 |
| **四輪胎壓 (TPMS)** | Byte 48: `uint16`:<br>`ts = bit 0..1` (輪位: 0=FL, 1=FR, 2=RL, 3=RR)<br>`t_ = bit 2..9` (壓力 raw)<br>`tc = bit 10` (軟警報)<br>`td = bit 11` (硬警報) | 胎壓 `bar = t_ / 40.0` (即 raw * 0.025 bar)。<br>`tc == 1 || td == 1` 時觸發對應輪低壓警告。 | **修復**：過去在 D 檔常態隱藏四輪胎壓讀數，現修復為四角常態精準顯示 (Bar)，異常時顯眼警示。 |
| **車內外溫度** | Byte 52: `uint16`:<br>`tw = bit 0..2` (0=室內, 1=室外)<br>`tp = bit 3..13` (溫度 raw) | 室內溫：`tp / 10.0 - 40.0` °C<br>室外溫：`tp / 2.0 - 40.0` °C | **補完新增**：頂部中軸精確顯示車內與車外溫度 (例：`21° | 18°`)。 |
| **六門狀態** | Byte 32: `uint8` (位元 0..5) | 依序為：FL, FR, RL, RR, 前備箱 (Frunk), 後備箱 (Trunk)。 | **修復**：與外圈紅弧及門開提示膠囊精確對應。 |

---

## 2. 系統架構重構規劃

```mermaid
flowchart TD
    subgraph Core 1: 通訊與解碼 (taskReadSerial)
        BLE[NimBLE Central] -->|廣播 Service 4fafc201...| Scan[快速掃描與重連 2s]
        Scan -->|MTU 512 握手| Connect[連接 GATT beb5483e 特徵]
        Connect -->|76-byte Notify 流| Codec[Raw76Codec 解碼器]
        Codec -->|微信小程序相同算法| CarStatus[TeslaCarStatus 車況數據結構]
        CarStatus -->|FreeRTOS xQueue 覆蓋寫入| Queue[雙核佇列 (深度 1)]
    end

    subgraph Core 0: 儀表渲染 (TaskDisplay)
        Queue -->|取最新一筆車況| UI[NaviUI 儀表引擎]
        UI --> TopBar[頂部: 限速牌/超速閃 + 車內外溫度 + 車燈圖標]
        UI --> Center[中央: 巨型時速 / HOLD / R檔測距 / P檔大電量]
        UI --> Bottom[底部: 警告膠囊 + 真功率條 108kW/81kW + 檔位徽章]
        UI --> Corners[四角落: FL/FR/RL/RR 四輪胎壓 Bar]
        UI --> Arcs[外圈光弧: 轉向燈(硬體同步) + 盲區琥珀 + 六門紅弧]
        UI --> Charging[P檔插槍: 充電動畫 + 剩餘時間小時分鐘]
        UI --> Screen[CO5300 AMOLED 466x466 QSPI 80MHz]
    end
```

---

## 3. 具體修改檔案與步驟

### 1) [MODIFY] `src/TeslaSerial.h` & `src/TeslaSerial.cpp`
- **掃描與過濾**：以 `4fafc201-1fb5-459e-8fcc-c5c9c331914b` 服務 UUID 作為第一匹配目標，不再限制特定名稱或 MAC 前綴。
- **GATT 訂閱**：連線後直接獲取 `TITA_V170_SERVICE_UUID` 及 `TITA_V170_CHAR_UUID`，刪除無效的 `FFE1`/`FFF1` 多餘往返查詢。
- **MTU 交換**：確保連線時交換 MTU 為 512。
- **重連機制**：斷線後以非阻塞方式快速重試（每 2 秒一次，對齊微信小程序），避免 15s-25s 冗長等待。

### 2) [MODIFY] `src/Raw76Codec.h` & `src/Raw76Codec.cpp`
- **轉向燈與雙閃**：改用 `indicator == 2` 為亮、`== 1` 為滅的真值邏輯；支援 `hazardLightRequest > 0` 雙閃同步。
- **盲區警示**：整合 `blindSpotRearLeft` / `blindSpotRearRight` 與轉向燈連動。
- **檔位仲裁**：移除 `isHold` 誤將 P 檔覆寫為 D 檔的邏輯。
- **車燈解碼**：加入近光燈 (`lightingState == 4`)、遠光燈 (`highBeamStatus == 1`)、霧燈 (`frontFogStatus == 1`)。
- **AP 與限速**：解碼 ACC (2) 與 AP (>=3)；超速閾值計算 (`floor(1.1 * limit)`)；輕轉方向盤警報 (`autopilotHandsOnState in {3,4,5}`)。
- **充電時間**：將剩餘時間單位定義為**分鐘** (`chargeRemainMin`)，並在充電完成時正確標記。
- **胎壓與警報**：解析 0.025 bar 精度讀數，並保留軟/硬警報標誌。

### 3) [MODIFY] `src/NaviUI.h` & `src/NaviUI.cpp`
- **轉向燈外圈光弧**：刪除軟體 `now / 500` 假時鐘閃爍，直接依照解碼後的閃爍狀態即時刷新，達到與車身 100% 物理同步。
- **四輪胎壓**：在 D 檔行駛時正常顯示四輪數值（單位 Bar），低於 2.5 或異常時變色警示。
- **頂部中軸**：
  - 限速圓牌（白底黑字；超速時紅白交替閃爍）。
  - 車內/車外溫度標籤（例：`22° | 19°`）。
  - 車燈狀態指示（近光綠燈、遠光藍燈、霧燈）。
- **底部能耗條**：使用真實功率（`car.powerBarPx`），行駛琥珀色（滿格 108kW），回充綠色（滿格 81kW）。
- **P 檔充電介面**：顯示大 SOC%、充電中/已充滿狀態、剩餘時間（換算為小時+分鐘）、增加續航里程。

### 4) [MODIFY] `src/HudBleServer.cpp`
- 設定預設 MTU 為 512，避免覆蓋 TeslaSerial 的 MTU 需求。

---

## 4. 驗證計劃

### 1) 編譯與靜態檢查
- 使用 `pio run` 驗證韌體編譯無誤，檢查 RAM / Flash 空間使用量。
- 檢查代碼中無未定義行為、緩衝區溢位或記憶體洩漏。

### 2) 封包解碼與邏輯單元驗證
- 對照 `wx_毛豆_TITA/packageA/app-service.js` 逐欄比對輸入二進位封包與輸出車況數值，確認公式 100% 吻合。

### 3) 實機上車驗證清單
- 啟動後 2-3 秒內自動連上車上 TITA 發射器。
- 打方向燈時，HUD 左右綠弧與車輛儀表燈**毫秒級完全同步閃爍**。
- 踩電門/放電門時，底部真功率條即時延伸/回充。
- D 檔行駛時，四角胎壓正確顯示且隨胎溫即時變化。
- 導航有限速路段時，頂部顯示限速牌，超速時閃爍。
- 插充電槍時，自動進入充電倒數介面，顯示剩餘分鐘與電量。
