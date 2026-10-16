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
//  編碼前提：本檔以 **UTF-8 無 BOM** 儲存，關鍵詞直接寫中文字面（唔好用
//  \xXX escape 砌——手工砌字節錯 1 粒就係靜默漏解，而且睇唔出）。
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

// 字節級找子串（唔靠 strcmp／字串編碼假設，因為入面可能有多條 UTF-8 序列）。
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
// 後面跟住係別嘅數字嗰類誤提取）。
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

// 轉向關鍵詞表。**順序即優先序**：「右轉」排最前，因為「請右轉，進入XX路」
// 同時含「進入」（路名）同「右轉」；「靠左／靠右」亦會同「直行」共現——
// 順序亂就係指錯方向（舊版同樣紀律，逐條保留）。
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

// ---- 車主簡報（功能三：iOS 捷徑自動化合成的 `[HUD]` 前綴通知）------------------
// 來源同一條 ANCS 字串通道，語義完全唔係導航 ⇒ 一定要喺高德解析**之前**分流，
// 否則「15:30 專案會議」嘅數字會被 naviParseDistance 當距離食走。
// 格式（用家拍板）：`[HUD] <天氣> | <行程>`，分隔符接受半形 `|`、全形 `｜`、換行。
struct NaviBrief {
    char weather[96];    // 第一段：UTF-8，截到完整字元邊界
    char schedule[96];   // 第二段：冇第二段的行程就係空＋scheduleHit=false
    bool weatherHit;
    bool scheduleHit;
};

static inline void naviBriefReset(NaviBrief* o) {
    o->weather[0] = '\0';
    o->schedule[0] = '\0';
    o->weatherHit = o->scheduleHit = false;
}

// 前綴識別：回傳「前綴之後嘅起始 offset」；0 ⇒ 無前綴。
// ⚠ 前綴字面一律直接寫（同檔頭紀律：escape 砌 byte 錯一粒＝靜默唔認，睇唔出）。
static inline size_t naviHudBriefPrefixSkip(const char* s, size_t len) {
    size_t i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\r' || s[i] == '\n')) ++i;
    if (len - i >= 5 && memcmp(s + i, "[HUD]", 5) == 0) return i + 5;
    if (len - i >= 9 && memcmp(s + i, "【HUD】", 9) == 0) return i + 9;
    return 0;
}

// 段內trim（頭尾空白／全形空白／CR）＋ UTF-8 邊界安全截斷。回傳 false ⇒ 空段。
static inline bool naviBriefTakeSegment(const char* s, size_t len,
                                        char* dst, size_t cap) {
    size_t a = 0, b = len;
    while (a < b && (s[a] == ' ' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    // 頭尾都退全形空格 U+3000（3 byte；逐粒字面比對，唔砌 hex）
    while (b - a >= 3 && memcmp(s + a, "　", 3) == 0) a += 3;
    while (b - a >= 3 && memcmp(s + b - 3, "　", 3) == 0) b -= 3;
    size_t n = b - a;
    if (n == 0) { dst[0] = '\0'; return false; }
    if (n > cap - 1) n = naviUtf8Floor(s, a + cap - 1) - a;
    if (n == 0) { dst[0] = '\0'; return false; }
    memcpy(dst, s + a, n);
    dst[n] = '\0';
    return true;
}

// 食「已經帶前綴嘅一段文字」。回傳 true ⇒ 呢則屬車主簡報（呼叫端唔准再落高德路）。
// 三段以上 ⇒ 第二個分隔符之後全部歸行程（簡報唔擬多段結構，保留原文比切碎片有用）。
// 分段主體（前綴之後先至落到呢度）：半形 `|`(0x7C)／換行逐字節安全（UTF-8
// 延續字節一律 ≥0x80，唔可能撞出假分隔）；全形 `｜` 3 byte 字面比對。
static inline void naviBriefSplitBody(const char* body, size_t blen, NaviBrief* out) {
    size_t sep = blen, adv = 0;
    for (size_t i = 0; i < blen; ++i) {
        if (body[i] == '|' || body[i] == '\n') { sep = i; adv = 1; break; }
        if (i + 3 <= blen && memcmp(body + i, "｜", 3) == 0) { sep = i; adv = 3; break; }
    }
    out->weatherHit = naviBriefTakeSegment(body, sep,
                                           out->weather, sizeof(out->weather));
    if (sep + adv < blen) {
        out->scheduleHit = naviBriefTakeSegment(body + sep + adv, blen - sep - adv,
                                                out->schedule, sizeof(out->schedule));
    }
}

static inline bool naviParseHudBrief(const char* text, size_t len, NaviBrief* out) {
    naviBriefReset(out);
    const size_t skip = naviHudBriefPrefixSkip(text, len);
    if (skip == 0) return false;
    if (skip >= len) return true;                 // 得前綴冇內容：照判簡報（空卡），唔准流入高德
    naviBriefSplitBody(text + skip, len - skip, out);
    return true;
}

// title／body 兩欄版本（ANCS 入口用）：邊欄有前綴就用邊欄；前綴淨喺 title 而
// title 冇內容 ⇒ 內容改食 body（捷徑好易寫成「標題 [HUD]／內文細節」，內文照樣分段）。
static inline bool naviParseHudBriefPair(const char* title, size_t tlen,
                                         const char* body, size_t blen,
                                         NaviBrief* out) {
    if (naviHudBriefPrefixSkip(body, blen) > 0)
        return naviParseHudBrief(body, blen, out);
    if (naviHudBriefPrefixSkip(title, tlen) > 0) {
        NaviBrief t;
        if (naviParseHudBrief(title, tlen, &t) && (t.weatherHit || t.scheduleHit)) {
            *out = t;
            return true;
        }
        naviBriefReset(out);
        naviBriefSplitBody(body, blen, out);
        return true;
    }
    naviBriefReset(out);
    return false;
}

#endif  // TITA_NAVI_TEXT_H
