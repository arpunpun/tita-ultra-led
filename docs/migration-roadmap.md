# 遷移路線圖（四個階段，每步有驗證訊號）

**重要前提**：本工作區冇 PlatformIO、冇編譯器、冇 ESP32 開發板。
我交付嘅係**已修改嘅 source**；每個階段後面嘅「驗證訊號」係要喺實車／實板確認嘅。
每完成一個階段先好行下一個。

---

## Slice 1 — 修解碼語義（Raw76Codec.cpp／Raw76Codec.h／TeslaSerial.h）

改咩：
- 功率：`battVoltage(u16@36) × smoothBattCurrent(i16@38) / 1e6` → kW（正=驅動，負=回收）
- 驅動條長 = `222 × kW / 108`（性能版 135）；回收條長 = `222 × |kW| / 81`；≤3/≤2 歸零
- 溫度：車內 = raw/10 − 40 °C；車外 = raw/2 − 40 °C（溫度索引 0=內 1=外）
- 限速牌值 = `floor(1.1 × (fusedSpeedLimit × 5))`；超速 = 車速 ≥ 限速 且 車速 ≥ 60
- 充電：狀態 ≥2 = 充電中；SOC≥100 = 已充滿；否則剩餘**分鐘**（欄位改名做 chargeRemainMin）
- 續航：採用小程序公式 `round(1.609344 × uiRangeRaw)`（英里→公里）；raw=1023 顯示 0

驗證訊號：
- USB 串口每秒嘅 `[RAW76]` 行，數值同小程序同屏對比（尤其功率正負號同溫度）
- 未決 Q1/Q2 喺度對答案：續航公里數、充電狀態值（decision-map.md）

## Slice 2 — 對齊 BLE 連線（TeslaSerial.cpp）

改咩：
- 連線後請求 MTU 512（而家冇顯式設；小程序用 512）
- 服務發現次序：V1.70 `4fafc201-…` 行先，再 FFE0／FFF0 後備（而家次序相反）
- 保持被動：唔寫任何特徵（同小程序一致）

驗證訊號：
- 開機 `[TeslaBleHost] MATCH FOUND` → `NimBLE Client Connected`
- 1 秒內有多條 76-byte notify（而唔係得連線成功一行）
- 斷線後自動重連（熄車再著車測試）

## Slice 3 — 補完顯示（NaviUI.cpp／NaviUI.h）

✅ **已完成（2026-10-08 §82／§82b）**——除「充電完成時間」文案改為剩餘**分鐘**外，
下列各項已落地（詳見 README §1 對照表）：

- 功率條（行駛琥珀→紅橙、回充綠；222px＝108kW 行駛／81kW 回充；dead zone
  ≤3kW／≤2kW 歸零；限 D 檔）＋ §82b 新量位 BOTTOM_MID(0,-89)
- 胎壓四輪 bar 值＋低壓警示（§53 已有，驗證後確認唔使改）
- 內／外溫度（頂部中軸，SNA 唔顯示）、限速牌數值＋超速紅白 250ms 閃爍
- 充電狀態列：剩餘**分鐘**（chargeHoursRemaining 係歷史誤名）／「CHARGE COMPLETE」
- 新欄位行 §63d 節流；`speeding` 佔 telemEventKey bit 27 即時套用

改咩（原始計劃留存）：
- 功率條（驅動向上綠→橙、回收向下藍，222px 量程）
- 胎壓四輪 bar 值＋低壓警示（已有 raw，加顯示）
- 內／外溫度、限速牌數值＋超速閃爍
- 充電狀態列：「充電中 · X 小時 Y 分後充滿」／「已充滿」
- 全部新欄位行 §63d 節流（連續數值最快 50ms 一次）

驗證訊號：
- 實車逐項對照小程序畫面：行車功率條郁動、打燈／車門提示仍然正常（冇回歸）
- 充電樁插槍一刻狀態列出現；SOC 100% 顯示「已充滿」

## Slice 4 — 組裝交付（新檔案）

改咩：
- `platformio.ini`：ESP32-S3（8MB PSRAM）、LVGL 8.3、NimBLE、分區表
- `README.md`：點樣裝 PlatformIO、點樣編譯、點樣燒錄、點樣用 `~` 指令診斷
- 誠實聲明：本倉庫 source 未經編證，首次編譯錯誤回報俾我修

驗證訊號：
- 一部乾淨電腦只跟 README 可以 `pio run` 編出 `.bin`

---

## 回滾

每個 slice 都係獨立檔案改動；任何一步出問題，`git checkout` 返上一個 slice 嘅檔案即 rollback。
（倉庫而家未係 git repo —— 建議第一步 `git init`＋第一次 commit 做基線。）
