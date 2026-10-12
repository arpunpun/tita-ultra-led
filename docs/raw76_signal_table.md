# Raw76 訊號解釋表

> **V1.70 發射器原生 notify** — 76-byte raw frame = 608 bit，LSB-first 位元組序
> 權威欄位表：`tools/vdf_fields.json`（128 欄）
> 守門工具：`tools/check_raw76_alignment.py`（C 表 ↔ JSON 逐欄撞）
> bit 對齊錨點：`timeStamp` 32u@bit32 = Unix 秒

---

## 一、協議 / 配置（bit 0–63）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 1 | protocolVer | 0 | 3u | — | 協議版本 |
| 2 | messageType | 3 | 2u | — | 消息類型 |
| 3 | isFastFrame | 5 | 1u | — | 快速幀標誌 |
| 4 | _reserved0 | 6 | 2u | — | 保留 |
| 5 | reservedUINT8 | 8 | 8u | — | 保留（預留） |
| 6 | mapRegion | 16 | 4u | — | 地圖區域代碼 |
| 7 | distanceUnits | 20 | 1u | — | **0 = km/h, 1 = mph**（⚠ DBC 極性衝突未收口） |
| 8 | drivetrainType | 21 | 1u | — | 動力類型（0 = 單電機, 1 = 雙電機） |
| 9 | tpmsTypeAuto | 22 | 1u | — | TPMS 自動類型 |
| 10 | rightHandDrive | 23 | 1u | — | 右舵標誌 |
| 11 | exteriorColor | 24 | 3u | — | 外觀顏色代碼 |
| 12 | _reserved1 | 27 | 5u | — | 保留 |
| 13 | timeStamp | 32 | 32u | — | **Unix 秒**（時間錨點） |

---

## 二、車機螢幕（bit 64–95）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 14 | displayOn | 64 | 1u | — | 螢幕開關 |
| 15 | isSunUp | 65 | 1u | — | 白天標誌（⚠ 語義未經實車證實） |
| 16 | isDarkMode | 66 | 1u | — | 深色主題（夜間亮度模式） |
| 17 | displayBrightness | 67 | 7u | — | 亮度 0–127 |
| 18 | activeTouchPoints | 74 | 3u | — | 觸控點數 |
| 19 | ambientLightEquipped | 77 | 1u | — | 氛圍燈配備 |
| 20 | _reserved2 | 78 | 2u | — | 保留 |
| 21 | ambientLightColor | 80 | 16u | — | 氛圍燈顏色（RGB565） |

---

## 三、行駛狀態（bit 96–175）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 22 | gear | 96 | 3u | — | 檔位：**1 = P, 2 = R, 3 = N, 4 = D**；0 = INVALID, 7 = SNA |
| 23 | pedalMap | 99 | 2u | — | 駕駛模式：**0 = CHILL, 1 = SPORT, 2 = PERFORMANCE**；3 clamp CHILL |
| 24 | trackModeState | 101 | 2u | — | 賽道模式（值域未列） |
| 25 | hornSwitchPressed | 103 | 1u | — | 喇叭按下 |
| 26 | sentryModeState | 104 | 3u | — | 哨兵模式狀態（值域未列） |
| 27 | simpleLockStatus | 107 | 2u | — | 鎖車狀態（值域未列） |
| 28 | locatedAtHome | 109 | 1u | — | 在家位置 |
| 29 | locatedAtWork | 110 | 1u | — | 在公司位置 |
| 30 | locatedAtFavorite | 111 | 1u | — | 在收藏位置 |
| 31 | hvacReqKeepClimateOn | 112 | 2u | — | HVAC 保持氣候（含義未明） |
| 32 | vehicleHeading | 114 | 9u | ° | 車頭羅盤方位 0~359（0=正北；§117⑦ 實車證**逆時針**，90=正西） |
| 33 | _reserved3 | 123 | 5u | — | 保留 |
| 34 | uiSpeed | 128 | 9u | — | 車速 0–510；**511 = SNA**（無資料） |
| 35 | steeringAngle | 137 | 14u | — | 舵角：raw − 8192 ⇒ **0.1°/tic**，直行 = 0（offset −819.2） |
| 36 | accelPedalPos | 151 | 8u | — | 油門踏板位置 0–255（⚠ 物理刻度未定案） |
| 37 | driverBrakeApply | 159 | 1u | — | 腳煞踩下 |
| 38 | brakePark | 160 | 3u | — | 手煞（==1 著） |
| 39 | vehicleHoldTelltaleOn | 163 | 1u | — | Auto-HOLD 指示燈 |
| 40 | tpmsTellTale | 164 | 2u | — | TPMS 警告燈 |
| 41 | tractionControlMode | 166 | 3u | — | 牽引控制模式（值域未列） |
| 42 | vdcTelltaleFlash | 169 | 1u | — | VDC 燈閃爍 |
| 43 | vdcTelltaleOn | 170 | 1u | — | VDC 燈亮 |
| 44 | tcTelltaleFlash | 171 | 1u | — | TC 燈閃爍 |
| 45 | tcTelltaleOn | 172 | 1u | — | TC 燈亮 |
| 46 | telltaleLimRegen | 173 | 1u | — | 限制回收指示 |
| 47 | _reserved4 | 174 | 2u | — | 保留 |

---

## 四、燈光 / 轉向 / 盲區（bit 176–207）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 48 | indicatorLeft | 176 | 2u | — | 左轉向燈：**0 = 熄, 1 = 暗, 2 = 亮** |
| 49 | indicatorRight | 178 | 2u | — | 右轉向燈：同上 |
| 50 | hazardLightRequest | 180 | 4u | — | 雙閃原因碼：**0 = NONE, 1 = BUTTON, 2 = LOCK, 3 = UNLOCK, 4 = MISLOCK, 5 = CRASH, 6 = CAR_ALARM, 7 = DAS, 8 = UDS** |
| 51 | blindSpotRearLeft | 184 | 2u | — | 左盲區：**0 = 無, 1 = L1, 2 = L2, 3 = SNA** |
| 52 | blindSpotRearRight | 186 | 2u | — | 右盲區：同上 |
| 53 | brakeLightStatus | 188 | 2u | — | 煞車燈狀態 |
| 54 | _reserved5 | 190 | 2u | — | 保留 |
| 55 | lightingState | 192 | 4u | — | 燈光狀態（**4 = 近光**） |
| 56 | lightSwitch | 196 | 3u | — | 燈開關位置：**0 = AUTO, 1 = ON, 2 = PARKING, 3 = OFF, 4 = SNA** |
| 57 | highBeamRequest | 199 | 2u | — | 遠光請求 |
| 58 | autoHighBeamEnabled | 201 | 1u | — | 自動遠光啟用 |
| 59 | highBeamStatus | 202 | 2u | — | 遠光狀態（**1 = 遠光著**） |
| 60 | frontFogStatus | 204 | 1u | — | 前霧燈 |
| 61 | rearFogStatus | 205 | 2u | — | 後霧燈 |
| 62 | courtesyLightRequest | 207 | 1u | — | 禮貌燈請求 |

---

## 五、自動駕駛 / 安全輔助（bit 208–239）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 63 | autopilotState | 208 | 4u | — | AP 狀態：**{3,4,5} = ACTIVE_\***；2 = ACC 巡航（灰方向盤）；8 = ABORTING, 9 = ABORTED, 14 = FAULT |
| 64 | autopilotHandsOnState | 212 | 4u | — | 扶手警示：**{3,4,5} = 警告**（3 = REQD_VISUAL, 4 = CHIME_1, 5 = CHIME_2 最終警告） |
| 65 | fusedSpeedLimit | 216 | 5u | — | 限速值：**× 5 = km/h**（0 = 無資料） |
| 66 | accState | 221 | 1u | — | ACC 巡航狀態 |
| 67 | autoparkReady | 222 | 1u | — | 自動泊車就緒 |
| 68 | _reserved6 | 223 | 1u | — | 保留 |
| 69 | forwardCollisionWarning | 224 | 2u | — | AEB 前碰撞預警 |
| 70 | laneDepartureWarning | 226 | 3u | — | 車道偏離預警 |
| 71 | sideCollisionAvoid | 229 | 2u | — | 側面碰撞規避 |
| 72 | sideCollisionInhibit | 231 | 1u | — | 側面碰撞抑制 |
| 73 | sideCollisionWarning | 232 | 2u | — | 側面碰撞警告 |
| 74 | _reserved7 | 234 | 6u | — | 保留 |

---

## 六、車身 / 車門 / 安全帶（bit 240–271）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 75 | tcControlLightState | 240 | 3u | — | TC 控制燈狀態 |
| 76 | tcControlDistance | 243 | 8u | — | TC 控制距離 |
| 77 | _reserved8 | 251 | 5u | — | 保留 |
| 78 | doorStatusFL | 256 | 1u | — | 左前門開 |
| 79 | doorStatusFR | 257 | 1u | — | 右前門開 |
| 80 | doorStatusRL | 258 | 1u | — | 左後門開 |
| 81 | doorStatusRR | 259 | 1u | — | 右後門開 |
| 82 | doorStatusFrunk | 260 | 1u | — | 前備箱開 |
| 83 | doorStatusTrunk | 261 | 1u | — | 後備箱開 |
| 84 | _reserved9 | 262 | 2u | — | 保留 |
| 85 | driverUnbuckled | 264 | 1u | — | 駕駛未繫安全帶 |
| 86 | passengerUnbuckled | 265 | 1u | — | 副駕未繫 |
| 87 | rearLeftUnbuckled | 266 | 1u | — | 後左未繫 |
| 88 | rearCenterUnbuckled | 267 | 1u | — | 後中未繫 |
| 89 | rearRightUnbuckled | 268 | 1u | — | 後右未繫 |
| 90 | _reserved10 | 269 | 3u | — | 保留 |

---

## 七、方向盤按鈕（bit 272–287）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 91 | swcLeftButton | 272 | 3u | — | 左滾輪按鈕 |
| 92 | swcleftScroll | 275 | 2u | — | 左滾輪滾動 |
| 93 | _reserved11 | 277 | 3u | — | 保留 |
| 94 | swcRightButton | 280 | 3u | — | 右滾輪按鈕 |
| 95 | swcRightScroll | 283 | 2u | — | 右滾輪滾動 |
| 96 | _reserved12 | 285 | 3u | — | 保留 |

---

## 八、電池 / 能量 / 充電（bit 288–383）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 97 | battVoltage | 288 | 16u | — | 電池電壓：**raw / 100 = V** |
| 98 | smoothBattCurrent | 304 | 16s | ✓ | 電池電流：**raw / 10 = A**（有號，正 = 放電, 負 = 回收） |
| 99 | uiRange | 320 | 10u | — | 續航（英里 raw）：**km = round(raw × 1.609344)**；0 / 1023 = SNA |
| 100 | uSOE | 330 | 7u | — | **SoC %（唯一權威）**，有效範圍 1–100 |
| 101 | speedTestResult | 337 | 10u | — | 速度測試結果（含義未列） |
| 102 | _reserved13 | 347 | 5u | — | 保留 |
| 103 | isHeatingBattery | 352 | 1u | — | 電池加熱中 |
| 104 | _reserved14 | 353 | 1u | — | 保留 |
| 105 | chargeStatus | 354 | 3u | — | 充電狀態 0–5：**≥ 2 = 充電中** |
| 106 | chargeHoursRemaining | 357 | 12u | — | 充電剩餘時間（**單位 = 分鐘**，欄名係歷史誤名） |
| 107 | _reserved15 | 369 | 15u | — | 保留（充電區大段） |

---

## 九、TPMS 胎壓（bit 384–399，每幀一輪 mux）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 108 | TPMSLocation | 384 | 2u | — | 輪位：**0 = FL, 1 = FR, 2 = RL, 3 = RR**；4 = UNKNOWN |
| 109 | tpmsPressure | 386 | 8u | — | 胎壓：**raw × 0.025 = bar**；≥ 200 = 無效（含 255 SNA） |
| 110 | tpmsSoftWarning | 394 | 1u | — | 低壓軟警告（⚠ bit 次序 VDF ↔ DBC 相反，未定案） |
| 111 | tpmsHardWarning | 395 | 1u | — | 低壓硬警告（⚠ 同上） |
| 112 | _reserved16 | 396 | 4u | — | 保留 |

---

## 十、溫度 / 加速度 / 電機（bit 400–511）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 113 | brakeTemp | 400 | 10u | — | 煞車溫度（⚠ 換算公式未標） |
| 114 | _reserved17 | 410 | 6u | — | 保留 |
| 115 | tempIdx | 416 | 3u | — | 溫度源：**0 = 車內, 1 = 車外** |
| 116 | temperature | 419 | 11u | — | 溫度 raw：車內 = **raw / 10 − 40 °C**，車外 = **raw / 2 − 40 °C**；0 / 2047 = SNA |
| 117 | _reserved18 | 430 | 2u | — | 保留 |
| 118 | accelLongitudinal | 432 | 8s | ✓ | 縱向加速度（有號，⚠ 刻度未標） |
| 119 | accelLateral | 440 | 8s | ✓ | 橫向加速度（有號，⚠ 刻度未標） |
| 120 | frontPower | 448 | 11u | — | 前電機功率（⚠ 刻度未校準） |
| 121 | frontTorque | 459 | 13u | — | 前電機扭矩（⚠ 刻度未校準） |
| 122 | frontStatorTemp | 472 | 8u | — | 前定子溫度 |
| 123 | rearPower | 480 | 11u | — | 後電機功率（⚠ 刻度未校準） |
| 124 | rearTorque | 491 | 13u | — | 後電機扭矩（⚠ 刻度未校準） |
| 125 | rearStatorTemp | 504 | 8u | — | 後定子溫度 |

---

## 十一、累計 / 里程（bit 512–607）

| # | 欄名 | Bit | 寬度 | 符號 | 說明 |
|---|------|-----|------|------|------|
| 126 | kwhChargeTotal | 512 | 32u | — | 累計充電 kWh |
| 127 | kwhDischargeTotal | 544 | 32u | — | 累計放電 kWh |
| 128 | odometer | 576 | 32u | — | 里程表 |

---

## 十二、未覆蓋位元（bit 600–607）

| Bit | 寬度 | 說明 |
|-----|------|------|
| 600–607 | 8u | **表尾 8 bit 完全無欄位覆蓋**，可能係隱藏訊號或對齊填充 |

---

## 關鍵換算公式速查

```
車速:       distanceUnits = 1 ⇒ km/h = round(raw × 1.609344)
舵角:       deg = (raw − 8192) × 0.1°
電池電壓:   V = battVoltage / 100
電池電流:   A = smoothBattCurrent / 10（有號）
功率:       kW = V × A / 1000（正 = 驅動, 負 = 回收）
續航:       km = round(uiRange × 1.609344)
SoC:        % = uSOE（7-bit，唯一權威，1–100）
限速牌:     km/h = fusedSpeedLimit × 5
胎壓:       bar = tpmsPressure × 0.025
車內溫度:   °C = temperature / 10 − 40
車外溫度:   °C = temperature / 2 − 40
```

---

## 守門紀律

- **已證定案** → 經 `raw76ApplyTo()` 入 `TeslaCarStatus` → 可渲染
- **未定案** → 只入 `Raw76Snapshot` + 1 Hz `[RAW76]` 取證 log → **不准入渲染**
- 守門工具：`tools/check_raw76_alignment.py`（C 表 ↔ JSON 逐欄撞）

---

## 盲點與待辦

### 未定案欄位

| 欄位 | 問題 |
|------|------|
| `accelPedalPos` (bit 151) | 0–255 raw，物理刻度未定案 ⇒ 只 snapshot，唔入渲染 |
| `isSunUp` (bit 65) | 語義未經實車證實 ⇒ 只取證，唔准落決策 |
| `tpmsSoftWarning` / `tpmsHardWarning` (bit 394/395) | VDF ↔ DBC bit 次序相反，邊個軟邊個硬未定案 |
| `frontPower` / `rearPower` / `frontTorque` / `rearTorque` | 有來源但刻度未校準 ⇒ 唔入渲染 |
| `speedTestResult` (bit 337) | 10u，完全無解釋 |

### 語義模糊欄位

| 欄位 | 問題 |
|------|------|
| `distanceUnits` (bit 20) | 代碼假設 1 = mph，但官方 DBC `DI_uiSpeedUnits` 1 = KPH 衝突未收口，要實車切 mph 擷取先可定案 |
| `brakeTemp` (bit 400) | 10u raw，無換算公式（幾多 = 幾多 °C？） |
| `accelLongitudinal` / `accelLateral` | 8s 有號，但刻度（m/s² per tic？）未標 |
| `tractionControlMode` (bit 166) | 3u，值域含義未列 |
| `sentryModeState` (bit 104) | 3u，值域含義未列 |
| `simpleLockStatus` (bit 107) | 2u，值域含義未列 |
| `tcControlLightState` / `tcControlDistance` | 3u / 8u，功能描述欠奉 |
| `trackModeState` (bit 101) | 2u，Track Mode 狀態值未列 |
| `hvacReqKeepClimateOn` (bit 112) | 2u，具體含義未明 |
| `vehicleHeading` (bit 114) | ~~9u，係角度定係羅盤方位？單位？~~ **已答（§117⑦ 實車）**：羅盤方位、單位度、**逆時針**（90=西）；渲染層角度取負 |

### 建議跟進

1. **實車擷取**：切 mph 確認 `distanceUnits` 極性（解決 DBC 衝突）
2. **reserved 掃描**：用 `check_raw76_alignment.py` 對照最新版 JSON 睇下有無 reserved 被重新分配
3. **刻度定案**：`accelPedalPos`、`brakeTemp`、`accelLong/Lat` 需要對照官方 DBC 或者實車數據反推
4. **bit 600–607**：檢查係咪真係全 0，定係有隱藏訊號
5. **TPMS soft/hard**：搵一次低胎壓場景實測，確認邊個 bit 對應邊個級別
