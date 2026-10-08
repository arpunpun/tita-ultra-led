#ifndef TITA_HUD_BLE_SERVER_H
#define TITA_HUD_BLE_SERVER_H

// §71(d) 高德導航退役：BLE 開機骨幹由 NaviANCS::begin() 搬至此處獨立持有。
//
// 點解要搬：`NimBLEDevice::init()` / `setMTU(247)` / `createServer()` 之前住喺
// NaviANCS（iPhone ANCS 導航）入面，但消費者一向唔止導航一個：
//   · BleDebug（無線調試面＋`hw_ble_cmd --via-ble`＋串流 log）需要 server＋MTU 247；
//   · LedLink（TL$ 燈帶）需要 init() 之後先可以 ledLinkBegin()；
//   · TeslaSerial 嘅 NimBLE 後備掃描同「防禦性排除自身廣播」依賴本模組嘅廣播名稱。
// 直接連導航一刪就會把上面三條鏈剪斷，所以骨幹必須先有家。
//
// 本模組**只負責骨幹**：協定棧初始化、GATT server、廣播、同兩個 client 模組嘅啟動次序。
// 服務／特徵內容一律喺 BleDebug.cpp（UUID、寫入回調、通知節流）。
//
// ★ §75e（2026-10-05，用家需求④「裝置唔准再發射一個含 notify 嘅藍牙服務」）：
//   GATT server ＋ 廣播收進 `#if HUD_DEBUG_UI` ⇒ 出廠版（factory env, HUD_DEBUG_UI=0）
//   唔做 peripheral：唔建 server、唔有 7a1b0001/2/3、唔以 `TITA-HUD-NAVI` 廣播。
//   `NimBLEDevice::init()`／`setMTU()`／安全性參數**照舊無條件**，因為它哋同時係
//   LedLink（燈帶 client）同 TeslaSerial NimBLE 後備掃描嘅前提 —— 結構順序由
//   `tools/check_consistency.py::check_ble_peripheral_gate_75e` 釘死。
void hudBleServerBegin();

#endif  // TITA_HUD_BLE_SERVER_H
