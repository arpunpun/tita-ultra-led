// ============================================================================
//  NaviANCS.cpp — iPhone ANCS GATT client（訂閱導航通知）
//  ----------------------------------------------------------------------------
//  母本：舊工作區 `b380c4b^:src/NaviANCS.cpp`（719 行，§48 治理後最終態）。
//  移植時對現行碼（§124）改咗四件事，逐條寫明點解：
//
//  1. **唔開專屬任務**：舊版 `xTaskCreatePinnedToCore(..., 6144, ..., Core 0)`
//     同渲染鏈同核，正正係 §45.8/§48 抖動嘅結構性原因。現行紀律（見 main.cpp
//     `ledLinkTick()` 嗰段）係「tick 掛 taskReadSerial，唔再養多支棧」——
//     內部 SRAM 得返 ~36 KB，再食 6 KB 棧會擠迫 xTaskCreate。
//     ⇒ 得不償失嘅代價：connect() 喺本任務入面係**阻塞**呼叫，所以一定要
//       有行車閘（下面 naviAncsSetDriveGate），而且計入 §98 [RXSTALL] 攔。
//
//  2. **回調每輪起掃前自己重設**：廢除舊版 `ancsRestoreScanCallbacks()` 交還
//     機制。原因：`NimBLEScan` 係全域單例、得一根回調指標，舊設計「註冊一次＋
//     別人用完交還」要三個消費者互相配合，少一個勾就靜默失聰。現行 TeslaSerial
//     （startNimBleFallbackScan）同 LedLink（LED_IDLE）本來就已經每輪自己重設
//     ⇒ ANCS 跟同一個紀律，三方各自為政、冇狀態要交還。
//
//  3. **唔使 std::regex**：解析改落 `NaviText.h` 手寫（回收 +173,989 B
//     libstdc++ regex＋locale 連帶稅，見 NaviText.h 檔頭）。
//
//  4. **Phase A 只取證，唔渲染**：本檔收通知→解析→落日誌，版面一律冇碰。
//     因為呢條鏈嘅生死問題係「高德喺 iPhone 會唔會真係 post 導航通知」
//     （舊版由 2026‑09‑12 跑到 10‑05 被刪，§6.3 白紙黑字承認**從未做過
//     iPhone 端到端驗證**）。通知都收唔到，渲染寫幾多都係白寫。
//     ⇒ `naviNotifCount` 就係呢條生死線嘅讀數：0 ⇒ 源頭冇嘢；>0 ⇒ 先值得落版面。
// ============================================================================
#include "HudFeatures.h"

#if HUD_NAV_ANCS

#include "NaviANCS.h"
#include <NimBLEDevice.h>       // 分支舊碼靠 TeslaSerial.h 傳入；現行版已抽走 ⇒ 自己帶明
#include "TeslaSerial.h"      // 讓路判據：getBleDiag()／getStatus().isLinked
#include <cstdio>
#include <cstring>
#include <cstdlib>            // naviAmsInjectTest 嘅 strtol（枱架注入先至用）

// ---- ANCS 協定常數（Apple 官方定義，唔可以改）--------------------------------
#define ANCS_SERVICE_UUID        "7905F431-B5CE-4E99-A40F-4B1E122D00D0"
#define ANCS_NOTIF_SOURCE_UUID   "9FBF120D-6301-42D9-8C58-25E699A21DBD"
#define ANCS_CONTROL_POINT_UUID  "69D1D8F3-45E1-49A8-9821-9BBDFDAAD9D9"
#define ANCS_DATA_SOURCE_UUID    "22EAC6E9-24D6-4BB5-BE44-B36ACE7C7BFB"

#define ANCS_EVENT_ADDED                     0
#define ANCS_CMD_GET_NOTIFICATION_ATTRIBUTES 0
#define ANCS_ATTR_TITLE                      1
#define ANCS_ATTR_MESSAGE                    3

// 請求上限：Title 24 + Message 120，連標頭 12 B 共 156 B。
// 骨幹已 `NimBLEDevice::setMTU(512)`（HudBleServer.cpp），協商到 247/512 都夠。
#define ANCS_MAX_TITLE_LEN   24
#define ANCS_MAX_MESSAGE_LEN 120

// ---- 節拍／讓路／退避（全部承自舊版 §48 實測值，唔好憑感覺調）--------------
// 舊版實測事故形態：只憑廠商碼 0x4C,0x00 揀候選 ⇒ 任何 Apple 週邊都中，
// 「Found candidate → Service not found → Disconnected」以 **約 2 秒** 週期無限重播，
// 同輪 [Tesla] 解碼行恆 0、fps 恆 1.00。收斃條件係下面四條一齊生效。
constexpr uint32_t ANCS_TICK_MS             = 100;
constexpr uint32_t ANCS_BACKOFF_INIT_MS     = 5000;
constexpr uint32_t ANCS_BACKOFF_MAX_MS      = 30000;
constexpr uint32_t ANCS_CONNECT_THROTTLE_MS = 30000;   // 兩次 connect() 最小間隔
constexpr uint32_t ANCS_BLACKLIST_TTL_MS    = 600000;  // 10 分鐘唔再碰同一部
constexpr size_t   ANCS_BLACKLIST_MAX       = 8;
constexpr int8_t   ANCS_MIN_RSSI            = -60;     // 只碰「喺身邊」嘅裝置
constexpr uint32_t ANCS_SCAN_ON_MS          = 10000;
constexpr uint32_t ANCS_SCAN_OFF_MS         = 20000;
constexpr uint32_t ANCS_TX_SCAN_GUARD_MS    = 8000;    // 發射器掃描窗口保護時限
constexpr uint32_t ANCS_LINKED_RECHECK_MS   = 60000;

// ---- 狀態 -------------------------------------------------------------------
enum AncsState : uint8_t {
    ANCS_IDLE = 0,
    ANCS_SCANNING,
    ANCS_CONNECTING,
    ANCS_READY,
    ANCS_BACKOFF,
    ANCS_REST
};

static AncsState  s_state = ANCS_IDLE;
static uint32_t   s_stateMs = 0;
static uint32_t   s_backoffMs = ANCS_BACKOFF_INIT_MS;
static uint32_t   s_lastTickMs = 0;
static bool       s_found = false;
static NimBLEAddress s_targetAddr;
static char       s_targetAddrStr[18] = "";
static NimBLEClient* s_client = nullptr;
static NimBLERemoteCharacteristic* s_controlPoint = nullptr;
static NimBLERemoteCharacteristic* s_dataSource = nullptr;
static uint32_t   s_lastConnectAttemptMs = 0;
static uint32_t   s_lastLinkedCheckMs = 0;
static bool       s_carLinkedNow = false;
static bool       s_driveGate = false;
static bool       s_connected = false;

static NaviLite   s_last;
static uint32_t   s_lastUpdateMs = 0;
static uint32_t   s_notifCount = 0;
static uint32_t   s_amapNotifCount = 0;

// 車主簡報 mailbox（功能三）：BLE 回調（Core 0 nimble_host）只寫呢三樣，
// UI（Core 1）輪詢拷貝——同 s_last 一條口徑，冇 queue、冇新任務。
static NaviBrief  s_brief;
static uint32_t   s_briefSeq = 0;         // 每收一條 +1：UI 靠變號判「新報」
static uint32_t   s_briefUpdateMs = 0;

// 黑名單：用定長字元陣而唔係 std::string/vector——內部 SRAM 得返 ~36 KB，
// 呢度冇必要為 8 條目養堆分配器。
struct AncsBad { char addr[18]; uint32_t untilMs; };
static AncsBad s_bad[ANCS_BLACKLIST_MAX];
static size_t  s_badN = 0;

static bool ancsBlacklisted(const char* addr, uint32_t now) {
    for (size_t i = s_badN; i-- > 0;) {
        // 用「有符號差值」判過期，唔可以寫 `now >= untilMs`：millis 回捲時
        // untilMs 可以係未來值，裸比較會把條目當永久有效。
        if ((int32_t)(s_bad[i].untilMs - now) > 0) continue;   // 未過期
        s_bad[i] = s_bad[s_badN - 1];                          // 過期 ⇒ 就地清
        --s_badN;
    }
    for (size_t i = 0; i < s_badN; ++i) {
        if (strcmp(s_bad[i].addr, addr) == 0) return true;
    }
    return false;
}

static void ancsBlacklistAdd(const char* addr, uint32_t now, const char* why) {
    for (size_t i = 0; i < s_badN; ++i) {
        if (strcmp(s_bad[i].addr, addr) == 0) { s_bad[i].untilMs = now + ANCS_BLACKLIST_TTL_MS; return; }
    }
    if (s_badN >= ANCS_BLACKLIST_MAX) {          // 最舊嘅先淘汰
        for (size_t i = 1; i < s_badN; ++i) s_bad[i - 1] = s_bad[i];
        --s_badN;
    }
    strncpy(s_bad[s_badN].addr, addr, sizeof(s_bad[s_badN].addr) - 1);
    s_bad[s_badN].addr[sizeof(s_bad[s_badN].addr) - 1] = '\0';
    s_bad[s_badN].untilMs = now + ANCS_BLACKLIST_TTL_MS;
    ++s_badN;
    Serial.printf("[ANCS] 黑名單 %s（%s）10 分鐘內唔再重試\n", addr, why);
}

// 發射器已連線 ⇒ 車況鏈郁緊，唔准 ANCS 郁 radio（READY 除外，已訂閱唔使再掃）。
static bool ancsCarLinked(uint32_t now) {
    if (s_lastLinkedCheckMs == 0 ||
        (uint32_t)(now - s_lastLinkedCheckMs) >= ANCS_LINKED_RECHECK_MS) {
        s_lastLinkedCheckMs = now;
        s_carLinkedNow = g_TeslaSerial.getStatus().isLinked;
    }
    return s_carLinkedNow;
}

// 發射器／燈帶正喺同一個全域 NimBLEScan 掃緊 ⇒ 呢一步乜都唔做。
// 呢條係「唯一免修硬體嘅車況路徑」，剪唔得。
static bool ancsScanBusyByOthers() {
    const BleDiagnostics d = g_TeslaSerial.getBleDiag();
    if ((d.state == BLE_SCANNING || d.state == BLE_CONNECT_SCAN) &&
        d.stateElapsedMs < ANCS_TX_SCAN_GUARD_MS) return true;
    NimBLEScan* scan = NimBLEDevice::getScan();
    return scan && scan->isScanning();
}

// ---- 解析＋取證日誌 ----------------------------------------------------------
static void naviApplyParsed(const NaviLite& p) {
    s_last = p;
    s_lastUpdateMs = millis();
    Serial.printf("[NAV] action=%d dist=%dm limit=%d road=%s (hit t%d d%d l%d r%d)\n",
                  (int)p.action, (int)p.distanceM, (int)p.speedLimit,
                  p.road[0] ? p.road : "-",
                  p.turnHit, p.distHit, p.limitHit, p.roadHit);
}

// 文字層面判「係咪高德」：舊版假設 title 恆為「高德地图」，但 iOS 顯示嘅 app 名
// 會跟系統語言／顯示名變（「AMAP」「高德地圖」「Amap」）。取證階段先寬進：
// 任何通知都落一行，係咪高德靠關鍵詞＋title 兩者湊，唔好憑 title 一句就丟。
static bool naviLooksLikeAmap(const char* title, const char* body) {
    const size_t tl = strlen(title), bl = strlen(body);
    if (naviFind(title, tl, "高德") || naviFind(title, tl, "AMAP") || naviFind(title, tl, "Amap") ||
        naviFind(title, tl, "amap")) return true;
    NaviLite probe;
    naviParseAmapText(body, bl, &probe);
    return probe.turnHit || (probe.distHit && probe.roadHit);
}

void naviAncsInjectTestText(const char* text) {
    if (text == nullptr || text[0] == '\0') return;
    NaviLite p;
    naviParseAmapText(text, strlen(text), &p);
    Serial.printf("[NAV] 注入（走生產同一路徑）: %s\n", text);
    naviApplyParsed(p);
}

// 簡報落格：兩段都空 ⇒ 唔覆蓋舊卡（保守口徑同 NaviLite「冇講就留上一輪」）。
static void naviApplyBrief(const NaviBrief& b, const char* via) {
    if (!b.weatherHit && !b.scheduleHit) {
        Serial.println("[BRIEF] 兩段皆空 ⇒ 唔寫 mailbox（保留舊簡報）");
        return;
    }
    s_brief = b;
    ++s_briefSeq;
    s_briefUpdateMs = millis();
    Serial.printf("[BRIEF] #%lu via=%s weather=\"%s\" schedule=\"%s\"\n",
                  (unsigned long)s_briefSeq, via,
                  b.weather[0] ? b.weather : "-",
                  b.schedule[0] ? b.schedule : "-");
}

void naviAncsInjectBriefTest(const char* text) {
    if (text == nullptr || text[0] == '\0') return;
    NaviBrief br;
    if (!naviParseHudBrief(text, strlen(text), &br)) {
        Serial.println("[BRIEF] 注入冇 [HUD]/【HUD】前綴 ⇒ 唔入簡報路");
        return;
    }
    Serial.printf("[BRIEF] 注入（走生產同一路徑）: %s\n", text);
    naviApplyBrief(br, "serial");
}

// ---- 通知處理 ----------------------------------------------------------------
static void ancsRequestAttributes(uint32_t uid) {
    if (s_controlPoint == nullptr || !s_controlPoint->canWrite()) return;
    uint8_t buf[16];
    size_t n = 0;
    buf[n++] = ANCS_CMD_GET_NOTIFICATION_ATTRIBUTES;
    buf[n++] = (uint8_t)(uid & 0xFF);
    buf[n++] = (uint8_t)((uid >> 8) & 0xFF);
    buf[n++] = (uint8_t)((uid >> 16) & 0xFF);
    buf[n++] = (uint8_t)((uid >> 24) & 0xFF);
    buf[n++] = ANCS_ATTR_TITLE;
    buf[n++] = (uint8_t)(ANCS_MAX_TITLE_LEN & 0xFF);
    buf[n++] = (uint8_t)((ANCS_MAX_TITLE_LEN >> 8) & 0xFF);
    buf[n++] = ANCS_ATTR_MESSAGE;
    buf[n++] = (uint8_t)(ANCS_MAX_MESSAGE_LEN & 0xFF);
    buf[n++] = (uint8_t)((ANCS_MAX_MESSAGE_LEN >> 8) & 0xFF);
    buf[n++] = 0;
    s_controlPoint->writeValue(buf, n, true);
}

static void ancsOnNotificationSource(NimBLERemoteCharacteristic* chr,
                                     uint8_t* data, size_t len, bool isNotify) {
    (void)chr; (void)isNotify;
    if (len < 8) return;
    const uint8_t eventId = data[0];
    const uint8_t eventFlags = data[1];
    const uint8_t categoryId = data[2];
    const uint32_t uid = (uint32_t)data[4] | ((uint32_t)data[5] << 8) |
                         ((uint32_t)data[6] << 16) | ((uint32_t)data[7] << 24);
    if (eventId != ANCS_EVENT_ADDED) return;        // 只理「新增」
    if (eventFlags & 0x01) return;                  // Silent 通知唔食
    ++s_notifCount;
    Serial.printf("[ANCS] NOTIF #%lu cat=%u uid=%u (高德計 %lu)\n",
                  (unsigned long)s_notifCount, categoryId, (unsigned)uid,
                  (unsigned long)s_amapNotifCount);
    ancsRequestAttributes(uid);
}

static void ancsOnDataSource(NimBLERemoteCharacteristic* chr,
                             uint8_t* data, size_t len, bool isNotify) {
    (void)chr; (void)isNotify;
    if (len < 5 || data[0] != ANCS_CMD_GET_NOTIFICATION_ATTRIBUTES) return;

    char title[ANCS_MAX_TITLE_LEN + 1] = "";
    char body[ANCS_MAX_MESSAGE_LEN + 1] = "";
    size_t i = 5;                                    // 跳過 cmdID(1) + uid(4)
    while (i + 3 <= len) {
        const uint8_t attrId = data[i];
        if (attrId == 0) break;                      // 屬性清單結束
        uint16_t attrLen = (uint16_t)data[i + 1] | ((uint16_t)data[i + 2] << 8);
        i += 3;
        if (i + attrLen > len) attrLen = (uint16_t)(len - i);   // 被 MTU 截斷
        char* dst = nullptr;
        size_t cap = 0;
        if (attrId == ANCS_ATTR_TITLE) { dst = title; cap = sizeof(title) - 1; }
        else if (attrId == ANCS_ATTR_MESSAGE) { dst = body; cap = sizeof(body) - 1; }
        if (dst && attrLen > 0) {
            const size_t take = attrLen < cap ? attrLen : cap;
            memcpy(dst, data + i, take);
            dst[take] = '\0';                        // 通知內容一律自己終端，唔信棧上殘值
        }
        i += attrLen;
    }

    if (title[0] == '\0' && body[0] == '\0') return;
    // 取證主線：原始文字一定要落得齊，先至有得判高德文案長點解。
    Serial.printf("[ANCS] title=\"%s\" body=\"%s\"\n", title, body[0] ? body : "(empty)");
    // 分流紀律（功能三）：`[HUD]`／`【HUD】` 前綴＝車主簡報，**唔准入高德解析**
    //——行程時間「15:30」呢類數字唔可以俾 naviParseDistance 當距離食走。
    {
        NaviBrief br;
        if (naviParseHudBriefPair(title, strlen(title), body, strlen(body), &br)) {
            naviApplyBrief(br, "ancs");
            return;
        }
    }
    const char* text = body[0] ? body : title;       // 內容空就退回標題，唔丟整則通知
    if (naviLooksLikeAmap(title, text)) {
        ++s_amapNotifCount;
        NaviLite p;
        naviParseAmapText(text, strlen(text), &p);
        naviApplyParsed(p);
    }
}

// ============================================================================
// 功能一：AMS（Apple Media Service／Now Playing）— 複用 ANCS 嗰條已加密嘅 s_client
// ----------------------------------------------------------------------------
// 紅線 3（用家原文：「必須複用……同一條 s_client，禁止另起新的 NimBLEScan 或阻塞式
//   connect()」）⇒ 呢節全部喺 `ANCS_READY` 之後先郁，攞嘅係 `s_client->getService()`。
//   探唔到服務／訂閱唔到 ⇒ 一行 log＋`s_amsReady=false`，主鏈（ANCS）一個 bit 冇改。
//
// 口徑同 ANCS Phase A：**呢度嘅生死問題唔係「渲染寫得靚唔靚」，而係「iOS 會唔會真係
//   畝實體更新、payload 長點解」**。所以：
//   ① 解析唔到嘅 payload ⇒ 印 `[AMS?]` 加 hex（前 32 B）後**原樣返回**，快照一個 bit
//      都冇改。寧缺勿誤：畫錯嘅歌名比冇歌名更糟（同 §143 溫度閘同一條規）。
//   ② 屬性 ID 編排照**任務書口徑**（Player→PlaybackInfo=1；Track→Artist=0/Album=1/
//      Title=2/Duration=3）。iAP2 官方 EPM 表裏邊 Player 嘅 0 係 PlaybackTime、
//      PlaybackInfo 係 2 ⇒ 邊個啱要由實機 hex 判，唔准呢度靠猜改數。
//      因此 [AMS] 取證行一律印 `ent=/attr=/type=/len=`，對得住就收口，對唔住就照改
//      （改嘅依據係 hex，唔係註解）。
//   ③ 截斷補讀（Entity Attribute 特徵）係**延後**做：回調只入佇列（4 格，滿則丟，
//      丟咗就照顯示短版），實際寫入喺 tick 發 ⇒ 唔准喺 notify 回調入面做阻塞 ATT
//      交換（§143 #7 嗰類「喺渲染路徑中央阻塞」嘅根因）。
// 執行緒：回調喺 nimble_host（Core 0），快照寫入者只有佢一個；渲染端（Core 1）只讀
//   ⇒ 同 `naviAncsLast()` 完全同一個 mailbox 口徑，冇 queue、冇新任務。
// ============================================================================
#define AMS_SERVICE_UUID           "89D3502B-0F36-433A-8EF4-C502AD55F8DC"
#define AMS_ENTITY_UPDATE_UUID     "2F7CABCE-808D-411F-9A0C-BB92BA96C102"
#define AMS_ENTITY_ATTRIBUTE_UUID  "C6B2F38C-23AB-46D8-A6AB-A3A870B55D7D"

// 實體／屬性 ID（任務書口徑，見上面 ②）
#define AMS_ENTITY_PLAYER          0
#define AMS_ENTITY_TRACK           2
#define AMS_ATTR_PLAYER_TIME       0   // 播放位置（秒）；官方表呢格先係 PlaybackTime
#define AMS_ATTR_PLAYER_INFO       1   // PlaybackInfo bitfield（狀態＋速率）
#define AMS_ATTR_TRACK_ARTIST      0
#define AMS_ATTR_TRACK_ALBUM       1
#define AMS_ATTR_TRACK_TITLE       2
#define AMS_ATTR_TRACK_DURATION    3

// iAP2 TLV 型別碼（Apple 官方定義，唔可以改）
#define AMS_T_UINT8    0
#define AMS_T_UINT16   1
#define AMS_T_UINT32   2
#define AMS_T_UINT64   3
#define AMS_T_FLOAT32  4
#define AMS_T_FLOAT64  5
#define AMS_T_BOOL     6
#define AMS_T_STRING   7
#define AMS_T_DATA     8
#define AMS_T_ARRAY    9
#define AMS_T_STRUCT   10
#define AMS_T_NIL      11

constexpr uint8_t AMS_MAX_CHILDREN   = 4;     // 只識「entityID + attrs(+flags)」呢級形態
constexpr int     AMS_MAX_DEPTH      = 3;     // 容器遞迴深度上限（防壞包無限深入）
constexpr size_t  AMS_HEX_BYTES      = 32;    // 解析失敗時最多印幾多 byte hex

static NaviMedia  s_media;
static uint32_t   s_mediaSeq = 0;
static uint32_t   s_mediaUpdateMs = 0;
static bool       s_amsReady = false;
static bool       s_amsProbed = false;         // 每條連線只探一次（失敗唔循環重探）
static NimBLERemoteCharacteristic* s_amsEntityUpdate = nullptr;
static NimBLERemoteCharacteristic* s_amsEntityAttr = nullptr;

// 截斷補讀佇列：回調只寫度數，寫 radio 由 tick 做。
struct AmsRead { uint8_t entity; uint8_t attr; };
static AmsRead s_amsPend[4];
static uint8_t s_amsPendN = 0;

static void amsScheduleRead(uint8_t entity, uint8_t attr) {
    for (uint8_t i = 0; i < s_amsPendN; ++i) {
        if (s_amsPend[i].entity == entity && s_amsPend[i].attr == attr) return;   // 已排緊
    }
    if (s_amsPendN >= sizeof(s_amsPend) / sizeof(s_amsPend[0])) return;           // 滿 ⇒ 顯示短版
    s_amsPend[s_amsPendN].entity = entity;
    s_amsPend[s_amsPendN].attr = attr;
    ++s_amsPendN;
}

// ---- TLV 標頭 ----------------------------------------------------------------
// byte0 = (count << 4) | type；count==15 ⇒ 跟 2 byte 小端擴展長度。
// 容器（Array/Structure）嘅 count＝子節點數；String/DataStream 嘅 count＝byte 數；
// 純量嘅 count＝元素個數（我哋只食 count==1 嗰啲，多元素純量一律拒收 ⇒ 唔准猜）。
static bool amsHead(const uint8_t* d, size_t len, size_t off, uint8_t* type,
                    size_t* count, size_t* body) {
    if (off + 1 > len) return false;
    const uint8_t b = d[off];
    *type = (uint8_t)(b & 0x0F);
    size_t n = (size_t)(b >> 4);
    size_t h = 1;
    if (n == 15) {
        if (off + 3 > len) return false;
        n = (size_t)d[off + 1] | ((size_t)d[off + 2] << 8);
        h = 3;
    }
    if (*type == AMS_T_ARRAY || *type == AMS_T_STRUCT) {
        *count = n;                     // 子節點個數（字節長度要 recurse 先計到）
    } else {
        size_t item = 0;
        switch (*type) {
            case AMS_T_UINT8: case AMS_T_BOOL: item = 1; break;
            case AMS_T_UINT16: item = 2; break;
            case AMS_T_UINT32: case AMS_T_FLOAT32: item = 4; break;
            case AMS_T_UINT64: case AMS_T_FLOAT64: item = 8; break;
            case AMS_T_STRING: case AMS_T_DATA: item = n; break;   // count 直接係 byte 數
            case AMS_T_NIL: item = 0; break;
            default: item = n; break;
        }
        if (item > 65535 || n > 65535) return false;
        *count = item;                  // 下面統一當「值嘅 byte 數」
    }
    *body = off + h;
    return *body + ( (*type == AMS_T_ARRAY || *type == AMS_T_STRUCT) ? 0 : *count ) <= len;
}

// 跳過一個節點（連子樹），回傳下一個兄弟嘅 offset；0 ⇒ 結構非法。
static size_t amsSkip(const uint8_t* d, size_t len, size_t off, int depth) {
    uint8_t type; size_t count, body;
    if (!amsHead(d, len, off, &type, &count, &body)) return 0;
    if (type != AMS_T_ARRAY && type != AMS_T_STRUCT) {
        return body + count;
    }
    if (depth >= AMS_MAX_DEPTH) return 0;
    size_t cur = body;
    for (size_t i = 0; i < count; ++i) {
        const size_t nxt = amsSkip(d, len, cur, depth + 1);
        if (nxt == 0 || nxt > len) return 0;
        cur = nxt;
    }
    return cur;
}

// 攞一個純量節點嘅數值（只支援整型／浮點單元素）。回傳 false ⇒ 唔識，呼叫端丟咗。
static bool amsNumber(const uint8_t* d, uint8_t type, size_t body, size_t nbytes, double* out) {
    switch (type) {
        case AMS_T_UINT8:  *out = (double)d[body]; return true;
        case AMS_T_BOOL:   *out = d[body] ? 1.0 : 0.0; return true;
        case AMS_T_UINT16: if (nbytes < 2) return false;
            *out = (double)((uint32_t)d[body] | ((uint32_t)d[body + 1] << 8)); return true;
        case AMS_T_UINT32: if (nbytes < 4) return false;
            *out = (double)((uint32_t)d[body] | ((uint32_t)d[body + 1] << 8) |
                            ((uint32_t)d[body + 2] << 16) | ((uint32_t)d[body + 3] << 24)); return true;
        case AMS_T_UINT64: if (nbytes < 8) return false; {
            uint64_t v = 0;
            for (int i = 7; i >= 0; --i) v = (v << 8) | (uint64_t)d[body + i];
            *out = (double)v; return true; }
        case AMS_T_FLOAT32: if (nbytes < 4) return false; {
            float f = 0.0f;
            memcpy(&f, d + body, 4);
            *out = (double)f; return true; }
        case AMS_T_FLOAT64: if (nbytes < 8) return false; {
            double dv = 0.0;
            memcpy(&dv, d + body, 8);
            *out = dv; return true; }
        default: return false;
    }
}

// 截到 UTF-8 字元邊界（唔准留半截序列 ⇒ 渲染端豆腐塊＋後面成串錯位）。
// 回傳「係咪被截」；被截嗰啲照樣要補讀全文。
static bool amsCopyUtf8(char* dst, size_t cap, const uint8_t* src, size_t n) {
    size_t take = n;
    bool cut = false;
    if (take > cap - 1) { take = cap - 1; cut = true; }
    const size_t floorPos = naviUtf8Floor((const char*)src, take);
    if (floorPos != take) { take = floorPos; cut = true; }
    memcpy(dst, src, take);
    dst[take] = '\0';
    return cut;
}

static void amsMarkChanged() {
    s_mediaUpdateMs = millis();
    ++s_mediaSeq;
}

// ---- 屬性落快照 --------------------------------------------------------------
static void amsApplyValue(uint8_t entity, uint8_t attr, const uint8_t* d, uint8_t type,
                          size_t body, size_t nbytes, bool flagTruncated) {
    // 字串類
    if (type == AMS_T_STRING) {
        // 通知帶嚟嘅字串有幾長照收：本端欄位 cap 先係上限，超出就截到字元邊界
        // 並且標 truncated（截斷補讀由 tick 發出）。
        const size_t n = nbytes;
        // 截斷判據有兩條，兩條都係「觀察到嘅事實」而唔係猜 flag：
        //   ① 通知本身帶住 EPM truncated flag；② 字串正好喺 ATT 邊界斷喺半截字元。
        const bool tailBroken = n > 0 && (((uint8_t)d[body + n - 1] & 0xC0) == 0x80);
        char* dst = nullptr;
        size_t cap = 0;
        if (entity == AMS_ENTITY_TRACK) {
            if (attr == AMS_ATTR_TRACK_TITLE)  { dst = s_media.title;  cap = sizeof(s_media.title); }
            else if (attr == AMS_ATTR_TRACK_ARTIST) { dst = s_media.artist; cap = sizeof(s_media.artist); }
            else if (attr == AMS_ATTR_TRACK_ALBUM)  { dst = s_media.album;  cap = sizeof(s_media.album); }
        }
        if (dst == nullptr) {
            Serial.printf("[AMS?] 字串屬性冇對應欄 ent=%u attr=%u len=%u\n",
                          entity, attr, (unsigned)nbytes);
            return;
        }
        const bool bufCut = amsCopyUtf8(dst, cap, d + body, n);
        s_media.trackHit = true;
        if (flagTruncated || tailBroken || bufCut) {
            s_media.truncated = true;
            amsScheduleRead(entity, attr);      // 補讀全文（喺 tick 先至郁 radio）
        }
        amsMarkChanged();
#if HUD_DEBUG_UI
        Serial.printf("[AMS] str ent=%u attr=%u len=%u cut=%d%d%d val=\"%s\"\n",
                      entity, attr, (unsigned)nbytes, flagTruncated, tailBroken, bufCut, dst);
#endif
        return;
    }
    // 數值類
    double v = 0.0;
    if (!amsNumber(d, type, body, nbytes, &v)) {
        Serial.printf("[AMS?] 唔識嘅值型 ent=%u attr=%u type=%u len=%u\n",
                      entity, attr, type, (unsigned)nbytes);
        return;
    }
    if (entity == AMS_ENTITY_PLAYER) {
        if (attr == AMS_ATTR_PLAYER_INFO) {
            const uint32_t bits = (uint32_t)v;
            const uint8_t st = (uint8_t)(bits & 0x03u);      // EPM playbackStatus 低位
            const uint8_t rt = (uint8_t)((bits >> 2) & 0x03u);
            if (s_media.status != st || s_media.rate != rt) {
                s_media.status = st;
                s_media.rate = rt;
                amsMarkChanged();
            }
#if HUD_DEBUG_UI
            Serial.printf("[AMS] player info=0x%lx status=%u rate=%u\n",
                          (unsigned long)bits, st, rt);
#endif
        } else if (attr == AMS_ATTR_PLAYER_TIME) {
            const int32_t sec = (int32_t)v;
            if (s_media.elapsedSec != sec) { s_media.elapsedSec = sec; amsMarkChanged(); }
        } else {
            Serial.printf("[AMS?] player 屬性未對應 attr=%u type=%u v=%d\n",
                          attr, type, (int)v);
        }
        return;
    }
    if (entity == AMS_ENTITY_TRACK && attr == AMS_ATTR_TRACK_DURATION) {
        const int32_t sec = (int32_t)(v + 0.5);
        if (s_media.durationSec != sec) { s_media.durationSec = sec; amsMarkChanged(); }
#if HUD_DEBUG_UI
        Serial.printf("[AMS] track duration=%d s (raw=%d type=%u)\n", sec, (int)v, type);
#endif
        return;
    }
    Serial.printf("[AMS?] track 數值屬性未對應 attr=%u type=%u v=%d\n", attr, type, (int)v);
}

// ---- 記錄識別：Structure { UInt8 entityID, Array{ Structure{ UInt8 attrID, <值> } } } ----
// 逐子節點行，唔靠「偏移固定」呢類假設（壞包 ⇒ 一路 bounds check）。
struct AmsChild { uint8_t type; size_t count; size_t body; };

// 讀一個節點嘅直接子節點表（最多 AMS_MAX_CHILDREN 個）。回傳子節點數；-1 ⇒ 唔似樣。
static int amsChildren(const uint8_t* d, size_t len, size_t body, size_t n,
                       int depth, AmsChild* out) {
    if (n > AMS_MAX_CHILDREN) return -1;
    size_t cur = body;
    for (size_t i = 0; i < n; ++i) {
        uint8_t t; size_t c, b;
        if (!amsHead(d, len, cur, &t, &c, &b)) return -1;
        out[i].type = t; out[i].count = c; out[i].body = b;
        const size_t nxt = amsSkip(d, len, cur, depth);
        if (nxt == 0 || nxt > len) return -1;
        cur = nxt;
    }
    return (int)n;
}

// 食一條 EntityUpdate 記錄。回傳 true ⇒ 呢個容器確實係記錄（否則呼叫端落一層再搵）。
static bool amsTryRecord(const uint8_t* d, size_t len, const AmsChild& node, int depth) {
    if (node.type != AMS_T_STRUCT) return false;
    AmsChild top[AMS_MAX_CHILDREN];
    if (amsChildren(d, len, node.body, node.count, depth, top) < 2) return false;
    if (top[0].type != AMS_T_UINT8 || top[1].type != AMS_T_ARRAY) return false;
    const uint8_t entity = d[top[0].body];
    if (entity != AMS_ENTITY_PLAYER && entity != AMS_ENTITY_TRACK) return false;

    AmsChild attrs[AMS_MAX_CHILDREN];
    const int nAttr = amsChildren(d, len, top[1].body, top[1].count, depth + 1, attrs);
    if (nAttr <= 0) return false;
    for (int i = 0; i < nAttr; ++i) {
        AmsChild one[AMS_MAX_CHILDREN];
        if (attrs[i].type != AMS_T_STRUCT) continue;
        const int m = amsChildren(d, len, attrs[i].body, attrs[i].count, depth + 2, one);
        if (m < 2 || one[0].type != AMS_T_UINT8) continue;
        const uint8_t attr = d[one[0].body];
        // 第三格（若有）係 EPM flags：佢存在就食，唔存在就當冇截斷（唔准憑空當 1）。
        bool flagTrunc = false;
        if (m >= 3 && (one[2].type == AMS_T_UINT8 || one[2].type == AMS_T_BOOL)) {
            flagTrunc = (d[one[2].body] & 0x01u) != 0;   // ⚠ 位值待實車取證（見檔頭 ②）
        }
        amsApplyValue(entity, attr, d, one[1].type, one[1].body, one[1].count, flagTrunc);
    }
    return true;
}

// 頂層掃描：容器逐個試當記錄，唔似就落一層（深度上限 AMS_MAX_DEPTH）。
static void amsScan(const uint8_t* d, size_t len, size_t off, int depth) {
    size_t cur = off;
    int seen = 0;
    while (cur < len && cur != 0 && seen < AMS_MAX_CHILDREN * 4) {
        uint8_t type; size_t count, body;
        if (!amsHead(d, len, cur, &type, &count, &body)) break;
        if (type == AMS_T_STRUCT || type == AMS_T_ARRAY) {
            AmsChild nd = { type, count, body };
            if (amsTryRecord(d, len, nd, depth)) {
                const size_t nxt = amsSkip(d, len, cur, depth);
                if (nxt == 0 || nxt > len) break;
                cur = nxt;
                ++seen;
                continue;
            }
            if (depth < AMS_MAX_DEPTH) amsScan(d, len, body, depth + 1);
        }
        const size_t nxt = amsSkip(d, len, cur, depth);
        if (nxt == 0 || nxt <= cur || nxt > len) break;
        cur = nxt;
        ++seen;
    }
}

static void amsDumpUnknown(const uint8_t* data, size_t len, const char* why) {
    Serial.printf("[AMS?] %s len=%u hex=", why, (unsigned)len);
    const size_t n = len < AMS_HEX_BYTES ? len : AMS_HEX_BYTES;
    for (size_t i = 0; i < n; ++i) Serial.printf("%02X", data[i]);
    Serial.println(len > n ? " …" : "");
}

static void amsOnEntityUpdate(NimBLERemoteCharacteristic* chr, uint8_t* data,
                              size_t len, bool isNotify) {
    (void)chr; (void)isNotify;
    if (len < 2) return;
    // 頂層一定要係一個容器（Structure/Array），先至值得行一次掃描。
    uint8_t type; size_t count, body;
    if (!amsHead(data, len, 0, &type, &count, &body) ||
        (type != AMS_T_STRUCT && type != AMS_T_ARRAY)) {
        amsDumpUnknown(data, len, "頂層唔係容器");
        return;
    }
    const size_t before = s_mediaSeq;
    AmsChild nd = { type, count, body };
    if (!amsTryRecord(data, len, nd, 0)) amsScan(data, len, body, 1);
    if (s_mediaSeq == before) amsDumpUnknown(data, len, "容器識別唔到記錄");
}

// ---- Entity Attribute 補讀（tick 發出，唔喺回調發出）--------------------------
// 請求形態：Structure{ UInt8 entityID, Array{ Structure{ UInt8 attrID } } }
static bool amsIssueRead(uint8_t entity, uint8_t attr) {
    if (s_amsEntityAttr == nullptr || !s_amsEntityAttr->canWrite()) return false;
    // ⚠ 呢個陣列千祈唔准加 `static`：block-scope static 嘅初始化**只做一次**，
    //   而 entity 係呼叫參數 ⇒ `static` 之下第二次補讀會照送第一次嗰個 entityID
    //   （排緊 album 嘅補讀實際問出 title）。attr 要逐次砌 ⇒ 本地每次重新填。
    uint8_t buf[7] = {
        0x2A,                       // Structure，2 個子節點
        0x10, entity,               // UInt8 entityID
        0x19,                       // Array，1 個子節點
        0x1A, 0x10                  // Structure{ UInt8 attrID }——attr 喺下一行補
    };
    buf[6] = attr;
    // response=false ⇒ 唔等 ACK，唔好將渲染路徑釘喺 ATT 上面（§143 #7 類同根因）。
    if (s_amsEntityAttr->canWriteNoResponse()) {
        return s_amsEntityAttr->writeValue(buf, 7, false);
    }
    return s_amsEntityAttr->writeValue(buf, 7, true);
}

static void amsFlushPendingReads(uint32_t now) {
    (void)now;
    while (s_amsPendN > 0) {
        const AmsRead r = s_amsPend[0];
        for (uint8_t i = 1; i < s_amsPendN; ++i) s_amsPend[i - 1] = s_amsPend[i];
        --s_amsPendN;
        if (!amsIssueRead(r.entity, r.attr)) {
            Serial.printf("[AMS] 補讀失敗 ent=%u attr=%u（顯示短版照用）\n", r.entity, r.attr);
            return;                     // 寫唔入就等下一輪，唔准循環重試
        }
    }
}

// ---- 探測：只喺 ANCS READY 之後、而且只探一次 --------------------------------
static void amsProbe(uint32_t now) {
    (void)now;
    if (s_client == nullptr || !s_client->isConnected()) return;
    NimBLERemoteService* svc = s_client->getService(NimBLEUUID(AMS_SERVICE_UUID));
    if (svc == nullptr) {
        Serial.println("[AMS] 冇媒體服務 89D3502B ⇒ 本會話唔再探（ANCS 照跑）");
        return;
    }
    s_amsEntityUpdate = svc->getCharacteristic(NimBLEUUID(AMS_ENTITY_UPDATE_UUID));
    s_amsEntityAttr   = svc->getCharacteristic(NimBLEUUID(AMS_ENTITY_ATTRIBUTE_UUID));
    if (s_amsEntityUpdate == nullptr) {
        Serial.println("[AMS] 有服務但冇 Entity Update 特徵 ⇒ 放棄");
        s_amsEntityAttr = nullptr;
        return;
    }
    if (!s_amsEntityUpdate->subscribe(true, amsOnEntityUpdate)) {
        Serial.println("[AMS] Entity Update 訂閱失敗（CCCD 寫唔入）⇒ 放棄");
        s_amsEntityUpdate = nullptr;
        s_amsEntityAttr = nullptr;
        return;
    }
    s_amsReady = true;
    Serial.println("[AMS] 已訂閱 Entity Update — 等實體更新");
    // 起手補讀：訂閱成功嗰一刻 iOS 唔會主動倒返成首歌嘅 metadata，所以要自己問。
    amsScheduleRead(AMS_ENTITY_PLAYER, AMS_ATTR_PLAYER_INFO);
    amsScheduleRead(AMS_ENTITY_TRACK, AMS_ATTR_TRACK_TITLE);
    amsScheduleRead(AMS_ENTITY_TRACK, AMS_ATTR_TRACK_ARTIST);
    amsScheduleRead(AMS_ENTITY_TRACK, AMS_ATTR_TRACK_DURATION);
}

// 枱架注入：`~MEDIA=<歌名>|<歌手>|<時長秒>|<狀態 0..3>[|<已播秒>]`
//   ⇒ 同 BLE notify 入口同一個落快照函式（naviAmsInjectTest 係本檔唯一注入點）。
// ⚠ 分段一律手逐 `|`、**保留空段**：`strtok_r` 會吞掉連續分隔符 ⇒「有歌名、冇歌手」
//   嗰種寫法會把時長讀成歌手，枱架判詞直接失真（呢個係本函式第一版嘅實病）。
struct AmsField { const char* p; size_t n; };

static long amsFieldNum(const AmsField& f, long fallback) {
    if (f.n == 0 || f.n > 11) return fallback;
    char tmp[12];
    memcpy(tmp, f.p, f.n);
    tmp[f.n] = '\0';
    char* end = nullptr;
    const long v = strtol(tmp, &end, 10);
    return (end != tmp) ? v : fallback;
}

void naviAmsInjectTest(const char* line) {
    if (line == nullptr || line[0] == '\0') return;
    AmsField f[5] = {{line, 0}, {line, 0}, {line, 0}, {line, 0}, {line, 0}};
    size_t idx = 0, start = 0;
    for (size_t i = 0; ; ++i) {
        if (line[i] == '|' || line[i] == '\0') {
            if (idx < 5) { f[idx].p = line + start; f[idx].n = i - start; }
            ++idx;
            start = i + 1;
            if (line[i] == '\0') break;
        }
    }
    if (f[0].n == 0) {
        Serial.println("[AMS] 注入冇歌名 ⇒ 整條丟掉（唔准造空白快照）");
        return;
    }
    amsCopyUtf8(s_media.title, sizeof(s_media.title),
                (const uint8_t*)f[0].p, f[0].n);
    amsCopyUtf8(s_media.artist, sizeof(s_media.artist),
                (const uint8_t*)f[1].p, f[1].n);   // 空段 ⇒ artist[0]=='\0'
    s_media.durationSec = (f[2].n > 0) ? (int32_t)amsFieldNum(f[2], -1) : -1;
    s_media.elapsedSec  = (f[4].n > 0) ? (int32_t)amsFieldNum(f[4], -1) : -1;
    s_media.status = (f[3].n > 0) ? (uint8_t)amsFieldNum(f[3], 1) : 1;
    s_media.rate = 1;
    s_media.trackHit = true;
    s_media.truncated = false;
    amsMarkChanged();
    Serial.printf("[AMS] 注入（走生產同一個快照）title=\"%s\" artist=\"%s\" dur=%ld el=%ld st=%u\n",
                  s_media.title, s_media.artist[0] ? s_media.artist : "-",
                  (long)s_media.durationSec, (long)s_media.elapsedSec,
                  (unsigned)s_media.status);
}

// ---- 掃描與連線 --------------------------------------------------------------
class AncsScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice* dev) override {
        if (s_found) return;
        // 判準（§48 收緊後）：
        //   1) 廣播帶 ANCS UUID — 最強證據，但 iPhone 平常唔會放，單靠呢條永遠掃唔到
        //      （舊版實作嘅盲點，寫喺 AMAP_INTEGRATION §3.2）。
        //   2) 名稱含 iPhone **且** RSSI > -60 — 導航通知只可能嚟自身邊嘅機。
        //   3) 廠商碼 0x4C,0x00 **唔准**單獨觸發（任何 Apple 週邊都中，
        //      正係 2 秒抖動嘅元兇之一）。
        const bool hasAncs = dev->isAdvertisingService(NimBLEUUID(ANCS_SERVICE_UUID));
        const std::string name = dev->getName();
        const bool looksLikeIphone = name.find("iPhone") != std::string::npos ||
                                     name.find("iphone") != std::string::npos ||
                                     name.find("iPad") != std::string::npos;
        const bool nearEnough = dev->getRSSI() > (int)ANCS_MIN_RSSI;
        if (!hasAncs && !(looksLikeIphone && nearEnough)) return;

        const std::string addrS = dev->getAddress().toString();
        const uint32_t now = millis();
        if (ancsBlacklisted(addrS.c_str(), now)) return;   // 黑名單最後先查，避免逐包字串比對

        s_targetAddr = dev->getAddress();
        strncpy(s_targetAddrStr, addrS.c_str(), sizeof(s_targetAddrStr) - 1);
        s_targetAddrStr[sizeof(s_targetAddrStr) - 1] = '\0';
        s_found = true;
        Serial.printf("[ANCS] 候選 %s (%s rssi=%d ancsUuid=%d nameHit=%d)\n",
                      name.c_str(), s_targetAddrStr, dev->getRSSI(), hasAncs, looksLikeIphone);
    }
};
static AncsScanCallbacks s_scanCb;

class AncsClientCallbacks : public NimBLEClientCallbacks {
    void onDisconnect(NimBLEClient* pClient) override {
        (void)pClient;
        Serial.println("[ANCS] 同 iPhone 斷線");
        s_controlPoint = nullptr;
        s_dataSource = nullptr;
        s_connected = false;
        // AMS 全部句柄跟連線一起作廢（重新連線先准再探一次；舊指針跨連線用＝use-after-free）。
        s_amsEntityUpdate = nullptr;
        s_amsEntityAttr = nullptr;
        s_amsReady = false;
        s_amsProbed = false;
        s_amsPendN = 0;
        // ★ §48 修正保留：只有 READY（真・掉線）先重置退避起 BACKOFF。
        //   「Service not found」路徑自己已經入咗 BACKOFF＋計時，呢度再無條件
        //   重戳 s_stateMs 會把先開始嘅退避歸零 ⇒ 退化做 2 秒無限重連。
        if (s_state == ANCS_READY) {
            s_state = ANCS_BACKOFF;
            s_stateMs = millis();
        }
    }
};
static AncsClientCallbacks s_clientCb;

static bool ancsSubscribe(NimBLEClient* client) {
    NimBLERemoteService* svc = client->getService(NimBLEUUID(ANCS_SERVICE_UUID));
    if (svc == nullptr) {
        Serial.println("[ANCS] 冇 ANCS 服務 ⇒ 對方未開「共享系統通知」／未解鎖過");
        ancsBlacklistAdd(s_targetAddrStr, millis(), "no ANCS service");
        return false;
    }
    NimBLERemoteCharacteristic* notifSrc = svc->getCharacteristic(NimBLEUUID(ANCS_NOTIF_SOURCE_UUID));
    s_controlPoint = svc->getCharacteristic(NimBLEUUID(ANCS_CONTROL_POINT_UUID));
    s_dataSource   = svc->getCharacteristic(NimBLEUUID(ANCS_DATA_SOURCE_UUID));
    if (!notifSrc || !s_controlPoint || !s_dataSource) {
        Serial.println("[ANCS] 特徵不完整，無法訂閱");
        s_controlPoint = nullptr;
        s_dataSource = nullptr;
        ancsBlacklistAdd(s_targetAddrStr, millis(), "incomplete ANCS chars");
        return false;
    }
    // 順序：先 Data Source（屬性回應嘅落點），先訂閱佢先至唔會甩第一條回應
    if (!s_dataSource->subscribe(true, ancsOnDataSource)) {
        Serial.println("[ANCS] Data Source 訂閱失敗");
        return false;
    }
    if (!notifSrc->subscribe(true, ancsOnNotificationSource)) {
        Serial.println("[ANCS] Notification Source 訂閱失敗");
        return false;
    }
    Serial.println("[ANCS] 訂閱完成 — 等高德通知");
    return true;
}

static void ancsStartScan(uint32_t now) {
    NimBLEScan* scan = NimBLEDevice::getScan();
    scan->setAdvertisedDeviceCallbacks(&s_scanCb, false);   // 每輪自己重設（見檔頭改動 2）
    scan->setActiveScan(true);        // 主動掃先食到服務 UUID 清單
    scan->setInterval(400);
    scan->setWindow(30);              // RF 佔空比 ≈7.5%
    // ★ 一定要三參數非阻塞多載。`scan->start(0, false)` 會解析到阻塞版
    //   （NimBLEScan.h:66，內部 ulTaskNotifyTake(portMAX_DELAY)），而 duration=0
    //   會被轉成 BLE_HS_FOREVER ⇒ 掃描永不結束。舊版實測：setup() 永久卡死，
    //   taskReadSerial／TaskDisplay 從未創建，TS$ 注入由 16/16 變 0/16。
    //   指紋係開機日誌嗰行 `W NimBLEScan: Blocking scan called with duration = forever`。
    scan->start(ANCS_SCAN_ON_MS / 1000, nullptr, false);
    s_state = ANCS_SCANNING;
    s_stateMs = now;
}

void naviAncsSetDriveGate(bool driveBusy) { s_driveGate = driveBusy; }

static const char* ancsStateName(AncsState st) {
    switch (st) {
        case ANCS_IDLE: return "IDLE";
        case ANCS_SCANNING: return "SCAN";
        case ANCS_CONNECTING: return "CONNECT";
        case ANCS_READY: return "READY";
        case ANCS_BACKOFF: return "BACKOFF";
        default: return "REST";
    }
}

void naviAncsTick() {
    const uint32_t now = millis();
    if (s_lastTickMs != 0 && (uint32_t)(now - s_lastTickMs) < ANCS_TICK_MS) return;
    s_lastTickMs = now;

    // 30 秒一行狀態心跳：枱架測試就靠呢行判「掃咗幾耐、連唔連到、收咗幾多則」。
    //   notif=0 而 state=READY 睇足 10 分鐘 ⇒ 源頭冇 post 導航通知（AMAP_INTEGRATION
    //   §6.3 從未閉環嘅正正係呢一格），唔好再往渲染落刀。
    static uint32_t s_lastStatusLogMs = 0;
    if (s_lastStatusLogMs == 0) s_lastStatusLogMs = now;
    if ((uint32_t)(now - s_lastStatusLogMs) >= 30000) {
        s_lastStatusLogMs = now;
        Serial.printf("[ANCS] state=%s notif=%lu amap=%lu brief=%lu gate=%d linked=%d tgt=%s\n",
                      ancsStateName(s_state),
                      (unsigned long)s_notifCount, (unsigned long)s_amapNotifCount,
                      (unsigned long)s_briefSeq,
                      s_driveGate, s_carLinkedNow,
                      s_targetAddrStr[0] ? s_targetAddrStr : "-");
    }

    // 讓路一：行車中（或車況鏈活著）完全不碰 radio，每 60 s 先回查一次連線狀態。
    //   READY 唔使讓——已訂閱嘅通知唔會因為唔掃而失。
    if (s_state != ANCS_READY && (s_driveGate || ancsCarLinked(now))) {
        if (s_state != ANCS_REST) {
            NimBLEScan* scan = NimBLEDevice::getScan();
            if (scan && scan->isScanning()) scan->stop();
            s_state = ANCS_REST;
            s_stateMs = now;
            s_found = false;
            Serial.println("[ANCS] 行車中／發射器已連線 → 讓路，暫停掃描");
        }
        return;
    }
    // 讓路二：別人（發射器／燈帶）正用緊同一個全域掃描單例
    if (s_state != ANCS_READY && ancsScanBusyByOthers()) return;

    switch (s_state) {
    case ANCS_IDLE:
        // 舊版呢度乜都唔做 ⇒ 第一次退避完就永遠停擺（「連唔到藍牙」嘅狀態機根因）。
        // 而家 IDLE 即起掃，形成 掃→連→(退避→重掃) 閉環。
        ancsStartScan(now);
        break;

    case ANCS_SCANNING:
        if (s_found) {
            NimBLEDevice::getScan()->stop();
            s_state = ANCS_CONNECTING;
            s_stateMs = now;
        } else if ((uint32_t)(now - s_stateMs) >= ANCS_SCAN_ON_MS + 1000) {
            NimBLEScan* scan = NimBLEDevice::getScan();
            if (scan && scan->isScanning()) scan->stop();
            s_state = ANCS_REST;
            s_stateMs = now;
        }
        break;

    case ANCS_REST:
        if ((uint32_t)(now - s_stateMs) >= ANCS_SCAN_OFF_MS) s_state = ANCS_IDLE;
        break;

    case ANCS_CONNECTING: {
        if (s_lastConnectAttemptMs != 0 &&
            (uint32_t)(now - s_lastConnectAttemptMs) < ANCS_CONNECT_THROTTLE_MS) {
            s_state = ANCS_REST;
            s_stateMs = now;
            break;
        }
        s_lastConnectAttemptMs = now;

        if (s_client) {                       // 清殘留：唔 disconnect 會掛住舊連線，
            if (s_client->isConnected()) s_client->disconnect();
            NimBLEDevice::deleteClient(s_client);
            s_client = nullptr;
        }
        s_client = NimBLEDevice::createClient(s_targetAddr);
        if (s_client == nullptr) {
            Serial.println("[ANCS] createClient 失敗（NimBLE 未就緒／內部 RAM 唔夠）");
            s_state = ANCS_BACKOFF;
            s_stateMs = now;
            break;
        }
        s_client->setClientCallbacks(&s_clientCb, false);
        Serial.println("[ANCS] 連 iPhone...");
        if (!s_client->connect(6000)) {       // 阻塞呼叫 ⇒ 正正係要有行車閘嘅原因
            Serial.println("[ANCS] 連線失敗");
            NimBLEDevice::deleteClient(s_client);
            s_client = nullptr;
            s_state = ANCS_BACKOFF;
            s_stateMs = now;
            break;
        }
        s_connected = true;
        if (ancsSubscribe(s_client)) {
            s_state = ANCS_READY;
            s_backoffMs = ANCS_BACKOFF_INIT_MS;
            Serial.printf("[ANCS] READY（目標 %s）\n", s_targetAddrStr);
        } else {
            s_client->disconnect();
            NimBLEDevice::deleteClient(s_client);
            s_client = nullptr;
            s_connected = false;
            s_state = ANCS_BACKOFF;
            s_stateMs = now;
        }
        break;
    }

    case ANCS_READY:
        if (s_client != nullptr && !s_client->isConnected()) {
            s_state = ANCS_BACKOFF;
            s_stateMs = now;
        } else if (!s_amsProbed) {
            // AMS 探測＝ATT 服務發現＋CCCD 寫入，兩樣都可能阻塞 ⇒ 同 connect() 一個口徑：
            //   行車中／發射器郁緊 radio 嗰陣一律唔做，泊定先探一次（每條連線一次）。
            if (!s_driveGate && !ancsCarLinked(now)) {
                s_amsProbed = true;
                amsProbe(now);
            }
        } else if (s_amsReady && s_amsPendN > 0 && !s_driveGate) {
            // 截斷補讀同樣唔喺行車中做：短版字串照顯示，泊定先補全文。
            amsFlushPendingReads(now);
        }
        break;

    case ANCS_BACKOFF:
        if ((uint32_t)(now - s_stateMs) >= s_backoffMs) {
            s_backoffMs = (s_backoffMs * 2 > ANCS_BACKOFF_MAX_MS) ? ANCS_BACKOFF_MAX_MS
                                                                  : s_backoffMs * 2;
            s_found = false;
            s_state = ANCS_IDLE;
        }
        break;
    }
}

void naviAncsBegin() {
    naviLiteReset(&s_last);
    // 媒體快照起手：空字串＋「冇資料」sentinel（-1），UI 判 seq==0 就乜都唔畫。
    memset(&s_media, 0, sizeof(s_media));
    s_media.durationSec = -1;
    s_media.elapsedSec = -1;
    // 骨幹（init／setMTU／安全性參數）全部由 `hudBleServerBegin()` 負責，呢度
    // **唔准**再調第二次 init——舊版 NaviANCS::begin() 自己 init＋setMTU(247)＋
    // createServer＋廣播，而家抽咗去 HudBleServer，重複調就係雙 init。
    // 配對參數已由骨幹設定：setSecurityAuth(true,true,true)＋IO_CAP=NO_INPUT_OUTPUT
    // （ANCS 需要綁定＋加密；呢組參數喺唔同 iOS 版本行為有差異，§6.3 從未實機閉環）。
    Serial.println("[ANCS] client enabled (HUD_NAV_ANCS=1) — 將由 tick 起掃");
    s_state = ANCS_IDLE;
    s_stateMs = millis();
}

bool naviAncsIsReady() { return s_state == ANCS_READY; }
bool naviAncsIsConnected() { return s_connected; }
const NaviLite& naviAncsLast() { return s_last; }
uint32_t naviAncsLastUpdateMs() { return s_lastUpdateMs; }
uint32_t naviAncsNotifCount() { return s_notifCount; }
const NaviBrief& naviAncsBrief() { return s_brief; }
uint32_t naviAncsBriefSeq() { return s_briefSeq; }
uint32_t naviAncsBriefUpdateMs() { return s_briefUpdateMs; }

const NaviMedia& naviAmsLast() { return s_media; }
uint32_t naviAmsSeq() { return s_mediaSeq; }
uint32_t naviAmsUpdateMs() { return s_mediaUpdateMs; }
bool naviAmsReady() { return s_amsReady; }

#endif  // HUD_NAV_ANCS
