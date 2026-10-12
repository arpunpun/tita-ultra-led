#include "NaviANCS.h"
#include "BleDebug.h"
#include <regex>
#include "FlightLog.h"
#ifdef ENABLE_LED_LINK
#include "LedLink.h"
#endif

// FlightLog：Serial 輸出同時鏡射到 flash（見 FlightLog.h）
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

NaviANCS g_NaviANCS;
static NaviInfo s_info = {false, TURN_NONE, 0, "", "", 0, 0};
static bool s_bleConnected = false;

// 當 iPhone 高德地圖推送通知時觸發解析
static void parseAmapNotification(const std::string& title, const std::string& message) {
    s_info.isNavigating = true;
    s_info.lastUpdateMs = millis();

    // 1. 解析轉向動作
    if (message.find("右转") != std::string::npos || message.find("右轉") != std::string::npos) {
        s_info.action = TURN_RIGHT;
    } else if (message.find("左转") != std::string::npos || message.find("左轉") != std::string::npos) {
        s_info.action = TURN_LEFT;
    } else if (message.find("掉头") != std::string::npos || message.find("掉頭") != std::string::npos) {
        s_info.action = TURN_U_TURN;
    } else if (message.find("靠左") != std::string::npos || message.find("左前方") != std::string::npos) {
        s_info.action = TURN_LEFT_FRONT;
    } else if (message.find("靠右") != std::string::npos || message.find("右前方") != std::string::npos) {
        s_info.action = TURN_RIGHT_FRONT;
    } else if (message.find("直行") != std::string::npos || message.find("沿当前道路") != std::string::npos) {
        s_info.action = TURN_STRAIGHT;
    } else if (message.find("到达") != std::string::npos || message.find("終點") != std::string::npos) {
        s_info.action = TURN_DESTINATION;
    }

    // 2. 正則提取剩餘距離（例如：300米 或 1.5公里）
    std::regex dist_regex("([0-9]+(?:\\.[0-9]+)?)\\s*(米|公里|m|km)");
    std::smatch match;
    if (std::regex_search(message, match, dist_regex)) {
        std::string num_str = match[1].str();
        std::string unit = match[2].str();
        float val = atof(num_str.c_str());
        if (unit == "公里" || unit == "km") {
            s_info.distanceMeters = (int)(val * 1000);
            snprintf(s_info.distanceText, sizeof(s_info.distanceText), "%.1f km", val);
        } else {
            s_info.distanceMeters = (int)val;
            snprintf(s_info.distanceText, sizeof(s_info.distanceText), "%d m", (int)val);
        }
    }

    // 3. 提取道路名稱（例如：進入深南大道）
    std::regex road_regex("进入(.+?)(?:，|,|\\s|$)");
    if (std::regex_search(message, match, road_regex)) {
        strncpy(s_info.roadName, match[1].str().c_str(), sizeof(s_info.roadName) - 1);
    }

    // 4. §55 R1：提取道路限速（高德推送文字如「限速120」「当前路段限速 80」）。
    //    小程序端「道路限速＋超速提醒」是發射層功能；HUD 端對應實作即此欄位
    //    （消費端 NaviUI.cpp 超速閃爍與限速圓牌原本因本欄恆 0 而是死代碼）。
    {
        std::regex limit_regex("限速\\s*(\\d{1,3})");
        if (std::regex_search(message, match, limit_regex)) {
            int v = atoi(match[1].str().c_str());
            if (v >= 10 && v <= 200) s_info.speedLimit = v;   // 合理域才收，防誤提取
        }
    }
}

// §62g：~N 除錯指令專用——把固定「高德直行＋限速60」通知餵入**生產同一路徑**
//   parseAmapNotification，令枱架可以閉環「超速白/橘閃爍 → 穩定橘」嘅橘色 tile
//   （speedLimit 正常只由 iPhone ANCS 推送，TS$ 管線模擬唔到）。
//   保鮮：ANCS 語義 5 秒無更新即 isNavigating=false（本檔 stale 計時），
//   所以測試期要每 <5 s 重發一次；停止重發即自動回落非導航態＝測試態自清洗。
void naviANCSInjectTestNotification()
{
    parseAmapNotification("高德地图", "沿当前道路直行，限速60");
    Serial.println("[NAVITEST] ~N injected: 直行 限速60 (expires in 5 s without refresh)");
}

// ==============================================================================
// ANCS GATT Client（可選，預設關閉）
// ==============================================================================
//
// 為什麼需要這段程式碼
// --------------------
// ANCS（Apple Notification Center Service）的正確用法是：
//   HUD 作為 GATT **Client**，主動連上 iPhone 並**訂閱**它的通知。
// 但原版實作把 HUD 當成 GATT **Server**，只是把 ANCS 的 UUID 放進廣播封包裡。
// 後果（已於 09-17 以實機 GATT 列舉證實）：
//   * 廣播裡有 7905F431-…，但裝置的 GATT 伺服器只有 0x1800 與 0x1801
//   * **ANCS 服務根本不存在於裝置上**，iPhone 連上後無從訂閱
//   * 導航通道實質不通
// 因此本段程式碼是「修正既有缺陷」，不只是新增功能。
//
// 保留原有行為
// ------------
// 原本的 GATT Server 廣播（TITA-HUD-NAVI）**完整保留**，
// 作為「被動等待 App 主動推送」的替代路徑。兩種模式並存，互不衝突。
//
// 預設關閉的理由
// --------------
// 本版**無法在沒有 iPhone 的環境完整驗證**此通道。程式碼經建置驗證，
// 但實際配對、訂閱與通知內容解析都需要實機測試才能確認。
// 啟用方式：platformio.ini 的 build_flags 取消註解 -DENABLE_ANCS_CLIENT=1
// ==============================================================================
#if defined(ENABLE_ANCS_CLIENT)

#include <string>
#include <vector>
#include "TeslaSerial.h"   // §48：ANCS 掃描需在發射器已連線時讓路

// ------------------------------------------------------------------------------
// ANCS 協定常數
// ------------------------------------------------------------------------------

// 服務與特徵 UUID（Apple 官方定義，不可變更）
#define ANCS_SERVICE_UUID        "7905F431-B5CE-4E99-A40F-4B1E122D00D0"
#define ANCS_NOTIF_SOURCE_UUID   "9FBF120D-6301-42D9-8C58-25E699A21DBD"
#define ANCS_CONTROL_POINT_UUID  "69D1D8F3-45E1-49A8-9821-9BBDFDAAD9D9"
#define ANCS_DATA_SOURCE_UUID    "22EAC6E9-24D6-4BB5-BE44-B36ACE7C7BFB"

// Notification Source 的事件類型
#define ANCS_EVENT_ADDED     0
#define ANCS_EVENT_MODIFIED  1
#define ANCS_EVENT_REMOVED   2

// Control Point 的命令
#define ANCS_CMD_GET_NOTIFICATION_ATTRIBUTES 0

// 屬性 ID
#define ANCS_ATTR_APP_IDENTIFIER 0
#define ANCS_ATTR_TITLE          1
#define ANCS_ATTR_SUBTITLE       2
#define ANCS_ATTR_MESSAGE        3

// 請求長度上限。ANCS 的通知受協商後的 MTU 限制，請求過長會導致回應被截斷。
// 取 Title 24 + Message 120，加上標頭（1+4+3+3+1 = 12）共 156 B，
// 在 MTU 247（有效負載 244 B）下有充足餘裕。
#define ANCS_MAX_TITLE_LEN   24
#define ANCS_MAX_MESSAGE_LEN 120

// ------------------------------------------------------------------------------
// 狀態
// ------------------------------------------------------------------------------

enum AncsState : uint8_t {
    ANCS_IDLE = 0,
    ANCS_SCANNING,
    ANCS_CONNECTING,
    ANCS_READY,
    ANCS_BACKOFF,
    ANCS_REST         // §48：掃描週期中的「休息」段（不碰 radio）
};

// ==============================================================================
// §48 連線抖動治理（流暢度根因之一）
// ==============================================================================
// 實測症狀（2026-09-23 台上bench，週邊有真實 iPhone）：
//   [ANCS] Found candidate device → Connecting → Service not found → Disconnected
//   以 **約 2 秒** 的週期無限重播，同輪 `[Tesla] 解碼行 : 0`、fps 恆 1.00。
// 原因：
//   ① 候選判準過寬 —— 只憑 manufacturer id 0x4C,0x00 就把週邊 Apple 裝置當目標；
//   ② 无失敗記憶 —— 同一台「沒有開共享系統通知」的 iPhone 被無限重試；
//   ③ 退避底限 2 s，且 onDisconnect 會重戳 s_ancsStateMs 把剛開始的退避歸零；
//   ④ 掃描 duration=0（永久掃）＋ 主動掃描，radio 一直被霸佔。
// 修法：黑名單（依 MAC）＋收緊判準（RSSI）＋全域連線節流＋掃描/休息週期化
//       ＋發射器已連線時讓路。
// ------------------------------------------------------------------------------
constexpr uint32_t ANCS_BACKOFF_INIT_MS     = 5000;    // 原 2000：對真人裝置太激進
constexpr uint32_t ANCS_BACKOFF_MAX_MS      = 30000;
constexpr uint32_t ANCS_CONNECT_THROTTLE_MS = 30000;   // 兩次 connect() 的最小間隔
constexpr uint32_t ANCS_BLACKLIST_TTL_MS    = 600000;  // 10 分鐘內不再碰同一台裝置
constexpr size_t   ANCS_BLACKLIST_MAX       = 8;
constexpr int8_t   ANCS_MIN_RSSI            = -60;     // 只碰「就在旁邊」的裝置
constexpr uint32_t ANCS_SCAN_ON_MS          = 10000;   // 掃描 10 s
constexpr uint32_t ANCS_SCAN_OFF_MS         = 20000;   // 休息 20 s
constexpr uint32_t ANCS_LINKED_RECHECK_MS   = 60000;   // 行車連線中每 60 s 才回查一次

static AncsState   s_ancsState      = ANCS_IDLE;
static uint32_t    s_ancsStateMs    = 0;
static uint32_t    s_ancsBackoffMs  = ANCS_BACKOFF_INIT_MS;   // 失敗後退避，避免瘋狂重試
static bool        s_ancsFound      = false;
static NimBLEAddress s_ancsTargetAddr;
static std::string s_ancsTargetAddrStr;
static NimBLEClient* s_ancsClient   = nullptr;
static NimBLERemoteCharacteristic* s_ancsControlPoint = nullptr;
static NimBLERemoteCharacteristic* s_ancsDataSource   = nullptr;

// 連線節流／讓路
static uint32_t    s_lastConnectAttemptMs = 0;
static uint32_t    s_lastLinkedCheckMs    = 0;
static bool        s_carLinkedNow         = false;

// 已確認「沒有 ANCS 服務」的裝置（依 MAC，帶 TTL）
struct AncsBadDevice { std::string addr; uint32_t untilMs; };
static std::vector<AncsBadDevice> s_ancsBlacklist;

/// 該 MAC 是否還在黑名單有效期內；順手清掉已過期的條目。
static bool ancsBlacklisted(const std::string& addr, uint32_t now)
{
    for (size_t i = s_ancsBlacklist.size(); i-- > 0;) {
        if ((int32_t)(now - s_ancsBlacklist[i].untilMs) >= 0) {
            s_ancsBlacklist.erase(s_ancsBlacklist.begin() + i);
        }
    }
    for (const auto& e : s_ancsBlacklist) {
        if (e.addr == addr) return true;
    }
    return false;
}

static void ancsBlacklistAdd(const std::string& addr, uint32_t now, const char* why)
{
    for (auto& e : s_ancsBlacklist) {
        if (e.addr == addr) { e.untilMs = now + ANCS_BLACKLIST_TTL_MS; return; }
    }
    if (s_ancsBlacklist.size() >= ANCS_BLACKLIST_MAX) {
        s_ancsBlacklist.erase(s_ancsBlacklist.begin());   // 最舊的先淘汰
    }
    s_ancsBlacklist.push_back({addr, now + ANCS_BLACKLIST_TTL_MS});
    Serial.printf("[ANCS] 黑名單 %s（%s）%u 分鐘內不再重試\n",
                  addr.c_str(), why, (unsigned)(ANCS_BLACKLIST_TTL_MS / 60000));
}

/// 發射器是否已連線（行車中）。連線中 ⇒ 渲染鏈不該再被 ANCS 掃描/連線打斷。
static bool ancsCarLinked(uint32_t now)
{
    if (s_lastLinkedCheckMs == 0 ||
        (uint32_t)(now - s_lastLinkedCheckMs) >= ANCS_LINKED_RECHECK_MS) {
        s_lastLinkedCheckMs = now;
        s_carLinkedNow = g_TeslaSerial.getStatus().isLinked;
    }
    return s_carLinkedNow;
}

/// §48：`NimBLEScan` 是**全域單例**，`TeslaSerial::startNimBleFallbackScan()`
/// 用同一個物件掃「TITA 發射器」（3 s 一輪、每 15 s 一次），而且會把自己的
/// callback 蓋過來。ANCS 若在此期間 start()/stop()，會直接踩掉發射器這條
/// **唯一不需硬體修復就能拿到車況資料**的路徑。故發射器掃描窗口內 ANCS 完全不碰 scan。
/// 上限 8 s：即使診斷狀態滯留，ANCS 也會自愈重啟掃描。
static bool ancsTxScanActive()
{
    const BleDiagnostics d = g_TeslaSerial.getBleDiag();
    const bool inScanWindow = (d.state == BLE_SCANNING || d.state == BLE_CONNECT_SCAN);
    return inScanWindow && d.stateElapsedMs < 8000;
}

// ------------------------------------------------------------------------------
// 通知處理
// ------------------------------------------------------------------------------

/// 向 Control Point 請求指定通知的標題與內容。
static void ancsRequestAttributes(uint32_t uid)
{
    if (s_ancsControlPoint == nullptr || !s_ancsControlPoint->canWrite()) {
        return;
    }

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

    buf[n++] = 0;   // 屬性清單結束

    s_ancsControlPoint->writeValue(buf, n, true);
}

/// Notification Source 通知：8 bytes 事件描述。
static void ancsOnNotificationSource(NimBLERemoteCharacteristic* chr,
                                     uint8_t* data, size_t len, bool isNotify)
{
    (void)chr; (void)isNotify;
    if (len < 8) {
        return;
    }

    const uint8_t eventId = data[0];
    const uint8_t eventFlags = data[1];
    const uint8_t categoryId = data[2];
    uint32_t uid = (uint32_t)data[4]
                 | ((uint32_t)data[5] << 8)
                 | ((uint32_t)data[6] << 16)
                 | ((uint32_t)data[7] << 24);

    // 只處理「新增」事件；Silent 的通知（bit0）不應顯示
    if (eventId != ANCS_EVENT_ADDED) {
        return;
    }
    if ((eventFlags & 0x01) != 0) {
        return;
    }

    Serial.printf("[ANCS] Notification: cat=%u uid=%u\n", categoryId, (unsigned)uid);
    ancsRequestAttributes(uid);
}

/// Data Source 通知：回應 GetNotificationAttributes。
/// 格式：cmdID(1) + uid(4) + [attrID(1) + len(2, LE) + data(len)]...
static void ancsOnDataSource(NimBLERemoteCharacteristic* chr,
                             uint8_t* data, size_t len, bool isNotify)
{
    (void)chr; (void)isNotify;
    if (len < 5 || data[0] != ANCS_CMD_GET_NOTIFICATION_ATTRIBUTES) {
        return;
    }

    std::string title;
    std::string message;

    size_t i = 5;   // 跳過 cmdID(1) + uid(4)
    while (i + 3 <= len) {
        const uint8_t attrId = data[i];
        if (attrId == 0) {
            break;   // 結束標記
        }
        uint16_t attrLen = (uint16_t)data[i + 1] | ((uint16_t)data[i + 2] << 8);
        i += 3;
        if (i + attrLen > len) {
            attrLen = (uint16_t)(len - i);   // 被 MTU 截斷，取實際可用長度
        }

        std::string val(reinterpret_cast<const char*>(data + i), attrLen);
        if (attrId == ANCS_ATTR_TITLE) {
            title = val;
        } else if (attrId == ANCS_ATTR_MESSAGE) {
            message = val;
        }
        i += attrLen;
    }

    if (title.empty() && message.empty()) {
        return;
    }

    // 導航指令通常落在 message；若為空則退回 title，避免整則通知被丟棄
    const std::string& body = message.empty() ? title : message;
    parseAmapNotification(title, body);
}

// ------------------------------------------------------------------------------
// 掃描與連線
// ------------------------------------------------------------------------------

class AncsAdvertisedDeviceCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice* dev) override {
        if (s_ancsFound) {
            return;
        }
        // iPhone 辨識（§48 收緊）：
        //   1) 廣播內含 ANCS UUID —— 最強證據，但 iPhone 平常**不**把 ANCS
        //      放進廣播封包，只靠這條幾乎永遠掃不到（原實作的盲點）。
        //   2) 名稱含 "iPhone"（含「○○的 iPhone」）**且 RSSI > -60**：
        //      導航通知只可能來自身邊的手機，遠端的同名裝置一律不理。
        //   3) ~~Manufacturer data = 0x4C,0x00~~ —— 已移除單獨觸發。
        //      這是最弱的一條：任何 Apple 週邊都帶這個公司 ID，却不是每台都有
        //      ANCS 可連。實測日誌（2026-09-23）為
        //      Found candidate → Service not found → Disconnected 以約 2 s 週期
        //      無限重播；無論候選是被哪條線索選出的，收斂條件都是下面的
        //      黑名單＋RSSI＋節流。
        // 誤判代價有限：黑名單會記住这台裝置 10 分鐘，不再重複嘗試。
        const uint32_t now = millis();
        const bool hasAncs = dev->isAdvertisingService(NimBLEUUID(ANCS_SERVICE_UUID));
        const std::string name = dev->getName();
        const bool looksLikeIphone =
            name.find("iPhone") != std::string::npos ||
            name.find("iphone") != std::string::npos;
        const bool nearEnough = dev->getRSSI() > (int)ANCS_MIN_RSSI;
        if (!hasAncs && !(looksLikeIphone && nearEnough)) {
            return;
        }
        // 黑名單檢查放在最後：避免對每一筆廣播結果做字串比較
        const std::string addr = dev->getAddress().toString();
        if (ancsBlacklisted(addr, now)) {
            return;
        }
        s_ancsTargetAddr     = dev->getAddress();
        s_ancsTargetAddrStr  = addr;
        s_ancsFound = true;
        Serial.printf("[ANCS] Found candidate device: %s (%s rssi=%d) ancs=%d name=%d\n",
                      name.c_str(), addr.c_str(), dev->getRSSI(), hasAncs, looksLikeIphone);
    }
};

// 掃描回調實例（常駐，不再每輪 new）。LED 燈帶 client 共用同一個全域 NimBLEScan
// 單例、起掃時會踩掉這根指標，掃完用 ancsRestoreScanCallbacks() 交還 —— 見
// src/LedLink.h 的說明（發射器每輪自己重設，不需要鉤子）。
static AncsAdvertisedDeviceCallbacks* s_ancsScanCb = nullptr;

class AncsClientCallbacks : public NimBLEClientCallbacks {
    void onDisconnect(NimBLEClient* pClient) override {
        (void)pClient;
        Serial.println("[ANCS] Disconnected from iPhone");
        s_ancsControlPoint = nullptr;
        s_ancsDataSource = nullptr;
        s_bleConnected = false;
        s_info.isNavigating = false;
        // ★ §48：原本無條件切 BACKOFF 並重戳 s_ancsStateMs。
        //   但「Service not found」路徑已經先自己進退避並計時了，
        //   斷線回調隨後又把時間戳覆蓋 ⇒ 退避從頭開始，實際週期退化成
        //   「約 2 秒就一直重連」。故只有在 READY（真的掉線）時才重置退避。
        if (s_ancsState == ANCS_READY) {
            s_ancsState = ANCS_BACKOFF;
            s_ancsStateMs = millis();
        }
    }
};

/// 連線成功後：探索 ANCS 服務下的三個特徵並訂閱。
static bool ancsSubscribe(NimBLEClient* client)
{
    NimBLERemoteService* svc = client->getService(NimBLEUUID(ANCS_SERVICE_UUID));
    if (svc == nullptr) {
        Serial.println("[ANCS] Service not found — 對方可能未開啟『共享系統通知』");
        ancsBlacklistAdd(s_ancsTargetAddrStr, millis(), "no ANCS service");
        return false;
    }

    NimBLERemoteCharacteristic* notifSrc = svc->getCharacteristic(NimBLEUUID(ANCS_NOTIF_SOURCE_UUID));
    s_ancsControlPoint = svc->getCharacteristic(NimBLEUUID(ANCS_CONTROL_POINT_UUID));
    s_ancsDataSource   = svc->getCharacteristic(NimBLEUUID(ANCS_DATA_SOURCE_UUID));

    if (notifSrc == nullptr || s_ancsControlPoint == nullptr || s_ancsDataSource == nullptr) {
        Serial.println("[ANCS] 特徵不完整，無法訂閱");
        s_ancsControlPoint = nullptr;
        s_ancsDataSource = nullptr;
        ancsBlacklistAdd(s_ancsTargetAddrStr, millis(), "incomplete ANCS chars");
        return false;
    }

    if (!s_ancsDataSource->subscribe(true, ancsOnDataSource)) {
        Serial.println("[ANCS] Data Source 訂閱失敗");
        return false;
    }
    if (!notifSrc->subscribe(true, ancsOnNotificationSource)) {
        Serial.println("[ANCS] Notification Source 訂閱失敗");
        return false;
    }

    Serial.println("[ANCS] 訂閱完成 — 等待高德地圖通知");
    return true;
}

/// 狀態機：每次 tick 只推進一步，不阻塞。
static void ancsClientTick()
{
    const uint32_t now = millis();

    // ★ §48 讓路：發射器已連線（行車資料鏈活著）時，ANCS 完全不碰 radio，
    //   每 ANCS_LINKED_RECHECK_MS 才回查一次；READY（已訂閱成功）不受影響。
    if (s_ancsState != ANCS_READY && ancsCarLinked(now)) {
        if (s_ancsState != ANCS_REST) {
            if (NimBLEDevice::getScan()->isScanning()) {
                NimBLEDevice::getScan()->stop();
            }
            s_ancsState = ANCS_REST;
            s_ancsStateMs = now;
            s_ancsFound = false;
            Serial.println("[ANCS] 發射器已連線 → ANCS 暫停掃描讓路");
        }
        return;
    }

    // ★ §48：發射器正在用同一個 NimBLEScan 掃 TITA ⇒ 這 100 ms 什麼都不做
    if (s_ancsState != ANCS_READY && ancsTxScanActive()) {
        return;
    }

    switch (s_ancsState) {
    case ANCS_IDLE:
        // ★ 修正：原本 IDLE 什麼都不做 ⇒ 第一次斷線/失敗後退避結束就永遠停在
        //   IDLE，再也不掃（「連不上藍牙」的狀態機層根因之一）。
        //   現在退避結束後重新起掃，形成 掃描→連線→(退避→重掃) 的閉環。
        if (!NimBLEDevice::getScan()->isScanning()) {
            s_ancsFound = false;
            // §48：原本 duration=0（永久掃）→ 改為 10 秒有界掃描（仍是非阻塞多載），
            //       掃描結束後由 SCANNING 分支進入 REST 休息，radio 不再被霸佔。
            NimBLEDevice::getScan()->start(ANCS_SCAN_ON_MS / 1000, nullptr, false);
            s_ancsState = ANCS_SCANNING;
            s_ancsStateMs = now;
        }
        break;

    case ANCS_SCANNING:
        if (s_ancsFound) {
            NimBLEDevice::getScan()->stop();
            s_ancsState = ANCS_CONNECTING;
            s_ancsStateMs = now;
        } else if ((uint32_t)(now - s_ancsStateMs) >= ANCS_SCAN_ON_MS + 1000) {
            // 掃完一輪沒掃到（或 NimBLE 自行結束）⇒ 休息段，不立刻再起掃
            if (NimBLEDevice::getScan()->isScanning()) {
                NimBLEDevice::getScan()->stop();
            }
            s_ancsState = ANCS_REST;
            s_ancsStateMs = now;
        }
        break;

    case ANCS_REST:
        if ((uint32_t)(now - s_ancsStateMs) >= ANCS_SCAN_OFF_MS) {
            s_ancsState = ANCS_IDLE;
        }
        break;

    case ANCS_CONNECTING: {
        // ★ §48 全域連線節流：兩次 connect() 嘗試至少間隔 30 s。
        //   connect() 本身會阻塞數百 ms～數秒，且連線期間 NimBLE 會壓掉掃描，
        //   這是最直接把 Core 0 渲染鏈與 Core 1 注入讀取拖慢的動作。
        if (s_lastConnectAttemptMs != 0 &&
            (uint32_t)(now - s_lastConnectAttemptMs) < ANCS_CONNECT_THROTTLE_MS) {
            s_ancsState = ANCS_REST;
            s_ancsStateMs = now;
            break;
        }
        s_lastConnectAttemptMs = now;

        s_ancsClient = NimBLEDevice::createClient(s_ancsTargetAddr);
        if (s_ancsClient == nullptr) {
            s_ancsState = ANCS_BACKOFF;
            s_ancsStateMs = now;
            break;
        }
        s_ancsClient->setClientCallbacks(new AncsClientCallbacks(), false);

        Serial.println("[ANCS] Connecting to iPhone...");
        if (!s_ancsClient->connect()) {
            Serial.println("[ANCS] 連線失敗");
            NimBLEDevice::deleteClient(s_ancsClient);
            s_ancsClient = nullptr;
            s_ancsState = ANCS_BACKOFF;
            s_ancsStateMs = now;
            break;
        }

        s_bleConnected = true;
        if (ancsSubscribe(s_ancsClient)) {
            s_ancsState = ANCS_READY;
            s_ancsBackoffMs = ANCS_BACKOFF_INIT_MS;   // 成功後重置退避
            Serial.println("[ANCS] Ready");
        } else {
            s_ancsClient->disconnect();
            NimBLEDevice::deleteClient(s_ancsClient);
            s_ancsClient = nullptr;
            s_bleConnected = false;
            s_ancsState = ANCS_BACKOFF;
            s_ancsStateMs = now;
        }
        break;
    }

    case ANCS_READY:
        // 連線若中斷，onDisconnect 會把狀態切到 BACKOFF
        if (s_ancsClient != nullptr && !s_ancsClient->isConnected()) {
            s_ancsState = ANCS_BACKOFF;
            s_ancsStateMs = now;
        }
        break;

    case ANCS_BACKOFF:
        if (now - s_ancsStateMs >= s_ancsBackoffMs) {
            // 指數退避，上限 30 秒
            s_ancsBackoffMs = (s_ancsBackoffMs * 2 > ANCS_BACKOFF_MAX_MS)
                              ? ANCS_BACKOFF_MAX_MS : s_ancsBackoffMs * 2;
            s_ancsFound = false;
            s_ancsState = ANCS_IDLE;
        }
        break;
    }
}

static void ancsClientTask(void* pvParameters)
{
    (void)pvParameters;
    Serial.println("[ANCS] Client task started on Core 0");

    for (;;) {
        ancsClientTick();
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

/// 啟動 ANCS Client：設定掃描並建立專屬任務。
static void ancsClientBegin()
{
    NimBLEScan* scan = NimBLEDevice::getScan();
    if (!s_ancsScanCb) s_ancsScanCb = new AncsAdvertisedDeviceCallbacks();
    scan->setAdvertisedDeviceCallbacks(s_ancsScanCb, false);
    scan->setActiveScan(true);     // 主動掃描，才拿得到服務 UUID 清單
    // 低佔空比：掃描視窗本身 400-tick 間隔／30-tick 窗口 ≈ 7.5% RF 活動；
    // §48 再把「何時允許掃」也週期化（掃 10 s → 休 20 s），
    // 因為持續掃描從開機跑到找到 iPhone 為止會無限期霸佔 radio，
    // 實測會搶佔 Core 0 的渲染鏈（§45.8 的嫌犯之一）。
    // iPhone 廣告間隔 100 ms~數秒，10 秒窗口仍足够掃到。
    scan->setInterval(400);
    scan->setWindow(30);

    // duration = ANCS_SCAN_ON_MS/1000 → 有界掃描（掃滿 10 s 由 NimBLE 自行結束），
    //             之後由狀態機進入 REST 休息 20 s，不再永久霸佔 radio。
    //
    // ★ 2026-09-17 修正：原本寫 `scan->start(0, false)`，那會解析到
    //   NimBLEScan.h:66 的 `NimBLEScanResults start(uint32_t, bool)` 多載 ——
    //   該多載的語意是「block until scanning has been completed」
    //   （NimBLEScan.cpp:394 註解），內部 `ulTaskNotifyTake(pdTRUE, portMAX_DELAY)`
    //   會永久阻塞；而 duration=0 會被轉成 BLE_HS_FOREVER，掃描永不結束。
    //
    //   實機後果（全可選環境實測）：ancsClientBegin() 由 setup() 呼叫，
    //   因此 setup() 卡在此處永不返回 → 後面的 xTaskCreatePinnedToCore
    //   (taskReadSerial / TaskDisplay) 從未執行 → 車況資料鏈完全失效
    //   （TS$ 注入 16/16 → 0/16）。開機日誌可見 NimBLE 的警告
    //   `W NimBLEScan: Blocking scan called with duration = forever`。
    //
    //   改用 NimBLEScan.h:65 的三參數多載：它只呼叫 ble_gap_disc() 後立即返回，
    //   是非阻塞版本，才符合此處註解所述的意圖。
    scan->start(ANCS_SCAN_ON_MS / 1000, nullptr, false);

    s_ancsState = ANCS_SCANNING;
    s_ancsStateMs = millis();

    // 獨立任務：連線與配對可能阻塞數秒，不可放在顯示任務裡
    xTaskCreatePinnedToCore(ancsClientTask, "ancsClient", 6144, NULL, 2, NULL, 0);

    Serial.println("[ANCS] Client mode enabled — scanning for ANCS devices");
}

#if defined(ENABLE_LED_LINK)
/// LED 燈帶 client 用完全域掃描後，把 ANCS 的回調重新註冊回去（宣告見 LedLink.h）。
/// 冪等、不阻塞：只重設指標，不改掃描參數、不啟掃。
/// NimBLE 尚未 init 時直接回調會拿到未定義狀態，故先查 getInitialized()。
void ancsRestoreScanCallbacks()
{
    if (s_ancsScanCb && NimBLEDevice::getInitialized()) {
        NimBLEDevice::getScan()->setAdvertisedDeviceCallbacks(s_ancsScanCb, false);
    }
}
#endif  // ENABLE_LED_LINK

#endif  // ENABLE_ANCS_CLIENT

// 藍牙伺服器回調
class MyServerCallbacks : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer* pServer) {
        s_bleConnected = true;
        Serial.println("[BLE] iPhone Connected!");
    }
    void onDisconnect(NimBLEServer* pServer) {
        s_bleConnected = false;
        s_info.isNavigating = false;
        Serial.println("[BLE] iPhone Disconnected!");
        NimBLEDevice::startAdvertising();
    }
};

void NaviANCS::begin() {
    // ★ MTU 必須在 init() 之前設定，且必須放大。
    //   預設 ATT MTU 為 23 → 單次寫入／通知上限只有 20 bytes，而一幀 TS$ 約 70 bytes、
    //   `[Tesla]` 結果行約 120 bytes，兩者都會被截斷。
    //   247 是常見的 ATT MTU 值（負載 244 bytes），足以容納本專案所有訊息。
    //   客戶端若協商出更小的 MTU，processChar 是逐位元組狀態機，分塊傳送仍可正確解析。
    NimBLEDevice::init("TITA-HUD-NAVI");
    NimBLEDevice::setMTU(247);
    NimBLEDevice::setSecurityAuth(true, true, true);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

    NimBLEServer* pServer = NimBLEDevice::createServer();
    pServer->setCallbacks(new MyServerCallbacks());

    // 在啟動廣播前建立 BLE 調試服務
    bleDebugBegin(pServer);

    NimBLEAdvertising* pAdvertising = NimBLEDevice::getAdvertising();
    pAdvertising->setName("TITA-HUD-NAVI");
    // ★ 修正 ADV 負載溢位：完整名稱(17B) + 128-bit ANCS UUID(18B) + Flags(3B)
    //   = 38B > 31B 上限，原本會被靜默截斷。UUID 改放 scan response。
    NimBLEAdvertisementData scanRespData;
    scanRespData.setCompleteServices(NimBLEUUID("7905F431-B5CE-4E99-A40F-4B1E122D00D0")); // Apple ANCS Service UUID
    pAdvertising->setScanResponseData(scanRespData);
    pAdvertising->setScanResponse(true);
    pAdvertising->start();
    Serial.println("[ANCS] Advertising as TITA-HUD-NAVI with Apple ANCS");

#if defined(ENABLE_ANCS_CLIENT)
    ancsClientBegin();
#endif

#if defined(ENABLE_LED_LINK)
    // LED 燈帶 client（TL$）：必須在 NimBLEDevice::init() 之後；tick 掛 taskReadSerial。
    // 見 src/LedLink.h 與 docs/LED_PROTOCOL.md。
    ledLinkBegin();
#endif
}

NaviInfo NaviANCS::getNaviInfo() {
    // 5秒無更新則視為退出導航
    if (millis() - s_info.lastUpdateMs > 5000) {
        s_info.isNavigating = false;
    }
    return s_info;
}

bool NaviANCS::isConnected() {
    return s_bleConnected;
}
