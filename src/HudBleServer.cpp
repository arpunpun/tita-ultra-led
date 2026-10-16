#include "HudBleServer.h"
#include <NimBLEDevice.h>
#include "HudFeatures.h"   // HUD_DEBUG_UI 同時係「作為 peripheral 發射與否」的總閘
#include "BleDebug.h"
#include "FlightLog.h"
#ifdef ENABLE_LED_LINK
#include "LedLink.h"
#endif
#if HUD_NAV_ANCS
#include "NaviANCS.h"
#endif

// FlightLog：Serial 輸出同時鏡射到 flash（見 FlightLog.h）
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

// ⚠ 廣播名稱**唔准改**：`TeslaSerial.cpp` 嘅 `isStockTransmitterHit()` 靠名字裡的
// "HUD-NAVI" 排除「自己嘅廣播」，改名會令 HUD 把自己當成原廠發射器。
static const char* const HUD_BLE_NAME = "TITA-HUD-NAVI";

const char* hudBleServerName() { return HUD_BLE_NAME; }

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

void hudBleServerBegin() {    // ★ MTU 必須放大：預設 ATT MTU 為 23 → 單次寫入／通知上限只有 20 bytes，
    //   而一幀 TS$ 約 70 bytes、`[Tesla]` 結果行約 120 bytes，兩者都會被截斷。
    //   客戶端若協商出更小的 MTU，BleDebug 嘅 processChar 是逐位元組狀態機，分塊傳送仍可正確解析。
    //   `NimBLEDevice::setMTU()` 只是轉調 `ble_att_set_preferred_mtu()`（NimBLE-Arduino）
    //   —— 堆疊全域設定，同 init() 冇先後限制。
    //
    // init()／setMTU()／安全性參數**無條件執行**，因為佢哋係 NimBLE 協定棧的全域設定，
    // 三個消費者全部要：
    //   · LedLink（TL$ 燈帶，GATT client／central）—— 需要 init() 之後先調到 ledLinkBegin()；
    //   · TeslaSerial::startNimBleFallbackScan()（原生 NimBLE 後備掃描）—— 需要 init()＋scan；
    //   · 連原廠發射器（TITA…）做 central —— 需要同一組安全性參數。
    // 即係話「出廠版唔做 peripheral」等如「唔 createServer() ＋ 唔 startAdvertising()」，
    // 而**唔係**「唔 init()」。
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
    // 出廠路徑（HUD_DEBUG_UI=0）：冇 GATT server ⇒ 冇 7a1b0001 服務、冇可寫特徵（7a1b0002）、
    //   亦冇 notify 特徵（7a1b0003）；冇廣播 ⇒ 手機/筆電掃唔到「TITA-HUD-NAVI」。
    //   bleDebugBegin() 本身喺 BleDebug.cpp 已有 #if !HUD_DEBUG_UI 早退，呢度連
    //   server 都唔會建，所以「無線注入通道」同「peripheral 身份」一次過消失；
    //   UART 有線嘅 `~` 指令通道同樣已被閘走（見 TeslaSerial）。
    Serial.println("[BLE] peripheral disabled (HUD_DEBUG_UI=0): no GATT server, no advertising");
#endif  // HUD_DEBUG_UI

#ifdef ENABLE_LED_LINK
    // LED 燈帶 client（TL$）：必須在 NimBLEDevice::init() 之後；tick 掛 taskReadSerial。
    // 協定細節見 src/LedLink.h。
    ledLinkBegin();
#endif

#if HUD_NAV_ANCS
    // ANCS client（iPhone 導航通知＋AMS 媒體）：同樣要在 init() 之後，tick 掛 taskReadSerial。
    // 骨幹（init／setMTU／安全性參數）一律由本函式持有，NaviANCS 唔准自己再 init。
    naviAncsBegin();
#endif
}
