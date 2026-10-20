#pragma once
// ==============================================================================
// BleDebug — 無線調試通道（BLE GATT）：喺 HUD 嘅 NimBLEServer 上加一個自訂服務
//   · 可寫特徵 → 將收到嘅位元組餵 TeslaSerial::processChar()（同 USB 完全相同路徑）
//   · 通知特徵 → 將 `[Tesla] ...` 結果行回傳電腦，令「期望 vs 實測」唔使插線
// ==============================================================================
//
// 設計紅線（未來改動唔准踩）：
//   ① 唔准覆寫 NimBLEServer 嘅 callbacks：server 層回調歸 HudBleServer（斷線後重啟廣播）；再設一次會換走佢 ⇒ 廣播永不恢復、無線注入跟著死。本模組只設「特徵層」callbacks。
//   ② 跨核安全：寫入 callback 喺 NimBLE host task、processChar 喺 taskReadSerial(Core 1)，直接互呼叫會競態（m_rxBuf／s_car）⇒ 寫入只進 StreamBuffer，由 taskReadSerial 排空。
//   ③ 唔准將 128-bit 服務 UUID（18 B）塞入 31 B 嘅 ADV 負載（只会挤走其他欄）；客戶端連線後做服務探索即可。
//   ④ MTU 必須放大：預設 ATT MTU 23 → 單次只寫 20 B，而一幀 TS$ 約 70 B、結果行約 120 B 會被截；processChar 係逐位元組狀態機，客戶端 MTU 較小仍可分塊正確解析。
// ==============================================================================

#include <Arduino.h>
#include <NimBLEServer.h>

/** 在既有的 BLE server 上建立調試服務。server 為 nullptr 時只印警告。 */
void bleDebugBegin(NimBLEServer* server);

/** 取出待注入的位元組（由 taskReadSerial 呼叫）。回傳實際取出的長度，0 表示無資料。 */
size_t bleDebugRead(uint8_t* dst, size_t maxLen);

/** 對已訂閱客戶端送通知（未訂閱直接返回）。text 建議 < 200 B。
 *  ⚠ 同步呼叫：notify() 會行進 NimBLE 棧（mbuf 分配＋可能等 TX 空位）⇒ 渲染任務一律唔准用佢，改下面嘅 Async 版；本函式留俾 BLE 上下文／非渲染任務用。 */
void bleDebugNotify(const char* text);

/** §優化#7 非阻塞通知：將文字塞入送話 Queue（滿即丟並計數），真正 notify() 由 Core 0 低優先級 hudBleNotify 任務執行。
 *  動機：TaskDisplay(Core 1/pri4) 嘅 [UI]/[MEM]/[BLEDBG] 诊断行若直接叫 bleDebugNotify() ⇒ 喺渲染路徑入 BLE 棧，mbuf 一阻塞就凍屏；挪去 Core 0 先符合「Core 0＝BLE／通訊、Core 1＝UI／解碼」核隔離紅線。
 *  行為：HUD_DEBUG_UI=0（出廠）⇒ 空函式零開銷；未訂閱唔發出；截斷同 bleDebugNotify（>244 B）；調試流幀永遠允許丟（判據「冇行」唔係「錯行」）。 */
void bleDebugNotifyAsync(const char* text);

/** Async 通道嘅丟棄計數（Queue 滿）＋任務有冇起咗。供诊断行取證。 */
uint32_t bleDebugNotifyDrops();

/** 目前是否有客戶端訂閱通知特徵。 */
bool bleDebugSubscribed();

/** §124 config mode 獨佔閂：NimBLEDevice::deinit() 之前必 Call — deinit 會 delete 成個 GATT server（含 s_notify），
 *  之後任何 bleDebugNotify() 都係用已釋放物件 ⇒ 隨機當機；本函式清返 nullptr 令 notify／read 自動唔做。
 *  ⚠ 順序：bleDebugInvalidate() → NimBLEDevice::deinit(true)。 */
void bleDebugInvalidate();

/** 統計：累計收到的位元組數／因緩衝滿而丟棄的位元組數。 */
void bleDebugStats(uint32_t* rxBytes, uint32_t* rxDropped);
