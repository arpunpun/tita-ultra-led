#pragma once
// ==============================================================================
// LedLink — TL$（Tita LED 燈帶協定）韌體端：幀編碼器 ＋ BLE GATT Client
// ==============================================================================
//
// 為什麼需要
// ----------
// HUD 後續要經藍牙連 LED 燈帶，把車況燈光訊息（轉向/盲區/AP/充電…）推過去。
// 目標燈帶的實際訊號格式**尚未收集**（2026-09-25 指示：先按常見 LED 燈帶協議
// 準備好）。本模組按 tools/led_spec.json（單一真相來源）實作候補協定 TL$，
// 燈效集合對齊兩張產品燈效圖（IMG_6018/IMG_6019，對照表見 docs/LED_PROTOCOL.md）。
//
// 分層（與 §48 藍牙共存的教訓對齊）
// ------------------------------
// 1. **編碼器是純函式**：不依賴 Arduino/NimBLE，可在 PC 上編譯，
//    由 tests/test_led_codec_crosscheck.py 與 Python 第二實作逐位元組對撞。
// 2. **BLE Client 狀態機**在 `#ifdef ENABLE_LED_LINK` 之後（預設關閉 ⇒ 產線映像零變化）。
//    非阻塞 tick 由 taskReadSerial 週期呼叫，不開專屬任務 —— 內部 SRAM 只剩 ~36 KB，
//    再養一支 6 KB 棧的任務要過 §49 的 xTaskCreate 實測閘門，故先掛既有任務。
// 3. **掃描禮讓**：NimBLEScan 是全域單例，已被發射器（TeslaSerial fallback）共用
//    （§48 的實測教訓）。LED client 只在發射器不活躍時才起掃，
//    且優先走 NVS 記住的 MAC 直連。
//
// ⚠ 未定案欄位（實物定案後只改 led_spec.json + 本檔常數，交叉驗證閘門強制對齊）：
//   · 燈帶的 GATT service/char UUID（候補 FFE0/FFE1，見 spec ble 節）
//   · 燈帶是否吃 TL$（若吃 Govee/B-luxee 私有格式，只需在 ledEncode* 之下
//     換一層 transport 適配器，呼叫端不動）
// ✅ §84b（2026-10-09）已定案：掃描目標＝廣播名稱前綴 **IOTBTCD**（實物 IOTBTCD0）。
// ==============================================================================

#include <cstdint>
#include <cstddef>

// ------------------------------------------------------------------------------
// 協定常數（鏡像 tools/led_spec.json；test_led_codec_crosscheck.py 逐欄對撞）
// ------------------------------------------------------------------------------
namespace led {

constexpr uint8_t SIG0 = 'T', SIG1 = 'L', SIG2 = '$';
constexpr uint8_t VERSION = 1;
constexpr size_t  MAX_PAYLOAD = 64;
constexpr size_t  MAX_FRAME = 3 + 1 + 1 + 2 + MAX_PAYLOAD + 1;   // = 72

enum Cmd : uint8_t {
    CMD_PING = 0, CMD_ACK = 1, CMD_SET_EFFECT = 2, CMD_SET_COLOR = 3,
    CMD_SET_PIXELS = 4, CMD_SET_BRIGHTNESS = 5, CMD_SET_SPEED = 6,
    CMD_EVENT = 7, CMD_STOP_EFFECT = 8,
};

enum Zone : uint8_t {
    ZONE_FULL = 0, ZONE_LEFT = 1, ZONE_RIGHT = 2,
    ZONE_CENTER = 3, ZONE_FRONT = 4, ZONE_REAR = 5,
};

enum Mode : uint8_t {
    MODE_SOLID = 0, MODE_FLASH = 1, MODE_DOUBLE_FLASH = 2, MODE_BREATHING = 3,
    MODE_FLOW = 4, MODE_RAINBOW_CYCLE = 5, MODE_SWEEP_TO_SIDES = 6,
    MODE_PULSE = 7, MODE_AURORA = 8,
};

// 效果 ID = led_spec.json effects[].id（16 項，對齊兩張燈效圖）
enum Effect : uint8_t {
    FX_OFF = 0,
    FX_TURN_LEFT = 1, FX_TURN_RIGHT = 2,
    FX_BSM_WARN = 3, FX_BSM_STRONG = 4,
    FX_WELCOME = 5, FX_CHARGE_FLOW = 6, FX_AEB = 7, FX_DOOR_OPEN = 8,
    FX_HARD_BRAKE = 9, FX_HAZARD = 10,
    FX_AP_WEAK = 11, FX_AP_STRONG = 12, FX_AP_EXIT = 13, FX_AP_CRUISE = 14,
    FX_OTA_PROGRESS = 15, FX_CRUISE_STEADY = 16,
};

// 顏色常量（RGB888；燈帶端自行轉 GRB 的是 SET_PIXELS，SET_EFFECT 帶純 RGB）
namespace color {
// ⚠ 命名刻意用 CamelCase：Arduino_GFX.h 有全域巨集 RED/GREEN/BLUE/YELLOW/
//   WHITE/ORANGE/…（`#define RED RGB565_RED`），全大寫常量在含 GFX 的 TU
//   （main.cpp）會先被巨集展開而編譯錯誤。spec 的色名對映見 crosscheck 測試。
constexpr uint8_t Red[3]        = {255, 0, 0};
constexpr uint8_t Orange[3]     = {255, 128, 0};
constexpr uint8_t OrangeRed[3]  = {255, 64, 0};    // IMG_6019「橙红色」（AEB）
constexpr uint8_t Amber[3]      = {255, 191, 0};
constexpr uint8_t Yellow[3]     = {255, 255, 0};
constexpr uint8_t Green[3]      = {0, 255, 0};
constexpr uint8_t Blue[3]       = {0, 96, 255};
constexpr uint8_t White[3]      = {255, 255, 255};
constexpr uint8_t Off[3]        = {0, 0, 0};
}  // namespace color

// 充電流水三段色（IMG_6019：≤8% 紅 | ≤20% 黃 | >20% 綠）
inline const uint8_t* chargeColor(int socPercent) {
    if (socPercent <= 8)  return color::Red;
    if (socPercent <= 20) return color::Yellow;
    return color::Green;
}

// ------------------------------------------------------------------------------
// 純編碼器（回傳寫入緩衝的位元組數；緩衝不足回 0）
// ------------------------------------------------------------------------------
struct EffectSpec {
    uint8_t id;
    uint8_t zone;      // ZONE_*（BSM 由呼叫端填 LEFT/RIGHT）
    uint8_t mode;      // MODE_*
    uint8_t r, g, b;
    uint16_t timingMs;
};

/** 查表取效果預設（spec effects 節）；未知 id 回 false。 */
bool effectDefaults(uint8_t effectId, EffectSpec* out);

/** 通用幀：TL$ + ver + len + cmd + seq + payload + checksum。回寫入長度。 */
size_t encodeFrame(uint8_t* buf, size_t cap, uint8_t cmd, uint8_t seq,
                   const uint8_t* payload, size_t payloadLen);

/** SET_EFFECT；tlv 可選（0xF0/0xF1 節流/亮度），tlvLen≤8。 */
size_t encodeSetEffect(uint8_t* buf, size_t cap, uint8_t seq, const EffectSpec& fx,
                       const uint8_t* tlv = nullptr, size_t tlvLen = 0);

/** SET_EFFECT 的查表版：只給 effectId，呼叫端可覆寫 zone/顏色/timing。 */
size_t encodeEffectPreset(uint8_t* buf, size_t cap, uint8_t seq, uint8_t effectId,
                          uint8_t zoneOverride = 0xFF,
                          const uint8_t* rgbOverride = nullptr,
                          uint16_t timingOverride = 0xFFFF);

/** SET_COLOR（5 或 7 位元組；fadeMs=0 時省略尾 2 欄）。 */
size_t encodeSetColor(uint8_t* buf, size_t cap, uint8_t seq, uint8_t zone,
                      uint8_t r, uint8_t g, uint8_t b, uint16_t fadeMs);

/** SET_PIXELS：GRB 序（WS2812），count ≤ 19/幀。 */
size_t encodeSetPixels(uint8_t* buf, size_t cap, uint8_t seq,
                       uint16_t start, uint16_t count, uint8_t flags,
                       const uint8_t* rgbTriples);

size_t encodeSetBrightness(uint8_t* buf, size_t cap, uint8_t seq, uint8_t level);
size_t encodeSetSpeed(uint8_t* buf, size_t cap, uint8_t seq, uint8_t percent);
size_t encodeEvent(uint8_t* buf, size_t cap, uint8_t seq, uint8_t eventId);
size_t encodeStopEffect(uint8_t* buf, size_t cap, uint8_t seq, uint8_t scope);
size_t encodePing(uint8_t* buf, size_t cap, uint8_t seq);

enum Event : uint8_t {
    EV_POWER_ON = 1, EV_WELCOME = 2, EV_CHARGE_START = 3,
    EV_CHARGE_STOP = 4, EV_GEAR_D = 5, EV_PARK = 6,
};

}  // namespace led

#ifdef ENABLE_LED_LINK
#include "TeslaSerial.h"   // TeslaCarStatus（映射層入參）

// ------------------------------------------------------------------------------
// BLE GATT Client（HUD → 燈帶）。預設關閉；-DENABLE_LED_LINK=1 開啟。
// 非阻塞：tick() 由 taskReadSerial（Core 1, 10 ms 週期）呼叫。
// ------------------------------------------------------------------------------
void ledLinkBegin();                 // 需在 NimBLEDevice::init() 之後（hudBleServerBegin 內）
void ledLinkTick();                  // 狀態機推進一步，不阻塞
/** §86：行車／倒車連線門。true ⇒ 唔准发起掃描／連線（阻塞呼叫會釘住遙測主鏈），
 *  只准「已連線 ⇒ 推送效果」。由 taskReadSerial 依車況每 10 ms 覆寫。 */
void ledLinkSetDriveGate(bool busy);
/** 車況 → 燈效仲裁＋去抖發送（同 tick 一起在 taskReadSerial 呼叫）。 */
void ledLinkMapSignals(const TeslaCarStatus& car);
bool ledLinkIsReady();               // 已連線且找到可寫特徵
/** 執行緒安全：只入環，由 tick 排空寫出。回傳 false = 環滿丟棄。 */
bool ledLinkSend(const uint8_t* frame, size_t len);
/** 便利層：查表＋發送（非同步；未連線時回 false，呼叫端自行節流重試）。 */
bool ledLinkPlayEffect(uint8_t effectId, uint8_t zoneOverride = 0xFF,
                       const uint8_t* rgbOverride = nullptr,
                       uint16_t timingOverride = 0xFFFF);
bool ledLinkStopAll();
uint32_t ledLinkTxCount();
uint32_t ledLinkTxDropped();

/* §71(d) 高德導航退役：曾經這裡宣告 `ancsRestoreScanCallbacks()`，讓 LED 燈帶掃完
 * 把全域 NimBLEScan 回調交還給 ANCS（NimBLEScan 只有一根 private 回調指標、無 getter）。
 * ANCS 係唯一需要「交還」嘅消費者（發射器每輪起掃自己重設），所以刪咗 ANCS 之後
 * 唔再需要交還動作；LedLink 端嘅 `ledReleaseScanCb()` 一併消失。
 */

#endif  // ENABLE_LED_LINK
