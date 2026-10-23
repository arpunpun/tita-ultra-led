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
// 關鍵命令：E1 03（逐段 HSV·20 段＝全條）、3B 23/24（開/關燈）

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
// hue: 0-180（＝色相度數 ÷ 2，見 LedLink.h::rgbToHsv 嗰五點枱架實據）
// sat/val/bri: 0-0x64
// ⚠ 呢條命令族本身仍未收口（設備會 ack、自報狀態跟住變，但喺**持續連線**下像素有冇跟
//   住變，用家判詞仲未落齊）⇒ 改色判詞一律用目視，唔准拿 ack／report 當「亮咗」。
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

// ------------------------------------------------------------------------------
// 具名探針編碼器（0x74／0xA0／E1 03／3B 25）
// 為咗加呢四條：`3B A1` 喺**持續連線**下像素零反應（紅／無彩白／文檔 combo 紅三格判詞都
// 「完全冇反應」），而 Mac 側逐條工具證唔到固件嗰邊嘅編碼器 ⇒ 只能把候選形色路放落
// 固件、經 `~LED` 逐格送。位形全部照 `tools/led_fx_console.py`（官方 APK 反編譯口徑），
// 信封一律用現行 `encodeFrame()`（v0 header，設備已證食呢種）。
// ------------------------------------------------------------------------------
// 0x74：`74 + 20×[R,G,B]`（Protocol/b.java:1308-1325 i0()）— 冇段數欄、冇地址。
// ⚠ 「全帶同色」只係 builder 嘅意圖：條幀構造上**只有 20 格**（140 格帶嘅 20/140），
//   判詞要睇實著幾長，唔准拿「亮咗一截」當全帶成功。payload 61 B ⇒ frame 70 B ≤ 73。
size_t encodeRgb74Solid(uint8_t* buf, size_t cap, uint8_t seq,
                        uint8_t r, uint8_t g, uint8_t b) {
    uint8_t payload[1 + LED_RGB74_PIX * 3];
    payload[0] = 0x74;
    for (size_t i = 0; i < LED_RGB74_PIX; i++) {
        payload[1 + i * 3 + 0] = r;
        payload[1 + i * 3 + 1] = g;
        payload[1 + i * 3 + 2] = b;
    }
    return encodeFrame(buf, cap, seq, payload, sizeof(payload));
}

// 0xA0：`A0 00 n [00 <idx> R G B 00 00 FF]×n`（Protocol/a.java:49-73；**idx 由 1 數起**）。
// 每段 8 B ⇒ 單包上限 n≤10（3 + 8n ≤ MAX_PAYLOAD；官方 builder 名義 7）；呢條只照官方形，唔准混入舊「idx 由 0」讀法。
size_t encodeA0Solid(uint8_t* buf, size_t cap, uint8_t seq, uint8_t n,
                     uint8_t r, uint8_t g, uint8_t b) {
    if (n == 0 || n > LED_A0_MAX_SEG) return 0;
    uint8_t payload[MAX_PAYLOAD];
    payload[0] = 0xA0; payload[1] = 0x00; payload[2] = n;
    size_t k = 3;
    for (uint8_t i = 0; i < n; i++) {
        payload[k++] = 0x00; payload[k++] = (uint8_t)(i + 1);
        payload[k++] = r;    payload[k++] = g;   payload[k++] = b;
        payload[k++] = 0x00; payload[k++] = 0x00; payload[k++] = 0xFF;
    }
    return encodeFrame(buf, cap, seq, payload, k);
}

// E1 03：`E1 03 00 n 00 00 n [A1 hue sat val]×n`。
// ⚠ 呢個形頭係**我哋自己嘅構造**（反編譯話官方 app 冇 `E1 03` 色命令：0xE1 只喺 0xE1 0F 頭出現）。
// ⚠ 每段係 **4 B**，第一粒 `0xA1` 係**段標記**（docs §4.2 嗰行形頭先至係啱嘅）：
//   設備按 `[marker, hue, sat, val]` 讀。2026-10-24 三輪目視收口（Mac 直送、同批 byte 對帳）：
//     · `[A1 00 64 64]×14` ⇒ 頭 70% 紅、尾段舊色；
//     · `[A1 00 64 64]×20`（96 B）⇒ **全條 140 粒紅**。
//   舊 3 B/段流（`h s v` 週期）落去會旋轉成 `(00,64,64)/(64,64,00)/(64,00,64)`
//   ⇒ 黑／白／紅三相輪替；idx 擺頭／擺尾兩種猜法都同 notify 對唔上。
// 4 B/段 ⇒ 單包上限 n≤20（整條 140 粒，MAX_PAYLOAD 87）。
size_t encodeE103Hsv(uint8_t* buf, size_t cap, uint8_t seq, uint8_t n,
                     uint8_t hue, uint8_t sat, uint8_t val) {
    if (n == 0 || n > LED_E103_MAX_SEG) return 0;
    uint8_t payload[MAX_PAYLOAD];
    payload[0] = 0xE1; payload[1] = 0x03; payload[2] = 0x00;
    payload[3] = n;   payload[4] = 0x00; payload[5] = 0x00; payload[6] = n;
    size_t k = 7;
    for (uint8_t i = 0; i < n; i++) {
        payload[k++] = 0xA1; payload[k++] = hue; payload[k++] = sat; payload[k++] = val;
    }
    return encodeFrame(buf, cap, seq, payload, k);
}

// E1 03 分區色：固件色彩主路（效果／恆亮底色／左右半條）。
// 永遠 20 段一整幀：0x74 只覆蓋 20 格、3B A1 零反應，得呢條證到「全條 140 粒」。
// 未亮嘅一半寫 `[A1 00 00 00]`（val=0 ⇒ 黑），唔好靠「唔送」當熄：舊色會留低。
size_t encodeE103Zone(uint8_t* buf, size_t cap, uint8_t seq, uint8_t zone,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t brightness) {
    const HsvColor hsv = rgbToHsv(r, g, b);
    const uint8_t bri = brightness > 100 ? 100 : brightness;
    uint8_t val = (uint8_t)((uint16_t)hsv.v * bri / 100u);
    if (hsv.v && val == 0) val = 1;         // 低亮度（≤1%）唔准變黑，否則同「熄」分唔開
    const uint8_t n = LED_E103_MAX_SEG;
    const uint8_t half = (uint8_t)(n / 2);
    const bool split = (zone == ZONE_LEFT || zone == ZONE_RIGHT);
    uint8_t payload[MAX_PAYLOAD];
    payload[0] = 0xE1; payload[1] = 0x03; payload[2] = 0x00;
    payload[3] = n;   payload[4] = 0x00; payload[5] = 0x00; payload[6] = n;
    size_t k = 7;
    for (uint8_t i = 0; i < n; i++) {
        const bool lit = !split || (zone == ZONE_LEFT ? i < half : i >= half);
        payload[k++] = 0xA1;
        payload[k++] = lit ? hsv.h : 0;
        payload[k++] = lit ? hsv.s : 0;
        payload[k++] = lit ? val   : 0;
    }
    return encodeFrame(buf, cap, seq, payload, k);
}

// 3B 25：`3B 25 <p> 00×9`（同 2026-10-12 `--param-sweep` 逐格嘅 Shape，p 掃 00..0f）。
// ⚠ 嗰輪已獨立證 `3B 25` ＝**電源翻轉**（每次令 report +4 喺 23/24 之間跳、參數無差異）
//   ⇒ 呢格嘅全部價值係「板上同 `~LED=off` 對照」：两者一樣 ⇒ effect mode 熄唔到手，
//   病根唔喺「控制器霸住動效」，唔准把「著咗熄咗」讀做動效已停。
size_t encode3B25(uint8_t* buf, size_t cap, uint8_t seq, uint8_t p) {
    uint8_t payload[12];
    payload[0] = 0x3B;
    payload[1] = 0x25;
    payload[2] = p;
    for (size_t i = 3; i < 12; i++) payload[i] = 0x00;
    return encodeFrame(buf, cap, seq, payload, 12);
}

// 效果預設 → E1 03 分區色。
// 邊個 zone 落幀：BSM（`sideOnly`）用執行期嗰邊（左／右）；其餘用 kPresets 自帶
//   （左右轉嘅預設就係 LEFT／RIGHT），FULL 效果唔准因為 UI 揀咗左右就只亮半條。
size_t encodeEffectPreset(uint8_t* buf, size_t cap, uint8_t seq, uint8_t effectId,
                          uint8_t zoneOverride, const uint8_t* rgbOverride,
                          uint16_t timingOverride, uint8_t brightness) {
    EffectSpec fx;
    if (!effectDefaults(effectId, &fx)) return 0;
    const PresetRow* p = findPreset(effectId);
    const bool side = (zoneOverride == ZONE_LEFT || zoneOverride == ZONE_RIGHT);
    if (p && p->sideOnly && !side) return 0;
    uint8_t r = fx.r, g = fx.g, b = fx.b;
    if (rgbOverride) { r = rgbOverride[0]; g = rgbOverride[1]; b = rgbOverride[2]; }
    // 分區取邊：sideOnly（BSM）用執行期嗰邊；其餘用 kPresets 自帶 zone（左右轉=LEFT/RIGHT）。
    const uint8_t zone = (p && p->sideOnly) ? zoneOverride : (p ? p->zone : ZONE_FULL);
    return encodeE103Zone(buf, cap, seq, zone, r, g, b, brightness);
}

}  // namespace led

// ==============================================================================
// ② BLE GATT Client（HUD → 燈帶）
// ==============================================================================
#ifdef ENABLE_LED_LINK

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <ctype.h>       // ~LED=<mac> 校驗：isxdigit／tolower
#include <stdlib.h>      // ~LED=hsv=… 解析：strtoul
#include <stdio.h>       // snprintf（notify hex dump）
#include <string.h>
#include "FlightLog.h"
#include "TeslaSerial.h"

#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

// Zengge IOTBT BLE UUID
// ⚠ 字面量只准有一份：本檔私有名 `LED_SVC_FFFF` 而家是 header 公開名嘅**別名**。
//   舊寫法兩邊各寫一次同一串 UUID ⇒ 邊日改咗其中一邊，「自己掃描嘅判據」同
//   「順風車帶返嚟嘅判據」就會靜靜分岔（同 §24 胎壓門檻兩份係一類缺陷）。
#define LED_SVC_FFFF  LED_LINK_SERVICE_UUID
#define LED_CHR_FF01  "0000FF01-0000-1000-8000-00805F9B34FB"  // write
#define LED_CHR_FF02  "0000FF02-0000-1000-8000-00805F9B34FB"  // notify

// 節流參數
// §180 掃描窗 10 s → **3 s**：`NimBLEScan` 係單例，燈帶霸住射頻嘅**長度**直接等于
//   車況鏈重連嘅最壞等待（實車「P→D 卡 20 秒」其中一條根：車況鏈喺燈帶窗入面
//   `start()` 回 EALREADY＝冇窗，但舊寫法照食 2 s 節拍 ⇒ 連輸幾輪）。
//   3 s 同車況鏈自己嗰個窗同量級 ⇒ 一家掃完下一家即刻接得上。
//   代價（老實登記）：燈帶自掃占空由 10/(10+20)=33% 降到 3/(3+20)=13%，发现變慢；
//   補返嚟嘅係**順風車**路（`ledLinkNoteAdvertised`：車況鏈每一輪扫描都會把命中嘅
//   燈帶轉交），所以「無車枱架」以外嘅場景唔會靠自掃先搵到燈帶。
static constexpr uint32_t LED_SCAN_ON_MS        = 3000;
static constexpr uint32_t LED_SCAN_OFF_MS       = 20000;
static constexpr uint32_t LED_CONNECT_THROTTLE  = 30000;
static constexpr uint32_t LED_BACKOFF_INIT_MS   = 5000;
static constexpr uint32_t LED_BACKOFF_MAX_MS    = 60000;
static constexpr uint32_t LED_PING_INTERVAL_MS  = 5000;
// 發送節拍下限＋重送上限（枱架 2026-10-19/20 兩手對起來定嘅值）
//   • `Write Command`（no-response）約**一半幀靜默唔著**；`Write Request` 51/51 全到
//     ⇒ 病根喺傳輸面，唔係控制器唔理 ⇒ 排環一律用 write-with-response。
//   • 設備喺持續 ~5.6–6.5 幀/秒 會**主動斷鏈** ⇒ 每幀最少隔 170 ms（≈5.9 幀/秒以內）。
//   • Mac 側逐條 ack 實測 ≈119 ms/幀 ⇒ 呢度 170 ms 係**下限**唔係目標，ack _round trip_
//     通常已經食住一大半。
static constexpr uint32_t LED_TX_MIN_GAP_MS     = 170;
static constexpr uint8_t  LED_TX_RETRY_MAX      = 3;
// 俾車機掃描讓路嘅**上限**（冇上限＝枱架無車時燈帶結構性永不發起掃描，見 ledScanYieldRequired）
static constexpr uint32_t LED_SCAN_YIELD_MAX_MS = 12000;
// §180「車況鏈而家要射頻」讓路嘅上限：比上面嗰條長得多，因為呢條閘成立嘅常態係
//   「泊緊車／發射器瞓咗」——真·行車優先係紅線，但唔准因此把燈帶永久鎖死
//   （通宵泊車 ⇒ 每 60 s 放行一窗，燈帶照舊 reconnect 得到）。
static constexpr uint32_t LED_CAR_PRIORITY_MAX_MS = 60000;
// 直連連續幾多先放低 RAM 入面嘅目標、返去等掃描結果（NVS 一律唔自動刪）
static constexpr uint8_t  LED_CONNECT_GIVEUP    = 4;
// `connect()` 等「射頻物理空檔」嘅上限（§186，枱架無車形態实证）。
static constexpr uint32_t LED_CONNECT_WAIT_MAX_MS = 20000;

enum LedState : uint8_t { LED_OFF = 0, LED_IDLE, LED_SCANNING, LED_CONNECTING,
                          LED_READY, LED_BACKOFF, LED_REST };

// 發送環（8 格 × 73 B）
static uint8_t  s_ring[8][led::MAX_FRAME + 1];
static volatile uint8_t s_ringHead = 0, s_ringTail = 0;
static uint32_t s_txCount = 0, s_txDropped = 0;
// 出線節拍／重送簿記（全由**同一支任務**叫 ⇒ 唔使鎖）：
//   s_nextTxMs＝下一幀最早時刻、s_txRetry＝tail 嗰幀已試送次數、
//   s_txAckMs／s_txAckMax＝write-with-response 實測阻塞耗時（呢度阻塞就係車況 RX 嘅塞點）。
static uint32_t s_nextTxMs = 0, s_txAckMs = 0, s_txAckMax = 0;
static uint32_t s_txRetried = 0;
static uint8_t  s_txRetry = 0;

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
static bool     s_seenOnAir = false;      // 本次開機有冇喺空氣中見過燈帶（區分「MAC 過期」vs「俾人搶連」）
static uint32_t s_yieldSinceMs = 0;       // 連續俾車機掃描閂喺 IDLE 嘅起點（0＝而家唔使讓）
// §180 車況鏈擁有權旗標（由 main.cpp 每拍餵 `TeslaSerial::carLinkWantsRadio()`）：
//   true ⇒ 射頻歸車況鏈，燈帶唔准起新窗、已開嘅窗即刻收、亦唔准食掉 30 s 連線節拍。
//   ⚠ 判據只准嚟自 TeslaSerial 嗰一份真相（§25⑦：第二份「好似射頻閒置」嘅條件就係分岔）。
static bool     s_carPriority = false;
static bool     s_forceScanOnce = false;  // `~LED=scan`：略過讓路閘一次（枱架取證用）
static uint8_t  s_connectFails = 0;
// §186 連線等有空檔嘅取證：`s_lastHandoverMs` 記「對上次向車鏈請求收窗」嘅時刻
//   （0＝未請求過；排程見 ledClientTick CONNECTING 嗰段 ⇒ 最快每 LED_CONNECT_WAIT_MAX_MS 一次，
//   唔准每拍 stop()）；`s_connectHandovers` 係累計數。
static uint32_t s_lastHandoverMs = 0;
static uint32_t s_connectHandovers = 0;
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

// 候選判據只有呢一份：名前綴＋FFFF 服務。自己掃描同「搭車機掃描嘅順風車」
//   （ledLinkNoteAdvertised）都要食同一個判據，唔准分岔做第二份。
static bool ledNameHit(const char* name) {
    static const char* kPrefixes[] = {"IOTBT", "TITA-LED", "LED-"};
    if (!name || !*name) return false;
    const size_t nlen = strlen(name);
    for (const char* p : kPrefixes) {
        const size_t plen = strlen(p);
        if (nlen >= plen && strncmp(name, p, plen) == 0) return true;
    }
    return false;
}

// 記低目標 → 下一拍直行「直連」分支（唔使自己起掃描）。
static void ledAdoptTarget(const char* name, const std::string& addrStr, int rssi) {
    s_targetAddr    = NimBLEAddress(addrStr);
    s_targetAddrStr = addrStr;
    s_addrFromScan  = true;
    s_seenOnAir     = true;
    s_found         = true;
    Serial.printf("[LED] 候選燈帶: %s (%s rssi=%d)\n",
                  (name && *name) ? name : "(noname)", s_targetAddrStr.c_str(), rssi);
}

class LedScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice* dev) override {
        if (s_found) return;
        const std::string name = dev->getName();
        // 燈帶廣播名稱前綴 IOTBT（實物 IOTBTCD0）
        bool hit = ledNameHit(name.c_str());
        // 或廣播內含 FFFF 服務 UUID
        if (!hit) hit = dev->isAdvertisingService(NimBLEUUID(LED_SVC_FFFF));
        if (!hit) return;
        ledAdoptTarget(name.c_str(), dev->getAddress().toString(), dev->getRSSI());
    }
};

static LedScanCallbacks s_ledScanCb;

// ---- FF02 通知回調（設備狀態回報）--------------------------------------------
// ⚠ 偏移一定要錨定，唔准寫死：FF02 俾我哋嘅係**成條 envelope**（前 8 byte 係
//   `00 xx 80 00 00 len-1 len marker`），docs §5 張表嘅 +0..+12 係**由設備標識
//   `01 00 AD` 開始數**。舊寫法 `data[9..11]` 直接當 payload 起點 ⇒ 印出嚟嘅
//   「hsv=」永遠係錯位元組（枱架取證會誤導成「燈帶冇跟命令變色」）。
//   同一份錨定邏輯 Mac 側已驗證（tools/led_strip_proto_ab.py parse_status）。
// ⚠ 索引全部照「同 seq／同 payload 長度」嘅成對樣本量出嚟（p[i] = data[a + i - 2]，
//   a＝`01 00 AD` 喺 envelope 入面嘅位置）：p[6] 電源 23/24、p[11..13] 色三元組、
//   p[17..18] 燈珠數 BE16（枱架條 180、用家條 140 ⇒ 兩個獨立來源同一對位）。
//   ⚠ 舊寫法把 p[14]（data[a+12]）當燈珠數印 ⇒ 嗰個 `led=` 從來唔係粒數。
//   ⚠ p[11..13] 嘅**順序**未收口（成對樣本指 (sat, val, hue) 兼滯後一條命令），
//   所以呢度只印 raw 三元組，唔准印成「hsv=」俾判詞面當已成語義。
// ⚠ report 係 **report-on-change**：冇 notify ≠ 命令冇實作（docs §5／§12）。
//   反過嚟都要講：report 有變只證明「設備收咗並記住咗」，**唔證明像素跟住變**。
static void ledNotifyCallback(NimBLERemoteCharacteristic* chr, uint8_t* data, size_t len, bool isNotify) {
    static const uint8_t kAnchor[3] = {0x01, 0x00, 0xAD};
    size_t a = 0;
    bool found = false;
    for (; a + 3 <= len; ++a) {
        if (data[a] == kAnchor[0] && data[a+1] == kAnchor[1] && data[a+2] == kAnchor[2]) { found = true; break; }
    }
    if (!found) {
        char hx[3 * 16 + 1] = {0};
        const size_t show = len < 16 ? len : 16;
        for (size_t i = 0; i < show; ++i) snprintf(hx + i * 3, 4, "%02x ", data[i]);
        Serial.printf("[LED] notify（未識格式 %zu B）: %s\n", len, hx);
        return;
    }
    if (a + 17 > len) { Serial.println("[LED] notify（錨定命中但太短）"); return; }
    const uint8_t power = data[a + 4];
    const unsigned nled = ((unsigned)data[a + 15] << 8) | data[a + 16];
    Serial.printf("[LED] notify: power=%s raw=%02x %02x %02x nled=%u\n",
                  power == 0x23 ? "on" : (power == 0x24 ? "off" : "?"),
                  data[a + 9], data[a + 10], data[a + 11], nled);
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
// 斷鏈 ⇒ 未送嘅幀全部作廢：重連之後補排一疊「舊狀態」會令燈帶展示幾格之前嘅色，
//   而新節拍每 170 ms 先出到一幀 ⇒ 8 格最坏 1.4 s 先排完，成段都係錯嘅判詞面。
static void ledRingFlush(const char* why) {
    uint8_t n = 0;
    while (s_ringTail != s_ringHead) {
        s_ring[s_ringTail][0] = 0;
        s_ringTail = (uint8_t)((s_ringTail + 1) % 8);
        n++;
    }
    s_txRetry = 0;
    if (n) {
        s_txDropped += n;
        Serial.printf("[LED] 未送 %u 格作廢（%s）drop=%u\n", (unsigned)n, why, (unsigned)s_txDropped);
    }
}


// ⚠ 為咩要 write-**with**-response（而唔係原本嗰個 `false`）：`writeValue(...,false)`
//   回 true 只代表「交俾咗協議棧」，構造上冇任何面證明控制器收到；枱架實測同一類幀
//   用 no-response 送約一半靜默唔著、用 write-with-response 51/51 全到。
//   舊寫法仲有一個更致命嘅組合：失敗都照推 `s_ringTail` ⇒ 幀永久 Lost，而判詞面
//   （`tx=`／`drop=`）睇落好似跑完咗 ⇒ 板上「送咗幀但燈帶黑」永遠分唔開邊一環冇到。
// ⚠ 成本要講清：`needResponse=true` 喺 NimBLE 1.x 係 `ulTaskNotifyTake(portMAX_DELAY)`
//   （NimBLERemoteCharacteristic.cpp 嗰條等待），靠 ATT 回包／斷鏈先醒。而呢度由
//   taskReadSerial（Core 1）叫 ⇒ 塞住嘅係車況 RX，所以**每 tick 最多排一幀**＋
//   LED_TX_MIN_GAP_MS 節拍下限，並把實測耗時落帳（超 HUD_RXSTALL_MS 自然由 main.cpp
//   嘅 [RXSTALL] 一齊捉到；`s_txAckMax` 俾 `~LED?` 直接睇到最坏幾長）。
//   射頻窗嘅「同任務」紀律（見 BleGalaxyRadar.cpp 檔頭）冇改：唔准另起一支任務去掃。
static void ledDrainRing() {
    if (s_writeChr == nullptr || !s_client || !s_client->isConnected()) return;
    if (s_ringTail == s_ringHead) return;              // 冇嘢送 ⇒ 一行都唔准阻塞
    const uint32_t now = millis();
    if ((int32_t)(now - s_nextTxMs) < 0) return;       // 節拍下限未到（唔准一次排晒）

    const uint8_t len = s_ring[s_ringTail][0];
    if (len == 0 || len > led::MAX_FRAME) {            // 環入面冇理由有呢個，守住越界
        s_txDropped++;
        s_ringTail = (uint8_t)((s_ringTail + 1) % 8);
        return;
    }

    const uint32_t t0 = now;
    const bool ok = s_writeChr->writeValue(&s_ring[s_ringTail][1], len, true);
    s_txAckMs = millis() - t0;
    if (s_txAckMs > s_txAckMax) s_txAckMax = s_txAckMs;
    s_nextTxMs = millis() + LED_TX_MIN_GAP_MS;

    if (ok) {
        s_txCount++;
        s_txRetry = 0;
        memcpy(s_lastFrame, &s_ring[s_ringTail][1], len);
        s_lastFrameLen = len;
        s_ring[s_ringTail][0] = 0;
        s_ringTail = (uint8_t)((s_ringTail + 1) % 8);
        return;
    }
    // 失敗：呢格**留喺 tail**，下一拍重送；食滿 LED_TX_RETRY_MAX 先肯認損（並落名講）
    if (++s_txRetry < LED_TX_RETRY_MAX) { s_txRetried++; return; }
    Serial.printf("[LED] 寫入連續失敗 %u 次 → 放棄呢格（%u B seq=%02x）drop=%u ackmax=%lu ms\n",
                  (unsigned)LED_TX_RETRY_MAX, len, s_ring[s_ringTail][1],
                  (unsigned)s_txDropped + 1u, (unsigned long)s_txAckMax);
    s_txRetried++;
    s_txDropped++;
    s_txRetry = 0;
    s_ring[s_ringTail][0] = 0;
    s_ringTail = (uint8_t)((s_ringTail + 1) % 8);
}

bool ledLinkSend(const uint8_t* frame, size_t len) {
    if (len == 0 || len > led::MAX_FRAME) return false;
    uint8_t next = (uint8_t)((s_ringHead + 1) % 8);
    if (next == s_ringTail) {
        // 環滿 ⇒ 丟**最旧**嗰格。燈效係**狀態**語義（最後一格先係而家應該亮嘅色），
        //   而新節拍每 170 ms 先出到一幀 ⇒ 一疊車況變化好快就會爆環；旧寫法丟新嘅，
        //   結果係「燈帶永遠展示幾格之前嘅狀態」，同用家目視判詞對唔落。
        //   ⚠ 清 tail 要連重送計數一齊清，唔准留低一半狀態（否則新格繼承舊格嘅 retry 數）。
        s_ring[s_ringTail][0] = 0;
        s_ringTail = (uint8_t)((s_ringTail + 1) % 8);
        s_txRetry = 0;
        s_txDropped++;
        next = (uint8_t)((s_ringHead + 1) % 8);
    }
    s_ring[s_ringHead][0] = (uint8_t)len;
    memcpy(&s_ring[s_ringHead][1], frame, len);
    s_ringHead = next;
    return true;
}

bool ledLinkPlayEffect(uint8_t effectId, uint8_t zoneOverride,
                       const uint8_t* rgbOverride, uint16_t timingOverride,
                       uint8_t brightness) {
    uint8_t buf[led::MAX_FRAME];
    const size_t n = led::encodeEffectPreset(buf, sizeof(buf), s_seq++, effectId,
                                             zoneOverride, rgbOverride, timingOverride,
                                             brightness);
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
// 呢條閘原本係**無限**讓路 ⇒ 结构性死鎖：枱架冇車（linked=0）時車機鏈每 2 s 重掃、
//   BleDiagnostics.state 恆 BLE_SCANNING，燈帶就永遠唔准發起掃描，串口連一行
//   `[LED]` 都出唔到（2026-10-12 枱架實測）。而家分三層：
//   ⓪§180 車況鏈**而家要射頻**（`carLinkWantsRadio()`：未連＋本開機收過 raw76＋封包已靜
//     ≥3 s）⇒ 讓，上限 `LED_CAR_PRIORITY_MAX_MS` 先放行一窗。呢層係本次新增，因為舊
//     閘只認「車機**策略**話自己忙」，而斷線後嘅 12 s 空窗（`isLinked` 都仲係 true）
//     喺舊閘眼中等價於「唔使讓」⇒ 燈帶正正喺車況鏈最要命嘅嗰十幾秒霸住射頻。
//   ①射頻**真的**俾人掃緊（isScanning）⇒ 硬讓（唔准搶同一粒 NimBLEScan 嘅 callback）；
//   ②只係車機**策略**喺掃描迴圈入面（射頻其實空閒）⇒ 讓，但最多讓 LED_SCAN_YIELD_MAX_MS，
//     逾時放行一個掃描窗，而且只准喺「車機本輪冇命中目標」時放行——
//     車機搵到緊 TITA ⇒ 讓路照守，唔准同車況鏈搶射頻（紅線：車況優先於燈帶）。
static bool ledScanYieldRequired() {
    NimBLEScan* scan = NimBLEDevice::getScan();
    if (scan && scan->isScanning()) {
        s_yieldSinceMs = 0;             // 射頻真俾人佔，唔計飢餓時長
        return true;
    }
    const BleDiagnostics d = g_TeslaSerial.getBleDiag();
    const bool policyBusy = (d.state == BLE_SCANNING || d.state == BLE_CONNECT_SCAN);
    if (!s_carPriority && !policyBusy) { s_yieldSinceMs = 0; return false; }
    const uint32_t now = millis();
    if (!s_yieldSinceMs) { s_yieldSinceMs = now; return true; }
    if (d.scanHit) { s_yieldSinceMs = now; return true; }   // 車機有目標要連 ⇒ 唔准放行
    // 兩層各自嘅飢餓上限（⓪ 長過②：行車優先係紅線，但唔准把燈帶永久鎖死）。
    const uint32_t cap = s_carPriority ? LED_CAR_PRIORITY_MAX_MS : LED_SCAN_YIELD_MAX_MS;
    if (now - s_yieldSinceMs >= cap) {
        s_yieldSinceMs = now;           // 每次放行重新計時：係「一窗一窗」唔係永久霸佔
        Serial.printf("[LED] %s逾 %lu ms 未讓完 → 放行燈帶掃描一窗\n",
                      s_carPriority ? "車鏈優先" : "車鏈空轉", (unsigned long)cap);
        return false;
    }
    return true;
}

// ---- 狀態機 -------------------------------------------------------------------
static void ledClientTick() {
    const uint32_t now = millis();
    ledDrainRing();

    switch (s_state) {
    case LED_IDLE:
        if (s_driveGate) {
            // 行車中唔發起連線
        } else if (!s_targetAddrStr.empty()) {
            ledSetState(LED_CONNECTING);
        } else if (s_forceScanOnce || !ledScanYieldRequired()) {
            s_forceScanOnce = false;    // 一次性：用家明確要求先至可以略過讓路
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
        // §180 抢占：車況鏈一有需要（未連＋封包已靜），燈帶**手上嗰個窗**即刻收。
        //   舊寫法只認 `s_driveGate`，而斷線瞬間 `isLinked` 仲係 true／檔位仲係 P ⇒
        //   燈帶會把成個窗掃完（舊 10 s），車況鏈就喺度等。
        if (s_driveGate || s_carPriority) {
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
        // 唔准喺「射頻而家真俾人掃緊」嗰一刻發起連線：`connect()` 同車機鏈嘅
        //   `scan->start()` 食同一粒 NimBLEScan 單例，搶輸嗰邊會拖慢車況鏈重連。
        //   ⚠ 呢度**唔食** `ledScanYieldRequired()`（佢第二層係「車機策略空轉」）：
        //   燈帶目標而家係搭車機掃描嘅順風車俾出嚟嘅，要等「策略唔忙」先至連，
        //   就係本批修之前嗰個死鎖嘅第二版。所以只閂「物理上掃緊」呢一條。
        //   ⚠ 閂住嘅時候**唔准更新節拍戳**：唔係「呢次嘗試用咗」係「而家未輪到」，
        //   否則每次射頻忙都食掉 30 s 節拍 ⇒ 忙得越密越連唔到（反向 throttling）。
        {
            NimBLEScan* scan = NimBLEDevice::getScan();
            if (scan && scan->isScanning()) {
                // §186 有界等：車鏈**冇聲明**（`s_carPriority`=0 ⇒ `carLinkWantsRadio()`
                //   行 `!s_hasEverLinked` 逃生口，或封包仍 fresh）卻仍然霸住射頻，係枱架
                //   冇車嘅常態：重連引擎一輪接一輪開 3 s 窗 ⇒ `isScanning()` 永真 ⇒ 上面
                //   嗰條 `break` 構造上永遠等唔到空檔（2026-10-12 死鎖嘅連線階段第二版：
                //   掃描側有 `LED_SCAN_YIELD_MAX_MS` 上限，連線側原本冇）。到上限就請求
                //   收窗一次、本集只准一次，然後照 `break` 交返畀下一拍（唔准喺呢一拍
                //   即連：`stop()` 返嚟未必即刻放控制器）。
                //   ⚠ 唔食 `s_carPriority`=1 呢邊：車鏈有聲明（搵到車、等緊 connect、
                //   封包已靜要重連）時照讓，行車中構造上唔會踩落去。
                //   ⚠ 排程用「距上次請求 ≥ 上限」而唔係「本集 CONNECTING 未請求過」：
                //     枱架實測（2026-10-23，新映像第一輪）證明一次唔夠——收窗嗰一刻
                //     `LED_CONNECT_THROTTLE`（30 s）仲未到期 ⇒ 嗰格窗口白白行空，車鏈 0.7 s
                //     後開返新窗；一集 CONNECTING 可以餓到永遠唔結。照時距排 ⇒ 每 20 s 一定有
                //     一格空檔，節拍一到就連得到（唔准為咗快而拆咗 30 s 節拍：connect 係 2.5 s
                //     阻塞呼叫，食住車況 RX 嗰條紅線照舊）。
                if (!s_carPriority
                    && now - s_stateMs >= LED_CONNECT_WAIT_MAX_MS
                    && now - s_lastHandoverMs >= LED_CONNECT_WAIT_MAX_MS) {
                    s_lastHandoverMs = now;
                    scan->stop();
                    s_connectHandovers++;
                    Serial.printf("[LED] 射頻空檔等咗 %lu ms（車鏈無聲明）→ 請求收窗 handover=%u\n",
                                  (unsigned long)(now - s_stateMs),
                                  (unsigned)s_connectHandovers);
                }
                break;
            }
        }
        // §180 車況鏈要射頻 ⇒ 呢度唔准發起 `connect(2500)`（阻塞 2.5 s 喺 taskReadSerial
        //   入面＝佇列唯一餵食點停擺，畫面凍喺舊幀）。⚠ 同樣**唔准食** 30 s 節拍戳：
        //   「而家未輪到」唔係「呢次用咗」（§25⑤），食咗就係越忙越連唔到。
        if (s_carPriority) break;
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
        //   本檔邊個任務叫就係邊個任務俾塞（§115 口徑：`ledLinkTick()` 由
        //   taskReadSerial 呼叫 ⇒ Core 1／pri 5，壓住車況 RX 同渲染任務），所以呢度一定要留實數，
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
            // NVS 嘅 MAC 當「提示」唔當「事實」：連唔著就放低直連捷徑、返去等掃描結果。
            //   ⚠ 但**唔准自動刪 NVS**：失敗原因唔係 MAC 過期——燈帶用 public 位址
            //   （2026-10-12 NimBLE 掃描實測 IOTBTCD0 = 08:65:f0:20:8c:d0，固定唔變）；
            //   真正原因係 BLE 點對點，Mac 同 ESP 邊個先連住就連唔到（舊版連輸 2 次
            //   就把啱嘅 MAC 刪走 ⇒ 間接令佢只能靠掃描返嚟，而掃描又俾讓路閘閂住）。
            //   清 NVS 而家係人手明確指令 `~LED=clear`，唔再係失敗自癒嘅副產品。
            if (++s_connectFails >= LED_CONNECT_GIVEUP) {
                s_connectFails = 0;
                // 放低嘅係 **RAM 入面嘅目標**，唔分佢嚟自 NVS 定掃描：兩邊都要放得走，
                //   否則本批修好嘅「掃描飢餓」會以第二種形式翻生——順風車 adopted 嘅
                //   MAC 一旦連唔著就永遠俾唔返機會（`s_targetAddrStr` 唔空 ⇒ IDLE 直行
                //   CONNECTING，掃描分支構造上永遠行唔到）。NVS 照留，刪只准人手 `~LED=clr`。
                s_targetAddrStr.clear();
                s_addrFromScan = false;
                s_found = false;
                Serial.printf("[LED] 直連連續 %u 次失敗 → 放低目標（NVS 保留，等掃描重新命中）%s\n",
                              (unsigned)LED_CONNECT_GIVEUP,
                              s_seenOnAir ? "／注意：本次開機見過燈帶廣播 ⇒ 好大機會係俾人搶連，唔係 MAC 錯"
                                          : "");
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
            ledRingFlush("鏈斷");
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

// §180 射頻擁有權（同 `ledLinkSetDriveGate` 分開兩格，語義唔同：
//   · drive gate＝「行緊車」⇒ 根本唔准燈帶做任何射頻動作；
//   · car priority＝「車況鏈而家要射頻」⇒ 唔准起新窗、已開窗即刻收、唔准食連線節拍，
//     但受 `LED_CAR_PRIORITY_MAX_MS` 上限約束（見 ledScanYieldRequired 注釋）。
//   兩格都只准喺 taskReadSerial 每拍餵，唔准喺其他任務改（避免同狀態機 Race）。）
void ledLinkSetCarRadioPriority(bool wanted) {
    const bool was = s_carPriority;
    s_carPriority = wanted;
    if (was && !wanted) Serial.println("[LED] 車鏈唔再需要射頻 → 燈帶恢復掃描/重連");
}

// ---- 搭車機掃描嘅順風車（枱架／無車時嘅唯一可行發現路）--------------------------
// 為咗唔使起第二個掃描：NimBLEScan 係**單例**，誰 start() 誰就佔住 callback＋interval/
//   window（HudRadar／NaviANCS／車機鏈全部自己每輪重設，習惯咗搶）。燈帶再起一輪掃描
//   （§180 起 3 s，舊 10 s）＝直接拖慢車況鏈重連。於是改由車機嗰邊將**每一條** scan result
//   轉交過嚟判一次：判據同一份（ledNameHit／FFFF 服務），命中就入直連隊。
void ledLinkNoteAdvertised(const char* name, const char* addr, int rssi,
                           bool advertisesLedService) {
    if (!addr || !*addr) return;
    if (!ledNameHit(name) && !advertisesLedService) return;
    s_seenOnAir = true;        // 見過燈帶廣播 ⇒ 連唔到嘅時候屬「俾人搶連」，唔係 MAC 錯
    if (s_state == LED_READY || s_found) return;
    if (s_targetAddrStr != addr) ledAdoptTarget(name, addr, rssi);
}

// ---- `~LED` 串口取證／控制 ------------------------------------------------------
static char ledLowerMac(const char* src, char* out, size_t cap) {
    size_t j = 0;
    for (const char* p = src; *p && j + 1 < cap; ++p) out[j++] = (char)tolower((unsigned char)*p);
    out[j] = '\0';
    return out[j];
}

static bool ledMacLooksValid(const char* s) {
    for (int i = 0; i < 17; ++i) {
        const char c = s[i];
        if (i % 3 == 2) { if (c != ':') return false; }
        else if (!isxdigit((unsigned char)c)) return false;
    }
    return s[17] == '\0';
}

// 十進制 CSV 小解析（唔准 malloc、唔准浮點；成條指令 31 字上限係串口嗰邊嘅硬閘）。
// ⚠ 起點必須係 `p`：第一格之前冇任何 delimiter，`e` 喺嗰一刻仲係 nullptr——
//   枱架 2026-10-24 就係踩呢格（`strtoul(NULL,…)` 直接把板 reset 一次，`~LED=rgb=` 連
//   echo 都印唔出，判詞會讀做「0x74 冇反應」）。空位（`,,`）會令 e==q ⇒ 判敗，唔准補 0。
static bool ledParseDec(const char* p, uint8_t cnt, unsigned long lo, unsigned long hi,
                        unsigned long* out) {
    if (!p || !*p) return false;
    char* e = nullptr;
    const char* q = p;
    for (uint8_t i = 0; i < cnt; ++i) {
        if (i) {
            if (*e != ',') return false;
            q = e + 1;
        }
        const unsigned long v = strtoul(q, &e, 10);
        if (e == q || v < lo || v > hi) return false;
        out[i] = v;
    }
    return *e == '\0';
}

// 探針結果行：四條探針共用**一粒**格式字面 ⇒ 取證帳目（`tools/hud_simulator.py` 閘 0h）
//   只認領一行，唔使每加一條探針就補一條正則。簿記要揈喺 `（ready=…）` 嗰舊（同
//   `~LED=hsv=` 同形 ⇒ 判詞面嘅 `LED_CMD_ECHO_RE` 先至食得到「入咗環但冇連線」）；
//   `note` 講嗰条形嘅**已知天花板**，唔准靠判詞讀者自己記得「0x74 得 20 格」。
static void ledPrintProbeSent(const char* tag, const char* args, size_t n, bool ok,
                              const char* note) {
    Serial.printf("[LED] cmd: ~LED=%s=%s → %s（ready=%d tx=%u drop=%u retry=%u ackmax=%lu ms）"
                  "·%u B 幀·%s\n",
                  tag, args, ok ? "已入環" : "入環失敗（幀無效）",
                  ledLinkIsReady() ? 1 : 0,
                  (unsigned)s_txCount, (unsigned)s_txDropped, (unsigned)s_txRetried,
                  (unsigned long)s_txAckMax, (unsigned)n, note);
}

static void ledPrintProbeUsage(const char* arg) {
    Serial.printf("[LED] cmd: 格式 ~LED=rgb=<r>,<g>,<b>｜seg=<1..%u>,<r>,<g>,<b>｜"
                  "segv=<1..%u>,<h>,<s>,<v>｜mode=off（r/g/b/h 0..255、s/v 0..100），"
                  "收到 '~LED=%s'\n",
                  (unsigned)led::LED_A0_MAX_SEG, (unsigned)led::LED_E103_MAX_SEG, arg);
}

void ledLinkDebugCommand(const char* arg) {
    // `~LED`／`~LED?`／`~LED=?` ⇒ 一行講清點解連唔到（成日係閘，唔係協議）
    if (!arg || !*arg || strcmp(arg, "?") == 0) {
        // ⚠ 呢行格式**唔准改**：`tools/hud_simulator.py` 嘅 `LED_SNAPSHOT_RE` 逐欄正則
        //   解析緊（錨 `$`，連 selfcheck 假快照），加欄／走欄都要跟住改。
        //   車況鏈擁有權（`carPri`）嘅取證喺 `[GEARLAG]`／`[RADIO]` 兩行，唔使喺度加欄。
        // 節拍簿記要一齊睇：`ring=` 未送幾多格、`gap=` 幾時輪到下一幀出線。
        //   只有 tx/drop 嘅話，「板唔郁」會俾人讀做「協議錯」，實情可能係閂喺節拍下限。
        // `ho=`＝§186 連線等空檔等滿上限、向車鏈請求收窗嘅累計（每集 CONNECTING 最多一次）。
        unsigned ring = 0;
        for (uint8_t i = s_ringTail; i != s_ringHead; i = (uint8_t)((i + 1) % 8)) ring++;
        const uint32_t now = millis();
        const long gap = (long)(s_nextTxMs - now);
        Serial.printf("[LED] st=%s(%lu ms) tgt=%s ready=%d sub=%d gate=%d "
                      "onAir=%d fromScan=%d fails=%u tx=%u drop=%u retried=%u "
                      "ack=%lu/%lu ms ring=%u gap=%ld ms yield=%lu ms ho=%u\n",
                      ledStateName(s_state), (unsigned long)(now - s_stateMs),
                      s_targetAddrStr.empty() ? "(未定)" : s_targetAddrStr.c_str(),
                      ledLinkIsReady() ? 1 : 0, s_notifySubscribed ? 1 : 0,
                      s_driveGate ? 1 : 0, s_seenOnAir ? 1 : 0, s_addrFromScan ? 1 : 0,
                      (unsigned)s_connectFails, (unsigned)s_txCount, (unsigned)s_txDropped,
                      (unsigned)s_txRetried, (unsigned long)s_txAckMs,
                      (unsigned long)s_txAckMax, ring, (long)(gap > 0 ? gap : 0),
                      s_yieldSinceMs ? (unsigned long)(now - s_yieldSinceMs) : 0UL,
                      (unsigned)s_connectHandovers);
        return;
    }
    if (strcmp(arg, "SCAN") == 0) {
        s_targetAddrStr.clear();
        s_addrFromScan = false;
        s_found = false;
        s_forceScanOnce = true;
        ledSetState(LED_IDLE);
        Serial.println("[LED] cmd: ~LED=scan → 下一次 IDLE 強制開一窗掃描（略過讓路閘一次）");
        return;
    }
    if (strcmp(arg, "CLR") == 0) {
        Preferences prefs;
        if (prefs.begin("ledlink", false)) { prefs.remove("mac"); prefs.end(); }
        s_targetAddrStr.clear();
        s_addrFromScan = false;
        ledSetState(LED_IDLE);
        Serial.println("[LED] cmd: ~LED=clr → 已刪 NVS MAC（人手明確指令先至刪）");
        return;
    }
    if (strcmp(arg, "ON") == 0 || strcmp(arg, "OFF") == 0) {
        // 用固件自己條推送路徑試開熄燈（唔靠 Mac 接管 ⇒ 同時證「連住＋寫得入」）
        uint8_t buf[led::MAX_FRAME];
        const size_t n = (arg[0] == 'O')
            ? led::encodePowerOn(buf, sizeof(buf), s_seq++, 0x32)
            : led::encodePowerOff(buf, sizeof(buf), s_seq++);
        const bool ok = n && ledLinkSend(buf, n);
        Serial.printf("[LED] cmd: ~LED=%s → %s（ready=%d tx=%u drop=%u retry=%u）\n", arg,
                      ok ? "已入環" : "入環失敗（幀無效）",
                      ledLinkIsReady() ? 1 : 0,
                      (unsigned)s_txCount, (unsigned)s_txDropped, (unsigned)s_txRetried);
        return;
    }
    // `~LED=hsv=<h>,<s>,<v>[,<bri>]`：用固件**自己條**推送路徑直接送一格靜態色。
    //   h 係**原始 hue 位元組**（＝色相度數 ÷ 2，枱架五點實證），唔係角度；
    //   s/v/bri 0..100，bri 唔填就用效果表嗰個 50%（0x32）。
    //   點解要呢條：之前只能靠 `~LED=on|off` 同車況映射間接出色 ⇒ 判「呢格色有冇落地」
    //   一定要改固件；而 Mac 逐格工具又唔能證固件嗰邊嘅編碼器（見 rgbToHsv 嗰段教訓）。
    if (strncmp(arg, "HSV=", 4) == 0) {
        const char* p = arg + 4;
        char* e = nullptr;
        const unsigned long h = strtoul(p, &e, 10);
        const bool c1 = (e && *e == ',');
        const unsigned long s = c1 ? strtoul(e + 1, &e, 10) : 0UL;
        const bool c2 = (e && *e == ',');
        const unsigned long v = c2 ? strtoul(e + 1, &e, 10) : 0UL;
        const bool c3 = (e && *e == ',');
        const unsigned long bri = c3 ? strtoul(e + 1, &e, 10) : 0x32UL;
        if (!c1 || !c2 || h > 0xFFUL || s > 100UL || v > 100UL || bri > 100UL || (e && *e)) {
            Serial.printf("[LED] cmd: 格式 ~LED=hsv=<0..255>,<0..100>,<0..100>[,<0..100>]，收到 '~LED=%s'\n", arg);
            return;
        }
        uint8_t buf[led::MAX_FRAME];
        const size_t n = led::encodeStaticHsv(buf, sizeof(buf), s_seq++, (uint8_t)h,
                                             (uint8_t)s, (uint8_t)v, (uint8_t)bri);
        const bool ok = n && ledLinkSend(buf, n);
        Serial.printf("[LED] cmd: ~LED=hsv=%lu,%lu,%lu,%lu → %s（ready=%d tx=%u drop=%u retry=%u ackmax=%lu ms）\n",
                      h, s, v, bri, ok ? "已入環" : "入環失敗（幀無效）",
                      ledLinkIsReady() ? 1 : 0,
                      (unsigned)s_txCount, (unsigned)s_txDropped, (unsigned)s_txRetried,
                      (unsigned long)s_txAckMax);
        return;
    }
    // ---- 具名形色探針（`3B A1` 喺板上出唔到色 ⇒ 官方形色路一律放落固件自己條推送路徑）----
    //   點解要四條：①`0x74`＝官方 builder 嘅純 RGB 形色（同 HSV 完全唔同路），②`0xA0`＝官方
    //   逐段 RGB（證「逐段地址有冇人識」），③`E1 03`＝我哋自己嗰個逐段 HSV 形（對照組），
    //   ④`3B 25`＝effect mode／電源翻轉。判詞一律目視，ack 唔算數。
    //   命令名分岔係因為 `seg`（RGB）同 `segv`（HSV）參數位置同形、無法靠欄數區分 ⇒
    //   寧可兩個具名，都係同一格批准範圍內（「~LED=seg=…（0xA0/E1 03 逐段）」）。
    if (strncmp(arg, "RGB=", 4) == 0) {
        unsigned long c[3];
        if (!ledParseDec(arg + 4, 3, 0UL, 255UL, c)) { ledPrintProbeUsage(arg); return; }
        uint8_t buf[led::MAX_FRAME];
        const size_t n = led::encodeRgb74Solid(buf, sizeof(buf), s_seq++,
                                              (uint8_t)c[0], (uint8_t)c[1], (uint8_t)c[2]);
        ledPrintProbeSent("rgb", arg + 4, n, n && ledLinkSend(buf, n),
                          "0x74·構造上只覆蓋 20/140 格");
        return;
    }
    if (strncmp(arg, "SEG=", 4) == 0) {
        unsigned long c[4];
        if (!ledParseDec(arg + 4, 4, 0UL, 255UL, c)
            || c[0] < 1UL || c[0] > (unsigned long)led::LED_A0_MAX_SEG) {
            ledPrintProbeUsage(arg);
            return;
        }
        uint8_t buf[led::MAX_FRAME];
        const size_t n = led::encodeA0Solid(buf, sizeof(buf), s_seq++, (uint8_t)c[0],
                                            (uint8_t)c[1], (uint8_t)c[2], (uint8_t)c[3]);
        ledPrintProbeSent("seg", arg + 4, n, n && ledLinkSend(buf, n),
                          "0xA0·idx 由 1 數起·官方形");
        return;
    }
    if (strncmp(arg, "SEGV=", 5) == 0) {
        // 固定 4 個參數：段數、h、s、v。每段出 `A1 h s v`（A1＝段標記，2026-10-24 目視收口）。
        unsigned long c[4];
        if (!ledParseDec(arg + 5, 4, 0UL, 255UL, c)
            || c[0] < 1UL || c[0] > (unsigned long)led::LED_E103_MAX_SEG
            || c[2] > 100UL || c[3] > 100UL) {
            ledPrintProbeUsage(arg);
            return;
        }
        uint8_t buf[led::MAX_FRAME];
        const size_t n = led::encodeE103Hsv(buf, sizeof(buf), s_seq++, (uint8_t)c[0],
                                            (uint8_t)c[1], (uint8_t)c[2], (uint8_t)c[3]);
        ledPrintProbeSent("segv", arg + 5, n, n && ledLinkSend(buf, n),
                          "E1 03·A1 段標記·n=20 即全條·官方 app 冇呢條");
        return;
    }
    if (strcmp(arg, "MODE=OFF") == 0) {
        // ⚠ 已獨立證 `3B 25` ＝電源翻轉 ⇒ 呢格只係「同 ~LED=off 對照」：两者一樣 ⇒
        //   effect mode 熄唔到手；唔准把「著咗又熄咗」讀做「動效已停、色路通咗」。
        uint8_t buf[led::MAX_FRAME];
        const size_t n = led::encode3B25(buf, sizeof(buf), s_seq++, 0x00);
        ledPrintProbeSent("mode", "off", n, n && ledLinkSend(buf, n),
                          "3B 25 p=00·已證係電源翻轉·要同 ~LED=off 對照");
        return;
    }
    char mac[20];
    ledLowerMac(arg, mac, sizeof(mac));
    if (!ledMacLooksValid(mac)) {
        Serial.printf("[LED] cmd: 格式 ~LED(=?|scan|clr|on|off|hsv=<h>,<s>,<v>[,<bri>]|rgb=<r>,<g>,<b>|seg=<n>,<r>,<g>,<b>|segv=<n>,<h>,<s>,<v>|mode=off|<xx:xx:xx:xx:xx:xx>)，收到 '~LED=%s'\n", arg);
        return;
    }
    s_targetAddrStr = mac;
    s_targetAddr = NimBLEAddress(s_targetAddrStr);
    s_addrFromScan = false;
    s_connectFails = 0;
    ledSetState(LED_IDLE);
    Serial.printf("[LED] cmd: ~LED=%s → 釘住目標直連（下次節拍即試，射頻空閒先至連得到）\n", mac);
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
        // 熄→著要有一次 3B 23 邊沿：3B 23 已證會令條帶著返（`~LED=on` 目視），
        //   淨係送色嘅話設備停喺 power=24，顏色寫入唔會自己亮。
        uint8_t buf[led::MAX_FRAME];
        const size_t n = led::encodePowerOn(buf, sizeof(buf), s_seq++, bri);
        if (n) ledLinkSend(buf, n);
        s_lastBriSent = 0xFF;
        s_lastFx = SENT_STOP;
    }
    s_lastStripOn = true;
    if (s_lastBriSent == 0xFF ||
        (bri > s_lastBriSent ? bri - s_lastBriSent : s_lastBriSent - bri) >= 8) {
        // 亮度變化時重發當前顏色（帶新亮度）
        // 亮度變化只需重發「恆亮底色」：效果色（轉向／BSM／警示）跟車速工況而唔跟
        //   螢幕光暗，亦要保留分區 ⇒ 唔准喺呢度用 FULL 蓋一次。
        if (s_lastFx == SENT_SOLID) {
            uint8_t buf[led::MAX_FRAME];
            size_t n = led::encodeE103Zone(buf, sizeof(buf), s_seq++, led::ZONE_FULL,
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
            size_t n = led::encodeE103Zone(buf, sizeof(buf), s_seq++, led::ZONE_FULL,
                                           ambientRgb[0], ambientRgb[1], ambientRgb[2], bri);
            if (n) ledLinkSend(buf, n);
        } else {
            // 效果唔食螢幕光暗（brightness 預設 100）：警示／轉向要最亮先睇得到。
            ledLinkPlayEffect(best.fx, best.zone, best.rgb);
        }
        s_lastFx = want; s_lastZone = best.zone;
        if (curRgb) { s_lastRgb[0] = curRgb[0]; s_lastRgb[1] = curRgb[1]; s_lastRgb[2] = curRgb[2]; }
    }
}

#endif  // ENABLE_LED_LINK
