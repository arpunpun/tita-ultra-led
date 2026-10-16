// ============================================================================
//  tests/test_navi_text.cpp — `src/NaviText.h` 嘅 host 側單元測試
//  ----------------------------------------------------------------------------
//  運行：`python tools/run_navi_text_tests.py`（自動揀 g++／clang／zig c++）。
//  紀律：本檔**只准** include NaviText.h＋stdlib——NaviText.h 檔頭承諾冇
//  Arduino／NimBLE／LVGL 依賴，呢支測試就係嗰條承諾嘅守門人：一日有人
//  喺 parser 引入板依賴，呢度即刻編譯唔到。
//
//  覆蓋：
//    ① `[HUD]`／`【HUD】` 前綴識別＋半形|／全形｜／換行分段＋三段合併
//    ② title/body 兩欄分流（ANCS 入口語義）
//    ③ UTF-8 邊界安全截斷（95 B cap 之下唔准出半截字元）
//    ④ 高德解析回歸（加咗簡報程式碼之後 naviParseAmapText 逐值冇變）
//  ⚠ 輸入 fixture 入面嘅簡體字（右转／进入／多云…）係刻意保留：佢模擬 iOS 實發
//  嘅字串，日後做字形校對時唔准「校繁」，改咗就等於測唔著實況。
// ============================================================================
#include "NaviText.h"

#include <cstdio>
#include <cstring>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond) do {                                          \
    if (cond) { ++g_pass; } else {                                \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        ++g_fail;                                                 \
    }                                                             \
} while (0)

// 砌測試輸入用：字面長度由 strlen 現計，唔准手砌數字（手工砌 byte 數錯一粒，
// 測試會「通過」但測嘅係另一條輸入）。回傳新寫入位置。
static size_t appendLiteral(char* buf, size_t off, const char* lit) {
    const size_t n = strlen(lit);
    memcpy(buf + off, lit, n);
    return off + n;
}

// 逐字節掃 UTF-8 結構：字元長度 1..4，延續字節必須 10xxxxxx。
// 截斷出半截序列 ⇒ 呢度必炸（渲染端就係靠呢條先至唔出豆腐塊）。
static bool utf8Valid(const char* s) {
    const size_t n = strlen(s);
    size_t i = 0;
    while (i < n) {
        const uint8_t c = (uint8_t)s[i];
        size_t want;
        if (c < 0x80)       want = 1;
        else if (c < 0xE0)  want = 2;
        else if (c < 0xF0)  want = 3;
        else if (c < 0xF8)  want = 4;
        else return false;              // 5/6 byte 序列＝非法
        if (i + want > n) return false; // 尾段被切走＝非法
        for (size_t k = 1; k < want; ++k)
            if (((uint8_t)s[i + k] & 0xC0) != 0x80) return false;
        i += want;
    }
    return true;
}

static void t_prefix_forms(void) {
    NaviBrief b;
    // ① 半形前綴＋半形分隔
    CHECK(naviParseHudBrief("[HUD] 26°C 多云 | 15:30 專案會議",
                            strlen("[HUD] 26°C 多云 | 15:30 專案會議"), &b));
    CHECK(b.weatherHit && b.scheduleHit);
    CHECK(strcmp(b.weather, "26°C 多云") == 0);
    CHECK(strcmp(b.schedule, "15:30 專案會議") == 0);

    // ② 全形前綴＋全形分隔
    CHECK(naviParseHudBrief("【HUD】26°C 多云｜10:00 牙醫",
                            strlen("【HUD】26°C 多云｜10:00 牙醫"), &b));
    CHECK(b.weatherHit && b.scheduleHit);
    CHECK(strcmp(b.weather, "26°C 多云") == 0);
    CHECK(strcmp(b.schedule, "10:00 牙醫") == 0);

    // ③ 冇分隔 ⇒ 淨行程段空，天氣照收
    CHECK(naviParseHudBrief("[HUD] 26°C 晴", strlen("[HUD] 26°C 晴"), &b));
    CHECK(b.weatherHit && !b.scheduleHit);
    CHECK(strcmp(b.weather, "26°C 晴") == 0);

    // ④ 前頭空白跳過
    CHECK(naviParseHudBrief("   [HUD] 多雲 26 度", strlen("   [HUD] 多雲 26 度"), &b));
    CHECK(b.weatherHit && strcmp(b.weather, "多雲 26 度") == 0);

    // ⑤ 淨前綴＝空簡報：照判「屬簡報」（分流要成立），但兩段皆 false
    CHECK(naviParseHudBrief("[HUD]", strlen("[HUD]"), &b));
    CHECK(!b.weatherHit && !b.scheduleHit);

    // ⑥ 三段以上 ⇒ 第二個分隔符之後全部歸行程（唔碎片化）
    CHECK(naviParseHudBrief("[HUD] 26°C | 15:30 專案會議 | 18:00 返程",
                            strlen("[HUD] 26°C | 15:30 專案會議 | 18:00 返程"), &b));
    CHECK(strcmp(b.weather, "26°C") == 0);
    CHECK(strcmp(b.schedule, "15:30 專案會議 | 18:00 返程") == 0);

    // ⑦ 換行分段
    CHECK(naviParseHudBrief("[HUD] 26°C\n09:00 晨會", strlen("[HUD] 26°C\n09:00 晨會"), &b));
    CHECK(strcmp(b.weather, "26°C") == 0);
    CHECK(strcmp(b.schedule, "09:00 晨會") == 0);

    // ⑧ 非簡報一律 false（唔准搶食普通通知）
    CHECK(!naviParseHudBrief("请在500米后右转", strlen("请在500米后右转"), &b));
    CHECK(!naviParseHudBrief("[Hud] 大細寫唔匹配", strlen("[Hud] 大細寫唔匹配"), &b));
}

static void t_pair_routing(void) {
    NaviBrief b;
    // body 帶前綴 ⇒ 食 body
    CHECK(naviParseHudBriefPair("捷徑", strlen("捷徑"),
                                "[HUD] 多雲 26度 | 14:00 會議",
                                strlen("[HUD] 多雲 26度 | 14:00 會議"), &b));
    CHECK(b.weatherHit && b.scheduleHit);

    // title 帶前綴＋有內容 ⇒ 食 title
    CHECK(naviParseHudBriefPair("[HUD] 晴 30°C | 08:30 取車",
                                strlen("[HUD] 晴 30°C | 08:30 取車"),
                                "(iOS 通知無內文)", strlen("(iOS 通知無內文)"), &b));
    CHECK(strcmp(b.weather, "晴 30°C") == 0);
    CHECK(strcmp(b.schedule, "08:30 取車") == 0);

    // title 淨前綴、內文冇前綴 ⇒ 內容改食 body 並且**照樣分段**（成條通知仍判簡報）
    CHECK(naviParseHudBriefPair("[HUD]", strlen("[HUD]"),
                                "26°C 多云 | 15:30 專案會議",
                                strlen("26°C 多云 | 15:30 專案會議"), &b));
    CHECK(strcmp(b.weather, "26°C 多云") == 0);
    CHECK(strcmp(b.schedule, "15:30 專案會議") == 0);

    // 兩欄都冇前綴 ⇒ false（高德路唔受影響）
    CHECK(!naviParseHudBriefPair("高德地圖", strlen("高德地圖"),
                                 "500米后右转", strlen("500米后右转"), &b));
}

static void t_utf8_truncation(void) {
    // 整 200 個「會」(3 B) 塞入行程段：cap 95 B ⇒ 截到 93 B（31 字）為準，
    // 重點係**截完必須仍係合法 UTF-8**（半截延續字節＝渲染豆腐塊＋後面成串錯位）。
    char in[4 + 2 + 640];
    size_t n = appendLiteral(in, 0, "[HUD] 晴 | ");
    for (int i = 0; i < 200; ++i) { memcpy(in + n, "會", 3); n += 3; }
    in[n] = '\0';

    NaviBrief b;
    CHECK(naviParseHudBrief(in, n, &b));
    CHECK(b.weatherHit);
    CHECK(b.scheduleHit);
    CHECK(strlen(b.schedule) <= 95);
    CHECK(utf8Valid(b.schedule));
    CHECK(utf8Valid(b.weather));

    // 邊界特偵：cap-1=95，95/3=31.67 ⇒ floor 返 31 字＝93 B，唔准留 2 粒延續字節
    CHECK(strlen(b.schedule) == 93);
}

static void t_amap_regression(void) {
    // §S2 紀律：加咗簡報段之後，高德逐值冇變（同 feature branch 實測值對撞）
    NaviLite p;
    naviParseAmapText("请在500米后右转进入深南大道", strlen("请在500米后右转进入深南大道"), &p);
    CHECK(p.turnHit && p.action == NAVI_TURN_RIGHT);
    CHECK(p.distHit && p.distanceM == 500);
    CHECK(p.roadHit && strcmp(p.road, "深南大道") == 0);

    naviParseAmapText("前方限速120，沿当前道路直行", strlen("前方限速120，沿当前道路直行"), &p);
    CHECK(p.limitHit && p.speedLimit == 120);
    CHECK(p.turnHit && p.action == NAVI_TURN_STRAIGHT);

    // 全形分隔＋「1.2公里」：公里要食喺米前面（舊教訓逐條保留）
    naviParseAmapText("1.2公里后掉头", strlen("1.2公里后掉头"), &p);
    CHECK(p.distHit && p.distanceM == 1200);
    CHECK(p.turnHit && p.action == NAVI_TURN_U_TURN);

    // 路名超 47 B ⇒ naviUtf8Floor 截斷照舊合法
    char in2[8 + 3 * 40 + 1];
    size_t k = appendLiteral(in2, 0, "进入");
    for (int i = 0; i < 40; ++i) { memcpy(in2 + k, "路", 3); k += 3; }
    in2[k] = '\0';
    naviParseAmapText(in2, k, &p);
    CHECK(p.roadHit);
    CHECK(strlen(p.road) <= 47);
    CHECK(utf8Valid(p.road));
}

int main(void) {
    t_prefix_forms();
    t_pair_routing();
    t_utf8_truncation();
    t_amap_regression();
    printf("test_navi_text: pass=%d fail=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
