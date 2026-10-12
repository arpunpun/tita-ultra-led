// ============================================================================
//  NaviText.h — 高德通知文字解析（純函式，PC 可直接編譯）
//  ----------------------------------------------------------------------------
//  分層紀律同 `LedLink`／`Raw76Codec`：本檔只食 <cstdint>/<cstring>，
//  冇 Arduino／NimBLE／LVGL 依賴 ⇒ 同一條碼可以喺 PC 上同參考實作逐條對撞。
//
//  ⚠ 唔好改返 std::regex：舊版（b380c4b^ 嘅 NaviANCS.cpp）用三條 regex，
//  體積歸因量到 regex＋其 locale 依賴一次過拉進 **173,989 B** libstdc++
//  （ANCS 功能本身只使 43,483 B）。呢度手寫就係為咗回收嗰 174 KB。
//
//  編碼前提：本檔以 **UTF-8 無 BOM** 儲存，关键词直接寫中文字面（唔好用
//  \xXX escape 砌——手工砌字节錯 1 粒就係靜默漏解，而且睇唔出）。
//  簡／繁兩邊都收，因為高德文案跟手機系統語言走。
//
//  資料源係 iOS ANCS 推出嚟嘅**字串**，唔係結構化欄位 ⇒ 文案一改就會漏解。
//  漏解嘅保守行為：維持上一輪（唔歸零），唔會亂指方向。
// ============================================================================
#ifndef TITA_NAVI_TEXT_H
#define TITA_NAVI_TEXT_H

#include <cstdint>
#include <cstring>

enum NaviTurn : uint8_t {
    NAVI_TURN_NONE = 0,
    NAVI_TURN_STRAIGHT,
    NAVI_TURN_LEFT,
    NAVI_TURN_RIGHT,
    NAVI_TURN_LEFT_FRONT,
    NAVI_TURN_RIGHT_FRONT,
    NAVI_TURN_U_TURN,
    NAVI_TURN_ROUNDABOUT,
    NAVI_TURN_DESTINATION
};

struct NaviLite {
    // 「未命中」一律 0／NONE／-1，唔好同合法值混：
    //   distanceM = -1 ⇒ 呢則通知冇距離（顯示端照留上一輪）
    //   speedLimit = 0 ⇒ 冇限速（限速牌唔顯示）
    // hit 旗寫明邊格係「呢則通知真係有」，令呼叫端分得出「冇講」定「講咗 0」。
    NaviTurn action;
    int32_t  distanceM;
    int16_t  speedLimit;
    char     road[48];      // UTF-8，截到完整字元邊界
    bool     turnHit;
    bool     distHit;
    bool     limitHit;
    bool     roadHit;
};

static inline void naviLiteReset(NaviLite* o) {
    o->action = NAVI_TURN_NONE;
    o->distanceM = -1;
    o->speedLimit = 0;
    o->road[0] = '\0';
    o->turnHit = o->distHit = o->limitHit = o->roadHit = false;
}

// 字节級找子串（唔靠 strcmp／字串編碼假設，因為入面可能有多條 UTF-8 序列）。
static inline const char* naviFind(const char* hay, size_t hayLen, const char* needle) {
    const size_t n = strlen(needle);
    if (n == 0 || hayLen < n) return nullptr;
    for (size_t i = 0; i + n <= hayLen; ++i) {
        if (memcmp(hay + i, needle, n) == 0) return hay + i;
    }
    return nullptr;
}

// 截斷點回退到 UTF-8 字元起點：喺任何位置切開多字節字元，渲染端會出豆腐塊，
// 而且半截序列會令後面成串錯位。
static inline size_t naviUtf8Floor(const char* s, size_t pos) {
    size_t i = pos;
    while (i > 0 && ((uint8_t)s[i] & 0xC0) == 0x80) --i;
    return i;
}

// 「限速」→ 跳半形／全形空白 → 1–3 位數字；合理域 10–200 先收（防「限速」
// 後面跟住係别嘅數字嗰類誤提取）。
static inline bool naviParseLimit(const char* s, size_t len, int* out) {
    const char* p = naviFind(s, len, "限速");
    if (!p) return false;
    size_t used = (size_t)(p - s) + strlen("限速");
    while (used < len) {
        if (s[used] == ' ') { ++used; continue; }
        if (len - used >= 3 && memcmp(s + used, "　", 3) == 0) { used += 3; continue; } // 全形空格 U+3000
        break;
    }
    if (used >= len || s[used] < '0' || s[used] > '9') return false;
    int v = 0, digits = 0;
    while (used < len && s[used] >= '0' && s[used] <= '9' && digits < 3) {
        v = v * 10 + (s[used] - '0');
        ++used; ++digits;
    }
    if (v < 10 || v > 200) return false;
    *out = v;
    return true;
}

// 「350米」／「1.2公里」／「300 m」／「1.5 km」：第一個**帶單位**嘅數字。
// ⚠ 單位順序一定要「公里」先於「米」：「1.2公里」尾嘟都食到「米」，
//   先試「米」會將 1.2 公里講成 2 米（呢個係本函式最易寫錯嘅一點）。
static inline bool naviParseDistance(const char* s, size_t len, int* outMeters) {
    for (size_t i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '9') continue;
        double val = 0.0;
        size_t j = i;
        while (j < len && s[j] >= '0' && s[j] <= '9') { val = val * 10 + (s[j] - '0'); ++j; }
        bool decimal = false;
        if (j + 1 < len && s[j] == '.' && s[j + 1] >= '0' && s[j + 1] <= '9') {
            decimal = true;
            ++j;
            double scale = 0.1;
            while (j < len && s[j] >= '0' && s[j] <= '9') { val += (s[j] - '0') * scale; scale *= 0.1; ++j; }
        }
        size_t k = j;
        while (k < len && s[k] == ' ') ++k;                 // 容納「300 米」
        if (k + 6 <= len && memcmp(s + k, "公里", 6) == 0) { *outMeters = (int)(val * 1000.0 + 0.5); return true; }
        if (k + 3 <= len && memcmp(s + k, "米", 3) == 0)    { *outMeters = (int)(val + 0.5); return true; }
        if (k < len && (s[k] == 'm' || s[k] == 'M'))        { *outMeters = (int)(val + 0.5); return true; }
        if (k + 1 < len && (s[k] == 'k' || s[k] == 'K') &&
            (s[k + 1] == 'm' || s[k + 1] == 'M'))           { *outMeters = (int)(val * 1000.0 + 0.5); return true; }
        if (decimal) continue;   // 純小數冇單位 ⇒ 大概唔係距離，攞後面有單位嘅數字
    }
    return false;
}

// 轉向关键词表。**順序即優先序**：「右轉」排最前，因為「請右轉，進入XX路」
// 同時含「進入」（路名）同「右轉」；「靠左／靠右」亦會同「直行」共現——
// 順序乱就係指錯方向（舊版同樣紀律，逐條保留）。
static inline bool naviParseTurn(const char* s, size_t len, NaviTurn* out) {
    struct Key { const char* word; NaviTurn act; };
    static const Key kKeys[] = {
        {"右转", NAVI_TURN_RIGHT}, {"右轉", NAVI_TURN_RIGHT},
        {"左转", NAVI_TURN_LEFT},  {"左轉", NAVI_TURN_LEFT},
        {"掉头", NAVI_TURN_U_TURN}, {"掉頭", NAVI_TURN_U_TURN},
        {"靠左", NAVI_TURN_LEFT_FRONT}, {"左前方", NAVI_TURN_LEFT_FRONT},
        {"靠右", NAVI_TURN_RIGHT_FRONT}, {"右前方", NAVI_TURN_RIGHT_FRONT},
        {"环岛", NAVI_TURN_ROUNDABOUT}, {"環島", NAVI_TURN_ROUNDABOUT},
        {"到达", NAVI_TURN_DESTINATION}, {"到達", NAVI_TURN_DESTINATION},
        {"终点", NAVI_TURN_DESTINATION}, {"終點", NAVI_TURN_DESTINATION},
        {"直行", NAVI_TURN_STRAIGHT},
        {"沿当前道路", NAVI_TURN_STRAIGHT}, {"沿當前道路", NAVI_TURN_STRAIGHT},
    };
    for (const Key& k : kKeys) {
        if (naviFind(s, len, k.word)) { *out = k.act; return true; }
    }
    return false;
}

// ---- 主入口 ------------------------------------------------------------------
// title 而家只用嚟判斷係唔係高德（呼叫端做），本函式淨食 body。
static inline void naviParseAmapText(const char* body, size_t bodyLen, NaviLite* out) {
    naviLiteReset(out);
    if (body == nullptr || bodyLen == 0) return;

    out->turnHit = naviParseTurn(body, bodyLen, &out->action);

    if (naviParseDistance(body, bodyLen, &out->distanceM)) out->distHit = true;

    int lim = 0;
    if (naviParseLimit(body, bodyLen, &lim)) { out->speedLimit = (int16_t)lim; out->limitHit = true; }

    // 路名：「进入／進入」→ 截到空白／半形逗號／讀號／句號／全形逗號／行尾
    const char* p = naviFind(body, bodyLen, "进入");
    if (!p) p = naviFind(body, bodyLen, "進入");
    if (!p) return;
    size_t s2 = (size_t)(p - body) + strlen("进入");
    size_t e = s2;
    while (e < bodyLen) {
        if (body[e] == ' ' || body[e] == ',' || body[e] == ';') break;
        // 全形標點一律同字面比對（砌 hex 錯一粒就係靜默唔截，睇唔出）：
        // 、 。 ， ； 全部 3 byte UTF-8
        if (e + 3 <= bodyLen &&
            (memcmp(body + e, "、", 3) == 0 || memcmp(body + e, "。", 3) == 0 ||
             memcmp(body + e, "，", 3) == 0 || memcmp(body + e, "；", 3) == 0)) break;
        ++e;
    }
    size_t take = e - s2;
    const size_t room = sizeof(out->road) - 1;
    if (take > room) take = naviUtf8Floor(body, s2 + room) - s2;
    if (take > 0) {
        memcpy(out->road, body + s2, take);
        out->road[take] = '\0';
        out->roadHit = true;
    }
}

#endif  // TITA_NAVI_TEXT_H
