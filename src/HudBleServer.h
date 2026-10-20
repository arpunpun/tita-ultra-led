#ifndef TITA_HUD_BLE_SERVER_H
#define TITA_HUD_BLE_SERVER_H

// BLE 開機骨幹（協定棧 init、GATT server、廣播、client 模組啟動次序）。
// 獨立模組原因：NimBLEDevice::init()/setMTU()/createServer() 消費者唔止一個 —— BleDebug（server＋大 MTU）、
//   LedLink（init 後先可以 ledLinkBegin）、TeslaSerial（NimBLE 後備掃描＋防禦排除自身廣播，靠本模組廣播名稱）。
// 本模組只負責骨幹；服務／特徵內容（UUID／寫入回調／通知節流）一律喺 BleDebug.cpp。
// ★ GATT server＋廣播收進 #if HUD_DEBUG_UI ⇒ 出廠版（HUD_DEBUG_UI=0）唔建 server／冇 7a1b0001/2/3／唔以
//   TITA-HUD-NAVI 廣播；但 init()／setMTU()／安全性參數**無條件執行**（佢哋同時係 LedLink＋TeslaSerial 掃描前提）。
void hudBleServerBegin();

#endif  // TITA_HUD_BLE_SERVER_H
