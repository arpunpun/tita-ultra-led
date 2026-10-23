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
// - E1 03：**現行色彩主路**。逐段 HSV，`E1 03 00 n 00 00 n [A1 h s v]×n`；
//   20 段＝96 B＝整條 140 粒。2026-10-24 上板目視收口（`~LED=segv=20,60,100,100`
//   ⇒ 全條綠）。效果色、恆亮底色、左右分區全部走呢條。
// - 3B 23/3B 24：開燈/熄燈
// - 3B A1：靜態 HSV 色。掛喺設備上**像素零反應**（紅／白／三格判詞全部「完全冇反應」）
//   ⇒ 只留作 `~LED=hsv=` 對照探針，唔准再當色彩主路。
//   ⚠ 官方 APK 反編譯（2026-10-19）喺 Java 層搵唔到 `E1 03` 色命令（色全部係 RGB：
//   0x74／0x51／0xA0，idx 由 1 數起），`0xE1` 只係 `3A E1 …` 配對子命令 ⇒ 呢條形頭係
//   我方自建，但**已經過實機目視**（見上），文書面要同時講明「非官方」同「已證」。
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
// 2026-10-24：64 → 87。E1 03 每段 4 B（`A1 h s v`），要一幀鋪滿 20 段（7 + 20×4 = 87）。
//   實測從 Mac 直送 96 B 幀（n=20）設備收貨兼**全條 140 粒目視全紅** ⇒ 容量唔再被
//   14 段（98 粒）截斷。MAX_FRAME 跟隨 = 7 + 1 + 87 + 1 = 96；環／lastFrame 各加 ~23 B。
constexpr size_t  MAX_PAYLOAD = 87;
constexpr size_t  MAX_FRAME = 7 + 1 + MAX_PAYLOAD + 1;  // envelope + marker + payload + ck = 96

// 具名探針嘅**單包**容量上限（全部由 MAX_PAYLOAD 推出，唔准寫死數字第二份真相）：
//   · 0x74：官方 builder 固定 20 格（1 + 20×3 = 61 B）⇒ 條帶 140 格只 coverage 20/140。
//   · 0xA0：每段 8 B ⇒ (87-3)/8 = 10 段（官方 builder 名義上限 7；容量放寬後探針可試 10）。
//   · E1 03：每段 **4 B**＝`[0xA1 hue sat val]`（A1 係段標記）⇒ (87-7)/4 = 20 段＝整條。
//     ⚠ 2026-10-24 目視收口（Mac 直送、固件同批 byte 對帳）：
//       · `[A1 00 64 64]×14` ⇒ 頭 70% 紅、尾舊色；
//       · `[A1 00 64 64]×20`（96 B）⇒ **全條 140 粒紅**。
//       · 舊 3 B/段流（`h s v` 週期）畀設備按 `[marker,h,s,v]` 讀 ⇒ 「黑白紅」三相輪替；
//         idx 擺頭／擺尾兩種猜法（`01 00 64 64` / `00 64 64 01`）都唔係呢個設備嘅形。
constexpr size_t  LED_RGB74_PIX   = 20;
constexpr uint8_t LED_A0_MAX_SEG  = (MAX_PAYLOAD - 3) / 8;
constexpr uint8_t LED_E103_MAX_SEG = (MAX_PAYLOAD - 7) / 4;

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

/** 0x74 官方形色（`74 + 20×[R,G,B]`，純 RGB）— 單包只覆蓋 20 格，唔等於全帶 */
size_t encodeRgb74Solid(uint8_t* buf, size_t cap, uint8_t seq,
                        uint8_t r, uint8_t g, uint8_t b);

/** 0xA0 官方逐段 RGB（`A0 00 n [00 idx R G B 00 00 FF]×n`，idx 由 1 數起；n≤7） */
size_t encodeA0Solid(uint8_t* buf, size_t cap, uint8_t seq, uint8_t n,
                     uint8_t r, uint8_t g, uint8_t b);

/** E1 03 自建逐段 HSV（4 B/段：`[0xA1 hue sat val]`，A1 係段標記；`E1 03 00 n 00 00 n` ＋ n 段）。
 *  2026-10-24 目視收口：14 段 ⇒ 頭 70% 紅；20 段／96 B ⇒ 全條 140 粒紅。
 *  n≤20 ＝ 整條（LED_E103_MAX_SEG）。 */
size_t encodeE103Hsv(uint8_t* buf, size_t cap, uint8_t seq, uint8_t n,
                     uint8_t hue, uint8_t sat, uint8_t val);

/** E1 03 分區色（固件色彩主路）：永遠一整幀 20 段（LED_E103_MAX_SEG）。
 *  zone=FULL ⇒ 全條同色；LEFT ⇒ 前 10 段亮、後 10 段黑；RIGHT ⇒ 反之。
 *  brightness 0..100 乘落每段 val（0 保持 0，非 0 至少 1）。 */
size_t encodeE103Zone(uint8_t* buf, size_t cap, uint8_t seq, uint8_t zone,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);

/** 3B 25（12 B payload，同 param-sweep 形）— 已證係電源翻轉，只准用作 `~LED=off` 嘅對照 */
size_t encode3B25(uint8_t* buf, size_t cap, uint8_t seq, uint8_t p);

/** 效果預設 → E1 03 分區色（BSM 用執行期嗰邊；其餘用 kPresets 自帶 zone） */
size_t encodeEffectPreset(uint8_t* buf, size_t cap, uint8_t seq, uint8_t effectId,
                          uint8_t zoneOverride = 0xFF,
                          const uint8_t* rgbOverride = nullptr,
                          uint16_t timingOverride = 0xFFFF,
                          uint8_t brightness = 100);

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
                       uint16_t timingOverride = 0xFFFF,
                       uint8_t brightness = 100);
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
