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
//     （startNimBleFallbackScan）同 LedLink（LED_IDLE）本来就已经每輪自己重設
//     ⇒ ANCS 跟同一個紀律，三方各自為政、冇狀態要交還。
//
//  3. **唔使 std::regex**：解析改落 `NaviText.h` 手寫（回收 +173,989 B
//     libstdc++ regex＋locale 連帶税，見 NaviText.h 檔頭）。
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
#include "TeslaSerial.h"      // 讓路判據：getBleDiag()／getStatus().isLinked
#include <cstdio>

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
constexpr uint32_t ANCS_BLACKLIST_TTL_MS    = 600000;  // 10 分鐘唔再碰同一台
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
// 任何通知都落一行，係咪高德靠关键词＋title 兩者湊，唔好憑 title 一句就丟。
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
    const char* text = body[0] ? body : title;       // 內容空就退回標題，唔丟整則通知
    if (naviLooksLikeAmap(title, text)) {
        ++s_amapNotifCount;
        NaviLite p;
        naviParseAmapText(text, strlen(text), &p);
        naviApplyParsed(p);
    }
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
        Serial.printf("[ANCS] state=%s notif=%lu amap=%lu gate=%d linked=%d tgt=%s\n",
                      ancsStateName(s_state),
                      (unsigned long)s_notifCount, (unsigned long)s_amapNotifCount,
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

        if (s_client) {                       // 清殘留：唔 disconnect 會掛住舊连接，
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

#endif  // HUD_NAV_ANCS
