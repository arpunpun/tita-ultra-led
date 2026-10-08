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

static void ledSetState(LedState st) { s_state = st; s_stateMs = millis(); }

// ---- 掃描候選判定 -------------------------------------------------------------

class LedScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice* dev) override {
        if (s_found) return;
        const std::string name = dev->getName();
        bool hit = false;
        // 名稱前綴（spec name_prefixes）
        static const char* kPrefixes[] = {"TITA-LED", "LED-", "Govee", "Lux"};
        for (const char* p : kPrefixes) {
            if (name.compare(0, strlen(p), p) == 0) { hit = true; break; }
        }
        // 或廣播內含候選服務 UUID
        if (!hit) {
            hit = dev->isAdvertisingService(NimBLEUUID(LED_SVC_FFE0)) ||
                  dev->isAdvertisingService(NimBLEUUID(LED_SVC_FF00));
        }
        if (!hit) return;
        s_targetAddr     = dev->getAddress();
        s_targetAddrStr  = dev->getAddress().toString();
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
        if (!s_targetAddrStr.empty()) {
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
        if (s_found) {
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
        if (s_lastConnectAttemptMs && now - s_lastConnectAttemptMs < LED_CONNECT_THROTTLE) break;
        s_lastConnectAttemptMs = now;
        s_client = NimBLEDevice::createClient(s_targetAddr);
        if (!s_client) { ledSetState(LED_BACKOFF); break; }
        Serial.printf("[LED] 連線燈帶 %s...\n", s_targetAddrStr.c_str());
        if (!s_client->connect()) {          // ⚠ 阻塞數百 ms～數秒（低頻動作，可接受）
            NimBLEDevice::deleteClient(s_client);
            s_client = nullptr;
            ledSetState(LED_BACKOFF);
            break;
        }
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

// ------------------------------------------------------------------------------
// 信號 → 燈效映射（對齊 IMG_6018/IMG_6019 的 12 項燈效語義）
// ------------------------------------------------------------------------------
// 由 taskReadSerial（Core 1）以 10 ms 週期呼叫。設計：
//   · 每 tick 從車況算出「目前最高優先級且成立」的效果；(effect,zone,rgb) 變化才發。
//   · 一次性效果（迎賓/開機事件）不進仲裁，直接入環。
//   · 急煞車用滑動視窗（300 ms 內速度降幅 ≥ 閾值），滯後 3 s 重觸發。
//   · 雙閃 = 左右轉向同時為真（發射器 b26 兩側 code 同 set）。
//   · 盲區強提醒 = 該側 BSM ∧ 該側轉向燈（IMG_6019 語義）；否則普通提醒。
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

    // prio 數字越小越優先（= 100 − spec.priority）；best.prio 初始 0xFFFF = 無效果
    consider(led::FX_HARD_BRAKE, led::ZONE_FULL, led::color::Red,   100 - 85,
             decelSince(300) >= 8 && moving);                        // 急煞車
    // ★ §75m（需求⑤「確保訊號已完成調整」）：舊條件用 `moving`（speed > 3），但載體
    //   `radarDistanceM` ← payload[10..11] 嘅已證語義係**倒車超聲波**（docs/
    //   RE_2026-09-23_STOCK_V323.md §5：倒車畫面／STOP／cm 單位），NaviUI 亦只在 R 檔
    //   視圖食佢（NaviUI.cpp §56 兩處）。燈帶呢邊冇擋位條件 ⇒ 一旦發射器開始寫 p[10..11]，
    //   行 D 檔倒後方有物都會觸發「碰撞預警 AEB」（優先級 80，高過 BSM 61/60、轉向 50、
    //   車門 55）⇒ 搶佔燈帶、同車況相反。故改成擋位閘，語義同載體對齊。
    //   ⚠ §56 同時已證 V1.70 builder 嘅寫入位址清單**冇** p[10..11] ⇒ `radarValid` 目前
    //   結構性假，呢條燈效現階段仍係死碼；要佢活就要先升發射器 firmware（需求⑤「訊號
    //   已完成調整」嘅其中一格，屬數據來源，唔係燈帶邏輯）。
    consider(led::FX_AEB,        led::ZONE_FULL, led::color::OrangeRed, 100 - 80,
             car.radarValid && car.radarDistanceM < 0.6f && car.gear == 'R'); // 倒車近距預警
    // 「即將退出 AP」與「手扶強提醒」需要「弱提醒後仍未扶」的第二級旗標，
    // 數據層（payload[33..35]）尚無 ⇒ 一律由 AP_WEAK 承載，寧缺勿誤（§12.9 紀律）。
    consider(led::FX_AP_WEAK,    led::ZONE_FULL, led::color::Blue,   100 - 65,
             car.apEngaged && car.apAttention);                       // AP 手扶提醒
    consider(led::FX_BSM_STRONG, car.isTurnLeft && car.blindSpotLeft ? led::ZONE_LEFT :
                                 (car.isTurnRight && car.blindSpotRight ? led::ZONE_RIGHT : led::ZONE_FULL),
             led::color::Red, 100 - 61,
             (car.isTurnLeft && car.blindSpotLeft) || (car.isTurnRight && car.blindSpotRight));
    consider(led::FX_BSM_WARN,   car.blindSpotLeft ? led::ZONE_LEFT :
                                 (car.blindSpotRight ? led::ZONE_RIGHT : led::ZONE_FULL),
             led::color::Orange, 100 - 60, car.blindSpotLeft || car.blindSpotRight);
    consider(led::FX_DOOR_OPEN,  led::ZONE_FULL, led::color::Yellow, 100 - 55, anyDoor);
    consider(led::FX_TURN_LEFT,  led::ZONE_LEFT,  led::color::Green, 100 - 50, car.isTurnLeft && !bothTurn);
    consider(led::FX_TURN_RIGHT, led::ZONE_RIGHT, led::color::Green, 100 - 50, car.isTurnRight && !bothTurn);
    consider(led::FX_HAZARD,     led::ZONE_FULL, led::color::Yellow, 100 - 45, bothTurn);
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


    // 與上次發送比較，變化才發（去抖＋省 radio）
    static uint8_t s_lastFx = 0xFF, s_lastZone = 0xFF;
    static uint8_t s_lastRgb[3] = {0xFF, 0xFF, 0xFF};
    const bool rgbChanged = best.rgb && (best.rgb[0] != s_lastRgb[0] || best.rgb[1] != s_lastRgb[1] ||
                                         best.rgb[2] != s_lastRgb[2]);
    if (best.fx != s_lastFx || best.zone != s_lastZone || rgbChanged) {
        if (best.fx == led::FX_OFF) {
            ledLinkStopAll();
        } else {
            ledLinkPlayEffect(best.fx, best.zone, best.rgb);
        }
        s_lastFx = best.fx; s_lastZone = best.zone;
        if (best.rgb) { s_lastRgb[0] = best.rgb[0]; s_lastRgb[1] = best.rgb[1]; s_lastRgb[2] = best.rgb[2]; }
    }
}

#endif  // ENABLE_LED_LINK
