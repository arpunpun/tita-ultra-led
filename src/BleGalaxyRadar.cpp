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
// 0) 1024 點弦表（int16 Q14）—— §157 升格根因：舊 256 點 int8 表喺 r=222 嘅
//    **振幅**格距係 222/127 ≈ 1.75 px、**角度**格距 5.45 px ⇒ 屏幕位構造上 snap
//    唔齊（外圈拖尾叠死喺亮核頭上、脈衝環 cardinal 豁口 7 px，全部由此嚟）。
//    1024 點 Q14 ⇒ 角度格距 r·2π/1024 = 1.36 px @r=222、振幅格距 0.0135 px
//    ⇒ 「2 px 弧長步进」必然落喺唔同像素，唔使第二份插值。
//    鐵律 1 照守：查表＋移位，渲染迴圈冇 float／sinf()／cosf()。
//    index 0..1023 ≡ 0°..360°（Q16 角 th 進 6 位）；餘弦＝同表進 256 格。
//    DRAM：表 +1.8 KB，但 §157 撤走拖尾歷史陣 −1.7 KB ⇒ 成檔淨 ≈ +0.1 KB。
// ----------------------------------------------------------------------------
DRAM_ATTR static const int16_t SINCOS_LUT_1024[1024] = {
         0,    101,    201,    302,    402,    503,    603,    703,
       804,    904,   1005,   1105,   1205,   1305,   1406,   1506,
      1606,   1706,   1806,   1906,   2005,   2105,   2205,   2304,
      2404,   2503,   2603,   2702,   2801,   2900,   2999,   3098,
      3196,   3295,   3393,   3491,   3590,   3688,   3785,   3883,
      3981,   4078,   4175,   4273,   4370,   4466,   4563,   4659,
      4756,   4852,   4948,   5044,   5139,   5234,   5330,   5425,
      5519,   5614,   5708,   5802,   5896,   5990,   6083,   6177,
      6270,   6362,   6455,   6547,   6639,   6731,   6822,   6914,
      7005,   7095,   7186,   7276,   7366,   7456,   7545,   7634,
      7723,   7811,   7900,   7988,   8075,   8162,   8249,   8336,
      8423,   8509,   8594,   8680,   8765,   8850,   8934,   9018,
      9102,   9185,   9268,   9351,   9433,   9515,   9597,   9678,
      9759,   9840,   9920,  10000,  10079,  10158,  10237,  10315,
     10393,  10471,  10548,  10625,  10701,  10777,  10852,  10927,
     11002,  11076,  11150,  11224,  11297,  11369,  11441,  11513,
     11585,  11655,  11726,  11796,  11865,  11934,  12003,  12071,
     12139,  12206,  12273,  12339,  12405,  12471,  12536,  12600,
     12664,  12728,  12791,  12853,  12915,  12977,  13038,  13099,
     13159,  13219,  13278,  13336,  13394,  13452,  13509,  13566,
     13622,  13678,  13733,  13787,  13841,  13895,  13948,  14000,
     14052,  14104,  14154,  14205,  14255,  14304,  14353,  14401,
     14449,  14496,  14542,  14588,  14634,  14679,  14723,  14767,
     14810,  14853,  14895,  14936,  14977,  15018,  15058,  15097,
     15136,  15174,  15212,  15249,  15285,  15321,  15356,  15391,
     15425,  15459,  15492,  15524,  15556,  15587,  15618,  15648,
     15678,  15706,  15735,  15762,  15790,  15816,  15842,  15867,
     15892,  15916,  15940,  15963,  15985,  16007,  16028,  16048,
     16068,  16088,  16106,  16124,  16142,  16159,  16175,  16191,
     16206,  16220,  16234,  16247,  16260,  16272,  16283,  16294,
     16304,  16314,  16323,  16331,  16339,  16346,  16352,  16358,
     16363,  16368,  16372,  16375,  16378,  16380,  16382,  16383,
     16383,  16383,  16382,  16380,  16378,  16375,  16372,  16368,
     16363,  16358,  16352,  16346,  16339,  16331,  16323,  16314,
     16304,  16294,  16283,  16272,  16260,  16247,  16234,  16220,
     16206,  16191,  16175,  16159,  16142,  16124,  16106,  16088,
     16068,  16048,  16028,  16007,  15985,  15963,  15940,  15916,
     15892,  15867,  15842,  15816,  15790,  15762,  15735,  15706,
     15678,  15648,  15618,  15587,  15556,  15524,  15492,  15459,
     15425,  15391,  15356,  15321,  15285,  15249,  15212,  15174,
     15136,  15097,  15058,  15018,  14977,  14936,  14895,  14853,
     14810,  14767,  14723,  14679,  14634,  14588,  14542,  14496,
     14449,  14401,  14353,  14304,  14255,  14205,  14154,  14104,
     14052,  14000,  13948,  13895,  13841,  13787,  13733,  13678,
     13622,  13566,  13509,  13452,  13394,  13336,  13278,  13219,
     13159,  13099,  13038,  12977,  12915,  12853,  12791,  12728,
     12664,  12600,  12536,  12471,  12405,  12339,  12273,  12206,
     12139,  12071,  12003,  11934,  11865,  11796,  11726,  11655,
     11585,  11513,  11441,  11369,  11297,  11224,  11150,  11076,
     11002,  10927,  10852,  10777,  10701,  10625,  10548,  10471,
     10393,  10315,  10237,  10158,  10079,  10000,   9920,   9840,
      9759,   9678,   9597,   9515,   9433,   9351,   9268,   9185,
      9102,   9018,   8934,   8850,   8765,   8680,   8594,   8509,
      8423,   8336,   8249,   8162,   8075,   7988,   7900,   7811,
      7723,   7634,   7545,   7456,   7366,   7276,   7186,   7095,
      7005,   6914,   6822,   6731,   6639,   6547,   6455,   6362,
      6270,   6177,   6083,   5990,   5896,   5802,   5708,   5614,
      5519,   5425,   5330,   5234,   5139,   5044,   4948,   4852,
      4756,   4659,   4563,   4466,   4370,   4273,   4175,   4078,
      3981,   3883,   3785,   3688,   3590,   3491,   3393,   3295,
      3196,   3098,   2999,   2900,   2801,   2702,   2603,   2503,
      2404,   2304,   2205,   2105,   2005,   1906,   1806,   1706,
      1606,   1506,   1406,   1305,   1205,   1105,   1005,    904,
       804,    703,    603,    503,    402,    302,    201,    101,
         0,   -101,   -201,   -302,   -402,   -503,   -603,   -703,
      -804,   -904,  -1005,  -1105,  -1205,  -1305,  -1406,  -1506,
     -1606,  -1706,  -1806,  -1906,  -2005,  -2105,  -2205,  -2304,
     -2404,  -2503,  -2603,  -2702,  -2801,  -2900,  -2999,  -3098,
     -3196,  -3295,  -3393,  -3491,  -3590,  -3688,  -3785,  -3883,
     -3981,  -4078,  -4175,  -4273,  -4370,  -4466,  -4563,  -4659,
     -4756,  -4852,  -4948,  -5044,  -5139,  -5234,  -5330,  -5425,
     -5519,  -5614,  -5708,  -5802,  -5896,  -5990,  -6083,  -6177,
     -6270,  -6362,  -6455,  -6547,  -6639,  -6731,  -6822,  -6914,
     -7005,  -7095,  -7186,  -7276,  -7366,  -7456,  -7545,  -7634,
     -7723,  -7811,  -7900,  -7988,  -8075,  -8162,  -8249,  -8336,
     -8423,  -8509,  -8594,  -8680,  -8765,  -8850,  -8934,  -9018,
     -9102,  -9185,  -9268,  -9351,  -9433,  -9515,  -9597,  -9678,
     -9759,  -9840,  -9920, -10000, -10079, -10158, -10237, -10315,
    -10393, -10471, -10548, -10625, -10701, -10777, -10852, -10927,
    -11002, -11076, -11150, -11224, -11297, -11369, -11441, -11513,
    -11585, -11655, -11726, -11796, -11865, -11934, -12003, -12071,
    -12139, -12206, -12273, -12339, -12405, -12471, -12536, -12600,
    -12664, -12728, -12791, -12853, -12915, -12977, -13038, -13099,
    -13159, -13219, -13278, -13336, -13394, -13452, -13509, -13566,
    -13622, -13678, -13733, -13787, -13841, -13895, -13948, -14000,
    -14052, -14104, -14154, -14205, -14255, -14304, -14353, -14401,
    -14449, -14496, -14542, -14588, -14634, -14679, -14723, -14767,
    -14810, -14853, -14895, -14936, -14977, -15018, -15058, -15097,
    -15136, -15174, -15212, -15249, -15285, -15321, -15356, -15391,
    -15425, -15459, -15492, -15524, -15556, -15587, -15618, -15648,
    -15678, -15706, -15735, -15762, -15790, -15816, -15842, -15867,
    -15892, -15916, -15940, -15963, -15985, -16007, -16028, -16048,
    -16068, -16088, -16106, -16124, -16142, -16159, -16175, -16191,
    -16206, -16220, -16234, -16247, -16260, -16272, -16283, -16294,
    -16304, -16314, -16323, -16331, -16339, -16346, -16352, -16358,
    -16363, -16368, -16372, -16375, -16378, -16380, -16382, -16383,
    -16383, -16383, -16382, -16380, -16378, -16375, -16372, -16368,
    -16363, -16358, -16352, -16346, -16339, -16331, -16323, -16314,
    -16304, -16294, -16283, -16272, -16260, -16247, -16234, -16220,
    -16206, -16191, -16175, -16159, -16142, -16124, -16106, -16088,
    -16068, -16048, -16028, -16007, -15985, -15963, -15940, -15916,
    -15892, -15867, -15842, -15816, -15790, -15762, -15735, -15706,
    -15678, -15648, -15618, -15587, -15556, -15524, -15492, -15459,
    -15425, -15391, -15356, -15321, -15285, -15249, -15212, -15174,
    -15136, -15097, -15058, -15018, -14977, -14936, -14895, -14853,
    -14810, -14767, -14723, -14679, -14634, -14588, -14542, -14496,
    -14449, -14401, -14353, -14304, -14255, -14205, -14154, -14104,
    -14052, -14000, -13948, -13895, -13841, -13787, -13733, -13678,
    -13622, -13566, -13509, -13452, -13394, -13336, -13278, -13219,
    -13159, -13099, -13038, -12977, -12915, -12853, -12791, -12728,
    -12664, -12600, -12536, -12471, -12405, -12339, -12273, -12206,
    -12139, -12071, -12003, -11934, -11865, -11796, -11726, -11655,
    -11585, -11513, -11441, -11369, -11297, -11224, -11150, -11076,
    -11002, -10927, -10852, -10777, -10701, -10625, -10548, -10471,
    -10393, -10315, -10237, -10158, -10079, -10000,  -9920,  -9840,
     -9759,  -9678,  -9597,  -9515,  -9433,  -9351,  -9268,  -9185,
     -9102,  -9018,  -8934,  -8850,  -8765,  -8680,  -8594,  -8509,
     -8423,  -8336,  -8249,  -8162,  -8075,  -7988,  -7900,  -7811,
     -7723,  -7634,  -7545,  -7456,  -7366,  -7276,  -7186,  -7095,
     -7005,  -6914,  -6822,  -6731,  -6639,  -6547,  -6455,  -6362,
     -6270,  -6177,  -6083,  -5990,  -5896,  -5802,  -5708,  -5614,
     -5519,  -5425,  -5330,  -5234,  -5139,  -5044,  -4948,  -4852,
     -4756,  -4659,  -4563,  -4466,  -4370,  -4273,  -4175,  -4078,
     -3981,  -3883,  -3785,  -3688,  -3590,  -3491,  -3393,  -3295,
     -3196,  -3098,  -2999,  -2900,  -2801,  -2702,  -2603,  -2503,
     -2404,  -2304,  -2205,  -2105,  -2005,  -1906,  -1806,  -1706,
     -1606,  -1506,  -1406,  -1305,  -1205,  -1105,  -1005,   -904,
      -804,   -703,   -603,   -503,   -402,   -302,   -201,   -101,
};
#define BG_SIN(th)   (SINCOS_LUT_1024[((uint16_t)(th) >> 6) & 0x3FF])
#define BG_COS(th)   (SINCOS_LUT_1024[(((uint16_t)(th) >> 6) + 256) & 0x3FF])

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
//   0＝微光、1＝其他手機、2＝自家系（apple/xiaomi/google）
//   §168 起呢份表嘅語義改成**品牌半徑天花板**（尺寸由距離三帶講事，品牌只收上限）：
//   mode 2→8 px、mode 1→5 px、mode 0→3 px ⇒ 「陌生星塵唔准大過自家手機」條舊紀律照住。
DRAM_ATTR static const uint8_t BG_RAD_CAP[3] = { 3, 5, 8 };
// §168 雷達掃描扇：前緣（級 0）最亮、向後 12 級遞暗到貼近純黑。呢度係**實色表**唔係
//   混合（鐵律 4）；青色系同 5 個品牌色全部唔重疊 ⇒ self-erase 嘅 `*px == col` 判據
//   構造上唔會誤擦粒子（擦扇擦到粒子色就係 §152 嗰類條碼根因）。
DRAM_ATTR static const uint16_t BG_LUT_SWEEP[BG_SWEEP_LEVELS] = {
    0x3464, 0x2B9E, 0x22F9, 0x1A54, 0x19D0, 0x116C, 0x1109,
    0x08C7, 0x08A5, 0x0884, 0x0863, 0x0042, 0x0021
};
//   分帶參考環（r = 118／170）用更暗嘅一級：只係「度尺」唔係主角。
//   ⚠ 0x0A84 係逐格核過先揀嘅：5 個品牌 LUT／脈衝 LUT／掃描 LUT／激發白全部冇呢個值。
//     舊稿一度用 0x0861，而佢正好 == BG_LUT[UNKNOWN][3]（光暈色）⇒ 同位像素會互相擦走，
//     「場色唔係粒子色」呢條前提立刻失效（唔係审美問題，係 self-erase 硬閘）。
#define BG_COLOR_TIER_RING  0x0A84

// ----------------------------------------------------------------------------
// 2) 軌道桶角速度（開普勒 T ∝ R^1.5；§157 數據帶 65..222 ⇒ 桶中心 75..212 px，
//    週期 5.0..26.3 s。呢份表同弧長拖尾無關——拖尾唔食時間，只食 r）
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
    uint8_t  rad;                // §168 本幀亮核**半徑** px（距離三帶＋呼吸＋激發＋品牌上限；喺 updateFrame 一次算定）
    uint8_t  prad;               // §168 上幀**實際畫過**嘅半徑（結清必食同一個精靈，否則大粒缺角永遠擦唔走）
    uint8_t  pad0;               // 對齊佔位：上面三粒 u8 ＋呢粒正好食晒 level 後面嘅填充 ⇒ 節點照係 48 B
    uint32_t excite_until_ms;
    uint32_t fade_acc;
    uint8_t  visible;
    // —— §153 self-erase 憑據：上幀**打算畫**嘅幾何。§157 起只需要 (θ, r) 一對——
    //   拖尾改「由當前 (θ,r) 倒退固定弧長」解析生成 ⇒ 繪製同結清食同一個函數、
    //   同一份輸入（判據只准有一份，砌第二份就係 §25⑦ 嗰類分岔缺陷），舊 th[]/tr[]/
    //   pth[]/ptr[] 四列歷史陣整套撤走（節點 104 B → 48 B，見檔尾帳）。
    //   色由 (pbrand, plevel, pexcite) 經 LUT 重算 ⇒ 唔使存色、唔使存屏幕位。
    uint16_t ptheta;             // 上幀角
    int32_t  pr_q8;              // 上幀半徑 Q8
    uint8_t  pbrand;             // 上幀品牌
    uint8_t  plevel;             // 上幀淡入階（決定邊一 k 有嘗試畫）
    uint8_t  pexcite;            // 上幀亮核係咪激發白
    uint8_t  pdrawn;             // 有未結清嘅繪製痕跡（1＝要擦）
    uint32_t phid;               // 痕跡所屬 s_bg_frame_id（同幀多區 composite 唔准重擦）
};
static DRAM_ATTR BleStarNode s_node[BG_MAX_NODES];
// §168：rad/prad 兩粒必須食 level 後面嗰三個填充字节（唔准加長節點）。鎖死喺度——
//   日後邊位再加欄位加到 49 B 就係 DRAM 帳（36 粒 × 每 4 B＝144 B），要睇住先改呢行。
static_assert(sizeof(BleStarNode) == 48, "BleStarNode must stay 48 B (see §157/§168 DRAM ledger)");

static portMUX_TYPE s_bg_mux = portMUX_INITIALIZER_UNLOCKED;
static const BleGalaxyRadar::Port* s_port = nullptr;
static uint32_t s_last_now_ms = 0;
static uint32_t s_last_push_ms = 0;
// §153：推送帶唔再喺物理段累積（舊 s_rows_y* 只計「本幀可見」，漏咗要擦嗰啲，就係
//   §152 星場條碼堆積嘅根因形態）⇒ 改由 bg_active_band() 現計「待擦 ∪ 待畫」聯集。
static uint32_t s_bg_frame_id = 1;   // 每次 updateFrame 遞增；phid 用佢閘「同幀唔准重擦」
static uint32_t s_ingested = 0, s_evicted = 0, s_windows = 0, s_refused = 0;
// §157 落筆賬（照 §155 [CS] 三欄成本口徑；「加強咗但冇代價」呢類說話之前必須有數）：
//   plots＝本幀**寫入嘗試**數（updateFrame 歸零、跨 composite/present 累積；stats 由
//     另一支任務讀 ⇒ 可能有半幀抖動，屬調試計數唔係真相帳）；
//   rows＝最近一次自主補推嘅推送帶行數（呢個先係 USB 成本大頭：§155 量過 466 行 ≈28 ms）；
//   push ＝累計自主補推筆數（同 [FRAMESTAT] 嘅幀數對帳，判有冇拖慢前景）。
static uint16_t s_bg_plots = 0;
static uint16_t s_bg_rows = 0;
static uint32_t s_bg_pushes = 0;
// §158 歸因：枱架第一輪實測 `plots=0`／`rows=419`／push 仍 ~2/s ⇒ 需要知道邊個 held 住
//   推送帶（待擦節點？脈衝環？），否則「空幀都推 419 行」答唔到係 leak 定係取樣錯位。
static uint16_t s_bg_pend = 0;          // 本幀 pdrawn 未結清嘅節點數
static uint8_t  s_bg_pb = 0;            // 脈衝環有未結清痕跡
static uint32_t s_bg_prows = 0;         // 累計推送行（÷時間軸＝推送賬）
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
// §168 掃描扇＋分帶環（Core 1 獨佔）：掃描角每幀變 ⇒ 同脈衝環一樣要「意圖＋幀號」先擦得淨。
//   注意呢度記嘅係**前緣角**（s_pw_prev），其餘幾何（級數／半徑步距／環位置）全部係編譯期
//   常數 ⇒ 一個 uint16 就係成個扇嘅真相，唔使存像素清單。
static uint16_t s_pw_lead = 0;
static uint16_t s_pw_prev = 0;
static uint8_t  s_pw_drawn = 0;
static uint32_t s_pw_phid = 0;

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

// 極速極座標→屏幕位（查表＋移位；r_q8 係 Q8 px、th 係 Q16 角）
//   §157：>>7（int8 振幅）→ >>14（int16 振幅），配合 1024 點表先至撑得住 2 px 弧長步进。
static inline void bg_polar(int32_t r_q8, uint16_t th, int* x, int* y) {
    const int32_t r = r_q8 >> 8;                      // r ≤ 226 ⇒ |偏移| ≤ 225 ✓
    *x = BG_C + ((int32_t)BG_COS(th) * r >> 14);
    *y = BG_C + ((int32_t)BG_SIN(th) * r >> 14);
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
    s_bg_plots = 0; s_bg_rows = 0; s_bg_pushes = 0;      // §157 落筆賬
    s_bg_pend = 0; s_bg_pb = 0; s_bg_prows = 0;          // §158 歸因欄
    s_last_window_ms = 0; s_last_burst_ms = 0;
    s_burst_r_q8 = 0; s_burst_on = 0;
    s_pb_r_q8 = 0; s_pb_drawn = 0; s_pb_phid = 0;   // §153
    // §168 掃描場：前緣角＋結清憑據一齊歸零（池先 memset 過 ⇒ 唔准留「場已畫、簿記話未畫」）
    s_pw_lead = 0; s_pw_prev = 0; s_pw_drawn = 0; s_pw_phid = 0;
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
    //   R_target = 65 + (−rssi − 35)·(222−65)/60（§157：MIN 60→65 留閘 ① 餘裕；
    //   −35 dBm ⇒ 65 px、−95 ⇒ 222 px）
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

    // §157：舊「每 40 ms 存一格 (θ,r) 歷史」整套撤走——拖尾像素改由 bg_node_pixels()
    //   喺繪製那一刻按弧長解析反算（dθ = ARC_PX·k·10430/r）。時基取樣係呢檔觀感單調
    //   嘅根因：同一格時間對應嘅**弧長**跨 8 個軌道桶差 16 倍 ⇒ 內圈變虛線、外圈叠死。
    //   解析生成另外買一條免費性質：拖尾全部同頭部共半徑 ⇒ 閘 ①（環帶）對成粒嘅
    //   取決一致，唔會再出現「頭喺帶內、尾已經出帶」嘅半截粒子。

    // —— 脈衝掃過 ⇒ 短暫閃白 ——
    if (s_burst_on) {
        const int dr = (int)((nd.r_q8 - s_burst_r_q8) >> 8);
        if (dr > -BG_BURST_EXCITE_PX && dr < BG_BURST_EXCITE_PX) {
            nd.excite_until_ms = now + BG_EXCITE_HOLD_MS;
        }
    }

    // —— §168 亮核半徑：距離三帶 → 呼吸 ±1 px → 激發 +1 px → 品牌上限 ——
    //   喺呢度一次算定、繪製同結清都讀呢個值（nd.rad／nd.prad）：呼吸係時間函數，
    //   擦除嗰一幀重新計會計出**唔同嘅半徑** ⇒ 大粒必留缺角（§153 收斂紅線）。
    const int32_t r_px = nd.r_q8 >> 8;
    int rad = (r_px <= BG_TIER_NEAR_R) ? BG_RAD_NEAR
            : (r_px <= BG_TIER_MID_R)  ? BG_RAD_MID
                                       : BG_RAD_FAR;
    // 相位：時基鋸齒（0..65535／BG_BREATH_PERIOD_MS）＋ id 哈希錯開 ⇒ 唔會成屏同步閃
    const uint16_t ph = (uint16_t)((((now % BG_BREATH_PERIOD_MS) * 65536u) / BG_BREATH_PERIOD_MS)
                                   + (uint16_t)(nd.id * 4093u));
    const int16_t sv = BG_SIN(ph);
    rad += (sv >= (int16_t)BG_BREATH_Q14) ? 1 : (sv <= -(int16_t)BG_BREATH_Q14 ? -1 : 0);
    // §168 掃描扇前緣掃過 ⇒ 都算一次 blip（雷達感：舊脈衝環係「週期性爆」，呢條係「被掃到」）
    if ((uint16_t)(s_pw_lead - nd.theta) < (uint16_t)BG_SWEEP_BLIP_TH) {
        nd.excite_until_ms = now + BG_EXCITE_HOLD_MS;
    }
    if (nd.excite_until_ms != 0 && now < nd.excite_until_ms) rad += 1;   // 被掃中＝腫一格
    const uint8_t bnd = (nd.brand < BRAND_COUNT) ? nd.brand : BRAND_UNKNOWN;
    const int cap = (int)BG_RAD_CAP[bg_clampi((int)BG_CORE_MODE[bnd], 0, 2)];
    if (rad > cap) rad = cap;
    if (rad < BG_RAD_MIN) rad = BG_RAD_MIN;   // 下限：用家判詞「要睇到大粒」⇒ 唔准退回微光
    nd.rad = (uint8_t)rad;

    // —— 可見性（推送帶聯集喺 §153 由 bg_active_band() 現計「待擦 ∪ 待畫」，
    //    唔再喺呢度積 y——level==0 嗰陣都要擦得）——
    int hx, hy;
    bg_polar(nd.r_q8, nd.theta, &hx, &hy);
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

    // —— §168 掃描扇前緣：整圈 4.2 s，幀率無關（同脈衝環一樣食 dt 而非「每幀 +定值」）——
    //   只喺 P 檔推進；退 P 之後 s_pw_lead 凍住，但 s_pw_drawn 未結清 ⇒ present() 嘅
    //   帶照舊包含待擦場像素（§153 收斂紅線：最後一筆必然擦得清，唔准留低一圈青痕）。
    if (s_gear_p) {
        s_pw_lead = (uint16_t)(s_pw_lead +
                               (uint32_t)(((uint64_t)BG_TH_FULL * dt) / BG_SWEEP_PERIOD_MS));
    }

    s_bg_frame_id++;                              // §153：幀號（self-erase 判「同幀唔准重擦」）
    s_bg_plots = 0;                               // §157：本幀落筆計數由呢一刻重新起手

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
    s_bg_plots++;                                      // §157 落筆嘗試（含擦除）
    uint16_t* px = &buf[(size_t)(y - y_base) * BG_SCREEN + x];
    if (erase) { if (*px == col) *px = 0; }            // 只認得上幀呢度寫過嘅色
    else if (*px == 0) *px = col;                      // 閘 ②：黑像素先寫（前景墨自保）
}

// §168 中點圓（一般化：圓心可給，唔再釘死喺屏幕中心）——實色圓盤由呢個一層層堆出來。
//   零三角函數、零開根號（純整數 Bresenham／中點法），8 重對稱。
static void bg_ring_at(uint16_t* buf, int y_base, int y_first, int y_last,
                       int cx, int cy, int r, uint16_t col, int erase, int* lo, int* hi) {
    if (r <= 0) { bg_put(buf, y_base, y_first, y_last, cx, cy, col, erase, lo, hi); return; }
    int x = 0, y = r, d = 3 - 2 * r;
    while (x <= y) {
        bg_put(buf, y_base, y_first, y_last, cx + x, cy - y, col, erase, lo, hi);
        bg_put(buf, y_base, y_first, y_last, cx - x, cy - y, col, erase, lo, hi);
        bg_put(buf, y_base, y_first, y_last, cx + x, cy + y, col, erase, lo, hi);
        bg_put(buf, y_base, y_first, y_last, cx - x, cy + y, col, erase, lo, hi);
        bg_put(buf, y_base, y_first, y_last, cx + y, cy - x, col, erase, lo, hi);
        bg_put(buf, y_base, y_first, y_last, cx - y, cy - x, col, erase, lo, hi);
        bg_put(buf, y_base, y_first, y_last, cx + y, cy + x, col, erase, lo, hi);
        bg_put(buf, y_base, y_first, y_last, cx - y, cy + x, col, erase, lo, hi);
        if (d < 0) { d += 4 * x + 6; }
        else       { d += 4 * (x - y) + 10; y--; }
        x++;
    }
}

// 一粒節點嘅全部像素（弧長拖尾＋圓形實粒＋兩圈光暈）。erase=0 畫／1 擦；buf==nullptr 只計 y 聯集。
//   §157：輸入由「兩條歷史陣（th[]/tr[]）」收做「一對 (θ, r)」——頭部＋拖尾每一格都係
//   bg_polar(r, θ − Δθ_k)，Δθ_k = BG_TRAIL_ARC_PX·k·10430/r ⇒ **弧距恆定、與軌道桶無關**。
//   繪製路徑同 bg_active_band() 聯集路徑食同一個函數、同一對輸入 ⇒ self-erase 幾何冇
//   第二份真相（呢度就係 §153 收斂紀律落點：改拖尾算法唔使改擦除簿記，因為簿記只記
//   「意圖嘅輸入」而唔記「輸出嘅像素」）。
//   §168 半徑照同一條紀律走：`rad` 係**輸入**之一（喺 bg_step_node 一幀算定一次），
//   呼吸係時間函數 ⇒ 上幀半徑必須記低（nd.prad）先擦得乾淨；意圖而家係
//   (θ, r, brand, level, excite, rad) 六件套。
//   ⚠ 拖尾起點由「頭位」改成「頭位外面 rad px」：粒子一但大過弧距（BG_TRAIL_ARC_PX=3），
//     尾格會成世喺圓盤覆蓋範圍內，閘 ②（黑像素先寫）構造上畫唔到 ⇒ 大粒睇落冇尾。
static void bg_node_pixels(uint16_t* buf, int y_base, int y_first, int y_last,
                           uint16_t theta, int32_t r_q8,
                           uint8_t brand, uint8_t level, uint8_t excite, uint8_t rad,
                           int erase, int* lo, int* hi) {
    const uint8_t b = (brand < BRAND_COUNT) ? brand : BRAND_UNKNOWN;
    const uint16_t* lut = BG_LUT[b];
    const int cap = (int)level - 1;                    // 淡入/淡出＝拖尾逐 k 開閘
    const int tl = BG_TRAIL_LEN[b];
    const int32_t r = r_q8 >> 8;
    int hx, hy;
    bg_polar(r_q8, theta, &hx, &hy);

    if (r > 0) {
        for (int k = 1; k < tl; k++) {                 // 拖尾（先畫尾 ⇒ 亮核永遠喺最上）
            if (k > cap) continue;                     // 比核心仲亮嘅級：淡入中未開
            // 倒退「rad ＋ k 格弧長」⇒ 角（純整數；uint16 自然回繞，減出負角照樣啱）
            const int32_t arc = (int32_t)rad + BG_TRAIL_ARC_PX * (int32_t)k;
            const uint16_t a = (uint16_t)(theta - (uint16_t)(
                (arc * (int32_t)k * (int32_t)BG_TH_PER_PX_Q0) / r));
            int x, y;
            bg_polar(r_q8, a, &x, &y);
            bg_put(buf, y_base, y_first, y_last, x, y,
                   lut[k < BG_LEVELS ? k : BG_LEVELS - 1], erase, lo, hi);
        }
    }

    // 亮核（品牌高亮：核心唔食淡出衰減 ⇒ 最低階都睇到；激發窗內＝白）
    //   §168 實色圓盤：由外殼向內逐層填（每層都係中點圓）⇒ 構造上唔會缺角；外圍兩圈
    //   用 LUT 暗級做 halo（冇 alpha 混合，鐵律 4）。每粒像素照食閘 ①（bg_in_band 逐粒
    //   判）⇒ 貼住中央禁區嗰邊只係成層縮細，唔會壓字。
    const uint16_t core = excite ? BG_COLOR_EXCITED : lut[0];
    bg_ring_at(buf, y_base, y_first, y_last, hx, hy, (int)rad + 2, lut[5], erase, lo, hi);
    bg_ring_at(buf, y_base, y_first, y_last, hx, hy, (int)rad + 1, lut[3], erase, lo, hi);
    for (int k = (int)rad; k >= 1; k--) {
        bg_ring_at(buf, y_base, y_first, y_last, hx, hy, k, core, erase, lo, hi);
    }
    bg_put(buf, y_base, y_first, y_last, hx, hy, core, erase, lo, hi);
}

// §157 中點圓（Bresenham）：每步 x+1、8 重對稱 ⇒ 周長 1 px 連續、純整數、零三角函數。
//   舊 256 步極座標查表攤唔喺周長上：r=225 ⇒ 周長 1414 px、樣本距 5.5 px，再撞 int8
//   振幅 snap ⇒ cardinal 附近最大跳 7 px（八個方位豁口，波前睇落係虛線唔係環）。
//   閘 ①／② 照經 bg_put 逐粒落（本函數唔抄第二份遮罩邏輯）。
//   §168：中點迴圈本體收做 bg_ring_at()（圓盤／度尺環都要用），呢度只留「屏幕中心」薄壳
//   ⇒ 全檔一條圓周判據，唔准出現第二份 Bresenham 抄手（§25⑦ 分岔形態）。
static void bg_circle_pts(uint16_t* buf, int y_base, int y_first, int y_last,
                          int r, uint16_t col, int erase, int* lo, int* hi) {
    bg_ring_at(buf, y_base, y_first, y_last, BG_C, BG_C, r, col, erase, lo, hi);
}

// 脈衝衝擊波：波前最亮＋兩圈回聲（三條同心中點圓）
//   ⚠ 半徑上下各留 1 px（[BG_R_IN+1, BG_R_OUT−1]＝[61,225]）：中點圓徑向誤差 ≤0.5 px，
//     落喺 60／226 呢兩個「恰好喺閘 ① 邊界」嘅半徑會俾 bg_in_band 成片彈走（host 實量
//     r=60：344 粒彈 120＝環帶一半係豁口）。回聲圈 r−6／r−12 起手嗰兩幀正正踩呢條線，
//     所以唔准只校波前。繪製同 self-erase 食同一個閘 ⇒ 彈走嘅粒構造上唔會留殘影。
static void bg_burst_pixels(uint16_t* buf, int y_base, int y_first, int y_last,
                            int r0, int erase, int* lo, int* hi) {
    for (int ring = 0; ring < 3; ring++) {
        const int r = r0 - ring * 6;
        if (r < BG_R_IN + 1 || r > BG_R_OUT - 1) continue;
        bg_circle_pts(buf, y_base, y_first, y_last, r, BG_LUT_BURST[ring], erase, lo, hi);
    }
}

// §168 雷達掃描場：前緣＋背後 12 級漸暗輻條，另外兩條分帶「度尺環」（r=118／170 虛線）。
//   全部幾何由**一個前緣角**派生（級數／步距／環位置一律編譯期常數）⇒ self-erase 簿記
//   只記 s_pw_prev 一粒 uint16，唔使記像素清單（同 §153「記意圖、唔記輸出」一條紀律）。
//   ⚠ 用條唔用實心扇：實心 32° 扇 ≈ 13,300 px／幀（結清再 ×2），係成屏光柵賬嘅數倍；
//     輻條角向隔 2.46°、徑向隔 3 px ⇒ 外沿空隙 9 px、內沿 2 px，暗色之下肉眼讀做半透扇。
//   ⚠ 色全部食品牌 LUT 以外嘅青級／暗藍級：閘 ② 係「黑像素先寫」、結清係「色對得上先擦」
//     ⇒ 扇色一但同粒子色重疊就會擦走別人像素（§152 條碼嗰類根因），呢條係硬閘唔係审美。
static void bg_field_pixels(uint16_t* buf, int y_base, int y_first, int y_last,
                            uint16_t lead, int erase, int* lo, int* hi) {
    for (int g = 0; g < 2; g++) {                      // 分帶度尺環（靜態虛線）
        const int rr = g ? BG_TIER_MID_R : BG_TIER_NEAR_R;
        int x = 0, y = rr, d = 3 - 2 * rr;
        while (x <= y) {
            const int X[8] = { BG_C + x, BG_C - x, BG_C + x, BG_C - x,
                               BG_C + y, BG_C - y, BG_C + y, BG_C - y };
            const int Y[8] = { BG_C - y, BG_C - y, BG_C + y, BG_C + y,
                               BG_C - x, BG_C - x, BG_C + x, BG_C + x };
            for (int i = 0; i < 8; i++) {
                if (((X[i] + Y[i]) & BG_TIER_DASH_MASK) == 0) {   // duty 只食座標 ⇒ 繪製／結清同口徑
                    bg_put(buf, y_base, y_first, y_last, X[i], Y[i],
                           BG_COLOR_TIER_RING, erase, lo, hi);
                }
            }
            if (d < 0) { d += 4 * x + 6; }
            else       { d += 4 * (x - y) + 10; y--; }
            x++;
        }
    }
    for (int lvl = 0; lvl < BG_SWEEP_LEVELS; lvl++) {  // 掃描輻條（級 0＝前緣）
        const uint16_t th = (uint16_t)(lead - (uint16_t)(lvl * (int)BG_SWEEP_STEP_TH));
        const int step = lvl ? BG_SWEEP_STEP_R : 2;    // 前緣徑向加密 ⇒ 條線睇落實淨
        for (int rr = BG_R_IN + 1; rr <= BG_R_OUT - 1; rr += step) {
            int x, y;
            bg_polar((int32_t)rr << 8, th, &x, &y);
            bg_put(buf, y_base, y_first, y_last, x, y, BG_LUT_SWEEP[lvl], erase, lo, hi);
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
            bg_node_pixels(buf, y_base, y_first, y_last, nd.ptheta, nd.pr_q8,
                           nd.pbrand, nd.plevel, nd.pexcite, nd.prad, 1, &lo, &hi);
            if (hi < lo || (lo >= y_first && hi <= y_last)) nd.pdrawn = 0;
        }
        if (nd.id == 0 || nd.level == 0 || !nd.visible) continue;
        // ⚠ 收斂紅線：上幀痕跡未成條結清 ⇒ 呢幀唔准畫新像素（否則 prev 被覆蓋，
        //   舊像素餘渣永遠 leak）。
        if (nd.pdrawn && nd.phid != s_bg_frame_id) continue;
        const uint8_t exc = (nd.excite_until_ms != 0 && now < nd.excite_until_ms) ? 1 : 0;
        bg_node_pixels(buf, y_base, y_first, y_last, nd.theta, nd.r_q8,
                       nd.brand, nd.level, exc, nd.rad, 0, nullptr, nullptr);
        // 記低本幀意圖（多次呼叫冪等：同色＋黑像素先寫閘 ⇒ 邊個先畫都一樣）
        nd.ptheta = nd.theta; nd.pr_q8 = nd.r_q8;
        nd.pbrand = nd.brand; nd.plevel = nd.level; nd.pexcite = exc;
        nd.prad = nd.rad;                              // §168：半徑都要入簿（呼吸會變）
        nd.phid = s_bg_frame_id; nd.pdrawn = 1;
    }

    // —— §168 掃描場（度尺環＋輻條扇）：先擦上幀前緣嘅場，再畫本幀 ——
    //   場喺粒子**之後**先畫：閘 ②（黑像素先寫）⇒ 粒子永遠壓喺扇上面，掃描線唔會啃走
    //   圓盤；結清同款道理（色對唔住就唔擦），所以場一但同粒子重疊，最多少擦一格場色，
    //   下一幀粒子結清之後場自然補返（唔會 leak：場色逐格核過，5 個品牌 LUT／脈衝／
    //   掃描 LUT 之間零重疊，見 BG_LUT_SWEEP 與 BG_COLOR_TIER_RING 註）。
    //   ⚠ 收斂紅線同節點一樣照抄，而且紅線必須在**擦之後**先判：擦成功（成條喺呢刀之內）
    //     ⇒ 同一幀就要畫新場； Snapshot 住「擦之前」嘅 pending 黎閘繪製 ⇒ 場會一幀擦、
    //     一幀畫咁交替（扇形 50% duty＝肉眼閃，而且 prows 賬會話成本冇變，實則畫一半）。
    //     呢個形頭本檔節點路徑已經有正寫法（`if (nd.pdrawn && ...) continue;` 放喺擦之後），
    //     場照抄，唔另發第二套。
    if (s_pw_drawn && s_pw_phid != s_bg_frame_id) {
        int lo = BG_SCREEN, hi = -1;
        bg_field_pixels(buf, y_base, y_first, y_last, s_pw_prev, 1, &lo, &hi);
        if (hi < lo || (lo >= y_first && hi <= y_last)) s_pw_drawn = 0;
    }
    if (s_gear_p && !(s_pw_drawn && s_pw_phid != s_bg_frame_id)) {
        bg_field_pixels(buf, y_base, y_first, y_last, s_pw_lead, 0, nullptr, nullptr);
        s_pw_prev = s_pw_lead; s_pw_phid = s_bg_frame_id; s_pw_drawn = 1;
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
    int pend = 0;                                        // §158 歸因計數
    for (int i = 0; i < BG_MAX_NODES; i++) {
        const BleStarNode& nd = s_node[i];
        if (nd.pdrawn && nd.phid != s_bg_frame_id) {     // 待擦
            pend++;
            bg_node_pixels(nullptr, 0, 0, BG_SCREEN - 1, nd.ptheta, nd.pr_q8,
                           nd.pbrand, nd.plevel, nd.pexcite, nd.prad, 1, &y0, &y1);
        }
        if (nd.id == 0 || nd.level == 0 || !nd.visible) continue;
        if (nd.pdrawn && nd.phid != s_bg_frame_id) continue;    // 呢幀構造上唔會畫 ⇒ 唔使計
        const uint8_t exc = (nd.excite_until_ms != 0 && now < nd.excite_until_ms) ? 1 : 0;
        bg_node_pixels(nullptr, 0, 0, BG_SCREEN - 1, nd.theta, nd.r_q8,
                       nd.brand, nd.level, exc, nd.rad, 0, &y0, &y1);  // 待畫
    }
    if (s_pb_drawn && s_pb_phid != s_bg_frame_id) {
        const int r = (int)(s_pb_r_q8 >> 8);
        if (BG_C - r < y0) y0 = BG_C - r;
        if (BG_C + r > y1) y1 = BG_C + r;
        s_bg_pb = 1;                                     // §158：環就係帶高嘅嫌疑人
    } else {
        s_bg_pb = 0;
    }
    // §168 掃描場入聯集：待擦／待畫**兩邊一律計**（唔學節點噉「pending 就跳過待畫」）。
    //   原因：本幀可能同時擦舊＋畫新（見 bg_paint_slice 紅線位置），只計一邊會俾帶細咗
    //   一截 ⇒ 新場前緣超出帶外嗰幾粒構造上畫唔到（一轉 4.2 s／20 fps ⇒ 每幀轉 1.4°，
    //   外沿 r=225 一切向位移 ~5 px）。帶闊啲只係多行幾行（§131：0.06 ms／行），
    //   少帶一截就係肉眼見到嘅扇形缺口——兩邊嘅代價唔對稱。
    //   ⚠ 唔准寫死 [C−225, C+225] 呢種「上界猜測」：成本大頭一直係行數唔係落筆數。
    if (s_pw_drawn && s_pw_phid != s_bg_frame_id) {
        bg_field_pixels(nullptr, 0, 0, BG_SCREEN - 1, s_pw_prev, 1, &y0, &y1);
    }
    if (s_gear_p) {
        bg_field_pixels(nullptr, 0, 0, BG_SCREEN - 1, s_pw_lead, 0, &y0, &y1);
    }
    s_bg_pend = (uint16_t)pend;                          // §158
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
    s_bg_rows = (uint16_t)(y1 - y0 + 1);          // §157 推送帶行數（成本大頭）
    s_bg_prows += (uint32_t)(y1 - y0 + 1);        // §158 累計推送行＝推送賬嘅分子
    s_bg_pushes++;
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
    out->plots         = s_bg_plots;              // §157 落筆賬
    out->rows          = s_bg_rows;
    out->pushes        = s_bg_pushes;
    out->pend          = s_bg_pend;               // §158 歸因
    out->pb            = s_bg_pb;
    out->prows         = s_bg_prows;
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
    // §168 分帶實測：用家判詞係「分近場／中距／外圍」，而枱架 ambient 全部弱訊號 ⇒ 淨睇
    //   螢幕會將「外圍帶本来就細」誤讀做「分帶冇生效」。判據同 bg_step_node 食同一對
    //   BG_TIER_* 常數（唔砌第二份閾值），口徑就係用家喺板前嗰句「邊粒屬於邊一帶」。
    int tN = 0, tM = 0, tF = 0;
    for (int i = 0; i < BG_MAX_NODES; i++) {
        const BleStarNode& nd = s_node[i];
        if (nd.id == 0 || nd.level == 0 || !nd.visible) continue;
        const int32_t r_px = nd.r_q8 >> 8;
        if (r_px <= BG_TIER_NEAR_R) tN++;
        else if (r_px <= BG_TIER_MID_R) tM++;
        else tF++;
    }
    if (arg == nullptr || arg[0] == '\0') {
        Serial.printf("[BG] ios=%d xiaomi=%d google=%d other=%d unknown=%d alive=%d vis=%d "
                      "tier=%d/%d/%d ing=%lu evict=%lu win=%lu refuse=%lu burst=%d r=%d "
                      "win_en=%d p=%d plots=%u rows=%u push=%lu pend=%u pb=%u prows=%lu\n",
                      (int)st.count[BRAND_APPLE], (int)st.count[BRAND_XIAOMI],
                      (int)st.count[BRAND_GOOGLE], (int)st.count[BRAND_OTHER_PHONE],
                      (int)st.count[BRAND_UNKNOWN], (int)st.alive,
                      BleGalaxyRadar::activeNodes(),
                      tN, tM, tF,
                      (unsigned long)st.ingested, (unsigned long)st.evicted,
                      (unsigned long)st.windows, (unsigned long)st.windowRefused,
                      (int)st.burstActive, (int)(BleGalaxyRadar::burstRadiusPx()),
                      BleGalaxyRadar::windowEnabled() ? 1 : 0,
                      BleGalaxyRadar::isActive() ? 1 : 0,
                      (unsigned)st.plots, (unsigned)st.rows,
                      (unsigned long)st.pushes,
                      (unsigned)st.pend, (unsigned)st.pb, (unsigned long)st.prows);
        return;
    }
    if (strcmp(arg, "burst") == 0) {
        BleGalaxyRadar::requestBurst();
        Serial.println("[BG] cmd: ~BLE=burst → 脈衝已排入（下一幀由 R=65 起手）");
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
//         plots= rows= push= pend= pb= prows=
//    · 「連住車時有冇餵到料」＝ing= 遞增 ＋ win=/refuse= 對帳；
//    · 「有冇拖累前景」照 [FRAMESTAT] render p50 同 [FLUSH_STAT]，唔准目測拍板；
//    · 「有冇餓死燈帶／車況鏈」＝~LED 嗰行 onAir=/yield= 同 [BLEDBG] scanCount 照舊有值；
//    · 「空幀有冇照推」＝plots=0 時 pend=/pb= 邊個非零，prows 對時間軸微分＝每秒推送行。
// ----------------------------------------------------------------------------

#endif  // HUD_BLEGALAXY
