#pragma once
// ==============================================================================
// BleDebug — 無線調試通道（BLE GATT）
// ==============================================================================
//
// 為什麼需要
// ----------
// 原本只有兩條注入路徑：Serial2（CH9141 車內模組）與 USB CDC（Serial）。
// 前者需要外接 CH9141 模組，後者需要插線。要做「無線操控」只能走晶片自身的 BLE。
// 實機列舉證實：改動前裝置上的 GATT Server 只有 0x1800 / 0x1801 兩個強制服務
// —— 也就是說沒有任何無線注入通道。
//
// 本模組掛在 HUD 自己的 NimBLEServer 上，追加一個自訂服務：
//   · 可寫特徵  → 把收到的位元組餵進 TeslaSerial::processChar()（與 USB 完全相同路徑）
//   · 通知特徵  → 把 `[Tesla] ...` 結果行回傳給電腦，讓「期望 vs 實測」不必插線
//
// 設計要點
// --------
// 1. **不覆寫 NimBLEServer 的 callbacks。** HudBleServer 已用 setCallbacks() 註冊
//    server 層回調（斷線後重啟廣播）。若這裡再設定一次會把它換掉 ⇒ 廣播永不恢復、
//    無線注入跟著死。本模組只設定「特徵層」的 callbacks。
//
// 2. **跨核安全。** 寫入 callback 由 NimBLE host task 呼叫，而 processChar 由
//    taskReadSerial（Core 1）呼叫。直接互呼叫會競態（m_rxBuf / s_car）。
//    故寫入只進 StreamBuffer，由 taskReadSerial 排空 —— 與 Serial2／USB 同一條路。
//
// 3. **不需要把服務 UUID 放進廣播封包。** 客戶端連上後做服務探索即可，
//    把 128-bit UUID（18 bytes）塞進 31 bytes 的 ADV 負載只會擠掉其他欄位。
//
// 4. **MTU 必須放大。** 一幀 TS$ 約 70 bytes，而預設 ATT MTU 23 只能寫 20 bytes。
//    HudBleServer 已呼叫 NimBLEDevice::setMTU(247)（必須在 init() 之前）。
//    即使客戶端 MTU 較小，processChar 是逐位元組狀態機，分塊寫入仍可正確解析。
// ==============================================================================

#include <Arduino.h>
#include <NimBLEServer.h>

/** 在既有的 BLE server 上建立調試服務。server 為 nullptr 時只印警告。 */
void bleDebugBegin(NimBLEServer* server);

/** 取出待注入的位元組（由 taskReadSerial 呼叫）。回傳實際取出的長度，0 表示無資料。 */
size_t bleDebugRead(uint8_t* dst, size_t maxLen);

/** 對已訂閱的客戶端送出通知（未訂閱時直接返回）。text 建議 < 200 bytes。
 *  ⚠ 呢個係**同步**呼叫：`NimBLECharacteristic::notify()` 會行進 NimBLE 棧
 *  （mbuf 分配＋可能等 TX 空位）。渲染任務一律唔准用佢 ⇒ 用下面嘅 Async 版。
 *  本函式留俺 BLE 上下文／非渲染任務直接使用。 */
void bleDebugNotify(const char* text);

/** §優化#7：**非阻塞**通知送出 —— 把文字塞入送話Queue（滿咗即丟並計數），
 *  真正嘅 `notify()` 由 Core 0 嘅低優先級 `hudBleNotify` 任務執行。
 *  動機：TaskDisplay（Core 1／pri 4）每 2 s 嘅 `[UI]`／`[MEM]`／`[BLEDBG]` 诊断行
 *  一直直接叫 `bleDebugNotify()` ⇒ 等於喺渲染路徑中央入 BLE 棧；一旦 mbuf 攞唔到
 *  就會喺 Core 1 阻塞，而渲染任務阻塞 = 屏幕凍喺上一幀（同 §115 把 nimble_host
 *  釘去 Core 0 係同一條理由）。挪去 Core 0 先符合「Core 0＝BLE／通訊、
 *  Core 1＝UI／解碼」嘅核隔離紅線。
 *  行為：`HUD_DEBUG_UI=0`（出廠）⇒ 空作函式，零開銷；未訂閱照舊唔發出；
 *  截斷口徑同 `bleDebugNotify()`（>244 B 截斷）。
 *  ⚠ 呢個唔係「可靠投递」通道：調試流幀永遠允許丟（判據係「冇行」唔係「錯行」）。 */
void bleDebugNotifyAsync(const char* text);

/** Async 通道嘅丟棄計數（Queue 滿）＋任務有冇起咗。供诊断行取證。 */
uint32_t bleDebugNotifyDrops();

/** 目前是否有客戶端訂閱通知特徵。 */
bool bleDebugSubscribed();

/** §124 config mode 獨佔閂：`NimBLEDevice::deinit()` **之前**必Call。
 *  deinit 會 delete 成個 GATT server（包含本模組持有嘅 `s_notify` 指標），
 *  之後任何 `bleDebugNotify()` 都係用已釋放物件 ⇒ 隨機當機。本函式把指標
 *  與訂閱狀態清返 nullptr，令 notify／read 全部自動變唔做（使用點本来就判 nullptr）。
 *  ⚠ 順序：bleDebugInvalidate() → NimBLEDevice::deinit(true)。 */
void bleDebugInvalidate();

/** 統計：累計收到的位元組數／因緩衝滿而丟棄的位元組數。 */
void bleDebugStats(uint32_t* rxBytes, uint32_t* rxDropped);
