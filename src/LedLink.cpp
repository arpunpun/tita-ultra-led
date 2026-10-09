// ==============================================================================
// LedLink.cpp — TL$ 幀編碼器 ＋ BLE GATT Client（見 LedLink.h 檔頭設計說明）
// ==============================================================================
//
// ⚠ 本檔刻意分成兩段：
//   ① 純編碼器（namespace led）：不依賴 Arduino/NimBLE，可在 PC 直接編譯，
//      供 tests/test_led_codec_crosscheck.py 與 Python 實作逐位元組對撞。
//   ② `#ifdef ENABLE_LED_LINK` 的 BLE client：只在韌體建置且開旗標時存在
//      （§48 同款治理：預設關閉 ⇒ 產線映像零變化）。
//
// 常數表鏡像 tools/led_spec.json —— 漂移由交叉驗證閘門抓，不靠人工比對。

#include "LedLink.h"
#include <string.h>

namespace led {

// 鏡像 led_spec.json effects[]（id, zone, mode, r,g,b, timing_ms）。
// BSM 兩項的 zone 欄只是佔位：實發必須由呼叫端覆寫 LEFT/RIGHT
// （encodeEffectPreset 對 sideOnly 效果強制檢查）。
struct PresetRow {
    uint8_t id;
    uint8_t zone;
    uint8_t mode;
    const uint8_t* rgb;    // 指向 led::color 常數陣列（單一真相，避免逐欄複製）
    uint16_t timingMs;
    bool sideOnly;
};
static const PresetRow kPresets[] = {
    {FX_TURN_LEFT, ZONE_LEFT, MODE_FLASH, color::Green, 500, false},
    {FX_TURN_RIGHT, ZONE_RIGHT, MODE_FLASH, color::Green, 500, false},
    {FX_BSM_WARN,      ZONE_FULL,  MODE_FLASH,        color::Orange, 500,  true },
    {FX_BSM_STRONG,    ZONE_FULL,  MODE_FLASH,        color::Red, 350,  true },
    {FX_WELCOME, ZONE_FULL, MODE_SWEEP_TO_SIDES, color::Blue, 1500, false},
    {FX_CHARGE_FLOW, ZONE_FULL, MODE_FLOW, color::Green, 1000, false},  // 顏色呼叫端按 SOC 覆寫
    {FX_AEB, ZONE_FULL, MODE_FLASH, color::OrangeRed, 120, false},
    {FX_DOOR_OPEN, ZONE_FULL, MODE_FLASH, color::Yellow, 120, false},
    {FX_HARD_BRAKE, ZONE_FULL, MODE_FLASH, color::Red, 120, false},
    {FX_HAZARD, ZONE_FULL, MODE_BREATHING, color::Yellow, 1000, false},
    {FX_AP_WEAK, ZONE_FULL, MODE_FLASH, color::Blue, 500, false},
    {FX_AP_STRONG, ZONE_FULL, MODE_FLASH, color::Orange, 350, false},
    {FX_AP_EXIT, ZONE_FULL, MODE_SOLID, color::Red, 0, false},
    {FX_AP_CRUISE, ZONE_FULL, MODE_RAINBOW_CYCLE, color::White, 3000, false},
    {FX_OTA_PROGRESS, ZONE_FULL, MODE_FLOW, color::White, 1000, false},
    {FX_CRUISE_STEADY, ZONE_FULL, MODE_BREATHING, color::Blue, 2000, false},
};
static const size_t kPresetCount = sizeof(kPresets) / sizeof(kPresets[0]);

static const PresetRow* findPreset(uint8_t id) {
    for (size_t i = 0; i < kPresetCount; i++) {
        if (kPresets[i].id == id) return &kPresets[i];
    }
    return nullptr;
}

bool effectDefaults(uint8_t effectId, EffectSpec* out) {
    if (effectId == FX_OFF) {
        out->id = 0; out->zone = ZONE_FULL; out->mode = MODE_SOLID;
        out->r = out->g = out->b = 0; out->timingMs = 0;
        return true;
    }
    const PresetRow* p = findPreset(effectId);
    if (p == nullptr) return false;
    out->id = p->id; out->zone = p->zone; out->mode = p->mode;
    out->r = p->rgb[0]; out->g = p->rgb[1]; out->b = p->rgb[2];
    out->timingMs = p->timingMs;
    return true;
}

size_t encodeFrame(uint8_t* buf, size_t cap, uint8_t cmd, uint8_t seq,
                   const uint8_t* payload, size_t payloadLen) {
    if (payloadLen > MAX_PAYLOAD) return 0;
    const size_t total = 5 + 2 + payloadLen + 1;   // sig3+ver+len + cmd+seq+payload + ck
    if (cap < total) return 0;
    buf[0] = SIG0; buf[1] = SIG1; buf[2] = SIG2;
    buf[3] = VERSION;
    buf[4] = (uint8_t)(payloadLen + 2);
    buf[5] = cmd;
    buf[6] = seq;
    uint16_t ck = (uint16_t)cmd + seq;
    for (size_t i = 0; i < payloadLen; i++) {
        buf[7 + i] = payload[i];
        ck += payload[i];
    }
    buf[7 + payloadLen] = (uint8_t)(ck & 0xFF);
    return total;
}

size_t encodeSetEffect(uint8_t* buf, size_t cap, uint8_t seq, const EffectSpec& fx,
                       const uint8_t* tlv, size_t tlvLen) {
    uint8_t payload[8 + 8];
    if (tlvLen > 8 || (tlvLen > 0 && tlv == nullptr)) return 0;
    payload[0] = fx.id;
    payload[1] = fx.zone;
    payload[2] = fx.mode;
    payload[3] = fx.r;
    payload[4] = fx.g;
    payload[5] = fx.b;
    payload[6] = (uint8_t)(fx.timingMs & 0xFF);
    payload[7] = (uint8_t)(fx.timingMs >> 8);
    if (tlvLen) memcpy(&payload[8], tlv, tlvLen);
    return encodeFrame(buf, cap, CMD_SET_EFFECT, seq, payload, 8 + tlvLen);
}

size_t encodeEffectPreset(uint8_t* buf, size_t cap, uint8_t seq, uint8_t effectId,
                          uint8_t zoneOverride, const uint8_t* rgbOverride,
                          uint16_t timingOverride) {
    EffectSpec fx;
    if (!effectDefaults(effectId, &fx)) return 0;
    const PresetRow* p = findPreset(effectId);
    if (p && p->sideOnly) {
        // BSM：zone 必須明確是 LEFT/RIGHT，否則拒發（寧可不畫不可畫錯側）
        if (zoneOverride != ZONE_LEFT && zoneOverride != ZONE_RIGHT) return 0;
    }
    if (zoneOverride <= ZONE_REAR) fx.zone = zoneOverride;
    if (rgbOverride) { fx.r = rgbOverride[0]; fx.g = rgbOverride[1]; fx.b = rgbOverride[2]; }
    if (timingOverride != 0xFFFF) fx.timingMs = timingOverride;
    return encodeSetEffect(buf, cap, seq, fx);
}

size_t encodeSetColor(uint8_t* buf, size_t cap, uint8_t seq, uint8_t zone,
                      uint8_t r, uint8_t g, uint8_t b, uint16_t fadeMs) {
    uint8_t payload[7];
    payload[0] = zone; payload[1] = r; payload[2] = g; payload[3] = b;
    size_t n = 4;
    if (fadeMs) { payload[4] = (uint8_t)(fadeMs & 0xFF); payload[5] = (uint8_t)(fadeMs >> 8); n = 6; }
    return encodeFrame(buf, cap, CMD_SET_COLOR, seq, payload, n);
}

size_t encodeSetPixels(uint8_t* buf, size_t cap, uint8_t seq,
                       uint16_t start, uint16_t count, uint8_t flags,
                       const uint8_t* rgbTriples) {
    if (count > (MAX_PAYLOAD - 5) / 3) return 0;   // ≤19 顆/幀
    uint8_t payload[5 + 19 * 3];
    payload[0] = (uint8_t)(start & 0xFF); payload[1] = (uint8_t)(start >> 8);
    payload[2] = (uint8_t)(count & 0xFF); payload[3] = (uint8_t)(count >> 8);
    payload[4] = flags;
    for (uint16_t i = 0; i < count; i++) {
        // 輸入 RGB → 線上 GRB（WS2812 序）
        payload[5 + i * 3 + 0] = rgbTriples[i * 3 + 1];
        payload[5 + i * 3 + 1] = rgbTriples[i * 3 + 0];
        payload[5 + i * 3 + 2] = rgbTriples[i * 3 + 2];
    }
    return encodeFrame(buf, cap, CMD_SET_PIXELS, seq, payload, 5 + (size_t)count * 3);
}

size_t encodeSetBrightness(uint8_t* buf, size_t cap, uint8_t seq, uint8_t level) {
    return encodeFrame(buf, cap, CMD_SET_BRIGHTNESS, seq, &level, 1);
}
size_t encodeSetSpeed(uint8_t* buf, size_t cap, uint8_t seq, uint8_t percent) {
    return encodeFrame(buf, cap, CMD_SET_SPEED, seq, &percent, 1);
}
size_t encodeEvent(uint8_t* buf, size_t cap, uint8_t seq, uint8_t eventId) {
    return encodeFrame(buf, cap, CMD_EVENT, seq, &eventId, 1);
}
size_t encodeStopEffect(uint8_t* buf, size_t cap, uint8_t seq, uint8_t scope) {
    return encodeFrame(buf, cap, CMD_STOP_EFFECT, seq, &scope, 1);
}
size_t encodePing(uint8_t* buf, size_t cap, uint8_t seq) {
    return encodeFrame(buf, cap, CMD_PING, seq, nullptr, 0);
}

}  // namespace led

// ==============================================================================
// ② BLE GATT Client（HUD → 燈帶）
// ==============================================================================
#ifdef ENABLE_LED_LINK

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include "FlightLog.h"
#include "TeslaSerial.h"   // 發射器連線/掃描讓路判斷（§48 同款）

#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

// NimBLEScan 1.4 的掃描回調是**全域單例上的一根指標**，且沒有 public getter
// （`m_pAdvertisedDeviceCallbacks` 是 private，只有 `friend class NimBLEDevice`）。
// 曾經用「衍生類別讀 protected 成員」想存取原回調 —— 編譯不過（private 不可見），
// 而且那本身就是依賴內部佈局的脆弱手法。此處改用**各自重設**：
// LED 起掃前唔需要讀別人的指標，每輪起掃都自己 setAdvertisedDeviceCallbacks()。
//   · 發射器：startNimBleFallbackScan() 每輪起掃前都會自己重設（TeslaSerial.cpp）
//     ⇒ 天生自我治癒，無需鉤子。
//   · §71(d)：ANCS 已整條刪除。原本它只在 ancsClientBegin() 註冊一次、重掃路徑
//     不會重設回調，所以必須額外提供「交還」鉤子；如今唯一另一個定址者係發射器
//     ⇒ 交還動作（ledReleaseScanCb）已連同 ANCS 一併移除。

// 候選 UUID（led_spec.json ble 節；實物定案後兩邊同改）
#define LED_SVC_FFE0  "0000FFE0-0000-1000-8000-00805F9B34FB"
#define LED_chr_FFE1  "0000FFE1-0000-1000-8000-00805F9B34FB"
#define LED_SVC_FF00  "0000FF00-0000-1000-8000-00805F9B34FB"

// 節流參數（鏡像 spec keepalive 節；§48 的教訓：無節流 = radio 風暴）
static constexpr uint32_t LED_SCAN_ON_MS        = 10000;
static constexpr uint32_t LED_SCAN_OFF_MS       = 20000;
static constexpr uint32_t LED_CONNECT_THROTTLE  = 30000;
static constexpr uint32_t LED_BACKOFF_INIT_MS   = 5000;
static constexpr uint32_t LED_BACKOFF_MAX_MS    = 60000;
static constexpr uint32_t LED_PING_INTERVAL_MS  = 5000;

enum LedState : uint8_t { LED_OFF = 0, LED_IDLE, LED_SCANNING, LED_CONNECTING,
                          LED_READY, LED_BACKOFF, LED_REST };

// ---- 發送環（跨核：任意任務 enqueue，tick 排空）------------------------------
// 環大小 8 格 × 72 B：行車事件（轉向/BSM）是突發性的，丟幀比延遲更不可接受，
// 但燈效本身有幂等性（同一效果重複 SET_EFFECT 無副作用），故環滿丟棄可接受。
static uint8_t  s_ring[8][led::MAX_FRAME + 1];   // [0]=len, [1..]=frame
static volatile uint8_t s_ringHead = 0, s_ringTail = 0;
static uint32_t s_txCount = 0, s_txDropped = 0;

static NimBLEClient* s_client = nullptr;
static NimBLERemoteCharacteristic* s_writeChr = nullptr;
static LedState s_state = LED_IDLE;
static uint32_t s_stateMs = 0, s_backoffMs = LED_BACKOFF_INIT_MS;
static uint32_t s_lastConnectAttemptMs = 0, s_lastPingMs = 0;
static uint8_t  s_seq = 0;
static bool     s_found = false;
static NimBLEAddress s_targetAddr;
static std::string s_targetAddrStr;      // NVS 記住的 MAC（直連優先）
// §84b：目標 MAC 來源＋直連自癒計數——NVS 記嘅 MAC 連 4 次都失敗（燈帶換咗／
// MAC 改咗）⇒ 清 NVS 返掃描；本輪掃描命中嘅 MAC 唔入計（人可能只係 temporarily 唔喺場）。
static bool     s_addrFromScan = false;
static uint8_t  s_connectFails = 0;
// ★ §86（2026-10-09 用家：「倒車時會 hang 機」）：行車／倒車期間嘅**連線門**。
//   根因唔係光毯：本模組嘅 `ledClientTick()` 掛喺 `taskReadSerial`（main.cpp:313），
//   而佢入面有兩樣嘢會食住條遙測主鏈：
//     · `s_client->connect(8000)` —— 最長**釘住 8 秒**，期內 `g_TeslaSerial.update()`
//       同 `xQueueOverwrite()` 一次都跑唔到 ⇒ 顯示佇列冇新數據 ⇒ 畫面凍喺最後一幀
//       （用家所見「hang 機」，而倒車正好係「睇落最要即時」嘅情境）。
//     · 掃描窗口 `LED_SCAN_ON_MS=10 s`（active scan）——同發射器搶 BLE 空中時間。
//   灯帶係裝飾性外設，代價唔該由行車安全付：`gate=true`（R／D／車速>0）期間
//   **唔准发起掃描亦唔准发起連線**，只保留「已連線 ⇒ 推送效果／亮度」。
//   泊定（P＋0 km/h）或未接車況時照舊自動重連。
static bool     s_drive_gate = false;

static void ledSetState(LedState st) { s_state = st; s_stateMs = millis(); }

// ---- 掃描候選判定 -------------------------------------------------------------

class LedScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice* dev) override {
        if (s_found) return;
        const std::string name = dev->getName();
        bool hit = false;
        // ★ §84b（2026-10-09 實物定案）：用家提供嘅燈帶廣播名稱係 **IOTBTCD0**。
        //   舊前綴表冇佢 ⇒ 掃描永遠唔命中（呢條就係「連燈帶冇效」嘅根因之一）。
        //   比對用前綴 "IOTBTCD"，保留擴充（IOTBTCD1… 同系燈帶直接命中）。
        static const char* kPrefixes[] = {"IOTBTCD", "TITA-LED", "LED-", "Govee", "Lux"};
        for (const char* p : kPrefixes) {
            if (name.size() >= strlen(p) && name.compare(0, strlen(p), p) == 0) { hit = true; break; }
        }
        // 或廣播內含候選服務 UUID
        if (!hit) {
            hit = dev->isAdvertisingService(NimBLEUUID(LED_SVC_FFE0)) ||
                  dev->isAdvertisingService(NimBLEUUID(LED_SVC_FF00));
        }
        if (!hit) return;
        s_targetAddr     = dev->getAddress();
        s_targetAddrStr  = dev->getAddress().toString();
        s_addrFromScan   = true;   // §84b：本輪命中來源＝掃描（NVS 直連自癒計數只食 NVS 來源）
        s_found          = true;
        Serial.printf("[LED] 候選燈帶: %s (%s rssi=%d)\n", name.c_str(),
                      s_targetAddrStr.c_str(), dev->getRSSI());
    }
};

// 常駐單例：LED 掃描回調是無狀態的，重複 new 只會在每輪掃描漏一個物件。
static LedScanCallbacks s_ledScanCb;

// ---- 連線後探索可寫特徵 --------------------------------------------------------
static bool ledDiscoverWriteChr(NimBLEClient* client) {
    static const char* kSvcs[] = {LED_SVC_FFE0, LED_SVC_FF00};
    for (const char* suuid : kSvcs) {
        NimBLERemoteService* svc = client->getService(NimBLEUUID(suuid));
        if (!svc) continue;
        // 先试 FFE1（spec 候補 write char），不行就掃服務取第一個可寫特徵
        NimBLERemoteCharacteristic* chr = svc->getCharacteristic(NimBLEUUID(LED_chr_FFE1));
        if (!chr) {
            for (auto* c : *svc->getCharacteristics(true)) {
                if (c->canWrite()) { chr = c; break; }
            }
        }
        if (chr && chr->canWrite()) {
            s_writeChr = chr;
            Serial.printf("[LED] 可寫特徵就緒 svc=%s\n", suuid);
            return true;
        }
    }
    return false;
}

// ---- 排空發送環 ---------------------------------------------------------------
static void ledDrainRing() {
    // §84：未連線時**唔好食環**——直接返回，留幀等 READY 後先排空。
    //   舊實作喺呢度逐幀 ++txDropped 兼丟棄，令 ledLinkBegin() 入環嘅
    //   EV_POWER_ON 喺連線建立前第一個 tick 就死咗，註標「連線後自動補發」
    //   從來唔成立。環得 8 格，滯留風險由 ledLinkSend 嘅環滿丟棄兜底。
    if (s_writeChr == nullptr || !s_client || !s_client->isConnected()) return;
    while (s_ringTail != s_ringHead) {
        uint8_t len = s_ring[s_ringTail][0];
        if (s_writeChr->writeValue(&s_ring[s_ringTail][1], len, false)) {
            s_txCount++;
        } else {
            s_txDropped++;
        }
        s_ringTail = (uint8_t)((s_ringTail + 1) % 8);
    }
}

bool ledLinkSend(const uint8_t* frame, size_t len) {
    if (len == 0 || len > led::MAX_FRAME) return false;
    const uint8_t next = (uint8_t)((s_ringHead + 1) % 8);
    if (next == s_ringTail) { s_txDropped++; return false; }   // 環滿
    s_ring[s_ringHead][0] = (uint8_t)len;
    memcpy(&s_ring[s_ringHead][1], frame, len);
    s_ringHead = next;
    return true;
}

bool ledLinkPlayEffect(uint8_t effectId, uint8_t zoneOverride,
                       const uint8_t* rgbOverride, uint16_t timingOverride) {
    uint8_t buf[led::MAX_FRAME];
    const size_t n = led::encodeEffectPreset(buf, sizeof(buf), s_seq++, effectId,
                                             zoneOverride, rgbOverride, timingOverride);
    if (!n) return false;
    return ledLinkSend(buf, n);
}

bool ledLinkStopAll() {
    uint8_t buf[led::MAX_FRAME];
    const size_t n = led::encodeStopEffect(buf, sizeof(buf), s_seq++, 0xFF);
    return n && ledLinkSend(buf, n);
}

uint32_t ledLinkTxCount()    { return s_txCount; }
uint32_t ledLinkTxDropped()  { return s_txDropped; }
bool     ledLinkIsReady()    { return s_state == LED_READY && s_writeChr != nullptr; }

// ---- 掃描資源禮讓（§48 教訓：NimBLEScan 是全域單例）---------------------------
// 發射器（TITA，車況資料主鏈）優先；LED 燈帶次之。
static bool ledScanYieldRequired() {
    const BleDiagnostics d = g_TeslaSerial.getBleDiag();
    if (d.state == BLE_SCANNING || d.state == BLE_CONNECT_SCAN) return true;   // 發射器窗口
    // 保守處理：LED 起掃前先查 scan 是否已被佔，被佔就等下一輪。
    NimBLEScan* scan = NimBLEDevice::getScan();
    if (scan && scan->isScanning()) return true;
    return false;
}

// ---- 狀態機 -------------------------------------------------------------------
static void ledClientTick() {
    const uint32_t now = millis();
    ledDrainRing();

    switch (s_state) {
    case LED_IDLE:
        // 有記住的 MAC ⇒ 直連；沒有 ⇒ 等掃描窗口
        if (s_drive_gate) {
            // §86：行車／倒車期間唔发起連線、唔起掃（見上面 s_drive_gate 長註）。
            //   已經連線嘅燈帶照推送（LED_READY 分支唔受本門影響）。
        } else if (!s_targetAddrStr.empty()) {
            ledSetState(LED_CONNECTING);
        } else if (!ledScanYieldRequired()) {
            NimBLEScan* scan = NimBLEDevice::getScan();
            scan->setAdvertisedDeviceCallbacks(&s_ledScanCb, false);   // 常駐單例，不 new（避免每輪洩漏）
            scan->setActiveScan(true);
            scan->setInterval(400);        // 低佔空比（§48 量過嘅數值）
            scan->setWindow(30);
            s_found = false;
            scan->start(LED_SCAN_ON_MS / 1000, (void(*)(NimBLEScanResults))nullptr, false);   // 非阻塞多載（勿用 (0,false)！）
            ledSetState(LED_SCANNING);
        }
        break;

    case LED_SCANNING:
        if (s_drive_gate) {
            // §86：行車中突然入檔（P→R）⇒ 即刻收掃，唔好繼續搶發射器嘅空中時間。
            if (NimBLEDevice::getScan()->isScanning()) NimBLEDevice::getScan()->stop();
            ledSetState(LED_REST);
        } else if (s_found) {
            NimBLEDevice::getScan()->stop();
            ledSetState(LED_CONNECTING);
        } else if (now - s_stateMs >= LED_SCAN_ON_MS + 1000) {
            if (NimBLEDevice::getScan()->isScanning()) NimBLEDevice::getScan()->stop();
            ledSetState(LED_REST);
        }
        break;

    case LED_REST:
        if (now - s_stateMs >= LED_SCAN_OFF_MS) ledSetState(LED_IDLE);
        break;

    case LED_CONNECTING: {
        if (s_drive_gate) {                 // §86：進入本態之後先入檔 ⇒ 呢度都要擋
            ledSetState(LED_BACKOFF);
            break;
        }
        if (s_lastConnectAttemptMs && now - s_lastConnectAttemptMs < LED_CONNECT_THROTTLE) break;
        s_lastConnectAttemptMs = now;
        // §84b：重建前先清殘留 client——舊實作每輪直接覆寫 s_client，弱訊號下
        //   每 30 s 漏一個 NimBLEClient 物件（內部 SRAM 只剩 ~36 KB，長跑必死）。
        //   死鎖教訓同款紅線：任何失敗出口都要先 disconnect() 再 deleteClient()。
        if (s_client) {
            if (s_client->isConnected()) s_client->disconnect();
            NimBLEDevice::deleteClient(s_client);
            s_client = nullptr;
            s_writeChr = nullptr;
        }
        s_client = NimBLEDevice::createClient(s_targetAddr);
        if (!s_client) { ledSetState(LED_BACKOFF); break; }
        Serial.printf("[LED] 連線燈帶 %s...\n", s_targetAddrStr.c_str());
        // ⚠ 阻塞（低頻動作）；§86：8 s → **2.5 s**。呢一下喺 taskReadSerial 內，
        //   再點都係「遙測主鏈被釘住」嘅最長窗口——掃描／連線嘅*发起*已歸零（上面
        //   s_drive_gate），呢度只剩「P 檔泊定先會行」，但窗口仍要有界：
        //   舊 §84b 由 30 s 縮到 8 s 係同一方向，繼續收到 2.5 s 先符合「倒車唔可以
        //   見唔到車速」嘅要求（P 檔先連 ⇒ 凍結窗口唔會同行車重叠）。
        if (!s_client->connect(2500)) {
            if (s_client->isConnected()) s_client->disconnect();   // 防禦：失敗出口唔留半開連結
            NimBLEDevice::deleteClient(s_client);
            s_client = nullptr;
            s_writeChr = nullptr;
            // §84b：NVS 直連自癒——記錯 MAC 連 4 次都死 ⇒ 清 NVS、返掃描模式，
            //   否則 IDLE 永遠行直連分支，換咗燈帶就永遠連唔返。
            if (!s_addrFromScan && ++s_connectFails >= 4) {
                Serial.println("[LED] 直連連續 4 次失敗 → 清除 NVS MAC，改回掃描");
                s_targetAddrStr.clear();
                s_connectFails = 0;
                Preferences prefs;
                if (prefs.begin("ledlink", false)) { prefs.remove("mac"); prefs.end(); }
            }
            ledSetState(LED_BACKOFF);
            break;
        }
        s_connectFails = 0;
        if (ledDiscoverWriteChr(s_client)) {
            ledSetState(LED_READY);
            s_backoffMs = LED_BACKOFF_INIT_MS;
            // 記住 MAC（下次開機直連，跳過掃描）
            Preferences prefs;
            if (prefs.begin("ledlink", false)) {
                prefs.putString("mac", s_targetAddrStr.c_str());
                prefs.end();
            }
            Serial.println("[LED] Ready — 等待燈效推送");
        } else {
            Serial.println("[LED] 找不到可寫特徵（不是 TL$ 兼容燈帶？）");
            s_client->disconnect();
            NimBLEDevice::deleteClient(s_client);
            s_client = nullptr;
            s_writeChr = nullptr;
            ledSetState(LED_BACKOFF);
        }
        break;
    }

    case LED_READY:
        if (!s_client || !s_client->isConnected()) {
            s_writeChr = nullptr;
            ledSetState(LED_BACKOFF);
            break;
        }
        // 空檔 keepalive：兼作鏈路健康探測（寫失敗 ⇒ 下輪 tick 走斷線分支）
        if (now - s_lastPingMs >= LED_PING_INTERVAL_MS) {
            s_lastPingMs = now;
            uint8_t buf[led::MAX_FRAME];
            size_t n = led::encodePing(buf, sizeof(buf), s_seq++);
            if (n) ledLinkSend(buf, n);
        }
        break;

    case LED_BACKOFF:
        if (now - s_stateMs >= s_backoffMs) {
            s_backoffMs = (s_backoffMs * 2 > LED_BACKOFF_MAX_MS) ? LED_BACKOFF_MAX_MS
                                                                 : s_backoffMs * 2;
            ledSetState(LED_IDLE);
        }
        break;

    default:
        ledSetState(LED_IDLE);
        break;
    }
}

void ledLinkBegin() {
    Preferences prefs;
    if (prefs.begin("ledlink", true)) {
        s_targetAddrStr = prefs.getString("mac", "").c_str();
        prefs.end();
        if (!s_targetAddrStr.empty()) {
            s_targetAddr = NimBLEAddress(s_targetAddrStr);
            Serial.printf("[LED] NVS 記住燈帶 %s → 直連模式\n", s_targetAddrStr.c_str());
        }
    }
    ledSetState(LED_IDLE);
    uint8_t buf[led::MAX_FRAME];
    size_t n = led::encodeEvent(buf, sizeof(buf), s_seq++, led::EV_POWER_ON);
    if (n) ledLinkSend(buf, n);   // 開機事件入環，連線後自動補發
    Serial.println("[LED] Client mode enabled (TL$)");
}

void ledLinkTick() { ledClientTick(); }

// §86：行車／倒車連線門（呼叫端：taskReadSerial，每 10 ms 依真實車況覆寫）。
// 只在「行車 → 泊定」嘅下降緣印一行，方便串口確認門有冇喺倒車時真係閂住。
void ledLinkSetDriveGate(bool busy) {
    const bool was = s_drive_gate;
    s_drive_gate = busy;
    if (was && !busy && s_state != LED_READY) {
        Serial.println("[LED] 行車門解除 → 允許掃描/重連（P 檔泊定）");
    }
}

// ------------------------------------------------------------------------------
// 信號 → 燈效映射（對齊 IMG_6018/IMG_6019 的 12 項燈效語義）
// ------------------------------------------------------------------------------
// 由 taskReadSerial（Core 1）以 10 ms 週期呼叫。設計：
//   · 每 tick 從車況算出「目前最高優先級且成立」的效果；(effect,zone,rgb) 變化才發。
//   · 一次性效果（迎賓/開機事件）不進仲裁，直接入環。
//   · 急煞車用滑動視窗（300 ms 內速度降幅 ≥ 閾值）＋ raw76 driverBrake 疊減速門（§84b）。
//   · 雙閃食 hazardLightRequest 正牌載體（car.isHazardActive，§79/§84b）；bothTurn 為後備。
//   · 盲區：同側 BSM ∧ 同側打燈（turnLevel!=0 含暗階段）或該側 L2 ⇒ 強提醒；否則普通提醒。
//   · §84b 跟車機：displayOn=false ⇒ STOP＋亮度 0（待機不落仲裁）；
//     displayBrightness 0..127 ×2 ⇒ SET_BRIGHTNESS；車燈著 ⇒ 氛圍色恆亮基底、熄 ⇒ STOP。
//   · 只在 ledLinkIsReady() 時評估，未連線零開銷（只留煞車取樣）。
// ⚠ 全部觸發條件都是「數據層欄位 → 燈效」的候選映射；燈帶實物與格式定案後
//   需實車覆核（尤其 apAttention 的弱/強分級目前只有單一旗標，先以弱提醒代）。
void ledLinkMapSignals(const TeslaCarStatus& car) {
    static uint32_t s_lastEvalMs = 0;
    const uint32_t now = millis();

    // 煞車取樣環（無論連線與否都要跑，否則連線瞬間算不出歷史減速度）
    struct Sample { uint32_t t; int v; };
    static Sample s_hist[8];
    static uint8_t s_histN = 0;
    if (s_histN == 0 || now - s_hist[s_histN % 8].t >= 100) {
        s_hist[s_histN % 8] = {now, car.speed};
        s_histN++;
    }
    auto decelSince = [&](uint32_t windowMs) -> int {
        int oldest = -1; uint32_t oldestT = 0;
        for (uint8_t i = 0; i < 8; i++) {
            const Sample& sm = s_hist[i];
            if (sm.t == 0 || now - sm.t > windowMs) continue;
            if (oldestT == 0 || sm.t < oldestT) { oldestT = sm.t; oldest = sm.v; }
        }
        return (oldest >= 0 && oldest > car.speed) ? oldest - car.speed : 0;
    };

    if (!ledLinkIsReady()) return;
    if (now - s_lastEvalMs < 100) return;      // 10 Hz 評估足夠（燈效是秒級語義）
    s_lastEvalMs = now;

    // 仲裁去重狀態（§84b：上移到車機跟隨段之前——待機邊緣要 reset 佢）。
    // s_lastFx 除真實 FX id（0..16）外另有兩個 sentinel：SENT_SOLID＝基礎恆亮、
    // SENT_STOP＝停效果。
    static uint8_t s_lastFx = 0xFF, s_lastZone = 0xFF;
    static uint8_t s_lastRgb[3] = {0xFF, 0xFF, 0xFF};
    enum SentKind : uint8_t { SENT_SOLID = 0xFE, SENT_STOP = 0xFF };

    // ----------------------------------------------------------------------------
    // §84b 開關燈＋光暗跟車機（用家需求：光暗跟 displayBrightness、開關燈跟車機）
    //   · 電源閘：car.displayOn（raw76 bit64，車機螢幕電源）＝false ⇒ 燈帶全滅。
    //     同 main.cpp §81 HUD 本體熄屏閘同一條載體，口径一致。
    //   · 亮度：car.displayBrightness（raw76 bit67，0..127）×2 ⇒ 0..254，
    //     同 §81 HUD 面板亮度映射同款口徑，經 CMD_SET_BRIGHTNESS 直送燈帶。
    //     死區 16/127（×2 後 32/255）先重發，避免細幅震盪食 radio。
    // ----------------------------------------------------------------------------
    static bool     s_lastStripOn  = true;
    static uint8_t  s_lastLevelSent = 0xFF;
    const bool stripOn = car.displayOn;
    const uint8_t level = stripOn ? uint8_t(car.displayBrightness * 2u) : 0u;   // 0..127 ⇒ 0..254
    if (!stripOn) {
        if (s_lastStripOn) {           // 下降緣：停效果＋亮度歸零，一次過搞掂
            ledLinkStopAll();
            uint8_t buf[led::MAX_FRAME];
            size_t n = led::encodeSetBrightness(buf, sizeof(buf), s_seq++, 0);
            if (n) ledLinkSend(buf, n);
            s_lastStripOn = false;
            s_lastLevelSent = 0;
            // 重置仲裁快取 ⇒ 車機醒返時同一燈號狀態都會重新推送（燈帶已滅）
            s_lastFx = SENT_STOP; s_lastZone = led::ZONE_FULL;
            s_lastRgb[0] = s_lastRgb[1] = s_lastRgb[2] = 0xFF;
        }
        return;                        // 待機期間唔評估燈效（仲裁留待甦醒重算）
    }
    if (!s_lastStripOn) {              // 上升緣：強制重推亮度＋重估燈效
        s_lastLevelSent = 0xFF;
        s_lastFx = SENT_STOP;
    }
    s_lastStripOn = true;
    if (s_lastLevelSent == 0xFF ||
        (level > s_lastLevelSent ? level - s_lastLevelSent : s_lastLevelSent - level) >= 16) {
        uint8_t buf[led::MAX_FRAME];
        size_t n = led::encodeSetBrightness(buf, sizeof(buf), s_seq++, level);
        if (n) ledLinkSend(buf, n);
        s_lastLevelSent = level;
    }

    struct Decision { uint8_t fx; uint8_t zone; const uint8_t* rgb; uint16_t prio; };
    auto mk = [](uint8_t f, uint8_t z, const uint8_t* c, uint16_t p) { return Decision{f, z, c, p}; };
    Decision best = mk(led::FX_OFF, led::ZONE_FULL, nullptr, 0xFFFF);   // 無效果佔位
    auto consider = [&](uint8_t f, uint8_t z, const uint8_t* c, uint16_t p, bool cond) {
        if (cond && p < best.prio) best = mk(f, z, c, p);
    };

    const bool anyDoor = car.doorDriverOpen || car.doorPassOpen ||
                         car.doorRearLeftOpen || car.doorRearRightOpen ||
                         car.frunkOpen || car.trunkOpen;
    const bool bothTurn = car.isTurnLeft && car.isTurnRight;
    const bool moving = car.speed > 3;
    // §84b：BSM「打燈中」判據用 turnLevel!=0（含暗階段 1/2），唔好食閃爍相位
    //   bool（TeslaSerial.h §82 註：判「打燈中」用 turnLevel!=0，3＝官方 SNA 排除）。
    const bool turnAnyL = (car.turnLevelLeft == 1 || car.turnLevelLeft == 2);
    const bool turnAnyR = (car.turnLevelRight == 1 || car.turnLevelRight == 2);

    // prio 數字越小越優先（= 100 − spec.priority）；best.prio 初始 0xFFFF = 無效果
    // ★ §84b（用家需求「煞車 driverBrakeApply→FX_HARD_BRAKE」）：雙來源——
    //   ① 純減速窗（300 ms 內降 ≥8，覆蓋 regen／滑行減速）；
    //   ② raw76 腳煞旗標 car.driverBrake（← driverBrakeApply bit159）＋ 較寬減速門
    //   （1.2 s 內降 ≥3）。②要疊加減速門係因為紅燈停定 driverBrake 會恆真，
    //   直接用會將「停車」講成「急煞」。⚠ brakeLightStatus（VDF bit188）未入
    //   TeslaCarStatus（Raw76Codec 白名單唔在本次改動範圍）⇒ driverBrake 係最接近嘅已證欄位。
    consider(led::FX_HARD_BRAKE, led::ZONE_FULL, led::color::Red,   100 - 85,
             moving && (decelSince(300) >= 8 ||
                        (car.driverBrake && decelSince(1200) >= 3)));
    // ★ §75m（需求⑤「確保訊號已完成調整」）：舊條件用 `moving`（speed > 3），但載體
    //   `radarDistanceM` ← payload[10..11] 嘅已證語義係**倒車超聲波**（docs/
    //   RE_2026-09-23_STOCK_V323.md §5：倒車畫面／STOP／cm 單位），NaviUI 亦只在 R 檔
    //   視圖食佢（NaviUI.cpp §56 兩處）。燈帶呢邊冇擋位條件 ⇒ 一旦發射器開始寫 p[10..11]，
    //   行 D 檔倒後方有物都會觸發「碰撞預警 AEB」（優先級 80，高過 BSM 61/60、轉向 50、
    //   車門 55）⇒ 搶佔燈帶、同車況相反。故改成擋位閘，語義同載體對齊。
    //   ⚠ §56 同時已證 V1.70 builder 嘅寫入位址清單**冇** p[10..11] ⇒ `radarValid` 目前
    //   結構性假，呢條燈效現階段仍係死碼；要佢活就要先升發射器 firmware（需求⑤「訊號
    //   已完成調整」嘅其中一格，屬數據來源，唔係燈帶邏輯）。
    // ★ §85（2026-10-09）解困：raw76 有正牌 AEB 載體 `forwardCollisionWarning`
    //   （2u@bit224，直通 car.fcwWarning）⇒ 食佢做主條件；2-bit 級別跟盲區同款慣例
    //   （3=SNA 唔當預警）。倒車超聲波後備條件照留（升咗發射器先會活）。
    consider(led::FX_AEB,        led::ZONE_FULL, led::color::OrangeRed, 100 - 80,
             car.fcwWarning == 1 || car.fcwWarning == 2 ||
             (car.radarValid && car.radarDistanceM < 0.6f && car.gear == 'R')); // AEB/預警
    // 「手扶強提醒」需要「弱提醒後仍未扶」嘅第二級時間旗標，數據層冇 ⇒ AP_STRONG
    //   唔開（寧缺勿誤，§12.9 紀律）；弱提醒照食 apEngaged ∧ apAttention。
    consider(led::FX_AP_WEAK,    led::ZONE_FULL, led::color::Blue,   100 - 65,
             car.apEngaged && car.apAttention);                       // AP 手扶提醒
    // ★ §84b：AP_EXIT 有正牌載體咗——raw76 `DAS_autopilotState` 8 ABORTING／9 ABORTED
    //   （直通 car.apStateCode）⇒「即將退出 AP」紅燈。
    consider(led::FX_AP_EXIT,    led::ZONE_FULL, led::color::Red,    100 - 66,
             car.apStateCode == 8 || car.apStateCode == 9);           // AP 退出中/已退出
    // ★ §84b（用家需求「BSM blindSpotLevelLeft/Right→FX_BSM_WARN/STRONG」）：
    //   官方 2-bit 級別（0 無／1 L1／2 L2／3 SNA，§84 已直通入 car.blindSpotLevel*）。
    //   STRONG ＝ 該側同打燈（IMG_6019 語義）OR 該側 L2（更近＝更強）；WARN ＝ 任一級別。
    //   bool 口徑（blindSpot*＝級別 1|2）照用，3=SNA 天然唔會命中。
    const bool bsmStrongL = (car.blindSpotLeft && turnAnyL)  || (car.blindSpotLevelLeft  == 2);
    const bool bsmStrongR = (car.blindSpotRight && turnAnyR) || (car.blindSpotLevelRight == 2);
    consider(led::FX_BSM_STRONG, bsmStrongL ? led::ZONE_LEFT :
                                 (bsmStrongR ? led::ZONE_RIGHT : led::ZONE_FULL),
             led::color::Red, 100 - 61, bsmStrongL || bsmStrongR);
    consider(led::FX_BSM_WARN,   car.blindSpotLeft ? led::ZONE_LEFT :
                                 (car.blindSpotRight ? led::ZONE_RIGHT : led::ZONE_FULL),
             led::color::Orange, 100 - 60, car.blindSpotLeft || car.blindSpotRight);
    consider(led::FX_DOOR_OPEN,  led::ZONE_FULL, led::color::Yellow, 100 - 55, anyDoor);
    consider(led::FX_TURN_LEFT,  led::ZONE_LEFT,  led::color::Green, 100 - 50, car.isTurnLeft && !bothTurn);
    consider(led::FX_TURN_RIGHT, led::ZONE_RIGHT, led::color::Green, 100 - 50, car.isTurnRight && !bothTurn);
    // ★ §84b（用家需求「hazardLightRequest→FX_HAZARD」）：改食 raw76 正牌 4-bit 原因碼
    //   （car.isHazardActive ＝ hazardLightRequest ∈ [1..8]，§79 已證載體）；
    //   bothTurn 保留做後備（TS$ 年代嘅左右同閃推斷，同 hazard 喺 raw76 裏邊天然共存）。
    //   註：isHazardActive 期間 raw76ApplyTo 會把 isTurnLeft/Right 同步置位 ⇒
    //   轉向考慮項被 !bothTurn 天然擋住，雙閃搶佔唔會漏去單側轉向。
    consider(led::FX_HAZARD,     led::ZONE_FULL, led::color::Yellow, 100 - 45,
             car.isHazardActive || bothTurn);
    consider(led::FX_AP_CRUISE,  led::ZONE_FULL, led::color::White,  100 - 40, car.apEngaged);
    consider(led::FX_CHARGE_FLOW, led::ZONE_FULL,
             led::chargeColor(car.batterySoc), 100 - 30,
             // ★ §74：舊式 `chargeStatus == 1`／`!= 2` 食嘅係自家編號，而解析器從 p[37]
             //   只會產出 0 或 2 ⇒ 「充電中」條件結構性永遠假＝死碼（§72 查出）。
             //   改用官方 `BMS_uiChargeStatus` 語義旗標（2 ABOUT_TO_CHARGE／3 CHARGING／4 COMPLETE）。
             // ★ §75m（需求⑤「確保訊號已完成調整」收口）：清走 `|| (isChargingPlugged &&
             //   !chargeComplete)`。解析器每幀無條件寫 `s_car.isChargingPlugged = false;`
             //   （TeslaSerial.cpp §65 已否證舊 bit7 推測 ⇒ 無實證載體），所以呢半邊條件
             //   **恆假**：唔會誤亮、亦唔會補到亮 ⇒ 純幽靈備援，但會令讀者以為「插槍而
             //   未鎖定 `~CHG` 時燈帶都有 fallback」，而事實係充電流水只食 §75g 嗰一位。
             //   ⚠ 唔准把 NaviUI 充電面板嘅 `chargeStatusCode ∈ [1,5]` 入場判準抄落嚟：
             //   該範圍含 4=COMPLETE／5=STOPPED（面板要睇到「完成」，燈帶唔應該為之流水）。
             //   §72／§74 guard 照守：b37 未同實測插槍對過數 ⇒ 唔准食 `chargeStatusCode == 3`。
             car.isChargingNow);


    // ----------------------------------------------------------------------------
    // §84b 基礎態（冇事件搶佔）：「開關燈跟車機」——
    //   車燈著（lightingState==4 近光／highBeamStatus==1 遠光／霧燈，即 car.isHeadlightOn）
    //   ⇒ 恆亮跟氛圍色（car.ambientLightColor RGB565→888；未設定 0xFFFF／全黑 ⇒ 白）；
    //   車燈熄 ⇒ STOP。亮度層由上面 SET_BRIGHTNESS 跟車機 displayBrightness，
    //   呢度只管「色＋開/關」，兩層正交。
    // ----------------------------------------------------------------------------
    uint8_t ambientRgb[3];
    bool wantSolid = false;
    if (best.fx == led::FX_OFF && car.isHeadlightOn) {
        wantSolid = true;
        const uint16_t v = car.ambientLightColor;
        if (v != 0xFFFF) {
            ambientRgb[0] = uint8_t((((v >> 11) & 0x1Fu) * 255u + 15u) / 31u);
            ambientRgb[1] = uint8_t((((v >> 5)  & 0x3Fu) * 255u + 63u) / 63u);
            ambientRgb[2] = uint8_t((( v        & 0x1Fu) * 255u + 15u) / 31u);
            if ((ambientRgb[0] | ambientRgb[1] | ambientRgb[2]) == 0)
                memcpy(ambientRgb, led::color::White, 3);   // 全黑 ⇒ 當未設定，用白
        } else {
            memcpy(ambientRgb, led::color::White, 3);
        }
    }

    // 與上次發送比較，變化才發（去抖＋省 radio）；s_last* 定義喺車機跟隨段之上。
    const uint8_t want = (best.fx == led::FX_OFF) ? (wantSolid ? SENT_SOLID : SENT_STOP) : best.fx;
    const uint8_t* curRgb = (want == SENT_SOLID) ? ambientRgb : best.rgb;
    const bool rgbChanged = curRgb && (curRgb[0] != s_lastRgb[0] || curRgb[1] != s_lastRgb[1] ||
                                       curRgb[2] != s_lastRgb[2]);
    if (want != s_lastFx || best.zone != s_lastZone || rgbChanged) {
        if (want == SENT_STOP) {
            ledLinkStopAll();
        } else if (want == SENT_SOLID) {
            uint8_t buf[led::MAX_FRAME];
            size_t n = led::encodeSetColor(buf, sizeof(buf), s_seq++, led::ZONE_FULL,
                                          ambientRgb[0], ambientRgb[1], ambientRgb[2], 300);
            if (n) ledLinkSend(buf, n);
        } else {
            ledLinkPlayEffect(best.fx, best.zone, best.rgb);
        }
        s_lastFx = want; s_lastZone = best.zone;
        if (curRgb) { s_lastRgb[0] = curRgb[0]; s_lastRgb[1] = curRgb[1]; s_lastRgb[2] = curRgb[2]; }
    }
}

#endif  // ENABLE_LED_LINK
