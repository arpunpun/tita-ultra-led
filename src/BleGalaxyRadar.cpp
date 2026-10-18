// ============================================================================
//  BleGalaxyRadar.cpp — P 檔藍牙星系粒子流（定點、零 LVGL 物件、零 malloc、只讀射頻）
//  口徑與設計理由見 BleGalaxyRadar.h 檔頭；本檔只寫實現，唔重複辯護。
// ============================================================================
#include "BleGalaxyRadar.h"

#if HUD_BLEGALAXY

#include <string.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "Arduino.h"
#include "NimBLEAdvertisedDevice.h"
#include "NimBLEUUID.h"
#include "TeslaSerial.h"

// ----------------------------------------------------------------------------
// 0) 256 點正弦表（鐵律 1：渲染／物理迴圈內唔准 float／sinf()／cosf()）
//    index 0..255 ≡ 0°..360°，值域 −127..+127；餘弦＝同表進 64 格。
//    座標：x = C + (r·cos)>>7、y = C + (r·sin)>>7；r ≤ 226 ⇒ |偏移| ≤ 225 ✓
// ----------------------------------------------------------------------------
DRAM_ATTR static const int8_t SIN_LUT_256[256] = {
       0,   3,   6,   9,  12,  16,  19,  22,
      25,  28,  31,  34,  37,  40,  43,  46,
      49,  51,  54,  57,  60,  63,  65,  68,
      71,  73,  76,  78,  81,  83,  85,  88,
      90,  92,  94,  96,  98, 100, 102, 104,
     106, 107, 109, 111, 112, 113, 115, 116,
     117, 118, 120, 121, 122, 122, 123, 124,
     125, 125, 126, 126, 126, 127, 127, 127,
     127, 127, 127, 127, 126, 126, 126, 125,
     125, 124, 123, 122, 122, 121, 120, 118,
     117, 116, 115, 113, 112, 111, 109, 107,
     106, 104, 102, 100,  98,  96,  94,  92,
      90,  88,  85,  83,  81,  78,  76,  73,
      71,  68,  65,  63,  60,  57,  54,  51,
      49,  46,  43,  40,  37,  34,  31,  28,
      25,  22,  19,  16,  12,   9,   6,   3,
       0,  -3,  -6,  -9, -12, -16, -19, -22,
     -25, -28, -31, -34, -37, -40, -43, -46,
     -49, -51, -54, -57, -60, -63, -65, -68,
     -71, -73, -76, -78, -81, -83, -85, -88,
     -90, -92, -94, -96, -98,-100,-102,-104,
    -106,-107,-109,-111,-112,-113,-115,-116,
    -117,-118,-120,-121,-122,-122,-123,-124,
    -125,-125,-126,-126,-126,-127,-127,-127,
    -127,-127,-127,-127,-126,-126,-126,-125,
    -125,-124,-123,-122,-122,-121,-120,-118,
    -117,-116,-115,-113,-112,-111,-109,-107,
    -106,-104,-102,-100, -98, -96, -94, -92,
     -90, -88, -85, -83, -81, -78, -76, -73,
     -71, -68, -65, -63, -60, -57, -54, -51,
     -49, -46, -43, -40, -37, -34, -31, -28,
     -25, -22, -19, -16, -12,  -9,  -6,  -3
};
#define BG_SIN(a)   (SIN_LUT_256[(uint8_t)(a)])
#define BG_COS(a)   (SIN_LUT_256[(uint8_t)(((a) + 64) & 0xFF)])

// ----------------------------------------------------------------------------
// 1) 5 品牌 × 6 級實色表（鐵律 4：查表即色，冇混合、冇運行期砌色）
//    [0]＝核心最亮，[1..5]＝彗星拖尾由亮至暗（編譯期一次性焗死，來源：規格書 §1）
// ----------------------------------------------------------------------------
DRAM_ATTR static const uint16_t BG_LUT[BRAND_COUNT][BG_LEVELS] = {
    { 0x07FF, 0x04F3, 0x032C, 0x0208, 0x0145, 0x00C3 },  // APPLE  極亮冰晶電光青
    { 0xFD20, 0x9B20, 0x6200, 0x4160, 0x28E0, 0x1880 },  // XIAOMI 高亮活力琥珀橙
    { 0x07E8, 0x04E5, 0x0323, 0x0202, 0x0141, 0x00C1 },  // GOOGLE 高亮霓虹翠綠
    { 0xF81F, 0x9813, 0x600C, 0x4008, 0x2805, 0x1803 },  // OTHER  中高亮星光紫
    { 0x2965, 0x18E3, 0x1082, 0x0861, 0x0841, 0x0821 }   // UNKNOWN 暗灰藍星塵
};
// 脈衝衝擊波：血紅 6 級（波前最亮，向內兩圈回聲遞減）
DRAM_ATTR static const uint16_t BG_LUT_BURST[BG_LEVELS] = {
    0xF800, 0x9800, 0x6000, 0x4000, 0x2800, 0x1800
};
#define BG_COLOR_EXCITED  0xFFFF     // 脈衝掃過 ⇒ 閃白（實色，唔係混合）

// 品牌→繪製設定：拖尾格數（規格書：6/6/6/4/1）＋亮核尺寸
DRAM_ATTR static const uint8_t BG_TRAIL_LEN[BRAND_COUNT] = { 6, 6, 6, 4, 1 };
DRAM_ATTR static const uint8_t BG_CORE_MODE[BRAND_COUNT] = { 2, 2, 2, 1, 0 };
//   0＝1×1 微光、1＝2×2 亮核、2＝3×3 十字

// ----------------------------------------------------------------------------
// 2) 軌道桶角速度（開普勒 T ∝ R^1.5；桶中心半徑 70..212 px，週期 5.0..26.3 s）
//    單位＝θ 單位/秒（一整圈 65536）；dθ = ω·dt_ms/1000 ⇒ 最大乘積 13107·250 撞唔到 int32
// ----------------------------------------------------------------------------
DRAM_ATTR static const uint16_t BG_OMEGA[BG_OMEGA_BUCKETS] = {
    13107, 8959, 6615, 5141, 4143, 3431, 2902, 2496
};
#define BG_BUCKET_Q8  ((BG_R_DATA_MAX - BG_R_DATA_MIN) * 256 / BG_OMEGA_BUCKETS)   // 5184

// ----------------------------------------------------------------------------
// 3) 粒子池（DRAM 靜態；鐵律：零 malloc）
//    寫入權分層（雙核安全）：
//      · id/brand/rssi_q4/last_seen_ms ＋ 槽認領 ⇒ 只由 **Core 0**（射頻進料）寫
//      · theta/r_q8/level/trail*/excite/螢幕位 ＋ 槽回收 ⇒ 只由 **Core 1**（渲染）寫
//    跨核讀取一律 ≤32-bit 對齊欄位（ESP32-S3 單詞存取原子），最坏一幀陈旧 ⇒ 視覺上冇意義。
//    真正需要鎖嘅得「槽生命週期」兩處（Core 0 認領、Core 1 回收），臨界區長度有界：
//    最多 36 次 uint32 比較＋一段有界 memset，微秒級，內冇 print／冇阻塞呼叫。
//    ⚠ 槽身份只存 id（＝MAC 嘅 FNV-1a 32-bit 摘要）；唔存 MAC 字串 ⇒ 省 216 B DRAM，
//      取證要睺 MAC 就食 [BLEDBG] scan[] 嗰份（車況鏈已有，唔砌第二份）。
// ----------------------------------------------------------------------------
struct BleStarNode {
    // —— Core 0 ——
    uint32_t id;                 // FNV-1a(MAC)；0＝空槽
    uint8_t  brand;
    uint8_t  active_iphone;      // Apple 子類型 0x10/0x0C ⇒ 亮核immune淡出衰減
    int16_t  rssi_q4;            // dBm×16，Q4 一階低通（α=1/4，喺進料側算）
    uint32_t last_seen_ms;
    // —— Core 1 ——
    uint16_t theta;              // Q16 角（uint16 自然回繞＝一整圈，順時針＝递增）
    int32_t  r_q8;               // 顯示半徑 Q8 px（0＝未起手）
    uint8_t  level;              // 1..BG_LEVELS（0＝完全唔畫）
    uint16_t th[BG_TRAIL_N];     // 拖尾歷史：存「角＋半徑」而唔係屏幕位
    int16_t  tr[BG_TRAIL_N];     //   ⇒ 禁區/幾何一改就全域生效，且永遠唔會拖出跨屏垃圾線
    uint32_t next_sample_ms;
    uint32_t excite_until_ms;
    uint32_t fade_acc;
    int16_t  hx, hy;             // 本幀頭部屏幕位
    uint8_t  visible;
    // —— §153 self-erase 憑據：上幀**打算畫**嘅幾何（唔記「實際寫入咗邊粒」，因為
    //   閘 ② 彈走嘅位置留低都係無害 no-op——擦除只認「*px == 上幀呢個位嘅色」）——
    uint16_t pth[BG_TRAIL_N];    // 上幀拖尾角／半徑（照 th/tr 同一套坐標系）
    int16_t  ptr[BG_TRAIL_N];
    int16_t  phx, phy;           // 上幀亮核中心
    uint8_t  pbrand;             // 上幀品牌（色由 LUT 重算 ⇒ 唔使存色）
    uint8_t  plevel;             // 上幀淡入階（決定邊一 k 有嘗試畫）
    uint8_t  pexcite;            // 上幀亮核係咪激發白
    uint8_t  pdrawn;             // 有未結清嘅繪製痕跡（1＝要擦）
    uint32_t phid;               // 痕跡所屬 s_bg_frame_id（同幀多區 composite 唔准重擦）
};
static DRAM_ATTR BleStarNode s_node[BG_MAX_NODES];

static portMUX_TYPE s_bg_mux = portMUX_INITIALIZER_UNLOCKED;
static const BleGalaxyRadar::Port* s_port = nullptr;
static uint32_t s_last_now_ms = 0;
static uint32_t s_last_push_ms = 0;
// §153：推送帶唔再喺物理段累積（舊 s_rows_y* 只計「本幀可見」，漏咗要擦嗰啲，就係
//   §152 星場條碼堆積嘅根因形態）⇒ 改由 bg_active_band() 現計「待擦 ∪ 待畫」聯集。
static uint32_t s_bg_frame_id = 1;   // 每次 updateFrame 遞增；phid 用佢閘「同幀唔准重擦」
static uint32_t s_ingested = 0, s_evicted = 0, s_windows = 0, s_refused = 0;
static uint32_t s_last_window_ms = 0;
static uint32_t s_last_burst_ms = 0;
static uint8_t  s_window_enabled = 1;
static uint8_t  s_gear_p = 0;
volatile uint8_t BleGalaxyRadar::s_burst_request = 0;

// 脈衝環狀態（Core 1 獨佔）
static int32_t  s_burst_r_q8 = 0;
static uint8_t  s_burst_on = 0;
// §153 脈衝環 self-erase 憑據：上幀畫咗邊個半徑嘅三圈（同節點一樣「意圖＋幀號」）
static int32_t  s_pb_r_q8 = 0;
static uint8_t  s_pb_drawn = 0;
static uint32_t s_pb_phid = 0;

// ----------------------------------------------------------------------------
// 工具（全整數、全無分支炸裂）
// ----------------------------------------------------------------------------
static inline int bg_clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// 32-bit FNV-1a over the 6 address bytes（規格書 §2）
static inline uint32_t bg_fnv1a(const uint8_t* b) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) { h ^= b[i]; h *= 16777619u; }
    return h ? h : 1u;               // 0 保留作空槽哨兵
}

// 環帶判定（鐵律：平方比較，唔開根號）
static inline bool bg_in_band(int x, int y) {
    const int dx = x - BG_C, dy = y - BG_C;
    const int32_t r2 = dx * dx + dy * dy;
    return (r2 >= BG_R_IN2) && (r2 <= BG_R_OUT2);
}

// 極速極座標→屏幕位（查表＋移位；r_q8 係 Q8 px）
static inline void bg_polar(int32_t r_q8, uint16_t th, int* x, int* y) {
    const int32_t r = r_q8 >> 8;
    *x = BG_C + (int32_t)((int32_t)BG_COS(th) * r >> 7);
    *y = BG_C + (int32_t)((int32_t)BG_SIN(th) * r >> 7);
}

// 判品牌——全倉唯一一份（公司 ID／子類型／三條服務全部由呼叫端打包成純資料）
static uint8_t bgClassify(const BleGalaxyAdv& a, uint8_t* active_iphone) {
    *active_iphone = 0;
    if (a.has_company) {
        if (a.company_id == 0x004C) {                 // Apple
            if (a.apple_subtype == 0x10 || a.apple_subtype == 0x0C) *active_iphone = 1;
            return BRAND_APPLE;
        }
        if (a.company_id == 0x038F) return BRAND_XIAOMI;
        if (a.company_id == 0x00E0) return BRAND_GOOGLE;
        if (a.company_id == 0x0075 || a.company_id == 0x027D) return BRAND_OTHER_PHONE;
    }
    if (a.svc_miot)                return BRAND_XIAOMI;               // 0xFE95
    if (a.svc_fastpair || a.svc_nearby) return BRAND_GOOGLE;          // 0xFE2C / 0xFEF3
    return BRAND_UNKNOWN;
}

// "AA:BB:CC:DD:EE:FF" → 6 bytes（NimBLE toString 恆大寫，但解析對大細階都一樣 ⇒
//   hash 唔會因為字串表示變化而換槽）
static uint8_t bg_nibble(char c) {
    if (c >= '0' && c <= '9') return (uint8_t)(c - '0');
    if (c >= 'A' && c <= 'F') return (uint8_t)(c - 'A' + 10);
    if (c >= 'a' && c <= 'f') return (uint8_t)(c - 'a' + 10);
    return 0xFF;
}
static void bg_parse_mac(const char* s, uint8_t out[6]) {
    memset(out, 0, 6);
    if (!s) return;
    int i = 0, byte = 0;
    while (s[i] && byte < 6) {
        const uint8_t hi = bg_nibble(s[i]);
        if (hi == 0xFF) { i++; continue; }
        const uint8_t lo = bg_nibble(s[i + 1]);
        if (lo == 0xFF) { i++; continue; }
        out[byte++] = (uint8_t)((hi << 4) | lo);
        i += 2;
        if (s[i] == ':') i++;
    }
}

// ----------------------------------------------------------------------------
// 4) init / attach
// ----------------------------------------------------------------------------
void BleGalaxyRadar::init() {
    memset((void*)s_node, 0, sizeof(s_node));
    s_last_now_ms = 0; s_last_push_ms = 0;
    s_bg_frame_id = 1;                    // §153：池靜態零初始化 ⇒ pdrawn 全 0，起錨安全
    s_ingested = 0; s_evicted = 0; s_windows = 0; s_refused = 0;
    s_last_window_ms = 0; s_last_burst_ms = 0;
    s_burst_r_q8 = 0; s_burst_on = 0;
    s_pb_r_q8 = 0; s_pb_drawn = 0; s_pb_phid = 0;   // §153
    s_burst_request = 0;
    s_gear_p = 0;
}

void BleGalaxyRadar::attach(const Port* p) { s_port = p; }

// ----------------------------------------------------------------------------
// 5) 射頻→純資料打包（全檔唯一接觸 NimBLE 類型嘅地方；判「自己人」食呼叫端已算過嘅
//    兩條判據 ⇒ 本模組冇第三份名稱比對，呢度就係 §25⑦ 講嘅歸一）
// ----------------------------------------------------------------------------
void BleGalaxyRadar::fillAndNote(NimBLEAdvertisedDevice* dev,
                                 uint8_t own_car_link, uint8_t own_led) {
    if (!dev) return;
    BleGalaxyAdv a;
    memset((void*)&a, 0, sizeof(a));
    a.rssi = (int16_t)dev->getRSSI();
    // ⚠ 唔拷名稱：本模組用唔著 name（「自己人」判定已由呼叫端用現成判據做咗），
    //   每條广播少一次 std::string 拷贝 ⇒ host task 嘅堆壓力低啲。

    uint8_t mac_b[6];
    bg_parse_mac(dev->getAddress().toString().c_str(), mac_b);
    memcpy(a.mac_b, mac_b, 6);

    if (dev->haveManufacturerData()) {
        const std::string md = dev->getManufacturerData();
        const size_t n = md.size();
        if (n >= 2) {
            a.has_company = 1;
            // 頭 2 Bytes = Company ID，Little-Endian
            a.company_id = (uint16_t)((uint8_t)(unsigned char)md[0] |
                                      ((uint8_t)(unsigned char)md[1] << 8));
            if (n >= 3) a.apple_subtype = (uint8_t)(unsigned char)md[2];
        }
    }
    a.svc_miot     = dev->isAdvertisingService(NimBLEUUID((uint16_t)0xFE95)) ? 1 : 0;
    a.svc_fastpair = dev->isAdvertisingService(NimBLEUUID((uint16_t)0xFE2C)) ? 1 : 0;
    a.svc_nearby   = dev->isAdvertisingService(NimBLEUUID((uint16_t)0xFEF3)) ? 1 : 0;
    a.own_car_link = own_car_link;
    a.own_led      = own_led;
    noteAdvertised(a);
}

// ----------------------------------------------------------------------------
// 6) 進料（Core 0，NimBLE host task）：槽認領＋Q4 RSSI 一階低通＋TTL 心跳
// ----------------------------------------------------------------------------
void BleGalaxyRadar::noteAdvertised(const BleGalaxyAdv& adv) {
    s_ingested++;
    if (adv.own_car_link || adv.own_led) return;      // 自己嘅發射器／燈帶唔當星系粒子
    if (adv.rssi == 0) return;                        // 冇 RSSI ⇒ 無半徑可言

    uint8_t active_iphone = 0;
    const uint8_t brand = bgClassify(adv, &active_iphone);
    const uint32_t id = bg_fnv1a(adv.mac_b);
    const uint32_t now = millis();
    const int16_t rssi_q4_new = BG_RSSI_Q4(bg_clampi((int)adv.rssi,
                                                     BG_RSSI_FLOOR, BG_RSSI_CEIL));

    portENTER_CRITICAL(&s_bg_mux);
    int idx = -1, free_idx = -1, worst_idx = -1;
    uint32_t worst_seen = 0xFFFFFFFFu;
    // 池滿時只准淘汰「陌生星塵之中最舊」嘅槽（規格書 §2：同一部機一定要更新同一個槽，
    //   唔准每次掃描重新隨機角度 ⇒ 踢走咗 Apple 粒子先至係真係會閃）
    for (int i = 0; i < BG_MAX_NODES; i++) {
        if (s_node[i].id == 0) { if (free_idx < 0) free_idx = i; continue; }
        if (s_node[i].id == id) { idx = i; break; }
        if (s_node[i].brand == BRAND_UNKNOWN && s_node[i].last_seen_ms < worst_seen) {
            worst_seen = s_node[i].last_seen_ms; worst_idx = i;
        }
    }
    if (idx < 0 && worst_idx < 0 && free_idx < 0) {
        // 冇空槽、又冇陌生槽 ⇒ 退回全局最舊（先至保證新設備永遠入得到池）
        for (int i = 0; i < BG_MAX_NODES; i++) {
            if (s_node[i].last_seen_ms < worst_seen) {
                worst_seen = s_node[i].last_seen_ms; worst_idx = i;
            }
        }
    }
    if (idx < 0) idx = (free_idx >= 0) ? free_idx : worst_idx;
    if (idx < 0) { portEXIT_CRITICAL(&s_bg_mux); return; }

    if (s_node[idx].id != id) {
        if (free_idx < 0) s_evicted++;                // 真係踢走咗一個活節點先計數
        memset((void*)&s_node[idx], 0, sizeof(BleStarNode));
        s_node[idx].id    = id;                       // 新世：身份＋品牌重置
        s_node[idx].brand = brand;
        s_node[idx].rssi_q4 = rssi_q4_new;            // 首樣本唔滤（唔造假歷史）
        // 規格書 §2：初始角 = mac_hash & 0xFFFF ⇒ 同一部機永遠同一相位，分佈均勻
        s_node[idx].theta = (uint16_t)(id & 0xFFFFu);
        s_node[idx].next_sample_ms = now;
    } else {
        s_node[idx].brand = brand;
        // 一階低通 α=1/4（Q4 定點；算術移位對負數向下取整——EMA 單調，唔影響收斂）
        s_node[idx].rssi_q4 = (int16_t)(s_node[idx].rssi_q4 +
                                        ((rssi_q4_new - s_node[idx].rssi_q4) >> 2));
    }
    s_node[idx].active_iphone = active_iphone;
    s_node[idx].last_seen_ms  = now;                  // 復活：TTL 由呢一刻重新起手
    portEXIT_CRITICAL(&s_bg_mux);
}

// ----------------------------------------------------------------------------
// 7) 每幀物理（Core 1）：只推幾何，唔碰 framebuffer
// ----------------------------------------------------------------------------
static void bg_step_node(BleStarNode& nd, uint32_t dt, uint32_t now, int p_on) {
    const int expired = ((uint32_t)(now - nd.last_seen_ms) > BG_TTL_MS) ? 1 : 0;

    // —— 淡入／淡出（唔准 alpha 混合 ⇒ 用 LUT 上限逐級收；時間累計，唔靠幀數）——
    const int steps_per_s = (expired || !p_on) ? BG_TTL_FADE_PER_S : BG_FADE_STEP_PER_S;
    const uint32_t step_ms = 1000u / (uint32_t)steps_per_s;
    nd.fade_acc += dt;
    while (nd.fade_acc >= step_ms) {
        nd.fade_acc -= step_ms;
        if (expired || !p_on) { if (nd.level > 0) nd.level--; }
        else if (nd.level < BG_LEVELS) nd.level++;
    }

    // —— 顯示半徑：RSSI(Q4) → 目標半徑(Q8 px) → 每幀 EMA 逼近 ——
    //   R_target = 60 + (−rssi − 35)·(222−60)/60（規格書 §2：−35 dBm ⇒ 60 px、−95 ⇒ 222 px）
    int32_t nrm_q4 = -(int32_t)nd.rssi_q4 - BG_RSSI_ZERO_Q4;
    if (nrm_q4 < 0) nrm_q4 = 0;
    if (nrm_q4 > BG_RSSI_SPAN_Q4) nrm_q4 = BG_RSSI_SPAN_Q4;
    const int32_t rt_q8 = (int32_t)BG_R_DATA_MIN * 256 +
                          (nrm_q4 * BG_R_SPAN_Q8) / BG_RSSI_SPAN_Q4;
    if (nd.r_q8 == 0) nd.r_q8 = rt_q8;                // 初值：唔准由圓心向外炸出
    const int32_t a_r = (256 * (int32_t)dt) / ((int32_t)dt + (int32_t)BG_R_TAU_MS);
    nd.r_q8 += ((rt_q8 - nd.r_q8) * a_r) >> 8;

    // —— 開普勒角速度：桶由當前半徑決定（越內越快；y 軸向下 ⇒ θ 递增＝順時針）——
    int bucket = (int)((nd.r_q8 - (int32_t)BG_R_DATA_MIN * 256) / BG_BUCKET_Q8);
    bucket = bg_clampi(bucket, 0, BG_OMEGA_BUCKETS - 1);
    nd.theta = (uint16_t)((uint32_t)nd.theta +
                          ((uint32_t)BG_OMEGA[bucket] * dt) / BG_OMEGA_DIV);

    // —— 拖尾取樣（每 BG_TRAIL_TICK_MS 一格；存角＋半徑，唔存屏幕位）——
    if (nd.next_sample_ms == 0 || (uint32_t)(now - nd.next_sample_ms) >= BG_TRAIL_TICK_MS) {
        for (int k = BG_TRAIL_N - 1; k > 0; k--) { nd.th[k] = nd.th[k - 1]; nd.tr[k] = nd.tr[k - 1]; }
        nd.th[0] = nd.theta;
        nd.tr[0] = (int16_t)(nd.r_q8 >> 8);
        nd.next_sample_ms = now;
    }

    // —— 脈衝掃過 ⇒ 短暫閃白 ——
    if (s_burst_on) {
        const int dr = (int)((nd.r_q8 - s_burst_r_q8) >> 8);
        if (dr > -BG_BURST_EXCITE_PX && dr < BG_BURST_EXCITE_PX) {
            nd.excite_until_ms = now + BG_EXCITE_HOLD_MS;
        }
    }

    // —— 頭部屏幕位（推送帶聯集喺 §153 由 bg_active_band() 現計「待擦 ∪ 待畫」，
    //    唔再喺呢度積 y——level==0 嗰陣都要擦得）——
    int hx, hy;
    bg_polar(nd.r_q8, nd.theta, &hx, &hy);
    nd.hx = (int16_t)hx; nd.hy = (int16_t)hy;
    nd.visible = (nd.level > 0 && bg_in_band(hx, hy)) ? 1 : 0;
}

void BleGalaxyRadar::updateFrame(uint8_t gear, uint32_t now_ms) {
    uint32_t dt = (s_last_now_ms == 0) ? 16u : (uint32_t)(now_ms - s_last_now_ms);
    s_last_now_ms = now_ms;
    dt = (uint32_t)bg_clampi((int)dt, 8, 250);        // 幀距鉗位（同 §106 環／CS 口徑）

    s_gear_p = (gear == 'P') ? 1 : 0;

    // —— 脈衝環排程（純視覺；5 秒自動一次，或 ~BLE=burst 插隊）——
    if (s_gear_p) {
        const bool due = (s_last_burst_ms != 0) &&
                         ((uint32_t)(now_ms - s_last_burst_ms) >= BG_BURST_PERIOD_MS);
        if (s_burst_request || due) {
            s_burst_request = 0;
            s_last_burst_ms = now_ms;
            s_burst_r_q8 = (int32_t)BG_R_DATA_MIN * 256;
            s_burst_on = 1;
        } else if (s_last_burst_ms == 0) {
            s_last_burst_ms = now_ms;                 // 首次入 P：5 秒計時由呢一刻起手
        }
    } else {
        s_burst_on = 0;
        s_burst_request = 0;
        s_last_burst_ms = 0;                          // 離開 P ⇒ 計時歸零（返 P 重新起手）
    }
    if (s_burst_on) {
        // 「每幀 +6 px」@60 fps 嘅**幀率無關**寫法：+360 px/s（§143 #6 口徑）
        s_burst_r_q8 += ((int32_t)BG_BURST_SPEED_PX_S * (int32_t)dt * 256) / 1000;
        if ((s_burst_r_q8 >> 8) > BG_R_BURST_END) { s_burst_on = 0; s_burst_r_q8 = 0; }
    }

    s_bg_frame_id++;                              // §153：幀號（self-erase 判「同幀唔准重擦」）

    for (int i = 0; i < BG_MAX_NODES; i++) {
        if (s_node[i].id == 0) continue;
        const int expired = ((uint32_t)(now_ms - s_node[i].last_seen_ms) > BG_TTL_MS) ? 1 : 0;
        if (s_node[i].level == 0 && expired) {
            // 回收槽（同 Core 0 認領用同一把鎖）——唔准留「殭屍槽」，否則池會被
            //   死粒子填滿，新設備就永遠入唔到 (evict 遞增＝呢條嘅證據)。
            // ⚠ §153：level 已經係 0 ⇒ 上幀痕跡必然已由 present()／composite() 擦清
            //   （pdrawn 未結清就唔准早退，見 bg_active_band 同 bg_paint_slice）。
            portENTER_CRITICAL(&s_bg_mux);
            if (s_node[i].id != 0 &&
                (uint32_t)(now_ms - s_node[i].last_seen_ms) > BG_TTL_MS &&
                s_node[i].level == 0) {
                s_node[i].id = 0;
            }
            portEXIT_CRITICAL(&s_bg_mux);
            continue;
        }
        if (s_node[i].level == 0 && !s_gear_p) continue;   // 完全退場：唔算物理（省電）
        bg_step_node(s_node[i], dt, now_ms, s_gear_p);
    }
}

// ----------------------------------------------------------------------------
// 8) 光柵化：亮核（十字／2×2／1×1）＋彗星拖尾＋脈衝環，逐像素雙閘
//    （① 環帶 ② 黑像素先寫／§153 self-erase）。slice：行距恆 466，buf[0] 對應絕對行 y_base。
//
//  §153 self-erase（照 CyberStarfield §152 同一套口徑，唔另發第二套規則）：
//    `s_panelShadow`／整屏 draw buffer 係**持久鏡像**，LVGL 只重繪髒區 ⇒ 舊星像素永遠
//    冇人清，而閘 ② 又令新星畫唔過舊星頭上 ⇒ 兩個機制夾出條碼堆積。對策：每粒記低
//    「上幀**打算畫**嘅幾何」（pth/ptr/phx/phy/pbrand/plevel/pexcite），繪製前先把上幀
//    嗰堆像素擦回 0x0000，擦除條件 `*px == 上幀呢個位嘅色`（精確匹配）⇒ 前景同色像素
//    最多被誤擦一格，而前景（充電環／SOC／徽章／背景車圖）每幀都由 LVGL 重畫 ⇒ 構造上
//    傷唔到前景。
//    ⚠ 記「意圖」而唔記「實寫」：被閘 ①／② 彈走嘅位置根本冇寫落嘢，擦除時色對唔住
//      ⇒ 天然 no-op，唔使第二份簿記。
//    ⚠ buf==nullptr ＝「只計 y 聯集、唔寫」：bg_active_band() 同繪製路徑食**同一份**幾何
//      遍歷 ⇒ 判據只准有一份（砌第二份就係 §25⑦ 嗰類分岔缺陷）。
// ----------------------------------------------------------------------------
static inline void bg_put(uint16_t* buf, int y_base, int y_first, int y_last,
                          int x, int y, uint16_t col, int erase, int* lo, int* hi) {
    if (x < 0 || x >= BG_SCREEN || y < 0 || y >= BG_SCREEN) return;
    if (!bg_in_band(x, y)) return;                     // 閘 ①：環帶硬邊（中央禁區＋外圈）
    if (lo && y < *lo) *lo = y;                        // 行聯集只計「真有可能寫過嘅位」
    if (hi && y > *hi) *hi = y;
    if (buf == nullptr) return;                        // 只計帶（bg_active_band 路徑）
    if (y < y_first || y > y_last) return;             // slice 外：留返比下一個 slice／下一幀
    uint16_t* px = &buf[(size_t)(y - y_base) * BG_SCREEN + x];
    if (erase) { if (*px == col) *px = 0; }            // 只認得上幀呢度寫過嘅色
    else if (*px == 0) *px = col;                      // 閘 ②：黑像素先寫（前景墨自保）
}

// 一粒節點嘅全部像素（拖尾＋亮核）。erase=0 畫／1 擦；buf==nullptr 只計 y 聯集。
static void bg_node_pixels(uint16_t* buf, int y_base, int y_first, int y_last,
                           const uint16_t* th, const int16_t* tr, int hx, int hy,
                           uint8_t brand, uint8_t level, uint8_t excite, int erase,
                           int* lo, int* hi) {
    const uint8_t b = (brand < BRAND_COUNT) ? brand : BRAND_UNKNOWN;
    const uint16_t* lut = BG_LUT[b];
    const int cap = (int)level - 1;                    // 淡入/淡出＝拖尾逐 k 開閘
    const int tl = BG_TRAIL_LEN[b];

    for (int k = 1; k < tl; k++) {                     // 拖尾（先畫尾 ⇒ 亮核永遠喺最上）
        if (k > cap) continue;                         // 比核心仲亮嘅級：淡入中未開
        int x, y;
        bg_polar((int32_t)tr[k] * 256, th[k], &x, &y);
        bg_put(buf, y_base, y_first, y_last, x, y,
               lut[k < BG_LEVELS ? k : BG_LEVELS - 1], erase, lo, hi);
    }

    // 亮核（品牌高亮：核心唔食淡出衰減 ⇒ 最低階都睇到；激發窗內＝白）
    uint16_t core = excite ? BG_COLOR_EXCITED : lut[0];
    switch (BG_CORE_MODE[b]) {
        case 2:                                        // 3×3 十字
            bg_put(buf, y_base, y_first, y_last, hx,     hy,     core, erase, lo, hi);
            bg_put(buf, y_base, y_first, y_last, hx - 1, hy,     core, erase, lo, hi);
            bg_put(buf, y_base, y_first, y_last, hx + 1, hy,     core, erase, lo, hi);
            bg_put(buf, y_base, y_first, y_last, hx,     hy - 1, core, erase, lo, hi);
            bg_put(buf, y_base, y_first, y_last, hx,     hy + 1, core, erase, lo, hi);
            break;
        case 1:                                        // 2×2
            bg_put(buf, y_base, y_first, y_last, hx,     hy,     core, erase, lo, hi);
            bg_put(buf, y_base, y_first, y_last, hx + 1, hy,     core, erase, lo, hi);
            bg_put(buf, y_base, y_first, y_last, hx,     hy + 1, core, erase, lo, hi);
            bg_put(buf, y_base, y_first, y_last, hx + 1, hy + 1, core, erase, lo, hi);
            break;
        default:                                       // 1×1 微光（陌生星塵）
            bg_put(buf, y_base, y_first, y_last, hx, hy, core, erase, lo, hi);
            break;
    }
}

// 脈衝衝擊波：波前最亮＋兩圈回聲（256 步查表成圓，零三角函數、零 sqrt）
static void bg_burst_pixels(uint16_t* buf, int y_base, int y_first, int y_last,
                            int r0, int erase, int* lo, int* hi) {
    for (int ring = 0; ring < 3; ring++) {
        const int r = r0 - ring * 6;
        if (r < BG_R_IN || r > BG_R_OUT) continue;
        const uint16_t col = BG_LUT_BURST[ring];
        for (int a = 0; a < 256; a++) {
            const int x = BG_C + (int32_t)((int32_t)BG_COS(a) * r >> 7);
            const int y = BG_C + (int32_t)((int32_t)BG_SIN(a) * r >> 7);
            bg_put(buf, y_base, y_first, y_last, x, y, col, erase, lo, hi);
        }
    }
}

static void bg_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last, uint32_t now) {
    for (int i = 0; i < BG_MAX_NODES; i++) {
        BleStarNode& nd = s_node[i];
        // —— ① 結清上幀痕跡（同幀多區 composite 只准擦一次 ⇒ phid 閘）——
        //   ⚠ 只有「成堆像素都喺呢個 slice 內」先准結清：部分擦除就留低 pdrawn，等
        //     覆蓋到嗰一刀（present() 嘅帶照待擦像素計 ⇒ 構造上必然收斂）。
        if (nd.pdrawn && nd.phid != s_bg_frame_id) {
            int lo = BG_SCREEN, hi = -1;
            bg_node_pixels(buf, y_base, y_first, y_last, nd.pth, nd.ptr, nd.phx, nd.phy,
                           nd.pbrand, nd.plevel, nd.pexcite, 1, &lo, &hi);
            if (hi < lo || (lo >= y_first && hi <= y_last)) nd.pdrawn = 0;
        }
        if (nd.id == 0 || nd.level == 0 || !nd.visible) continue;
        // ⚠ 收斂紅線：上幀痕跡未成條結清 ⇒ 呢幀唔准畫新像素（否則 prev 被覆蓋，
        //   舊像素餘渣永遠 leak）。
        if (nd.pdrawn && nd.phid != s_bg_frame_id) continue;
        const uint8_t exc = (nd.excite_until_ms != 0 && now < nd.excite_until_ms) ? 1 : 0;
        bg_node_pixels(buf, y_base, y_first, y_last, nd.th, nd.tr, nd.hx, nd.hy,
                       nd.brand, nd.level, exc, 0, nullptr, nullptr);
        // 記低本幀意圖（多次呼叫冪等：同色＋黑像素先寫閘 ⇒ 邊個先畫都一樣）
        for (int k = 0; k < BG_TRAIL_N; k++) { nd.pth[k] = nd.th[k]; nd.ptr[k] = nd.tr[k]; }
        nd.phx = nd.hx; nd.phy = nd.hy;
        nd.pbrand = nd.brand; nd.plevel = nd.level; nd.pexcite = exc;
        nd.phid = s_bg_frame_id; nd.pdrawn = 1;
    }

    // —— 脈衝環：先擦上幀三圈，再畫本幀（環係圓 ⇒ 結清條件用 [C−r, C+r] 外沿）——
    if (s_pb_drawn && s_pb_phid != s_bg_frame_id) {
        const int r = (int)(s_pb_r_q8 >> 8);
        bg_burst_pixels(buf, y_base, y_first, y_last, r, 1, nullptr, nullptr);
        if (BG_C - r >= y_first && BG_C + r <= y_last) s_pb_drawn = 0;
    }
    if (s_burst_on) {
        const int r = (int)(s_burst_r_q8 >> 8);
        bg_burst_pixels(buf, y_base, y_first, y_last, r, 0, nullptr, nullptr);
        s_pb_r_q8 = s_burst_r_q8; s_pb_phid = s_bg_frame_id; s_pb_drawn = 1;
    }
}

// §153 推送帶聯集：「待擦嘅上幀痕跡 ∪ 待畫嘅本幀像素」⇒ present() 一筆推「擦乾淨＋畫
//   好」嘅完整橫帶（舊 s_rows 只計本幀可見，漏咗要擦嗰啲就係 §152 講嘅條碼根因）。
static bool bg_active_band(int* y0o, int* y1o, uint32_t now) {
    int y0 = BG_SCREEN, y1 = -1;
    for (int i = 0; i < BG_MAX_NODES; i++) {
        const BleStarNode& nd = s_node[i];
        if (nd.pdrawn && nd.phid != s_bg_frame_id)              // 待擦
            bg_node_pixels(nullptr, 0, 0, BG_SCREEN - 1, nd.pth, nd.ptr, nd.phx, nd.phy,
                           nd.pbrand, nd.plevel, nd.pexcite, 1, &y0, &y1);
        if (nd.id == 0 || nd.level == 0 || !nd.visible) continue;
        if (nd.pdrawn && nd.phid != s_bg_frame_id) continue;    // 呢幀構造上唔會畫 ⇒ 唔使計
        const uint8_t exc = (nd.excite_until_ms != 0 && now < nd.excite_until_ms) ? 1 : 0;
        bg_node_pixels(nullptr, 0, 0, BG_SCREEN - 1, nd.th, nd.tr, nd.hx, nd.hy,
                       nd.brand, nd.level, exc, 0, &y0, &y1);  // 待畫
    }
    if (s_pb_drawn && s_pb_phid != s_bg_frame_id) {
        const int r = (int)(s_pb_r_q8 >> 8);
        if (BG_C - r < y0) y0 = BG_C - r;
        if (BG_C + r > y1) y1 = BG_C + r;
    }
    if (s_burst_on) {
        const int r = (int)(s_burst_r_q8 >> 8);
        if (BG_C - r < y0) y0 = BG_C - r;
        if (BG_C + r > y1) y1 = BG_C + r;
    }
    *y0o = y0; *y1o = y1;
    return y1 >= y0;
}

// flush 掛鉤（同 naviui_ring_composite_rows／CyberStarfield 同款口徑）
void BleGalaxyRadar::composite(uint16_t* buf, int y_first, int y_last) {
    if (buf == nullptr) return;
    if (y_first < 0) y_first = 0;
    if (y_last > BG_SCREEN - 1) y_last = BG_SCREEN - 1;
    if (y_first > y_last) return;
    bg_paint_slice(buf, y_first, y_first, y_last,
                   s_last_now_ms ? s_last_now_ms : (uint32_t)millis());
}

// 閒置幀自主補推：fb 直寫＋全寬 Y 帶推送（X 恆 0..465——§106g 治理紅線）
bool BleGalaxyRadar::present(uint32_t now_ms) {
    if (s_port == nullptr || s_port->fb == nullptr || s_port->push_rect == nullptr)
        return false;
    // §153：帶＝「待擦 ∪ 待畫」。兩邊都空 ⇒ 一筆都唔推（退 P 檔之後最後一筆必然
    //   包含待擦像素，所以殘影一定清得完，唔准拿「下次 flush 先至清」當交代）。
    int y0b, y1b;
    if (!bg_active_band(&y0b, &y1b, now_ms)) return false;
    // 脈衝嗰 ~0.46 s 推送帶接近全高 ⇒ 用一個較疏嘅節流（唔准拖累前景幀率）
    const uint32_t min_ms = s_burst_on ? (BG_PUSH_MIN_MS + 17u) : BG_PUSH_MIN_MS;
    if (s_last_push_ms != 0 && (uint32_t)(now_ms - s_last_push_ms) < min_ms) return false;
    const int y0 = bg_clampi(y0b, 0, BG_SCREEN - 1);
    const int y1 = bg_clampi(y1b, 0, BG_SCREEN - 1);
    uint16_t* fb = s_port->fb();
    if (fb == nullptr) return false;
    bg_paint_slice(fb, 0, y0, y1, now_ms);
    // DCache 寫回由呼叫端跟 §106c 同一條規處理（本檔唔抄第二份 cache 口徑）
    s_port->push_rect(0, y0, BG_SCREEN - 1, y1);
    s_last_push_ms = now_ms;
    return true;
}

// ----------------------------------------------------------------------------
// 9) 射頻觀察窗——必須喺 taskReadSerial（同 ledLinkTick 同一支任務）呼叫
//    規則：只有 P 檔＋窗週期到咗先請求；窗用**車況鏈自己嗰份 callback** 起，所以窗入面
//    每條 result 照樣餵車況鏈匹配／燈帶順風車／scanCount 診斷 ⇒ 冇人可以餓死。
//    ⚠ 車況鏈未連線時佢自己每 2 s 起一輪 3 s 掃描 ⇒ requestObservedScanWindow 會喺
//      「非連線／射頻俾人掃緊／正在連線／棧未就緒」直接拒絕，唔准同重連引擎搶單例。
// ----------------------------------------------------------------------------
void BleGalaxyRadar::radioTick(uint8_t gear, uint32_t now_ms) {
    if (!s_window_enabled) return;
    if (gear != 'P') return;
    if (s_last_window_ms != 0 &&
        (uint32_t)(now_ms - s_last_window_ms) < BG_WINDOW_PERIOD_MS) return;
    if (g_TeslaSerial.requestObservedScanWindow(BG_WINDOW_MS)) {
        s_last_window_ms = now_ms;                    // 只有真起咗窗先消耗 8 s 節拍
        s_windows++;
    } else {
        s_refused++;
        // ⚠ 拒絕唔係 bug，係讓路；被拒時**唔准**更新 s_last_window_ms ⇒ 語義係「而家
        //   未輪到」唔係「呢次用咗」（同 §25⑤ 嗰條「忙得越密越連唔到」反向 throttling
        //   紅線一模一樣）。
    }
}

// ----------------------------------------------------------------------------
// 10) 取證／統計（真相只有上面啲檔案靜態，呢度只係包裝，唔另存第二份狀態）
// ----------------------------------------------------------------------------
void BleGalaxyRadar::stats(BleRadarStats* out) {
    if (!out) return;
    memset((void*)out, 0, sizeof(*out));
    portENTER_CRITICAL(&s_bg_mux);
    for (int i = 0; i < BG_MAX_NODES; i++) {
        if (s_node[i].id == 0) continue;
        const uint8_t b = (s_node[i].brand < BRAND_COUNT) ? s_node[i].brand : BRAND_UNKNOWN;
        if (s_node[i].level > 0) { out->count[b]++; out->alive++; }
    }
    portEXIT_CRITICAL(&s_bg_mux);
    out->ingested      = s_ingested;
    out->evicted       = s_evicted;
    out->windows       = s_windows;
    out->windowRefused = s_refused;
    out->burstActive   = s_burst_on;
}

bool BleGalaxyRadar::isActive() { return s_gear_p != 0; }
int  BleGalaxyRadar::burstRadiusPx() { return s_burst_on ? (int)(s_burst_r_q8 >> 8) : 0; }
int  BleGalaxyRadar::activeNodes() {
    int n = 0;
    for (int i = 0; i < BG_MAX_NODES; i++) if (s_node[i].visible) n++;
    return n;
}
void BleGalaxyRadar::setWindowEnabled(bool on) {
    s_window_enabled = on ? 1 : 0;
    s_last_window_ms = on ? 0u : (uint32_t)millis();  // 開返就即刻可以試一窗（A/B 唔使等）
}
bool BleGalaxyRadar::windowEnabled() { return s_window_enabled != 0; }

// ----------------------------------------------------------------------------
// 11) 取證／控制面（`~BLE`，由 TeslaSerial 轉交；同 ~LED 嗰條鏈同一個口徑）
//     ⚠ 呢度只准**讀**上面嗰啲狀態＋落一條明確意圖，唔准砌第二套判據。
//     ⚠ 冇喺呢度做起掃：起掃只准經 radioTick（taskReadSerial）→ requestObservedScanWindow。
// ----------------------------------------------------------------------------
void bleGalaxyDebugCommand(const char* arg) {
    BleRadarStats st;
    BleGalaxyRadar::stats(&st);
    if (arg == nullptr || arg[0] == '\0') {
        Serial.printf("[BG] ios=%d xiaomi=%d google=%d other=%d unknown=%d alive=%d vis=%d "
                      "ing=%lu evict=%lu win=%lu refuse=%lu burst=%d r=%d win_en=%d p=%d\n",
                      (int)st.count[BRAND_APPLE], (int)st.count[BRAND_XIAOMI],
                      (int)st.count[BRAND_GOOGLE], (int)st.count[BRAND_OTHER_PHONE],
                      (int)st.count[BRAND_UNKNOWN], (int)st.alive,
                      BleGalaxyRadar::activeNodes(),
                      (unsigned long)st.ingested, (unsigned long)st.evicted,
                      (unsigned long)st.windows, (unsigned long)st.windowRefused,
                      (int)st.burstActive, (int)(BleGalaxyRadar::burstRadiusPx()),
                      BleGalaxyRadar::windowEnabled() ? 1 : 0,
                      BleGalaxyRadar::isActive() ? 1 : 0);
        return;
    }
    if (strcmp(arg, "burst") == 0) {
        BleGalaxyRadar::requestBurst();
        Serial.println("[BG] cmd: ~BLE=burst → 脈衝已排入（下一幀由 R=60 起手）");
        return;
    }
    if (strcmp(arg, "win=0") == 0 || strcmp(arg, "win=1") == 0) {
        const bool on = (arg[4] == '1');
        BleGalaxyRadar::setWindowEnabled(on);
        Serial.printf("[BG] cmd: ~BLE=win=%u → 觀察窗%s（0＝純搭車況鏈順風車）\n",
                      (unsigned)(on ? 1 : 0), on ? "開返" : "閂咗");
        return;
    }
    Serial.println("[BG] cmd: 未識 — 得 ~BLE / ~BLE=burst / ~BLE=win=0|1");
}

// ----------------------------------------------------------------------------
// INTEGRATION（實際接線見 main.cpp／NaviUI.cpp／TeslaSerial.cpp，全部掛現成口徑）：
//
//  ① main.cpp ring-direct attach 嗰段（同 CyberStarfield 排埋一齊、同一對 fb/push）
//  ② main.cpp flush 三掛鉤（shadow 切片／draw buffer 切片／整屏幀）各加一行 composite
//  ③ NaviUI.cpp 渲染段（同 CyberStarfield 同一個 tick，唔准第二處叫）updateFrame+present
//  ④ main.cpp taskReadSerial（ledLinkTick 之後，同支任務、同一把射頻治理）radioTick
//  ⑤ TeslaSerial.cpp TITAAdvertisedDeviceCallbacks::onResult 順風車（同燈帶同段）
//     ⚠ own_car_link／own_led 食呼叫端**已經算過**嗰兩條判據 ⇒ 冇第三份名稱比對。
//
//  中央品牌統計（規格書 §3）：API 已交齊（BleRadarStats::count[BRAND_*]），但**本批冇
//  落版面**——P 檔中央目前係充電 hero（§121 閃電＋SOC＋%），再加一行屬版面決定，
//  唔准单方面改（倉內口徑：顏色/形状承載語義、唔准開第二份文字膠囊）。
//  拍板邊種表達（色點＋數字／只色點／純密度唔出字）之後先至接 NaviUI.cpp。
//
//  取證判詞（上板先收口，HUD_DEBUG_UI）：1 Hz 印
//    [BG] ios= xiao= goog= oth= unk= alive= vis= ing= evict= win= refuse= burst= r=
//    · 「連住車時有冇餵到料」＝ing= 遞增 ＋ win=/refuse= 對帳；
//    · 「有冇拖累前景」照 [FRAMESTAT] render p50 同 [FLUSH_STAT]，唔准目測拍板；
//    · 「有冇餓死燈帶／車況鏈」＝~LED 嗰行 onAir=/yield= 同 [BLEDBG] scanCount 照舊有值。
// ----------------------------------------------------------------------------

#endif  // HUD_BLEGALAXY
