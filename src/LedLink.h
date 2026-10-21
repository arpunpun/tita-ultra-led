#pragma once
// ==============================================================================
// LedLink — Zengge IOTBT 協議韌體端：幀編碼器 ＋ BLE GATT Client
// ==============================================================================
//
// 為什麼需要
// ----------
// HUD 要經藍牙連 LED 燈帶（IOTBTCD0），把車況燈光訊息推送過去。
// 本模組實作 Zengge IOTBT Segment 分支協議（0x0A 命令族）。
//
// 協議詳情
// --------
// 見 docs/ZENGGE_IOTBT_PROTOCOL.md
//
// 關鍵命令
// --------
// - 3B A1：靜態 HSV 色（繞過 effect mode，全條燈帶顯示同一顏色）
// - 3B 23/3B 24：開燈/熄燈
// - E1 03：Segment HSV（會被 effect mode 覆蓋，暫時唔用）
//   ⚠ 官方 APK 反編譯（2026-10-19）喺 Java 層搵唔到呢條色命令（色全部係 RGB：0x74／
//   0x51／0xA0，idx 由 1 數起），`0xE1` 只係 `3A E1 …` 配對子命令 ⇒ 「E1 03 HSV」係
//   我哋自己照未外部驗證嘅 doc 砌出嚟嘅形頭，引用時要講明未收口。
//
// 分層
// ----
// 1. **編碼器是純函式**：只依賴 <cstdint>/<cstddef>，喺 PC 上都可以直接編譯。
// 2. **BLE GATT Client 狀態機**在 `#ifdef ENABLE_LED_LINK` 之後（預設關閉）。
// 3. **FF02 訂閱**：必須先訂閱 FF02 notify，設備先會接受命令。
//
// ⚠ 動態效果（閃爍/呼吸/流水）暫時未實現，所有效果映射到靜態色。
//   日後可研究 E1 01 場景命令或軟件模擬。
// ==============================================================================

#include <cstdint>
#include <cstddef>
#include <cmath>

// ------------------------------------------------------------------------------
// Zengge 協議常數（幀格式：0x00 + seq + 0x80 + 0x00 + 0x00 + (len-1) + len +
// 0x0A + payload + checksum）
// ------------------------------------------------------------------------------
namespace led {

constexpr uint8_t MARKER = 0x0A;  // Segment/IOTBT 命令族標記
constexpr size_t  MAX_PAYLOAD = 64;
constexpr size_t  MAX_FRAME = 7 + 1 + MAX_PAYLOAD + 1;  // envelope + marker + payload + ck = 73

// 效果 ID（保留兼容原 TL$ 定義，信號映射層唔使改）
enum Effect : uint8_t {
    FX_OFF = 0,
    FX_TURN_LEFT = 1, FX_TURN_RIGHT = 2,
    FX_BSM_WARN = 3, FX_BSM_STRONG = 4,
    FX_WELCOME = 5, FX_CHARGE_FLOW = 6, FX_AEB = 7, FX_DOOR_OPEN = 8,
    FX_HARD_BRAKE = 9, FX_HAZARD = 10,
    FX_AP_WEAK = 11, FX_AP_STRONG = 12, FX_AP_EXIT = 13, FX_AP_CRUISE = 14,
    FX_OTA_PROGRESS = 15, FX_CRUISE_STEADY = 16,
};

// Zone（保留兼容，Zengge 協議唔分區，全條燈帶同一顏色）
enum Zone : uint8_t {
    ZONE_FULL = 0, ZONE_LEFT = 1, ZONE_RIGHT = 2,
    ZONE_CENTER = 3, ZONE_FRONT = 4, ZONE_REAR = 5,
};

// Mode（保留兼容，Zengge 協議暫時只支持靜態色）
enum Mode : uint8_t {
    MODE_SOLID = 0, MODE_FLASH = 1, MODE_DOUBLE_FLASH = 2, MODE_BREATHING = 3,
    MODE_FLOW = 4, MODE_RAINBOW_CYCLE = 5, MODE_SWEEP_TO_SIDES = 6,
    MODE_PULSE = 7, MODE_AURORA = 8,
};

// 顏色常量（RGB888）
namespace color {
constexpr uint8_t Red[3]        = {255, 0, 0};
constexpr uint8_t Orange[3]     = {255, 128, 0};
constexpr uint8_t OrangeRed[3]  = {255, 64, 0};
constexpr uint8_t Amber[3]      = {255, 191, 0};
constexpr uint8_t Yellow[3]     = {255, 255, 0};
constexpr uint8_t Green[3]      = {0, 255, 0};
constexpr uint8_t Blue[3]       = {0, 96, 255};
constexpr uint8_t White[3]      = {255, 255, 255};
constexpr uint8_t Off[3]        = {0, 0, 0};
}  // namespace color

// 充電流水三段色（≤8% 紅 | ≤20% 黃 | >20% 綠）
inline const uint8_t* chargeColor(int socPercent) {
    if (socPercent <= 8)  return color::Red;
    if (socPercent <= 20) return color::Yellow;
    return color::Green;
}

// ------------------------------------------------------------------------------
// RGB → HSV 轉換（Zengge 協議用 HSV：hue 0-180＝度數÷2, sat/val 0-0x64）
// ------------------------------------------------------------------------------
struct HsvColor {
    uint8_t h, s, v;
};

/** RGB888 → Zengge HSV（hue 0-180＝度數÷2, sat/val 0-0x64） */
inline HsvColor rgbToHsv(uint8_t r, uint8_t g, uint8_t b) {
    const float rf = r / 255.0f, gf = g / 255.0f, bf = b / 255.0f;
    const float maxc = rf > gf ? (rf > bf ? rf : bf) : (gf > bf ? gf : bf);
    const float minc = rf < gf ? (rf < bf ? rf : bf) : (gf < bf ? gf : bf);
    const float delta = maxc - minc;

    float h = 0.0f;
    if (delta > 0.001f) {
        if (maxc == rf) {
            h = 60.0f * fmodf((gf - bf) / delta, 6.0f);
        } else if (maxc == gf) {
            h = 60.0f * ((bf - rf) / delta + 2.0f);
        } else {
            h = 60.0f * ((rf - gf) / delta + 4.0f);
        }
        if (h < 0) h += 360.0f;
    }

    const float s = (maxc > 0.001f) ? (delta / maxc) : 0.0f;
    const float v = maxc;

    // 映射到 Zengge 範圍：hue 0-180（=度數÷2）, sat/val 0-0x64
    // Zengge hue 刻度係**一條直線：位元組 = 度數 ÷ 2**。枱架 2026-10-19 逐格目視
    //   五點全中：0x00⇒紅 0°／0x0A⇒橙 20°／0x3C⇒綠 120°／0x78⇒藍 240°／0xAA⇒桃紅 340°。
    // ⚠ 舊寫法立喺「藍 240° 要送 0xAA」呢個錯錨上做三段線性（120°..240° 拉去 60..170），
    //   故 h≥120° 全段送錯色（送藍出桃紅、送青光出錯色）；佢喺 h<120° 啱，淨係因為
    //   嗰段本來就係 h/2。分段係多餘，作廢（`hud_simulator --selfcheck` 有閘盯住
    //   返生嘅分段斜率，呢段註解唔算證據）。
    HsvColor out;
    out.h = static_cast<uint8_t>(h * 0.5f + 0.5f) & 0xFF;
    out.s = static_cast<uint8_t>(s * 100.0f);
    out.v = static_cast<uint8_t>(v * 100.0f);
    return out;
}

// ------------------------------------------------------------------------------
// 純編碼器（回傳寫入緩衝的位元組數；緩衝不足回 0）
// ------------------------------------------------------------------------------
struct EffectSpec {
    uint8_t id;
    uint8_t zone;
    uint8_t mode;
    uint8_t r, g, b;
    uint16_t timingMs;
};

/** 查表取效果預設；未知 id 回 false。 */
bool effectDefaults(uint8_t effectId, EffectSpec* out);

/** Zengge envelope：0x00 + seq + 0x80 + 0x00 + 0x00 + (len-1) + len + 0x0A + payload + ck */
size_t encodeFrame(uint8_t* buf, size_t cap, uint8_t seq,
                   const uint8_t* payload, size_t payloadLen);

/** 3B A1 靜態 HSV 色（繞過 effect mode） */
size_t encodeStaticHsv(uint8_t* buf, size_t cap, uint8_t seq,
                       uint8_t hue, uint8_t sat, uint8_t val, uint8_t brightness);

/** RGB → 3B A1 靜態色 */
size_t encodeSetColor(uint8_t* buf, size_t cap, uint8_t seq,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);

/** 3B 23 開燈 */
size_t encodePowerOn(uint8_t* buf, size_t cap, uint8_t seq, uint8_t brightness);

/** 3B 24 熄燈 */
size_t encodePowerOff(uint8_t* buf, size_t cap, uint8_t seq);

/** 效果預設 → 3B A1 靜態色（暫時所有效果都映射到靜態色） */
size_t encodeEffectPreset(uint8_t* buf, size_t cap, uint8_t seq, uint8_t effectId,
                          uint8_t zoneOverride = 0xFF,
                          const uint8_t* rgbOverride = nullptr,
                          uint16_t timingOverride = 0xFFFF);

enum Event : uint8_t {
    EV_POWER_ON = 1, EV_WELCOME = 2, EV_CHARGE_START = 3,
    EV_CHARGE_STOP = 4, EV_GEAR_D = 5, EV_PARK = 6,
};

}  // namespace led

#ifdef ENABLE_LED_LINK
#include "TeslaSerial.h"   // TeslaCarStatus（映射層入參）

// 燈帶廣播內嘅主命令服務 UUID（IOTBT／LEDnetWF 家族共用）。判「呢條係唔係燈帶」
//   嘅第二條據，由車機掃描嗰邊帶返嚟（見 ledLinkNoteAdvertised）。
constexpr const char* LED_LINK_SERVICE_UUID = "0000FFFF-0000-1000-8000-00805F9B34FB";

// ------------------------------------------------------------------------------
// BLE GATT Client（HUD → 燈帶）。預設關閉；-DENABLE_LED_LINK=1 開啟。
// 非阻塞：tick() 由 taskReadSerial（Core 1, 10 ms 週期）呼叫。
// ------------------------------------------------------------------------------
void ledLinkBegin();                 // 需在 NimBLEDevice::init() 之後（hudBleServerBegin 內）
void ledLinkTick();                  // 狀態機推進一步，不阻塞
/** 行車／倒車連線門。true ⇒ 唔准發起掃描／連線（阻塞呼叫會釘住遙測主鏈），
 *  只准「已連線 ⇒ 推送效果」。由 taskReadSerial 依車況每 10 ms 覆寫。 */
void ledLinkSetDriveGate(bool busy);
/** §180 射頻擁有權門。true＝`TeslaSerial::carLinkWantsRadio()` ⇒ 車況鏈而家要射頻：
 *  燈帶唔准起新掃描窗、已開嘅窗即刻收、亦唔准發起阻塞嘅 `connect()`（而且唔食
 *  30 s 節拍戳）。有 `LED_CAR_PRIORITY_MAX_MS` 上限，唔准把燈帶結構性餓死。
 *  由 taskReadSerial 每 10 ms 覆寫；判據只准嚟自 TeslaSerial，唔准第二份。 */
void ledLinkSetCarRadioPriority(bool wanted);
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

/** 搭車機掃描嘅順風車：由 TeslaSerial 每次 scan result 呼叫，唔使燈帶自己抢射頻。
 *  命中（名稱前綴／FFFF 服務）⇒ 記低目標，狀態機下一拍直行「直連」分支。 */
void ledLinkNoteAdvertised(const char* name, const char* addr, int rssi,
                           bool advertisesLedService);

/** `~LED…` 串口取證／控制入口（`?` 狀態dump｜`=<mac>` 釘住目標｜`=scan` 即刻掃
 *  ｜`=clr` 清 NVS｜`=on|off` 開熄燈｜`=hsv=<h>,<s>,<v>[,<bri>]` 直接推一條靜態色）。
 *  `arg` 係 `~LED` 之後嗰段（已由呼叫端大寫化）。 */
void ledLinkDebugCommand(const char* arg);

#endif  // ENABLE_LED_LINK
