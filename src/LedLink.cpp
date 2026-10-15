// ==============================================================================
// LedLink.cpp — Zengge IOTBT 協議幀編碼器 ＋ BLE GATT Client（見 LedLink.h 檔頭設計說明）
// ==============================================================================
//
// ⚠ 本檔刻意分成兩段：
//   ① 純編碼器（namespace led）：不依賴 Arduino/NimBLE，可在 PC 直接編譯。
//   ② `#ifdef ENABLE_LED_LINK` 的 BLE client：只在韌體建置且開旗標時存在
//      （預設關閉 ⇒ 產線映像零變化）。
//
// 協議：Zengge IOTBT Segment 分支（0x0A 命令族）
// 關鍵命令：3B A1（靜態 HSV）、3B 23/24（開/關燈）

#include "LedLink.h"
#include <string.h>

namespace led {

// 效果預設表（保留兼容原 TL$ 定義）
struct PresetRow {
    uint8_t id;
    uint8_t zone;
    uint8_t mode;
    const uint8_t* rgb;
    uint16_t timingMs;
    bool sideOnly;
};
static const PresetRow kPresets[] = {
    {FX_TURN_LEFT, ZONE_LEFT, MODE_FLASH, color::Green, 500, false},
    {FX_TURN_RIGHT, ZONE_RIGHT, MODE_FLASH, color::Green, 500, false},
    {FX_BSM_WARN,      ZONE_FULL,  MODE_FLASH,        color::Orange, 500,  true },
    {FX_BSM_STRONG,    ZONE_FULL,  MODE_FLASH,        color::Red, 350,  true },
    {FX_WELCOME, ZONE_FULL, MODE_SWEEP_TO_SIDES, color::Blue, 1500, false},
    {FX_CHARGE_FLOW, ZONE_FULL, MODE_FLOW, color::Green, 1000, false},
    {FX_AEB, ZONE_FULL, MODE_FLASH, color::OrangeRed, 120, false},
    {FX_DOOR_OPEN, ZONE_FULL, MODE_FLASH, color::Yellow, 120, false},
    {FX_HARD_BRAKE, ZONE_FULL, MODE_FLASH, color::Red, 50, false},
    {FX_HAZARD, ZONE_FULL, MODE_BREATHING, color::Yellow, 1000, false},
    {FX_AP_WEAK, ZONE_FULL, MODE_FLASH, color::Blue, 500, false},
    {FX_AP_STRONG, ZONE_FULL, MODE_FLASH, color::Orange, 350, false},
    {FX_AP_EXIT, ZONE_FULL, MODE_SOLID, color::Red, 0, false},
    {FX_AP_CRUISE, ZONE_FULL, MODE_RAINBOW_CYCLE, color::Blue, 3000, false},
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

// ------------------------------------------------------------------------------
// Zengge envelope 編碼器
// ------------------------------------------------------------------------------
// 格式：[0x00, seq, 0x80, 0x00, 0x00, bodyLen-1, bodyLen, 0x0A, payload..., checksum]
// body = [0x0A] + payload + [checksum]
// checksum = sum(payload) & 0xFF
size_t encodeFrame(uint8_t* buf, size_t cap, uint8_t seq,
                   const uint8_t* payload, size_t payloadLen) {
    if (payloadLen > MAX_PAYLOAD) return 0;
    // body = marker(1) + payload + checksum(1)
    const size_t bodyLen = 1 + payloadLen + 1;
    const size_t total = 7 + bodyLen;  // envelope(7) + body
    if (cap < total) return 0;

    // Envelope header
    buf[0] = 0x00;
    buf[1] = seq;
    buf[2] = 0x80;  // last fragment
    buf[3] = 0x00;
    buf[4] = 0x00;
    buf[5] = (uint8_t)(bodyLen - 1);
    buf[6] = (uint8_t)bodyLen;

    // Body: marker + payload + checksum
    buf[7] = MARKER;
    uint16_t ck = 0;
    for (size_t i = 0; i < payloadLen; i++) {
        buf[8 + i] = payload[i];
        ck += payload[i];
    }
    buf[8 + payloadLen] = (uint8_t)(ck & 0xFF);
    return total;
}

// ------------------------------------------------------------------------------
// 3B A1 靜態 HSV 色（繞過 effect mode）
// 格式：3B A1 <hue> <sat> <val> 00 00 00 00 00 00 <bri>
// hue: 0-0xFF, sat/val: 0-0x64, bri: 0-0x64
// ------------------------------------------------------------------------------
size_t encodeStaticHsv(uint8_t* buf, size_t cap, uint8_t seq,
                       uint8_t hue, uint8_t sat, uint8_t val, uint8_t brightness) {
    uint8_t payload[12];
    payload[0] = 0x3B;
    payload[1] = 0xA1;
    payload[2] = hue;
    payload[3] = sat;
    payload[4] = val;
    payload[5] = 0x00;
    payload[6] = 0x00;
    payload[7] = 0x00;
    payload[8] = 0x00;
    payload[9] = 0x00;
    payload[10] = 0x00;
    payload[11] = brightness;
    return encodeFrame(buf, cap, seq, payload, 12);
}

// RGB → 3B A1 靜態色
size_t encodeSetColor(uint8_t* buf, size_t cap, uint8_t seq,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t brightness) {
    HsvColor hsv = rgbToHsv(r, g, b);
    return encodeStaticHsv(buf, cap, seq, hsv.h, hsv.s, hsv.v, brightness);
}

// 3B 23 開燈
size_t encodePowerOn(uint8_t* buf, size_t cap, uint8_t seq, uint8_t brightness) {
    uint8_t payload[12];
    payload[0] = 0x3B;
    payload[1] = 0x23;
    payload[2] = 0x00;
    payload[3] = 0x00;
    payload[4] = 0x00;
    payload[5] = 0x00;
    payload[6] = 0x00;
    payload[7] = 0x00;
    payload[8] = 0x00;
    payload[9] = brightness;
    payload[10] = 0x00;
    payload[11] = 0x00;
    return encodeFrame(buf, cap, seq, payload, 12);
}

// 3B 24 熄燈
size_t encodePowerOff(uint8_t* buf, size_t cap, uint8_t seq) {
    uint8_t payload[12];
    payload[0] = 0x3B;
    payload[1] = 0x24;
    payload[2] = 0x00;
    payload[3] = 0x00;
    payload[4] = 0x00;
    payload[5] = 0x00;
    payload[6] = 0x00;
    payload[7] = 0x00;
    payload[8] = 0x00;
    payload[9] = 0x00;
    payload[10] = 0x00;
    payload[11] = 0x00;
    return encodeFrame(buf, cap, seq, payload, 12);
}

// 效果預設 → 3B A1 靜態色（暫時所有效果都映射到靜態色）
size_t encodeEffectPreset(uint8_t* buf, size_t cap, uint8_t seq, uint8_t effectId,
                          uint8_t zoneOverride, const uint8_t* rgbOverride,
                          uint16_t timingOverride) {
    EffectSpec fx;
    if (!effectDefaults(effectId, &fx)) return 0;
    const PresetRow* p = findPreset(effectId);
    if (p && p->sideOnly) {
        if (zoneOverride != ZONE_LEFT && zoneOverride != ZONE_RIGHT) return 0;
    }
    uint8_t r = fx.r, g = fx.g, b = fx.b;
    if (rgbOverride) { r = rgbOverride[0]; g = rgbOverride[1]; b = rgbOverride[2]; }
    // 亮度固定 50%（0x32），日後可從 car.displayBrightness 動態調整
    return encodeSetColor(buf, cap, seq, r, g, b, 0x32);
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
#include "TeslaSerial.h"

#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

// Zengge IOTBT BLE UUID
#define LED_SVC_FFFF  "0000FFFF-0000-1000-8000-00805F9B34FB"
#define LED_CHR_FF01  "0000FF01-0000-1000-8000-00805F9B34FB"  // write
#define LED_CHR_FF02  "0000FF02-0000-1000-8000-00805F9B34FB"  // notify

// 節流參數
static constexpr uint32_t LED_SCAN_ON_MS        = 10000;
static constexpr uint32_t LED_SCAN_OFF_MS       = 20000;
static constexpr uint32_t LED_CONNECT_THROTTLE  = 30000;
static constexpr uint32_t LED_BACKOFF_INIT_MS   = 5000;
static constexpr uint32_t LED_BACKOFF_MAX_MS    = 60000;
static constexpr uint32_t LED_PING_INTERVAL_MS  = 5000;

enum LedState : uint8_t { LED_OFF = 0, LED_IDLE, LED_SCANNING, LED_CONNECTING,
                          LED_READY, LED_BACKOFF, LED_REST };

// 發送環（8 格 × 73 B）
static uint8_t  s_ring[8][led::MAX_FRAME + 1];
static volatile uint8_t s_ringHead = 0, s_ringTail = 0;
static uint32_t s_txCount = 0, s_txDropped = 0;

static NimBLEClient* s_client = nullptr;
static NimBLERemoteCharacteristic* s_writeChr = nullptr;
static NimBLERemoteCharacteristic* s_notifyChr = nullptr;
static LedState s_state = LED_IDLE;
static uint32_t s_stateMs = 0, s_backoffMs = LED_BACKOFF_INIT_MS;
static uint32_t s_lastConnectAttemptMs = 0, s_lastPingMs = 0;
static uint8_t  s_seq = 0;
static bool     s_found = false;
static NimBLEAddress s_targetAddr;
static std::string s_targetAddrStr;
static bool     s_addrFromScan = false;
static uint8_t  s_connectFails = 0;
static bool     s_driveGate = false;
static bool     s_notifySubscribed = false;
// 最近一次**實際送出去**嘅幀（keepalive 重發用）。黑色 keepalive 會把
//   write-only-on-change 嘅靜態燈效喺 5 s 內抹走 ⇒ 必須重發上一格色。
static uint8_t  s_lastFrame[led::MAX_FRAME + 1] = {0};
static uint8_t  s_lastFrameLen = 0;

static const char* ledStateName(LedState st) {
    switch (st) {
    case LED_OFF:       return "OFF";
    case LED_IDLE:      return "IDLE";
    case LED_SCANNING:  return "SCANNING";
    case LED_CONNECTING:return "CONNECTING";
    case LED_READY:     return "READY";
    case LED_BACKOFF:   return "BACKOFF";
    case LED_REST:      return "REST";
    }
    return "?";
}

static void ledSetState(LedState st) {
    if (st != s_state) {
        Serial.printf("[LED] 狀態 %s → %s\n", ledStateName(s_state), ledStateName(st));
    }
    s_state = st;
    s_stateMs = millis();
}

// ---- 掃描候選判定 -------------------------------------------------------------

class LedScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice* dev) override {
        if (s_found) return;
        const std::string name = dev->getName();
        bool hit = false;
        // 燈帶廣播名稱前綴 IOTBT（實物 IOTBTCD0）
        static const char* kPrefixes[] = {"IOTBT", "TITA-LED", "LED-"};
        for (const char* p : kPrefixes) {
            if (name.size() >= strlen(p) && name.compare(0, strlen(p), p) == 0) { hit = true; break; }
        }
        // 或廣播內含 FFFF 服務 UUID
        if (!hit) {
            hit = dev->isAdvertisingService(NimBLEUUID(LED_SVC_FFFF));
        }
        if (!hit) return;
        s_targetAddr     = dev->getAddress();
        s_targetAddrStr  = dev->getAddress().toString();
        s_addrFromScan   = true;
        s_found          = true;
        Serial.printf("[LED] 候選燈帶: %s (%s rssi=%d)\n", name.c_str(),
                      s_targetAddrStr.c_str(), dev->getRSSI());
    }
};

static LedScanCallbacks s_ledScanCb;

// ---- FF02 通知回調（設備狀態回報，暫時只打印）--------------------------------
static void ledNotifyCallback(NimBLERemoteCharacteristic* chr, uint8_t* data, size_t len, bool isNotify) {
    // 狀態回報格式見 docs/ZENGGE_IOTBT_PROTOCOL.md §5
    // +9..+11 = HSV（滯後一條命令）
    if (len >= 12) {
        Serial.printf("[LED] notify: hsv=%02x %02x %02x led=%d\n",
                      data[9], data[10], data[11], data[12]);
    }
}

// ---- 連線後探索可寫特徵 + 訂閱 FF02 ------------------------------------------
static bool ledDiscoverChars(NimBLEClient* client) {
    NimBLERemoteService* svc = client->getService(NimBLEUUID(LED_SVC_FFFF));
    if (!svc) {
        Serial.println("[LED] 找不到 FFFF 服務");
        return false;
    }

    // FF01 write characteristic
    s_writeChr = svc->getCharacteristic(NimBLEUUID(LED_CHR_FF01));
    if (!s_writeChr || !s_writeChr->canWrite()) {
        Serial.println("[LED] 找不到 FF01 可寫特徵");
        s_writeChr = nullptr;
        return false;
    }

    // FF02 notify characteristic（必須訂閱，設備先會接受命令）
    s_notifyChr = svc->getCharacteristic(NimBLEUUID(LED_CHR_FF02));
    if (s_notifyChr && s_notifyChr->canNotify()) {
        if (s_notifyChr->subscribe(true, ledNotifyCallback, false)) {
            s_notifySubscribed = true;
            Serial.println("[LED] FF02 訂閱成功");
        } else {
            Serial.println("[LED] FF02 訂閱失敗（設備可能唔接受命令）");
        }
    } else {
        Serial.println("[LED] 找不到 FF02 通知特徵");
    }

    Serial.printf("[LED] 就緒 svc=%s chr=%s\n", LED_SVC_FFFF, s_writeChr->getUUID().toString().c_str());
    return true;
}

// ---- 排空發送環 ---------------------------------------------------------------
static void ledDrainRing() {
    if (s_writeChr == nullptr || !s_client || !s_client->isConnected()) return;
    while (s_ringTail != s_ringHead) {
        uint8_t len = s_ring[s_ringTail][0];
        if (s_writeChr->writeValue(&s_ring[s_ringTail][1], len, false)) {
            s_txCount++;
            if (len <= led::MAX_FRAME) {
                memcpy(s_lastFrame, &s_ring[s_ringTail][1], len);
                s_lastFrameLen = (uint8_t)len;
            }
        } else {
            s_txDropped++;
        }
        s_ringTail = (uint8_t)((s_ringTail + 1) % 8);
    }
}

bool ledLinkSend(const uint8_t* frame, size_t len) {
    if (len == 0 || len > led::MAX_FRAME) return false;
    const uint8_t next = (uint8_t)((s_ringHead + 1) % 8);
    if (next == s_ringTail) { s_txDropped++; return false; }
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
    // 熄燈 = 3B 24
    uint8_t buf[led::MAX_FRAME];
    const size_t n = led::encodePowerOff(buf, sizeof(buf), s_seq++);
    return n && ledLinkSend(buf, n);
}

uint32_t ledLinkTxCount()    { return s_txCount; }
uint32_t ledLinkTxDropped()  { return s_txDropped; }
bool     ledLinkIsReady()    { return s_state == LED_READY && s_writeChr != nullptr; }

// ---- 掃描資源禮讓 -------------------------------------------------------------
static bool ledScanYieldRequired() {
    const BleDiagnostics d = g_TeslaSerial.getBleDiag();
    if (d.state == BLE_SCANNING || d.state == BLE_CONNECT_SCAN) return true;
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
        if (s_driveGate) {
            // 行車中唔发起連線
        } else if (!s_targetAddrStr.empty()) {
            ledSetState(LED_CONNECTING);
        } else if (!ledScanYieldRequired()) {
            NimBLEScan* scan = NimBLEDevice::getScan();
            scan->setAdvertisedDeviceCallbacks(&s_ledScanCb, false);
            scan->setActiveScan(true);
            scan->setInterval(400);
            scan->setWindow(30);
            s_found = false;
            scan->start(LED_SCAN_ON_MS / 1000, (void(*)(NimBLEScanResults))nullptr, false);
            ledSetState(LED_SCANNING);
        }
        break;

    case LED_SCANNING:
        if (s_driveGate) {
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
        if (s_driveGate) {
            ledSetState(LED_BACKOFF);
            break;
        }
        if (s_lastConnectAttemptMs && now - s_lastConnectAttemptMs < LED_CONNECT_THROTTLE) break;
        s_lastConnectAttemptMs = now;
        if (s_client) {
            if (s_client->isConnected()) s_client->disconnect();
            NimBLEDevice::deleteClient(s_client);
            s_client = nullptr;
            s_writeChr = nullptr;
            s_notifyChr = nullptr;
            s_notifySubscribed = false;
        }
        Serial.printf("[LED] 連線燈帶 %s...\n", s_targetAddrStr.c_str());
        s_client = NimBLEDevice::createClient(s_targetAddr);
        if (!s_client) {
            Serial.println("[LED] createClient 失敗（NimBLE 未就绪／內部 RAM 唔夠）");
            ledSetState(LED_BACKOFF);
            break;
        }
        // §優化#7 取證：燈帶連線同發光一樣係**阻塞**呼叫（`connect(2500)` 上限 2.5 s）。
        //   本檔邊個任務叫就係邊個任務俾塞（§115 口徑：`ledLinkUpdate()` 喺
        //   taskReadSerial ⇒ Core 1／pri 5，壓住渲染任務），所以呢度一定要留實數，
        //   唔准再靠「應該唔會中」嘅推測。語意零改動，只係計時＋一行取證。
        const uint32_t t_led_conn0_us = micros();
        const bool led_conn_ok = s_client->connect(2500);
        Serial.printf("[BLEBLOCK] led_connect=%uus ok=%d task=%s core=%d\n",
                      (unsigned)(micros() - t_led_conn0_us), led_conn_ok ? 1 : 0,
                      pcTaskGetName(nullptr), (int)xPortGetCoreID());
        if (!led_conn_ok) {
            if (s_client->isConnected()) s_client->disconnect();
            NimBLEDevice::deleteClient(s_client);
            s_client = nullptr;
            s_writeChr = nullptr;
            s_notifyChr = nullptr;
            s_notifySubscribed = false;
            // NVS 嘅 MAC 當「提示」唔當「事實」：連唔著就快啲返轉頭按名掃描。
            //   注意：失敗原因唔係 MAC 過期——燈帶用 public 位址（2026-10-12 NimBLE 掃描實測
            //   IOTBTCD0 = 08:65:f0:20:8c:d0，固定唔變）；真正原因係 BLE 點對點，Mac 同 ESP
            //   搶邊個連到。節流 30 s＋退避 5..60 s 令舊版 4 次先自癒 ⇒ 枱架 3 分鐘出唔到掃描。
            if (!s_addrFromScan && ++s_connectFails >= 2) {
                Serial.println("[LED] 直連連續失敗 → 清除 NVS MAC，改回掃描");
                s_targetAddrStr.clear();
                s_connectFails = 0;
                Preferences prefs;
                if (prefs.begin("ledlink", false)) { prefs.remove("mac"); prefs.end(); }
            }
            ledSetState(LED_BACKOFF);
            break;
        }
        s_connectFails = 0;
        if (ledDiscoverChars(s_client)) {
            ledSetState(LED_READY);
            s_backoffMs = LED_BACKOFF_INIT_MS;
            Preferences prefs;
            if (prefs.begin("ledlink", false)) {
                prefs.putString("mac", s_targetAddrStr.c_str());
                prefs.end();
            }
            Serial.println("[LED] Ready — 等待燈效推送");
        } else {
            Serial.println("[LED] 找不到可寫特徵（不是 Zengge IOTBT 燈帶？）");
            s_client->disconnect();
            NimBLEDevice::deleteClient(s_client);
            s_client = nullptr;
            s_writeChr = nullptr;
            s_notifyChr = nullptr;
            s_notifySubscribed = false;
            ledSetState(LED_BACKOFF);
        }
        break;
    }

    case LED_READY:
        if (!s_client || !s_client->isConnected()) {
            s_writeChr = nullptr;
            s_notifyChr = nullptr;
            s_notifySubscribed = false;
            ledSetState(LED_BACKOFF);
            break;
        }
        // Keepalive：重發**上一格實際送出去嘅命令**（唔 send 黑色）。
        //   舊實作每 5 s 送 3B A1 h=s=v=0（靜態黑），而 ledLinkMapSignals() 係
        //   write-only-on-change ⇒ 任何靜態燈效撐唔過 5 s 就被抹黑（枱架 2026-10-12 目視前查實）。
        if (now - s_lastPingMs >= LED_PING_INTERVAL_MS) {
            s_lastPingMs = now;
            if (s_lastFrameLen) ledLinkSend(s_lastFrame, s_lastFrameLen);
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
    // 開機事件：發一條開燈命令
    uint8_t buf[led::MAX_FRAME];
    size_t n = led::encodePowerOn(buf, sizeof(buf), s_seq++, 0x32);
    if (n) ledLinkSend(buf, n);
    Serial.println("[LED] Client mode enabled (Zengge IOTBT)");
}

void ledLinkTick() { ledClientTick(); }

void ledLinkSetDriveGate(bool busy) {
    const bool was = s_driveGate;
    s_driveGate = busy;
    if (was && !busy && s_state != LED_READY) {
        Serial.println("[LED] 行車門解除 → 允許掃描/重連（P 檔泊定）");
    }
}

// ------------------------------------------------------------------------------
// 信號 → 燈效映射（對齊 IMG_6018/IMG_6019 的 12 項燈效語義）
// ------------------------------------------------------------------------------
void ledLinkMapSignals(const TeslaCarStatus& car) {
    static uint32_t s_lastEvalMs = 0;
    const uint32_t now = millis();

    // 煞車取樣環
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
    if (now - s_lastEvalMs < 100) return;
    s_lastEvalMs = now;

    static uint8_t s_lastFx = 0xFF, s_lastZone = 0xFF;
    static uint8_t s_lastRgb[3] = {0xFF, 0xFF, 0xFF};
    enum SentKind : uint8_t { SENT_SOLID = 0xFE, SENT_STOP = 0xFF };

    // 開關燈＋光暗跟車機
    static bool     s_lastStripOn  = true;
    static uint8_t  s_lastBriSent = 0xFF;
    const bool stripOn = car.displayOn;
    // 亮度映射：displayBrightness 0..127 → Zengge bri 0..0x64
    const uint8_t bri = stripOn ? uint8_t(car.displayBrightness * 100u / 127u) : 0u;
    if (!stripOn) {
        if (s_lastStripOn) {
            ledLinkStopAll();
            s_lastStripOn = false;
            s_lastBriSent = 0;
            s_lastFx = SENT_STOP; s_lastZone = led::ZONE_FULL;
            s_lastRgb[0] = s_lastRgb[1] = s_lastRgb[2] = 0xFF;
        }
        return;
    }
    if (!s_lastStripOn) {
        s_lastBriSent = 0xFF;
        s_lastFx = SENT_STOP;
    }
    s_lastStripOn = true;
    if (s_lastBriSent == 0xFF ||
        (bri > s_lastBriSent ? bri - s_lastBriSent : s_lastBriSent - bri) >= 8) {
        // 亮度變化時重發當前顏色（帶新亮度）
        if (s_lastFx == SENT_SOLID || (s_lastFx != SENT_STOP && s_lastFx != 0xFF)) {
            uint8_t buf[led::MAX_FRAME];
            size_t n = led::encodeSetColor(buf, sizeof(buf), s_seq++,
                                          s_lastRgb[0], s_lastRgb[1], s_lastRgb[2], bri);
            if (n) ledLinkSend(buf, n);
        }
        s_lastBriSent = bri;
    }

    struct Decision { uint8_t fx; uint8_t zone; const uint8_t* rgb; uint16_t prio; };
    auto mk = [](uint8_t f, uint8_t z, const uint8_t* c, uint16_t p) { return Decision{f, z, c, p}; };
    Decision best = mk(led::FX_OFF, led::ZONE_FULL, nullptr, 0xFFFF);
    auto consider = [&](uint8_t f, uint8_t z, const uint8_t* c, uint16_t p, bool cond) {
        if (cond && p < best.prio) best = mk(f, z, c, p);
    };

    const bool anyDoor = car.doorDriverOpen || car.doorPassOpen ||
                         car.doorRearLeftOpen || car.doorRearRightOpen ||
                         car.frunkOpen || car.trunkOpen;
    const bool bothTurn = car.isTurnLeft && car.isTurnRight;
    const bool moving = car.speed > 3;
    const bool turnAnyL = (car.turnLevelLeft == 1 || car.turnLevelLeft == 2);
    const bool turnAnyR = (car.turnLevelRight == 1 || car.turnLevelRight == 2);

    consider(led::FX_HARD_BRAKE, led::ZONE_FULL, led::color::Red,   100 - 80,
             moving && (decelSince(300) >= 8 ||
                        (car.driverBrake && decelSince(1200) >= 3)));
    consider(led::FX_AEB,        led::ZONE_FULL, led::color::OrangeRed, 100 - 85,
             car.fcwWarning == 1 || car.fcwWarning == 2 ||
             (car.radarValid && car.radarDistanceM < 0.6f && car.gear == 'R'));
    consider(led::FX_AP_WEAK,    led::ZONE_FULL, led::color::Blue,   100 - 35,
             car.apEngaged && car.apAttention);
    consider(led::FX_AP_EXIT,    led::ZONE_FULL, led::color::Red,    100 - 36,
             car.apStateCode == 8 || car.apStateCode == 9);
    const bool bsmStrongL = (car.blindSpotLeft && turnAnyL)  || (car.blindSpotLevelLeft  == 2);
    const bool bsmStrongR = (car.blindSpotRight && turnAnyR) || (car.blindSpotLevelRight == 2);
    consider(led::FX_BSM_STRONG, bsmStrongL ? led::ZONE_LEFT :
                                 (bsmStrongR ? led::ZONE_RIGHT : led::ZONE_FULL),
             led::color::Red, 100 - 55, bsmStrongL || bsmStrongR);
    consider(led::FX_BSM_WARN,   car.blindSpotLeft ? led::ZONE_LEFT :
                                 (car.blindSpotRight ? led::ZONE_RIGHT : led::ZONE_FULL),
             led::color::Orange, 100 - 50, car.blindSpotLeft || car.blindSpotRight);
    consider(led::FX_DOOR_OPEN,  led::ZONE_FULL, led::color::Yellow, 100 - 48, anyDoor);
    consider(led::FX_TURN_LEFT,  led::ZONE_LEFT,  led::color::Green, 100 - 45, car.isTurnLeft && !bothTurn);
    consider(led::FX_TURN_RIGHT, led::ZONE_RIGHT, led::color::Green, 100 - 45, car.isTurnRight && !bothTurn);
    consider(led::FX_HAZARD,     led::ZONE_FULL, led::color::Yellow, 100 - 42,
             car.isHazardActive || bothTurn);
    consider(led::FX_AP_CRUISE,  led::ZONE_FULL, led::color::Blue,   100 - 30, car.apEngaged);
    consider(led::FX_CHARGE_FLOW, led::ZONE_FULL,
             led::chargeColor(car.batterySoc), 100 - 30,
             car.isChargingNow);

    // 基礎態：車燈著 ⇒ 恆亮跟氛圍色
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
                memcpy(ambientRgb, led::color::White, 3);
        } else {
            memcpy(ambientRgb, led::color::White, 3);
        }
    }

    const uint8_t want = (best.fx == led::FX_OFF) ? (wantSolid ? SENT_SOLID : SENT_STOP) : best.fx;
    const uint8_t* curRgb = (want == SENT_SOLID) ? ambientRgb : best.rgb;
    const bool rgbChanged = curRgb && (curRgb[0] != s_lastRgb[0] || curRgb[1] != s_lastRgb[1] ||
                                       curRgb[2] != s_lastRgb[2]);
    if (want != s_lastFx || best.zone != s_lastZone || rgbChanged) {
        if (want == SENT_STOP) {
            ledLinkStopAll();
        } else if (want == SENT_SOLID) {
            uint8_t buf[led::MAX_FRAME];
            size_t n = led::encodeSetColor(buf, sizeof(buf), s_seq++,
                                          ambientRgb[0], ambientRgb[1], ambientRgb[2], bri);
            if (n) ledLinkSend(buf, n);
        } else {
            ledLinkPlayEffect(best.fx, best.zone, best.rgb);
        }
        s_lastFx = want; s_lastZone = best.zone;
        if (curRgb) { s_lastRgb[0] = curRgb[0]; s_lastRgb[1] = curRgb[1]; s_lastRgb[2] = curRgb[2]; }
    }
}

#endif  // ENABLE_LED_LINK
