#ifndef TITA_HUD_BLE_SERVER_H
#define TITA_HUD_BLE_SERVER_H

// BLE 開機骨幹（協定棧初始化、GATT server、廣播、client 模組啟動次序）。
//
// 點解要獨立模組：`NimBLEDevice::init()` / `setMTU()` / `createServer()` 嘅消費者
// 唔止一個：
//   · BleDebug（無線調試面＋串流 log）需要 server＋大 MTU；
//   · LedLink（TL$ 燈帶）需要 init() 之後先可以 ledLinkBegin()；
//   · TeslaSerial 嘅 NimBLE 後備掃描同「防禦性排除自身廣播」依賴本模組嘅廣播名稱。
//
// 本模組**只負責骨幹**：服務／特徵內容一律喺 BleDebug.cpp（UUID、寫入回調、通知節流）。
//
// ★ GATT server ＋ 廣播收進 `#if HUD_DEBUG_UI` ⇒ 出廠版（factory env, HUD_DEBUG_UI=0）
//   唔做 peripheral：唔建 server、唔有 7a1b0001/2/3、唔以 `TITA-HUD-NAVI` 廣播。
//   `NimBLEDevice::init()`／`setMTU()`／安全性參數**無條件執行**，因為它哋同時係
//   LedLink（燈帶 client）同 TeslaSerial NimBLE 後備掃描嘅前提。
void hudBleServerBegin();

/** 本機廣播名稱（唯一來源）。
 *  點解要暴露：`TeslaSerial.cpp` 嘅 `isStockTransmitterHit()` 靠名字裡的 "HUD-NAVI"
 *  排除自己嘅廣播，而任何自己再上廣播嘅模組（HudRadar burst）都**必須**用同一份字面量
 *  ——抄第二次就係漂移風險（改名 ⇒ HUD 把自己當原廠發射器，呢條警告喺
 *  HudBleServer.cpp:18–20）。 */
const char* hudBleServerName();

#endif  // TITA_HUD_BLE_SERVER_H
