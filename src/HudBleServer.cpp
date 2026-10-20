#include "HudBleServer.h"
#include <NimBLEDevice.h>
#include "HudFeatures.h"   // HUD_DEBUG_UI 同時係「作為 peripheral 發射與否」的總閘
#include "BleDebug.h"
#include "FlightLog.h"
#ifdef ENABLE_LED_LINK
#include "LedLink.h"
#endif

// FlightLog：Serial 輸出同時鏡射到 flash（見 FlightLog.h）
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

// ⚠ 廣播名稱**唔准改**：`TeslaSerial.cpp` 嘅 `isStockTransmitterHit()` 靠名字裡的
// "HUD-NAVI" 排除「自己嘅廣播」，改名會令 HUD 把自己當成原廠發射器。
static const char* const HUD_BLE_NAME = "TITA-HUD-NAVI";

class HudBleServerCallbacks : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer* pServer) override {
        Serial.println("[BLE] client connected");
    }
    void onDisconnect(NimBLEServer* pServer) override {
        Serial.println("[BLE] client disconnected");
        // 斷線後一定要重新廣播，否則二次連線要靠復啟。
        NimBLEDevice::startAdvertising();
    }
};

void hudBleServerBegin() {
    // ★ MTU 必須放大：預設 ATT MTU 23 ⇒ 單次寫入／通知上限只有 20 B，而一幀 TS$ ~70 B、[Tesla] 結果行
    //   ~120 B 都會被截。客戶端協商出更細 MTU 都冇事——BleDebug processChar 係逐位元組狀態機，分塊照解析。
    //   setMTU() 只轉調 ble_att_set_preferred_mtu()（堆疊全域設定，同 init() 冇先後）。
    // [紅線] init()／setMTU()／安全性參數**無條件執行**：NimBLE 協定棧全域設定，三個消費者全部要——
    //   LedLink（GATT client）、TeslaSerial::startNimBleFallbackScan()（後備掃描）、連原廠發射器做 central。
    //   「出廠版唔做 peripheral」＝唔 createServer()＋唔 startAdvertising()，**唔係**唔 init()。
    NimBLEDevice::init(HUD_BLE_NAME);
    NimBLEDevice::setMTU(512);
    NimBLEDevice::setSecurityAuth(true, true, true);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

#if HUD_DEBUG_UI
    NimBLEServer* pServer = NimBLEDevice::createServer();
    pServer->setCallbacks(new HudBleServerCallbacks());

    // 在啟動廣播前建立 BLE 調試服務（UUID／寫入回調喺 BleDebug.cpp）。
    bleDebugBegin(pServer);

    NimBLEAdvertising* pAdvertising = NimBLEDevice::getAdvertising();
    pAdvertising->setName(HUD_BLE_NAME);
    pAdvertising->start();
    Serial.print("[BLE] Advertising as ");
    Serial.println(HUD_BLE_NAME);
#else
    // 出廠路徑（HUD_DEBUG_UI=0）：冇 GATT server ⇒ 冇 7a1b0001 服務／7a1b0002 可寫／7a1b0003 notify，冇廣播
    //   ⇒ 掃唔到 TITA-HUD-NAVI；bleDebugBegin() 本身已有 #if !HUD_DEBUG_UI 早退，UART `~` 指令通道同被閘。
    Serial.println("[BLE] peripheral disabled (HUD_DEBUG_UI=0): no GATT server, no advertising");
#endif  // HUD_DEBUG_UI

#ifdef ENABLE_LED_LINK
    // LED 燈帶 client（TL$）：必須喺 NimBLEDevice::init() 之後；tick 掛 taskReadSerial，協定細節見 src/LedLink.h。
    ledLinkBegin();
#endif
}
