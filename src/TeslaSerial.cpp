#include "TeslaSerial.h"
#include "BleDebug.h"      // 無線注入通道（BLE 可寫特徵）與結果行回傳
#include "HudFeatures.h"   // HUD_DEBUG_UI 決定 `~` 指令通道有冇編譯入產品
#include "NaviUI.h"        // ~SEAM 撕裂光學探針（實作喺 main.cpp，喺渲染迴圈度行）
#include "HudPortal.h"     // §124 ~CFG／~SWC：枱架直接入 config mode＋偽造方向盤鍵
#include "HudConfig.h"     // §124 ~CFGSET：按 NVS key 改單項設定（模擬器唔使靠手機）
#ifdef ENABLE_LED_LINK
#include "LedLink.h"       // §S-LED 燈帶搭車機掃描嘅順風車＋~LED 取證指令
#endif
#if HUD_BLEGALAXY
#include "BleGalaxyRadar.h" // §151 P 檔星系雷達：同上搭順風車，唔開第三條掃描路
#endif
#include <esp_system.h>    // §124 ~RST：配置只喺開機套用 ⇒ 枱架要一條重啟路
#include <time.h>
#include <ctype.h>         // toupper()：除錯指令大小寫不拘
#include <string.h>        // §124 ~CFGSET：strchr／key 比對
#include <NimBLEDevice.h>
#include "FlightLog.h"
#include "Raw76Codec.h"   // V1.70 原生 notify（76-byte raw76）VDF 解碼器

// FlightLog：Serial 輸出同時鏡射到 flash。必須在所有 #include 之後（見 FlightLog.h）
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

TeslaSerial g_TeslaSerial;

// §124 config mode 獨佔閘（宣告＋語義見 TeslaSerial.h）。
//   volatile：寫入者可以係 taskReadSerial 以外嘅任務（portal task 重啟前／
//   TaskDisplay 進入點），讀取者係 taskReadSerial。
static volatile bool s_radioPaused = false;
void teslaSetRadioPaused(bool paused) { s_radioPaused = paused; }
bool teslaRadioPaused() { return s_radioPaused; }

static TeslaCarStatus s_car;

// ============================================================================
// §178 S1 熄屏射頻退避（HUD_SLEEP_BACKOFF）
// ----------------------------------------------------------------------------
// 唯一被改嘅數＝「未連線時兩輪起掃之間最快間隔」。原代碼有**兩道**節流（重連引擎
// 2000 ms ＋起掃入口 2000 ms），兩邊都一定要食同一粒 `TESLA_SCAN_GAP_MS()`：只改一邊
// 就等於冇改（内层 2 s 會把階梯靜靜鉗返 2 s）。
// 台階：2 → 4 → 8 → 上限（`HUD_SLEEP_BACKOFF_MAX_MS`，預設 10 s）。每**真起一輪**
// 掃描先升一格；食到一幀／退避解除／手動 ~R 一律歸零 ⇒ 慢落去嘅路徑一定要量得到，
// 唔准喺度留低一粒「睇落退避、實際照掃」嘅假狀態。
// ⚠ 閘 0（出货）行 `#else`：三粒巨集全部展開成常數／空句 ⇒ 兩道節流回到字面 2000、
//   階梯同取證行構造上唔入映像（§24「閘 0 連 unused function 都唔留」口徑，先至量到
//   default env 對 §176 基數嘅真實差值）。呼叫端一律用巨集、唔准直接叫函數，
//   否則 gate 0 會多一份冇人食嘅符號，A/B 就報銷。
// ============================================================================
#if HUD_SLEEP_BACKOFF
static volatile bool s_radio_backoff = false;   // 寫入者＝TaskDisplay，讀者＝taskReadSerial
static uint8_t s_backoff_step = 0;
static const uint32_t kBackoffLadderMs[] = {2000u, 4000u, 8000u, 10000u};
static const uint8_t kBackoffLadderLast =
    (uint8_t)(sizeof(kBackoffLadderMs) / sizeof(kBackoffLadderMs[0]) - 1);

uint32_t teslaScanGapMs() {
    if (!s_radio_backoff) return 2000u;         // 屏亮 ⇒ 恒等原節流
    const uint8_t i = (s_backoff_step > kBackoffLadderLast) ? kBackoffLadderLast : s_backoff_step;
    const uint32_t gap = kBackoffLadderMs[i];
    return (gap > (uint32_t)HUD_SLEEP_BACKOFF_MAX_MS) ? (uint32_t)HUD_SLEEP_BACKOFF_MAX_MS : gap;
}

void teslaSetRadioBackoff(bool on) {
    if (s_radio_backoff == on) return;          // 一次邊沿先印一行（口徑同 [DISP]）
    s_radio_backoff = on;
    s_backoff_step = 0;
    // 取證行：格式字串只寫一次。`gap=` 係**下一步**嘅間隔（step 已歸零 ⇒ 第一輪照樣
    // 2 s 起掃），唔係「而家仲掃唔掃」；`link=` 先係「射頻有冇野做」嘅正面旁證
    // （已連線 ⇒ 本閘構造上零作用，重連引擎唔起掃）。
    char line[96];
    snprintf(line, sizeof(line), "[SLEEP] st=%s step=%u gap=%ums link=%d max=%u",
             on ? "backoff" : "active", (unsigned)s_backoff_step,
             (unsigned)teslaScanGapMs(), s_car.isLinked ? 1 : 0,
             (unsigned)HUD_SLEEP_BACKOFF_MAX_MS);
    Serial.println(line);
}

#define TESLA_SCAN_GAP_MS()     teslaScanGapMs()
#define TESLA_BACKOFF_STEP_UP() do { if (s_backoff_step < kBackoffLadderLast) s_backoff_step++; } while (0)
#define TESLA_BACKOFF_RESET()   do { s_backoff_step = 0; } while (0)
#else
#define TESLA_SCAN_GAP_MS()     (2000u)
#define TESLA_BACKOFF_STEP_UP() do { } while (0)
#define TESLA_BACKOFF_RESET()   do { } while (0)
#endif

// ==============================================================================
// 原生 NimBLE BLE 主機連線（TeslaBleHost）—— 唯一車況鏈路
// ------------------------------------------------------------------------------
// ESP32 內建 NimBLE Central 掃描車上 "TITA" 發射器，GATT 連線後訂閱 V1.70 自建
// 服務（4fafc201-…／beb5483e-…）收 76-byte raw76 幀，交 Raw76Codec 解碼。
// ==============================================================================

static bool s_nimbleClientConnected = false;
static bool s_nimbleClientConnecting = false;
static uint32_t s_lastNimbleScanMs = 0;
static NimBLEClient* s_titaNimbleClient = nullptr;
static NimBLEAddress s_targetNimbleAddress;
static volatile bool s_pendingNimbleConnect = false;
// §180 射頻擁有權兩粒取證＋決策欄（P→D 卡 20 秒呢单事故）：
//   · `s_hasEverLinked`：本開機有冇收過**至少一個** raw76 幀。燈帶讓路閘要用佢做
//     「枱架永遠冇車 ⇒ 唔准把燈帶餓死」嘅反證（2026-10-12 死鎖教訓同一條根：
//     讓路閘一旦構造上永遠成立，隔籬條鏈就永遠唔會有人起掃描）。
//   · `s_scanRefusedBusy`：車況鏈想掃、但射頻**物理上**俾人佔緊嘅次數。
static bool     s_hasEverLinked = false;
static uint32_t s_scanRefusedBusy = 0;
static uint32_t s_scanRefusedLastLogMs = 0;
// 「封包已靜」嘅唯一門檻（ms）：重連 watchdog 同燈帶讓路閘都食呢一粒，唔准各寫 3000。
static constexpr uint32_t CAR_RX_STALE_MS = 3000;

const char* const STOCK_TX_NAMES[] = {
    STOCK_TX_NAME_TITA,
    STOCK_TX_NAME_TITA_ULTRA,
    STOCK_TX_NAME_TITA_SENDER
};
const size_t STOCK_TX_NAMES_COUNT = sizeof(STOCK_TX_NAMES) / sizeof(STOCK_TX_NAMES[0]);

// 原廠寫死嘅發射器 MAC 得 3 個（05:DF:39:4C:99:B4 / …B5 / E4:DE:9F:A7:14:54），
//   ⇒ 前綴表只有呢兩個。
const char* const STOCK_TX_MAC_PREFIXES[] = {
    TITA_TX_MAC_PREFIX,     // "05:DF:39" ← 05:DF:39:4C:99:B4 / 05:DF:39:4C:99:B5
    STOCK_TX_MAC_E4DE9F     // "E4:DE:9F" ← E4:DE:9F:A7:14:54
};
const size_t STOCK_TX_MAC_PREFIXES_COUNT = sizeof(STOCK_TX_MAC_PREFIXES) / sizeof(STOCK_TX_MAC_PREFIXES[0]);

bool isStockTransmitterHit(const char* name, const char* mac, const char* rawStr, const char* targetMac) {
    // 1. 防禦性自身廣播過濾：排除 HUD 自己嘅廣播 ("TITA-HUD-NAVI")。
    //    呢個名稱係跟 iPhone ANCS 導航年代叫 "NAVI"，但名稱未改
    //    （改要連 HudBleServer.cpp 同下面三條比對一次過改），故過濾照留 ——
    //    冇咗佢 HUD 會把自己當原廠發射器。
    if (name && (strcasestr(name, "-HUD-NAVI") != nullptr || strcasestr(name, "HUD-NAVI") != nullptr)) return false;
    if (rawStr && (strcasestr(rawStr, "-HUD-NAVI") != nullptr || strcasestr(rawStr, "HUD-NAVI") != nullptr)) return false;

    // 2. 目標 MAC 比對 (若有指定且非空)
    if (targetMac && targetMac[0] != '\0') {
        if (mac && strcasestr(mac, targetMac) != nullptr) return true;
        if (rawStr && strcasestr(rawStr, targetMac) != nullptr) return true;
    }

    // 3. 原廠發射器已知 MAC 前綴比對（目前只有 "05:DF:39" 與 "E4:DE:9F"）
    for (size_t i = 0; i < STOCK_TX_MAC_PREFIXES_COUNT; i++) {
        const char* prefix = STOCK_TX_MAC_PREFIXES[i];
        if (mac && strcasestr(mac, prefix) != nullptr) return true;
        if (rawStr && strcasestr(rawStr, prefix) != nullptr) return true;
    }

    // 4. 原廠發射器已知廣播名稱比對 ("TITA", "TITA_ULTRA", "TITA_SENDER")
    for (size_t i = 0; i < STOCK_TX_NAMES_COUNT; i++) {
        const char* devName = STOCK_TX_NAMES[i];
        if (name && strcasestr(name, devName) != nullptr) return true;
        if (rawStr && strcasestr(rawStr, devName) != nullptr) return true;
    }

    return false;
}

class TITAAdvertisedDeviceCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice* dev) override {
        std::string name = dev->getName();
        std::string addr = dev->getAddress().toString();
        int rssi = dev->getRSSI();

        const char* tgtMac = g_TeslaSerial.getTargetMac();

        // 1. 優先精確比對廣播服務 UUID 4fafc201-1fb5-459e-8fcc-c5c9c331914b
        bool isHit = false;
        if (dev->isAdvertisingService(NimBLEUUID(TITA_V170_SERVICE_UUID))) {
            isHit = true;
        } else if (isStockTransmitterHit(name.c_str(), addr.c_str(), nullptr, tgtMac)) {
            isHit = true;
        }
        // 命中只認 4fafc201 服務／已知名稱／已知 MAC：附近**手機**都愛廣播 FFE0，
        //   若以 FFE0 作判據會抢先 MATCH FOUND 鎖死錯目標（搶走真 TITA 嘅連線窗口）。

        g_TeslaSerial.addScanDiag(name.c_str(), addr.c_str(), (int16_t)rssi, isHit);

#ifdef ENABLE_LED_LINK
        // 燈帶唔使自己起掃描：NimBLEScan 係單例，兩份 callback／interval 互搶等於
        //   拖慢車況鏈重連（而且車鏈喺枱架一直掃 ⇒ 燈帶嗰邊俾讓路閘閂死，2026-10-12
        //   實測串口一行 [LED] 都出唔到）。呢度將每條 scan result 轉交 LedLink 判一次，
        //   判據（名前綴／FFFF 服務）留喺 LedLink 度，只有一份。
        const bool advLedService = dev->isAdvertisingService(NimBLEUUID(LED_LINK_SERVICE_UUID));
        ledLinkNoteAdvertised(name.c_str(), addr.c_str(), rssi, advLedService);
#elif HUD_BLEGALAXY
        const bool advLedService = false;
#endif
#if HUD_BLEGALAXY
        // §151 P 檔星系雷達都係**搭車**：NimBLEScan 單例＋單一 callback 槽，第三份
        //   「自己起掃」就係 §25 根因 2 嘅形狀。呢度照燈帶一樣轉交每條 result；
        //   「係咪自己人」食上面**已經算過**嘅兩條判據（isHit／advLedService），
        //   BleGalaxyRadar 唔另抄第三份名稱比對（§25⑦ 歸一口徑）。
        BleGalaxyRadar::fillAndNote(dev, isHit ? 1 : 0, advLedService ? 1 : 0);
#endif

        if (isHit && !s_nimbleClientConnected && !s_nimbleClientConnecting && !s_pendingNimbleConnect) {
            Serial.printf("[TeslaBleHost] MATCH FOUND: %s (%s, RSSI: %d dBm)\n",
                          name.c_str(), addr.c_str(), rssi);
            s_targetNimbleAddress = dev->getAddress();
            s_pendingNimbleConnect = true;
            NimBLEDevice::getScan()->stop();
        }
    }
};

class TITANimBLEClientCallbacks : public NimBLEClientCallbacks {
    void onConnect(NimBLEClient* pClient) override {
        Serial.println("[TeslaBleHost] NimBLE Client Connected to TITA Transmitter!");
    }
    void onDisconnect(NimBLEClient* pClient) override {
        s_nimbleClientConnected = false;
        s_nimbleClientConnecting = false;
        Serial.println("[TeslaBleHost] NimBLE Client Disconnected from TITA Transmitter.");
        g_TeslaSerial.onNimBleDisconnect();
    }
};


// ==============================================================================
// BLE 連線診斷實作
// ==============================================================================
// 設計原則：**診斷不可改變被診斷的行為**。
//   所有 diag* 函式只寫 m_bleDiag，不碰射頻、不延遲、不影響控制流。
// ==============================================================================

static const char* bleStateName(BleLinkState s) {
    switch (s) {
    case BLE_IDLE:         return "IDLE";
    case BLE_SCANNING:     return "SCANNING";
    case BLE_CONNECT_SCAN: return "CONN_SCAN";
    case BLE_LINKED:       return "LINKED";
    case BLE_FAILED:       return "FAILED";
    }
    return "?";
}

static const char* bleFailName(BleFailReason f) {
    switch (f) {
    case BLE_ERR_NONE:         return "-";
    case BLE_ERR_CONN_NORESP:  return "CONN no reply";
    case BLE_ERR_CONN_REJECT:  return "CONN rejected";
    }
    return "?";
}

/** 供 UI 模組使用（避免把這兩個 switch 重複一份在 NaviUI.cpp）。 */
const char* bleStateNamePublic(uint8_t s) { return bleStateName((BleLinkState)s); }
const char* bleFailNamePublic(uint8_t f)  { return bleFailName((BleFailReason)f); }

void TeslaSerial::diagSetState(BleLinkState st, uint8_t fail) {
    if (m_bleDiag.state == st && fail == BLE_ERR_NONE) {
        return;   // 同狀態且非失敗，不記 trace（避免刷屏）
    }

    // 環形緩衝：滿了就往前搬一格（BLE_MAX_TRACE 只有 10，成本可忽略）
    if (m_bleDiag.traceCount >= BLE_MAX_TRACE) {
        memmove(&m_bleDiag.trace[0], &m_bleDiag.trace[1],
                sizeof(BleTraceEntry) * (BLE_MAX_TRACE - 1));
        m_bleDiag.traceCount = BLE_MAX_TRACE - 1;
    }
    BleTraceEntry& e = m_bleDiag.trace[m_bleDiag.traceCount++];
    e.atMs = millis();
    e.from = m_bleDiag.state;
    e.to   = st;
    e.fail = fail;

    m_bleDiag.state        = st;
    m_bleDiag.stateSinceMs = millis();
    if (fail != BLE_ERR_NONE) {
        m_bleDiag.lastFail = (BleFailReason)fail;
    }

    Serial.printf("[BLEDBG] %s -> %s%s%s\n",
                  bleStateName(e.from), bleStateName(st),
                  (fail != BLE_ERR_NONE) ? " | FAIL: " : "",
                  (fail != BLE_ERR_NONE) ? bleFailName((BleFailReason)fail) : "");
}

void TeslaSerial::diagResetScan() {
    m_bleDiag.scanCount = 0;
    m_bleDiag.scanHit   = false;
    for (int i = 0; i < BLE_MAX_SCAN_ENTRIES; i++) {
        m_bleDiag.scan[i].name[0] = '\0';
        m_bleDiag.scan[i].mac[0]  = '\0';
        m_bleDiag.scan[i].rssi    = 0;
        m_bleDiag.scan[i].matched = false;
    }
}

void TeslaSerial::diagAddScan(const char* name, const char* mac, int16_t rssi, bool matched) {
    // 同 MAC 去重（掃描會持續回報同一裝置，去重先睇得到「有幾個不同裝置」）
    for (int i = 0; i < m_bleDiag.scanCount; i++) {
        if (strcmp(m_bleDiag.scan[i].mac, mac) == 0) {
            // 已有：更新 RSSI（取較新值）與 matched（一旦命中就維持）
            m_bleDiag.scan[i].rssi = rssi;
            if (matched) {
                m_bleDiag.scan[i].matched = true;
                m_bleDiag.scanHit = true;
            }
            return;
        }
    }
    if (m_bleDiag.scanCount >= BLE_MAX_SCAN_ENTRIES) {
        return;   // 滿了，只保留最初幾個（通常是最近、最強的）
    }
    BleScanEntry& e = m_bleDiag.scan[m_bleDiag.scanCount++];
    strncpy(e.name, name ? name : "", sizeof(e.name) - 1);
    e.name[sizeof(e.name) - 1] = '\0';
    strncpy(e.mac, mac ? mac : "", sizeof(e.mac) - 1);
    e.mac[sizeof(e.mac) - 1] = '\0';
    e.rssi    = rssi;
    e.matched = matched;
    if (matched) {
        m_bleDiag.scanHit = true;
    }

#if FLIGHTLOG_ENABLE
    // 流暢度：掃描明細行**只走 USB、不入 flash**。
    //   原因：littlefs 的 commit（含偶發 4 KB sector erase）會**關閉 cache**，
    //   而 PSRAM 绘制緩衝與 flash 上的 LVGL 字型**共用同一個 cache** ⇒
    //   每一次日誌寫入都把渲染與推屏同時拖慢數倍。
    //   因此體積最大的掃描明細（每次掃描 8–9 行、約 600–700 B/s）不入檔。
    //   證據不遺失：每秒的 `[BLEDBG] T+...` 狀態行仍保留 `scan=N hit=N retry=..`
    //   計數，而 `scan#N` 明細在台架 USB 上照常可見。
    Stream& scanOut = g_FlightLogSerial.raw();
    scanOut.printf("[BLEDBG] scan#%u %s %s rssi=%d%s\n",
                   (unsigned)m_bleDiag.scanCount, e.name, e.mac, (int)rssi,
                   matched ? "  <== MATCH" : "");
#else
    Serial.printf("[BLEDBG] scan#%u %s %s rssi=%d%s\n",
                  (unsigned)m_bleDiag.scanCount, e.name, e.mac, (int)rssi,
                  matched ? "  <== MATCH" : "");
#endif
}

void TeslaSerial::begin() {
    m_lastSuccessPacketMs = millis();
    m_lastReconnectAttemptMs = millis();
    // 開機唔做同步連線：由 update() 負責「開機首次嘗試」。
    // 必須在 begin() 就設起來，否則 update() 首次執行時無從得知。
    m_bootConnectPending = true;

    // --- 診斷初始化 ---
    m_bootMs = millis();
    memset(&m_bleDiag, 0, sizeof(m_bleDiag));
    m_bleDiag.state        = BLE_IDLE;
    m_bleDiag.stateSinceMs = millis();
    strncpy(m_bleDiag.targetMac, m_targetMac, sizeof(m_bleDiag.targetMac) - 1);
    diagResetScan();
    Serial.println("[TeslaSerial] §80 raw76-only link (native NimBLE) initialized");
}


// ==========================================================================
// '~' 文字命令（調試用）。出廠版（HUD_DEBUG_UI=0）一律吃掉不解析。
//   調試通道（USB Serial／BLE 寫特徵）只認 '~' 命令 ＋ A5A55A 二進位信封。
// ==========================================================================
static bool teslaHandleCommandChar(uint8_t c) {
#if !HUD_DEBUG_UI
    (void)c;
    return false;
#else
    // §124：24 → 32。`~CFGSET=ring_sweep=20000`（最長 key 10 + 4 位值）連 '~' 已 24 字，
    //   舊尺寸會**靜截尾** ⇒ 值變一半、key 唔識，難查。多 8 byte 靜態 RAM 換掉呢類坑。
    static char s_cmdBuf[32];
    static uint8_t s_cmdLen = 0;
    if (s_cmdLen == 0 && c == '~') {
        s_cmdBuf[s_cmdLen++] = (char)c;
        return true;
    }
    if (s_cmdLen > 0) {
        if (c == '\n' || c == '\r') {
            s_cmdBuf[s_cmdLen] = '\0';
            char* name = s_cmdBuf + 1;
            for (char* p = name; *p; ++p) *p = (char)toupper((unsigned char)*p);

            if (strcmp(name, "R") == 0 || strcmp(name, "RECONNECT") == 0) {
                g_TeslaSerial.requestReconnect();
                Serial.println("[TeslaSerial] cmd: reconnect requested (immediate)");
            } else if (strcmp(name, "D") == 0 || strcmp(name, "DIAG") == 0) {
                BleDiagnostics d = g_TeslaSerial.getBleDiag();
                Serial.printf("[BLEDBG] (on-demand) state=%s fail=%s "
                              "scan=%u hit=%d retry=%u/%u\n",
                              bleStateName((BleLinkState)d.state),
                              bleFailName((BleFailReason)d.lastFail),
                              (unsigned)d.scanCount,
                              d.scanHit ? 1 : 0, (unsigned)d.attempts,
                              (unsigned)d.totalAttempts);
            } else if (strcmp(name, "L") == 0 || strcmp(name, "LOG") == 0) {
                // 匯出 FlightLog 到 USB（#FLIGHTLOG BEGIN/END 由 flightLogDump 自印）。
                // ★ 必須用 raw()：本檔 `#define Serial g_FlightLogSerial`，
                //   用 &Serial 會自我污染（匯出內容又被寫回 boot.log）。
                Stream& raw = g_FlightLogSerial.raw();
                flightLogDump(&raw);
            } else if (strcmp(name, "C") == 0 || strcmp(name, "CLEARLOG") == 0) {
                flightLogClear();
                // 刻意用替身留痕（寫喺清空之後，唔影響啱啱被清掉嘅內容）
                Serial.println("[TeslaSerial] cmd: flight log cleared");
            } else if (strcmp(name, "F") == 0 || strcmp(name, "F=GO") == 0 ||
                       strcmp(name, "FORMAT") == 0 ||
                       strcmp(name, "FORMAT=GO") == 0) {
                // `~F` 只報告 used vs 實體日誌位元組；`~F=GO` 先真落刀
                //   （抹分區不可逆，一定要明確批准）。
                const bool go = (strstr(name, "=GO") != nullptr);
                flightLogFormatPartition(go);
            } else if (strcmp(name, "SEAM") == 0 ||
                       strncmp(name, "SEAM=", 5) == 0) {
                // 撕裂「移動縫」光學探針（P 檔静止限定；行車中即時自動退出）
                char* arg = strchr(name, '=');
                if (arg && strcmp(arg + 1, "OFF") == 0) {
                    hudSeamProbeStop("用家手動停止");
                    Serial.println("[TeslaSerial] cmd: ~SEAM=OFF 已請求停止探針");
                } else {
                    uint32_t secs = 0;
                    bool bad = false;
                    if (arg) {
                        const char* p = arg + 1;
                        if (!*p) bad = true;
                        while (*p) {
                            if (!isdigit((unsigned char)*p)) { bad = true; break; }
                            if (secs < 600u) secs = secs * 10u + (uint32_t)(*p - '0');
                            p++;
                        }
                    }
                    if (bad) {
                        Serial.println("[TeslaSerial] cmd: 格式 ~SEAM=<秒 1..60> "
                                       "或 ~SEAM=OFF");
                    } else {
                        hudSeamProbeStart(secs * 1000u);
                    }
                }
            } else if (strncmp(name, "RG", 2) == 0 && name[2] == '=') {
                // §106c/g/h A/B 探針：~RG=0 關推送、1 bbox、2 全幀漸進、3 全寬 Y-band
                const char* v = name + 3;
                if (v[0] >= '0' && v[0] <= '3' && !v[1]) {
                    hudRingPushSetMode((uint8_t)(v[0] - '0'));
                } else {
                    Serial.println("[TeslaSerial] cmd: 格式 ~RG=0/1/2/3");
                }
            } else if (strncmp(name, "SLF=", 4) == 0) {
                // §106f 讀幀掃描探針：~SLF=<hdrcmd hex>,<addrmode 0..6>,<dummy bits 0..16>[,<dcs hex>]
                const char* p = name + 4;
                char* e1 = nullptr; char* e2 = nullptr; char* e3 = nullptr; char* e4 = nullptr;
                const unsigned long cmd = strtoul(p, &e1, 16);
                const bool has_am = (e1 && *e1 == ',');
                const unsigned long am = has_am ? strtoul(e1 + 1, &e2, 10) : 0xFF;
                const bool has_dm = (e2 && *e2 == ',');
                const unsigned long dm = has_dm ? strtoul(e2 + 1, &e3, 10) : 0xFF;
                const bool has_dcs = (e3 && *e3 == ',');
                const unsigned long dcs = has_dcs ? strtoul(e3 + 1, &e4, 16) : 0;
                if (cmd <= 0xFF && has_am && am <= 6 && has_dm && dm <= 16 &&
                    (!has_dcs || (dcs <= 0xFF && e4 && !*e4)) &&
                    (has_dcs || (e3 && !*e3))) {
                    hudRingScanGateSetFraming((uint8_t)cmd, (uint8_t)am, (uint8_t)dm, (uint8_t)dcs);
                } else {
                    Serial.println("[TeslaSerial] cmd: 格式 ~SLF=<hex>,<0..6>,<0..16>[,<dcs hex>] "
                                   "例 ~SLF=33,4,8 或 ~SLF=33,4,8,0A");
                }
            } else if (strncmp(name, "SL", 2) == 0 && name[2] == '=') {
                // §106f 臨時 A/B 探針：~SL=0 關掃描線閘（§106e 行為）、~SL=1 開
                const char* v = name + 3;
                if (v[0] == '0' && !v[1]) {
                    hudRingScanGateSetEnabled(false);
                } else if (v[0] == '1' && !v[1]) {
                    hudRingScanGateSetEnabled(true);
                } else {
                    Serial.println("[TeslaSerial] cmd: 格式 ~SL=0 或 ~SL=1");
                }
            } else if (strcmp(name, "SENT") == 0) {
                // §95 哨兵閃動**視覺**測試（觸發閘未接：sentryModeState 語義待實車 log 定案）
                naviui_sentry_flash_request();
                Serial.println("[TeslaSerial] cmd: ~SENT → 哨兵閃動 3 下已請求（僅測試視覺）");
            } else if (strcmp(name, "BYE") == 0) {
                // §96 告別圖預覽：即刻擺 5 秒，唔使凑「關門＋45 s 冇郁」呢類熄屏證據。
                //   熄屏判定一行冇改；5 秒之後政策照原樣接管（該熄就熄、該亮就亮）。
                hudFarewellPreview();
                Serial.println("[TeslaSerial] cmd: ~BYE → 告別圖 5 秒預覽（唔改熄屏判定）");
#ifdef ENABLE_LED_LINK
            } else if (strcmp(name, "LED") == 0 || strncmp(name, "LED=", 4) == 0) {
                // 燈帶取證／控制：`~LED` dump 狀態、`~LED=scan` 強制開一窗掃描、
                //   `~LED=<mac>` 釘住直連、`~LED=on|off` 用固件推送路徑試開熄、
                //   `~LED=hsv=<h>,<s>,<v>[,<bri>]` 直接送一格靜態色（h 0..255 半度数
                //   ＝度數÷2，台架逐格目視閉環嘅刻度；唔使繞效果表先試到色），
                //   `~LED=clr` 清 NVS（唯一刪 MAC 嘅路，失敗自癒唔准自己刪）。
                ledLinkDebugCommand(name[3] == '=' ? name + 4 : "");
#endif
#if HUD_BLEGALAXY
            } else if (strcmp(name, "BLE") == 0 || strncmp(name, "BLE=", 4) == 0) {
                // §151 星系雷達取證／控制：`~BLE` dump、`~BLE=burst` 即刻爆一次、
                //   `~BLE=win=0|1` A/B 射頻觀察窗（0＝純搭車況鏈順風車）。
                //   ⚠ 呢度**冇**任何發射／配對偽造入口：本模組射頻只讀（見檔頭紅線）。
                bleGalaxyDebugCommand(name[3] == '=' ? name + 4 : "");
#endif
#if HUD_WIFI_CONFIG
            } else if (strcmp(name, "CFG") == 0) {
                // §124 枱架入口：即刻請求入 config mode（跳過方向盤長按偵測，
                //   所以實車未證到 SWC 碼之前照樣可以驗熱點／網頁／OTA／QR 成條路）。
                //   ⚠ 呢度**唔复查** P 檔＋速 0：指令係人手喺 USB/BLE 打落去嘅明確意圖，
                //   行車中亂打會斷車況鏈 ⇒ 用家責任；正常行車入口請用方向盤長按。
                hudPortalRequest("cmd ~CFG");
                Serial.println("[TeslaSerial] cmd: ~CFG → config mode 已請求（下一輪 taskReadSerial 進入）");
            } else if (strncmp(name, "SWC=", 4) == 0) {
                // §124 偽造方向盤鍵：~SWC=<左鍵>/<左滾>/<右鍵>/<右滾>（十進，0..7）
                //   ⇒ 枱架用嚟驗「長按 N 秒進入 config」偵測，唔使改代碼。
                //   呢四格正常由 raw76ApplyTo 寫；注入之後冇真幀先會保留（幀到就覆蓋，符合預期）。
                unsigned long a = 0, b = 0, c = 0, d = 0;
                const char* p = name + 4;
                char* e = nullptr;
                a = strtoul(p, &e, 10);
                bool ok = (e && *e == '/');
                if (ok) { p = e + 1; b = strtoul(p, &e, 10); ok = (e && *e == '/'); }
                if (ok) { p = e + 1; c = strtoul(p, &e, 10); ok = (e && *e == '/'); }
                if (ok) { p = e + 1; d = strtoul(p, &e, 10); ok = (e && !*e); }
                if (!ok || a > 7u || b > 3u || c > 7u || d > 3u) {
                    Serial.println("[TeslaSerial] cmd: 格式 ~SWC=<0..7>/<0..3>/<0..7>/<0..3> 例 ~SWC=0/0/1/0");
                } else {
                    s_car.swcLeftButton  = (uint8_t)a;
                    s_car.swcLeftScroll  = (uint8_t)b;
                    s_car.swcRightButton = (uint8_t)c;
                    s_car.swcRightScroll = (uint8_t)d;
                    Serial.printf("[TeslaSerial] cmd: ~SWC → L=%u/%u R=%u/%u（僅本輪注入，raw76 幀到即覆蓋）\n",
                                  (unsigned)a, (unsigned)b, (unsigned)c, (unsigned)d);
                }
            } else if (strncmp(name, "CFGSET=", 7) == 0) {
                // §124 枱架改**單項**設定：~CFGSET=<key>=<值>（key 大細唔敏感，值十進）。
                //   做咩要：配置嘅生效時機係**開機**（HudConfig.h 紅線：充電環 LUT／
                //   遮蔽表喺 NaviUI::init 一次砌好，行中改會切口），而网页 save 又一定要
                //   手機 ⇒ 冇呢條路就驗證唔到「改值 → [CFG] 對帳 → 重啟生效」。
                //   ⚠ 命令名經 toupper 過 ⇒ key 要落返小寫先至搵到 kCfgFields。
                const char* kv = name + 7;
                const char* eq = strchr(kv, '=');
                const CfgField* f = nullptr;
                char key[16];
                if (eq && eq > kv) {
                    const size_t n = (size_t)(eq - kv);
                    if (n < sizeof(key)) {
                        for (size_t i = 0; i < n; i++) {
                            key[i] = (char)tolower((unsigned char)kv[i]);
                        }
                        key[n] = '\0';
                        f = hudConfigFind(key);
                    }
                }
                char* e = nullptr;
                const unsigned long v = eq ? strtoul(eq + 1, &e, 10) : 0;
                const bool val_ok = eq && e && *e == '\0' && e != eq + 1;
                if (!f || !val_ok) {
                    Serial.printf("[TeslaSerial] cmd: 格式 ~CFGSET=<key>=<值> "
                                  "（key 例 br_day/off_frozen/ring_w，值十進）\n");
                } else {
                    hudCfgSetFieldValue(*f, (uint16_t)v);
                    // 鉗位＝同網頁 save 同一條路（逐項 min/max ＋ soc 交叉校驗）
                    const int fixed = hudConfigClamp(hudConfigMutable());
                    const bool ok = hudConfigSave();
                    Serial.printf("[TeslaSerial] cmd: ~CFGSET %s=%lu 鉗位=%d NVS=%s "
                                  "⇒ 重啟先生效（~RST）\n",
                                  f->key, v, fixed, ok ? "ok" : "FAILED");
                    hudConfigLog("serial");   // 模擬器逐字對帳用
                }
            } else if (strcmp(name, "RST") == 0) {
                // §124 枱架重啟路徑：改完設定要重开机先見到效果；USB 拔插之外呢條先至能
                //   同 ~CFGSET 排住用。esp_restart 前印一行 ⇒ 開機 [CFG] src=nvs 先有對照。
                Serial.println("[TeslaSerial] cmd: ~RST → esp_restart（配置生效路徑）");
                esp_restart();
// §126 順手接：上面 RST 分支體結束嘅 `}` 唔喺呢度——成條 if-chain 由下面
// `} else {unknown}` 收口，#endif 必須貼喺佢前面（先至同時攞到 =1 接鏈／=0 跳鏈）。
// 併發 session 18:51 重組時多留咗一支 `}` ⇒ 三 env 全部 compile 唔到，呢度移除。
#endif  // HUD_WIFI_CONFIG
            } else {
                Serial.printf("[TeslaSerial] cmd: unknown '~%.16s' "
                              "(known: ~R, ~D, ~L, ~C, ~F[=GO], "
                              "~SEAM[=<秒>|=OFF], ~RG=<0|1|2|3>, ~SL=<0|1>, ~SLF=<h>,<a>,<d>[,<dcs>], "
                              "~SENT, ~BYE, ~CFG, ~SWC=<l>/<ls>/<r>/<rs>, "
                              "~CFGSET=<key>=<值>, ~RST"
#ifdef ENABLE_LED_LINK
                              ", ~LED（取證）/ ~LED=scan / ~LED=<mac> / ~LED=on|off "
                              "/ ~LED=hsv=<h>,<s>,<v>[,<bri>] / ~LED=clr"
#endif
#if HUD_BLEGALAXY
                              ", ~BLE（取證）/ ~BLE=burst / ~BLE=win=0|1"
#endif
                              ")\n", name);
            }
            s_cmdLen = 0;
            return true;
        }
        if (s_cmdLen < sizeof(s_cmdBuf) - 1) {
            s_cmdBuf[s_cmdLen++] = (char)c;
        } else {
            s_cmdLen = 0;
            Serial.println("[TeslaSerial] cmd: too long, discarded");
        }
        return true;
    }
    return false;
#endif  // HUD_DEBUG_UI
}

// ==========================================================================
// 調試通道路由器（USB Serial ＋ BLE 寫特徵共用）。
//   '~' 文字命令只喺 IDLE 認前綴；其餘位元組行 0xA5 0xA5 0x5A ＋
//   76-byte 信封狀態機。信封點解要有：二進位 raw76 幀入面可以有
//   '~'/'T'/'S'/'$' 任何 byte，無信封就無法同文字命令可靠分流。
//   100ms 位元組間逾時：半截封包唔好卡死路由器。
//
//   信封係**三粒同位元組**（A5 A5 5A）逐粒核對：第三粒唔啱 ⇒ 呢粒可以再當
//   新頭嘅第一粒（A5 A5 A5 5A 都要食到）。因為有第三粒，漏咗一粒 byte 就
//   讀唔中 0x5A ⇒ 丟幀並重新對齊，唔會將錯就錯渲染移位嘅欄位；偽同機率
//   亦由 2 粒特定 byte（1/65,536）降到 3 粒（1/16,777,216）。
//   ⚠ 只影響 **USB／BLE 調試通道**：實車 BLE notify 直入 `ingestRaw76`，
//   唔經呢部狀態機。工具端 `hud_simulator.py` 嘅 `ENVELOPE` 同步（3 byte）。
// ==========================================================================
void TeslaSerial::processStreamByte(uint8_t c) {
    if (teslaHandleCommandChar(c)) return;

    // 逾時時間戳武裝：信封首 byte（入 state1）同 state1 出口都刷新時間戳
    //   ⇒ 逾時語義係「信封內相鄰 byte 間隔 >100ms 就丟」。
    //   時間戳一定要喺第一粒就武裝，否則初值 0 會令第一粒 payload byte 必被判逾時
    //   丟走、再都冇機會刷新 ⇒ A5A55A 通道成條死（chicken-and-egg）。
    // 狀態：0 IDLE ／ 1 已見 A5 ／ 2 已見 A5A5（等 0x5A）／ 3 收 76-byte payload
    if (m_streamState == 0) {
        if (c == 0xA5) { m_streamState = 1; m_streamLastByteMs = millis(); }
        return;
    }
    if (m_streamState == 1) {
        m_streamLastByteMs = millis();
        m_streamState = (c == 0xA5) ? 2 : 0;
        m_streamLen = 0;
        return;
    }
    // state 2：等第三粒信封 byte（0x5A）。逾時照樣返 IDLE（半截信封唔准卡死路由器）。
    if (m_streamState == 2) {
        if (hud_elapsed_ms(m_streamLastByteMs, millis()) > 100) {
            m_streamState = (c == 0xA5) ? 1 : 0;
            m_streamLen = 0;
            return;
        }
        m_streamLastByteMs = millis();
        if (c == 0x5A) { m_streamState = 3; m_streamLen = 0; return; }
        // 唔係 0x5A ⇒ 呢粒本身可以係新頭嘅第一粒：A5 A5 A5 5A 都要食到（連續 A5 就
        //   喺度等埋，非 A5 就返 IDLE 由 state0 重新認）。
        m_streamState = (c == 0xA5) ? 2 : 0;
        return;
    }
    // state 3：收 payload。逾時或收齊都返 IDLE；收齊 76 byte 先交 ingestRaw76。
    if (hud_elapsed_ms(m_streamLastByteMs, millis()) > 100) {
        m_streamState = 0;
        m_streamLen = 0;
        if (c == 0xA5) m_streamState = 1;
        return;
    }
    m_streamLastByteMs = millis();
    m_streamBuf[m_streamLen++] = c;
    if (m_streamLen == sizeof(m_streamBuf)) {
        m_streamLen = 0;
        m_streamState = 0;
        ingestRaw76(m_streamBuf, sizeof(m_streamBuf));
    }
}

// 76-byte raw76 幀唯一入口（BLE notify 同調試通道 A5A55A 信封共用）。
//      解碼 → 時序守門 → raw76ApplyTo → 檔位仲裁鏡像 → [Tesla] 診斷行。
void TeslaSerial::ingestRaw76(const uint8_t* data, size_t len) {
    static Raw76Snapshot s_snap;
    static uint32_t s_lastTs = 0;
    static uint32_t s_regressDropped = 0;
    static uint32_t s_lastLogMs = 0;

    if (!raw76Extract(data, len, s_snap)) return;

    // 時序守門：timeStamp 倒退 ⇒ 冇理會（發射器重啟先回捲；回捲幀唔准蓋過新狀態）
    if (s_snap.timeStamp != 0 && s_lastTs != 0 && s_snap.timeStamp < s_lastTs) {
        s_regressDropped++;
        if ((uint32_t)(millis() - s_lastLogMs) >= 1000) {
            s_lastLogMs = millis();
            flightLogPrintf("[RAW76] ts-regress drop=%u got=%u last=%u\n",
                            (unsigned)s_regressDropped, (unsigned)s_snap.timeStamp,
                            (unsigned)s_lastTs);
        }
        return;
    }
    if (s_snap.timeStamp != 0) s_lastTs = s_snap.timeStamp;

    // 鏡像 raw76ApplyTo 嘅仲裁次序：佢先寫 speed、跟住判 gear（用新速度＋舊 isHold）、
    //   最後先寫 isHold。capture 喺 apply 之前，先可以如實報告「呢幀點樣判落嚟」。
    const int speed_now = (s_snap.uiSpeed <= 510) ? (int)s_snap.uiSpeed : s_car.speed;
    const bool hold_prev = s_car.isHold;

    raw76ApplyTo(s_car, s_snap);
    s_car.isLinked = true;
    s_car.lastUpdateMs = millis();
    m_lastSuccessPacketMs = millis();
    TESLA_BACKOFF_RESET();     // §178：食到一幀就證明射頻搵到嘢 ⇒ 階梯即刻返 2 s
    s_hasEverLinked = true;    // §180：本開機收過至少一格 raw76 ⇒ 射頻歸車況鏈優先
    diagSetState(BLE_LINKED);

    // 檔位仲裁鏡像（同 raw76ApplyTo 逐值一致；Basis 標明判決來源，調試用）
    const uint8_t raw_gear = s_snap.gear;
    char resolved_gear = 'P';
    const char* decision_basis = "UNDEFINED";
    switch (raw_gear) {
        case 1: resolved_gear = 'P'; decision_basis = "CAN-P"; break;
        case 2: resolved_gear = 'R'; decision_basis = "CAN-R"; break;
        case 3: resolved_gear = 'N'; decision_basis = "CAN-N"; break;
        case 4: resolved_gear = 'D'; decision_basis = "CAN-D"; break;
        case 0: resolved_gear = 'P'; decision_basis = "INVALID-0"; break;
        case 7: resolved_gear = 'P'; decision_basis = "SENTINEL-7"; break;
        default: resolved_gear = 'P'; decision_basis = "UNDEFINED"; break;  // 5/6 未定義
    }
    if (resolved_gear == 'P') {
        if (speed_now > 0)  { resolved_gear = 'D'; decision_basis = "OVR-SPEED"; }
        else if (hold_prev) { resolved_gear = 'D'; decision_basis = "OVR-HOLD"; }
    }

    // 車門 bits：FL/FR/RL/RR/Frunk/Trunk（同 raw76ApplyTo 序）
    const uint8_t doors =
        (uint8_t)s_car.doorDriverOpen
      | (uint8_t)s_car.doorPassOpen << 1
      | (uint8_t)s_car.doorRearLeftOpen << 2
      | (uint8_t)s_car.doorRearRightOpen << 3
      | (uint8_t)s_car.frunkOpen << 4
      | (uint8_t)s_car.trunkOpen << 5;

    emitTeslaDiagLine(decision_basis, raw_gear, doors);

    // 1 Hz 取證行：已證欄摘要 ＋ 未定案欄（power/current/voltage 只准 log 唔准入渲染）
    if ((uint32_t)(millis() - s_lastLogMs) >= 1000) {
        s_lastLogMs = millis();
        // 1 Hz 取證行：已證欄摘要 ＋ 未定案欄（power/current/voltage 只准 log 唔准入渲染）
        //   欄名契約：亮度用 dp=／br=，溫度用 tmp=（tempIdx/temperatureRaw），
        //   steer= 係 raw76 舵角原值（0.1°/tic）畀實車對帳 ⇒ 34 個格式符對 34 個參數（§126④ +belt）。
        //   §95：sentry= 係哨兵狀態原值（3u@bit104）——用家要收實車 log 先分得到
        //   「武裝待命」同「被觸發」兩格語義，故只准取證、唔准入渲染。
        //   §124：swcL=/swcR= 係方向盤控制鍵四格原值（左鍵/左滾／右鍵/右滾），用家要喺
        //   實車揸住「向右滾、向左滾、按下」三種動作各收一輪，先定到 config 觸發嗰格碼。
        //   §126④：belt= 係安全帶 5 格 bitmask（bit0=駕駛…unbuckled 口徑，raw76 bit264-268）
        //   ——語義未經實車證實（空位 vs 坐住未扣能不能分，呢格先答到）⇒ 只准取證、
        //   唔准入任何決策；證實「扣咗帶＝有人」後先可以做第三條硬性喚醒（比腳煞覆盖面大）。
        flightLogPrintf("[RAW76] ts=%u gear=%u spd=%u u=%d hold=%d P=%u/%u kWraw "
                        "V=%u I=%d soc=%u rng=%u ap=%u ho=%u chg=%u hz=%u "
                        "L=%u R=%u bL=%u bR=%u dr=%02X light=%u/%u/%u dp=%d br=%u steer=%d tmp=%u/%u sentry=%u "
                        "swcL=%u/%u swcR=%u/%u belt=%02X\n",
                        (unsigned)s_snap.timeStamp,
                        (unsigned)s_snap.gear, (unsigned)s_snap.uiSpeed,
                        (int)s_snap.distanceUnits, (int)s_snap.vehicleHoldTelltaleOn,
                        (unsigned)s_snap.frontPowerRaw, (unsigned)s_snap.rearPowerRaw,
                        (unsigned)s_snap.battVoltageRaw, (int)s_snap.smoothBattCurrentRaw,
                        (unsigned)s_snap.uSOE, (unsigned)s_snap.uiRangeRaw,
                        (unsigned)s_snap.autopilotState, (unsigned)s_snap.autopilotHandsOnState,
                        (unsigned)s_snap.chargeStatus, (unsigned)s_snap.hazardLightRequest,
                        (unsigned)s_snap.indicatorLeft, (unsigned)s_snap.indicatorRight,
                        (unsigned)s_snap.blindSpotRearLeft, (unsigned)s_snap.blindSpotRearRight,
                        (unsigned)s_snap.doorBits, (unsigned)s_snap.lightingState,
                        (unsigned)s_snap.lightSwitch, (unsigned)s_snap.highBeamStatus,
                        (unsigned)s_snap.displayOn, (unsigned)s_snap.displayBrightness,
                        (int)s_snap.steeringAngle01,
                        (unsigned)s_snap.tempIdx, (unsigned)s_snap.temperatureRaw,
                        (unsigned)s_snap.sentryModeState,
                        (unsigned)s_snap.swcLeftButton, (unsigned)s_snap.swcLeftScroll,
                        (unsigned)s_snap.swcRightButton, (unsigned)s_snap.swcRightScroll,
                        (unsigned)s_snap.seatbeltBits);
    }
}

// [Tesla] 診斷行 —— tools/inject_scenarios.py 等枱架工具以行首 `[Tesla]` 對帳，
//   格式字串一字唔准改（唔准拆字面量拼接）。狀態有變即刻印；
//   純速度變化 100ms 節流。
void TeslaSerial::emitTeslaDiagLine(const char* basis, uint8_t rawGear, uint8_t doors) {
    static uint32_t s_last_diag_ms = 0;
    static int s_last_speed = -1;
    static char s_last_gear = 0;
    static bool s_last_hold = false;
    static uint8_t s_last_doors = 0xFF;
    // ：BSM 級別原值（raw76 2-bit：0 無／1 L1／2 L2／3 SNA）落取證欄。
    //  渲染層「L1＝橙／L2·打燈＝紅」係純函數，`blindSpotLevel*` 唔喺 log 出現就
    //  永遠分唔到「訊號冇到」定「到咗但上色錯」（§93④ 嗰課：觸發條件係證據一部分）。
    static uint8_t s_last_bsm = 0xFF;
    const uint8_t bsm_key = (uint8_t)(((s_car.blindSpotLevelLeft & 3u) << 4) |
                                      (s_car.blindSpotLevelRight & 3u));
    // §101⑤：轉向「等級」原值（raw76 indicator 0 OFF／1 暗階段／2 亮階段）都要落欄。
    //  `Turn:` 係**閃爍相位**（indicator==2 先 1），而 HUD 方向燈改「常亮唔閃」之後
    //  食嘅係 **level != 0** ⇒ 冇呢欄就分唔到「暗階段訊號冇到」定「到咗但渲染錯」。
    static uint8_t s_last_turn = 0xFF;
    const uint8_t turn_key = (uint8_t)(((s_car.turnLevelLeft & 3u) << 4) |
                                       (s_car.turnLevelRight & 3u));
    const uint32_t now_ms = millis();
    const bool state_changed = (s_car.speed != s_last_speed || s_car.gear != s_last_gear ||
                                s_car.isHold != s_last_hold || doors != s_last_doors ||
                                bsm_key != s_last_bsm || turn_key != s_last_turn);
    if (state_changed || (now_ms - s_last_diag_ms >= 100)) {
        s_last_diag_ms = now_ms; s_last_speed = s_car.speed; s_last_gear = s_car.gear;
        s_last_hold = s_car.isHold; s_last_doors = doors; s_last_bsm = bsm_key;
        s_last_turn = turn_key;
        char line[256];
        // 欄位預算（最壞：Speed 3 位／Range 3 位／SOC 3 位／Basis "CAN-D"）≈ 168 字；
        //  §101⑤ 再加 `| Tlvl: L2R2`（14 字）⇒ ≈ 182 字 ≤ 256（冇縮 buffer、冇加實參漏位）。
        snprintf(line, sizeof(line), "[Tesla] Speed: %d km/h | Gear: %c | HOLD: %d | Unit: %s | Doors: %02X | Range: %d km | SOC: %d%% | Time: %02d:%02d | RawGear: %d | Basis: %s | Turn: L%dR%d | BSM: L%dR%d | Tlvl: L%dR%d", s_car.speed, s_car.gear, s_car.isHold ? 1 : 0, s_car.unitIsMph ? "MPH" : "KM/H", (unsigned)doors, s_car.remainRangeKm, s_car.batterySoc, s_car.hour, s_car.minute, (int)rawGear, basis, s_car.isTurnLeft ? 1 : 0, s_car.isTurnRight ? 1 : 0, s_car.blindSpotLevelLeft, s_car.blindSpotLevelRight, s_car.turnLevelLeft, s_car.turnLevelRight);

#if FLIGHTLOG_ENABLE
        {   // 事件（檔位/HOLD/車門）立即入檔；純速度變化每 500ms 取樣
            static uint32_t s_last_log_ms = 0;
            static char f_gear = 0; static bool f_hold = false; static uint8_t f_doors = 0xFF;
            bool event_changed = (f_gear != s_car.gear || f_hold != s_car.isHold || f_doors != doors);
            if (event_changed || (uint32_t)(now_ms - s_last_log_ms) >= 500) {
                f_gear = s_car.gear; f_hold = s_car.isHold; f_doors = doors;
                s_last_log_ms = now_ms;
                flightLogWrite(line);
            }
        }
        g_FlightLogSerial.printlnUSB(line);
#else
        Serial.println(line);
#endif
        bleDebugNotify(line);
    }
}

void TeslaSerial::update() {
    uint32_t now = millis();

    // ① USB Serial：'~' 命令 ＋ A5A55A raw76 信封共用 processStreamByte 路由
    while (Serial.available()) {
        processStreamByte((uint8_t)Serial.read());
    }
    // ② BLE 調試特徵：host task 只入 StreamBuffer，呢度排空走同一路由
    //   §124：config mode 期間 BLE 已 deinit ⇒ 呢段同下面成條重連引擎一齊閂。
    //   USB CDC（①）照跑 ⇒ 枱架喺 config mode 仍然可以注入 raw76 幀／`~` 指令。
    if (s_radioPaused) return;
    {
        uint8_t tmp[64];
        size_t n;
        while ((n = bleDebugRead(tmp, sizeof(tmp))) > 0) {
            for (size_t i = 0; i < n; i++) {
                processStreamByte(tmp[i]);
            }
        }
    }

    // 監聽超時：12 秒無車況且無 BLE 連線 ⇒ 未連線
    //（一定要用 hud_elapsed_ms，裸減會喺 millis 回捲時誤判）
    if (s_car.isLinked && !s_nimbleClientConnected &&
        (hud_elapsed_ms(s_car.lastUpdateMs, now) > 12000)) {
        s_car.isLinked = false;
        Serial.println("[TeslaSerial] Notice: Car telemetry standby (waiting for vehicle data)...");
    }

    // 掃描命中後喺本 task 執行連線（NimBLE 掃描回調上下文唔准直接 connect）
    if (s_pendingNimbleConnect && !s_nimbleClientConnected) {
        s_pendingNimbleConnect = false;
        s_nimbleClientConnecting = true;
        connectNimBleTarget((const void*)&s_targetNimbleAddress);
    }

    // ==========================================================================
    // 單一重連引擎：native NimBLE 掃描（非阻塞；掃描窗 3 s）。
    //   未連線時最快每 2000 ms 起一輪；自動重連（watchdog）仲要多一條
    //   「距最後成功封包 >3 s」嘅閘，手動 ~R 直接穿透。
    // ==========================================================================
    if (m_bootConnectPending && !s_car.isLinked) {
        m_bootConnectPending = false;
        Serial.println("[TeslaSerial] Initial connect attempt (post-boot, non-blocking setup)...");
        // §180：開機第一輪都唔准「假起掃」⇒ 射頻俾人佔（例如 LED 開機即掃）時回滾戳，
        //   交俾下面嘅 watchdog 分支下一拍即刻再試（`>2000 ms` 條件即時成立）。
        if (startNimBleFallbackScan()) m_lastReconnectAttemptMs = now;
        else                            m_lastReconnectAttemptMs = 0;
        return;
    }

    const bool forceAttempt = m_forceReconnect;   // 手動 ~R 無條件生效
    // §178 S1：呢道節流一定要食 TESLA_SCAN_GAP_MS()（同起掃入口嗰道同一粒數）。
    //   手動 ~R／開機首試構造上唔食呢条閘 ⇒ 退避永遠唔會閂死「叫得返」呢條路。
    //   ⚠ 裸減形態照留（uint32 對 uint32，同原代碼逐位同口徑）：改成 hud_elapsed_ms
    //     會喺回捲時返 0 ⇒ 節流窗口喺回捲嗰一刻靜靜變長。
    if (forceAttempt
        || (!s_car.isLinked
            && now - m_lastReconnectAttemptMs > TESLA_SCAN_GAP_MS())) {
        m_forceReconnect = false;
        if (forceAttempt
            || hud_elapsed_ms(m_lastSuccessPacketMs, now) >= CAR_RX_STALE_MS) {
            // 「嘗試」一行做 1 Hz 節流：§180 之後唔食戳嘅拒絕會每拍（10 ms）返嚟，
            //   無節流就係刷屏（而刷屏本身喺 taskReadSerial 入面係真嘅阻塞成本）。
            static uint32_t s_attempt_log_ms = 0;
            if (forceAttempt || (uint32_t)(now - s_attempt_log_ms) >= 1000u) {
                s_attempt_log_ms = now;
                Serial.printf("[TeslaSerial] Reconnect attempt (%s)...\n",
                              forceAttempt ? "manual ~R" : "watchdog");
            }
            if (forceAttempt) TESLA_BACKOFF_RESET();   // §178：~R ⇒ 由最快嗰格重新上船
            // ★ §180：節拍戳只喺「窗真開咗」先寫。回 false＝「而家未輪到」，
            //   唔係「呢次嘗試用咗」（§25⑤）⇒ 唔食戳，下一拍（10 ms）即刻再試，
            //   射頻一空出嚟就有人起掃，唔使再等成 2 s／成個燈帶窗。
            //   ⚠ 呢格唔食戳**唔等於**繞過 §178 退避：真正嘅「最快相隔」喺
            //   startNimBleFallbackScan() 入面食 `TESLA_SCAN_GAP_MS()`，階梯照舊有效。
            if (startNimBleFallbackScan()) m_lastReconnectAttemptMs = now;
        }
    }
}

BleDiagnostics TeslaSerial::getBleDiag() {
    m_bleDiag.stateElapsedMs = millis() - m_bleDiag.stateSinceMs;
    m_bleDiag.bootMs         = millis() - m_bootMs;
    return m_bleDiag;
}

void TeslaSerial::requestReconnect() {
    m_forceReconnect = true;
    // 手動重連一定要清咗掃描節流時間戳，否則會被 startNimBleFallbackScan() 嘅
    //   2 s 節流靜默吞掉（假確認：印咗「requested」但根本冇起掃）。
    s_lastNimbleScanMs = 0;
    TESLA_BACKOFF_RESET();   // §178：~R 一定要由最快嗰格起步，否則枱架「叫得醒但慢半拍」
    Serial.println("[BLEDBG] Manual reconnect requested");
}

void TeslaSerial::setTargetMac(const char* mac) {
    if (mac && strlen(mac) > 0) {
        strncpy(m_targetMac, mac, sizeof(m_targetMac) - 1);
        m_targetMac[sizeof(m_targetMac) - 1] = '\0';
        Serial.printf("[BLEDBG] target MAC set to %s\n", m_targetMac);
    }
}

TeslaCarStatus TeslaSerial::getStatus() {
    return s_car;
}

void TeslaSerial::addScanDiag(const char* name, const char* mac, int16_t rssi, bool matched) {
    diagAddScan(name, mac, rssi, matched);
}

// 唯一車況鏈路。掃描：active，interval 100 ms／window 50 ms，時長 3 s；
// 同一輪起掃最快相隔 **2 秒**（見上面重連引擎），兼顧連線成功率與渲染效能。
// §178 S1：熄屏退避**只改上面嗰個「最快相隔」**（TESLA_SCAN_GAP_MS()），掃描參數
//   一律唔准郁——window/interval／3 s 窗係「命中率」，改咗就變成用「掃得淺」
//   換「瞓得耐」，判詞會归唔到冧；退避要量到嘅係**佔空比**，唔係探測深度。
// ⚠ callback 用**檔內靜態單例**（§151 連同觀察窗都要食呢一份）：舊寫法每輪起掃都
//   `new TITAAdvertisedDeviceCallbacks()` 而 deleteCallbacks=false ⇒ 每 2 秒漏一粒。
static TITAAdvertisedDeviceCallbacks s_titaScanCallbacks;

// §180：回傳「有冇真起咗掃描窗」，呼叫端（重連引擎）只准喺 true 先食節拍戳。
//   ⚠ 舊寫法係**先食戳、後 start()**：`pScan->start()` 喺「射頻已經俾人掃緊」時
//     回 EALREADY ⇒ NimBLE 只清重複_cache_、**唔會重新計時長**（NimBLEScan.cpp:361-364），
//     即「掃描窗根本没開」；但節拍戳已經俾食咗，而 `setAdvertisedDeviceCallbacks`
//     已經把單例嘅 callback 搶咗過嚟（隔籬嗰邊掃緊卻食住我哋嘅 callback ⇒ 佢睇唔到
//     自己嘅候選）。實車形態：燈帶掃描窗 10 s ⇒ 車況鏈最多連輸 5 輪＝**十幾秒零掃描**，
//     正正對住用家報嘅「P→D 有時卡 20 秒」。
//   ⇒ 兩條紀律：① 射頻物理俾人佔 ⇒ **直接企返**，唔准食戳、唔准改 callback；
//     ② 未輪到 ≠ 用咗（§25⑤ 反向 throttling 同一條規）。
//   §178 退避照守：呢度個「最快相隔」一定要食 `TESLA_SCAN_GAP_MS()`（同重連引擎
//     嗰道同一粒數），唔准写死 2000 ⇒ 寫死就係第二份真相，熄屏退避構造上食唔到。
bool TeslaSerial::startNimBleFallbackScan() {
    if (s_radioPaused) return false;      // §124：config mode 唔碰 BLE 棧
    if (s_nimbleClientConnected || s_nimbleClientConnecting) return false;

    if (!NimBLEDevice::getInitialized()) {
        NimBLEDevice::init("TITA-HUD-NAVI");
        NimBLEDevice::setMTU(512);
    }
    NimBLEScan* pScan = NimBLEDevice::getScan();
    if (pScan == nullptr) return false;

    const uint32_t now = millis();
    if (pScan->isScanning()) {            // 閘 ⓪：射頻真俾人佔（LED 窗／上一輪未收）
        s_scanRefusedBusy++;
        if (now - s_scanRefusedLastLogMs >= 1000) {   // 1 Hz 節流，閒時零流量
            s_scanRefusedLastLogMs = now;
            Serial.printf("[RADIO] car-scan 讓路：射頻被佔 ref=%u ever=%d pktgap=%ums\n",
                          (unsigned)s_scanRefusedBusy, s_hasEverLinked ? 1 : 0,
                          (unsigned)(m_lastSuccessPacketMs ?
                                     hud_elapsed_ms(m_lastSuccessPacketMs, now) : 0u));
        }
        return false;
    }
    // §178＋§180 合併點：呢道入口節流一定要食 `TESLA_SCAN_GAP_MS()`（同重連引擎
    //   :877 嗰道同一粒數）——寫死 2000 就係第二份「最快相隔」，熄屏退避喺呢度食唔到。
    //   ⚠ 變數名照留 `gap_ms`：`tools/hud_simulator_v2.py` 條 §178 結構閘係逐字食
    //   「`const uint32_t gap_ms = TESLA_SCAN_GAP_MS();`＋`s_lastNimbleScanMs < gap_ms`」，
    //   改咗先至令到舊閘假紅（鐵律 8：固件改口徑要同鏡像一齊改，呢度冇必要改）。
    const uint32_t gap_ms = TESLA_SCAN_GAP_MS();
    if (now - s_lastNimbleScanMs < gap_ms) return false;
    s_lastNimbleScanMs = now;             // ★ 只有「而家真起掃」先至食得到節拍戳

    diagSetState(BLE_SCANNING);
    // §178：真起咗一輪先升格（唔係「打算起」）⇒ 未連線期間先 2 s、再 4/8/10 s；
    //   食到一幀或退避解除會由 TESLA_BACKOFF_RESET()／teslaSetRadioBackoff() 歸零。
    TESLA_BACKOFF_STEP_UP();
    Serial.println("[TeslaBleHost] Native NimBLE active scanning for 'TITA' transmitter (3s)...");
    pScan->setAdvertisedDeviceCallbacks(&s_titaScanCallbacks, false);
    pScan->setActiveScan(true);
    pScan->setInterval(160);   // 100 ms (unit 0.625 ms)
    pScan->setWindow(80);      // 50 ms
    // §180：`start()` 失敗（EBUSY／host reset）都唔准當成功 ⇒ 戳已經食咗係事實，
    //   但至少 [RADIO] 有一行講緊「呢輪冇窗」。
    const bool started = pScan->start(3, nullptr, false);
    if (!started) Serial.println("[RADIO] car-scan start() 失敗（呢輪冇掃描窗）");
    return started;
}

// §180 射頻擁有權查詢（燈帶讓路閘＋`[GEARLAG]` 取證都用呢一份真相，唔准各砌一套）：
//   「車況鏈**而家**需唔需要射頻」＝冇連線／冇連線中 ＋ 有幀要等（本開機收過 raw76）
//   ＋ 封包已靜 ≥ CAR_RX_STALE_MS。三個消費者食同一個答案，先至唔會出現
//   「LED 以為空閒、車況鏈其實喺等」呢類分岔（§25⑦ 形態）。
//   ⚠ 刻意唔用 `s_car.isLinked` 做判據：呢格要 12 s 無封包先翻 false（上面「監聽超時」
//     嗰條），而让路要喺封包一靜落嚟就生效——差嗰 9 秒正正係用家報嘅「卡咗先至郁」。
bool TeslaSerial::carLinkWantsRadio() {
    if (s_radioPaused) return false;
    // 連線中／已連 ⇒ 車況鏈而家唔需要「額外」個射頻窗（佢已經攞住咗）。
    if (s_nimbleClientConnected || s_nimbleClientConnecting) return false;
    // 掃描命中、等住喺 taskReadSerial 執行 connect ⇒ 射頻一定唔准俾第二家食。
    if (s_pendingNimbleConnect) return true;
    // 枱架逃生口：本開機從未收過 raw76 ⇒ 車況鏈構造上冇嘢要連，唔准霸住射頻
    //   （2026-10-12 死鎖教訓：否則燈帶永遠唔會有人起掃描）。
    if (!s_hasEverLinked) return false;
    // ★ 判據用「**封包有冇靜**」而唔係「GATT 有冇連」：USB 信封注入（`A5A55A`）同
    //   BLE notify 行同一條 `ingestRaw76`，注入中照樣有 fresh 幀 ⇒ 車況鏈唔使射頻，
    //   燈帶應該可以继续掃。門檻食**同一粒** CAR_RX_STALE_MS（重連 watchdog 用嗰粒），
    //   唔准兩邊各寫一份 3000 ⇒ 兩份「封包已靜」定義迟早分岔。
    return hud_elapsed_ms(m_lastSuccessPacketMs, millis()) >= CAR_RX_STALE_MS;
}

bool TeslaSerial::hasEverLinked() { return s_hasEverLinked; }

// ============================================================================
// §151 被動觀察窗（P 檔星系雷達用）——射頻擁有權仍然只有一份
// ----------------------------------------------------------------------------
// 呢個函式係「雷達可唔可以食射頻」嘅**唯一答案**：所有拒絕條件喺度判，caller 唔准
// 自己砌第二套「好似射頻閒置」嘅條件（分岔就係 §25⑦ 講嗰類缺陷）。
//   • 一定要 `s_nimbleClientConnected`：未連線 ⇒ 重連引擎每 2 s 自己起 3 s 窗，
//     呢度搶單例就係 §25 根因 2 嘅第二版；
//   • 一定要 `!pScan->isScanning()`：射頻**物理上**俾人掃緊 ⇒ 硬讓（同 LED 閘第一層
//     同一條規），唔准「插隊」；
//   • callback 用車況鏈**自己嗰份**（s_titaScanCallbacks）⇒ 窗入面每條 result 照餵
//     車況鏈匹配／燈帶順風車／scanCount 診斷，冇人可以餓死；
//   • 刻意**唔做** diagSetState(BLE_SCANNING)：車況鏈狀態語義係「我哋嘅連結」，
//     被動觀察唔係連結事件；亂 set 會令 LED 讓路閘同 UI 面板講假話。
// 回 false 係「而家未輪到」，唔係「呢次用咗」⇒ caller（BleGalaxyRadar::radioTick）
//   構造上唔准更新佢自己嗰份節拍（§25⑤ 反向 throttling 紅線）。
// ============================================================================
// ⚠ 成組包喺 HUD_BLEGALAXY：閘 0 ⇒ 呢度一句都唔編譯（照 §24「閘 0 時連 unused
//   function 都唔留」口徑，先至量到出貨映像對 baseline 嘅真實差值）。
#if HUD_BLEGALAXY
bool TeslaSerial::requestObservedScanWindow(uint16_t duration_ms) {
    if (s_radioPaused) return false;                 // config mode 已 deinit 棧
    if (!NimBLEDevice::getInitialized()) return false;  // 棧未來過 ⇒ 唔准自己 init
    if (!s_nimbleClientConnected || s_nimbleClientConnecting) return false;
    NimBLEScan* pScan = NimBLEDevice::getScan();
    if (pScan == nullptr || pScan->isScanning()) return false;

    pScan->setAdvertisedDeviceCallbacks(&s_titaScanCallbacks, false);
    pScan->setActiveScan(true);
    pScan->setInterval(160);      // 同車況鏈逐位相同：射頻參數只准有一份
    pScan->setWindow(80);
    const uint16_t dur_s = (uint16_t)((duration_ms + 999u) / 1000u);
    if (dur_s == 0) return false;
    if (!pScan->start(dur_s, nullptr, false)) return false;
    Serial.printf("[TeslaBleHost] observation scan window %us (galaxy radar; callbacks=car-link)\n",
                  (unsigned)dur_s);
    return true;
}

bool TeslaSerial::releaseObservedScanWindow() {
    if (s_radioPaused) return false;                    // config mode 已 deinit 棧
    if (!NimBLEDevice::getInitialized()) return false;  // 棧未來過 ⇒ 冇窗可收
    //   ★ 同「起窗」用同一把拒絕條件（鐵律 7）：連線中／未連線 ⇒ 而家行緊嘅掃描屬
    //     重連引擎，呢度閂咗就係「越睇越連唔到」嗰類反向故障。
    if (!s_nimbleClientConnected || s_nimbleClientConnecting) return false;
    NimBLEScan* pScan = NimBLEDevice::getScan();
    if (pScan == nullptr || !pScan->isScanning()) return false;
    pScan->stop();          // NimBLEScan::stop() 內部 clearResults()（m_maxResults==0 路徑）
    return true;
}
#endif  // HUD_BLEGALAXY

void TeslaSerial::connectNimBleTarget(const void* devPtr) {
    NimBLEAddress targetAddr = s_targetNimbleAddress;
    if (devPtr && targetAddr == NimBLEAddress("")) {
        targetAddr = *(const NimBLEAddress*)devPtr;
    }
    if (targetAddr == NimBLEAddress("")) return;

    diagSetState(BLE_CONNECT_SCAN);
    if (!s_titaNimbleClient) {
        s_titaNimbleClient = NimBLEDevice::createClient();
        s_titaNimbleClient->setClientCallbacks(new TITANimBLEClientCallbacks(), false);
        s_titaNimbleClient->setConnectTimeout(6);
    }

    // 連線前強制清殘留：subscribe 失敗／断線後如果唔 disconnect()，NimBLE 棧會
    //   掛住舊连接（"Client busy, connected to …, id=3"）⇒ 之後每次 connect()
    //   即刻假失敗，掃描循環永遠連唔返。
    if (s_titaNimbleClient->isConnected()) {
        Serial.println("[TeslaBleHost] Stale connection found -> forced disconnect");
        s_titaNimbleClient->disconnect();
    }

    // §優化#7 耗時取證：`connect()` 同「服務／特徵列舉＋subscribe」雨條都係**阻塞**呼叫
    //   （前者等 GAP 應答、後者逐條等 ATT 回應），而本函式由 taskReadSerial
    //   （Core 1／pri 5）呼叫 ⇒ 佢塞住嘅每一毫秒都係渲染任務（pri 4）俾搶走嘅時間。
    //   呢度唔改任何語意，只係把兩段阻塞實名量低：判詞見 `[BLEBLOCK]`。
    const uint32_t t_conn0_us = micros();
    // `conn_us` 要喺 `if` **之外**宣告：失敗結尾（else 分支）都要印到呢個數，
    //   唔准只量成功路徑。
    uint32_t conn_us = 0;
    if (s_titaNimbleClient->connect(targetAddr, false)) {
        conn_us = micros() - t_conn0_us;
        const uint32_t t_disc0_us = micros();
        Serial.println("[TeslaBleHost] Connected! Discovering V1.70 (4fafc201...) service...");
        // 只認 4fafc201 服務與 beb5483e 特徵（76-byte raw76 嘅正牌載體）；
        //   掃唔到就先喺本服務搵第一條可 notify／indicate 嘅特徵，再 fallback 去
        //   列舉所有服務兜底。
        NimBLERemoteService* pSvc = s_titaNimbleClient->getService(NimBLEUUID(TITA_V170_SERVICE_UUID));
        NimBLERemoteCharacteristic* pChr = nullptr;
        if (pSvc) {
            pChr = pSvc->getCharacteristic(NimBLEUUID(TITA_V170_CHAR_UUID));
        }
        if (!pChr && pSvc) {
            auto chrs = pSvc->getCharacteristics();
            if (chrs) {
                for (auto chr : *chrs) {
                    if (chr->canNotify() || chr->canIndicate()) {
                        pChr = chr;
                        break;
                    }
                }
            }
        }
        // 最後一道：列舉所有服務
        if (!pChr) {
            auto svcs = s_titaNimbleClient->getServices();
            if (svcs) {
                for (auto svc : *svcs) {
                    auto chrs = svc->getCharacteristics();
                    if (!chrs) continue;
                    for (auto chr : *chrs) {
                        if (chr->canNotify() || chr->canIndicate()) {
                            pSvc = svc;
                            pChr = chr;
                            break;
                        }
                    }
                    if (pChr) break;
                }
            }
        }

        if (pChr && (pChr->canNotify() || pChr->canIndicate())) {
            if (pChr->subscribe(true, [](NimBLERemoteCharacteristic* chr, uint8_t* pData, size_t length, bool isNotify) {
                g_TeslaSerial.onNimBleData(pData, length);
            })) {
                Serial.printf("[TeslaBleHost] LINK OK! Subscribed: svc=%s chr=%s\n",
                              pSvc ? pSvc->getUUID().toString().c_str() : "(none)",
                              pChr->getUUID().toString().c_str());
                // §優化#7 取證行：邊個任務、塞咗幾耐。連上之後本行每輪只印一次
                //   （重連最快 2 s 一輪）⇒ 唔係刷屏源，唔使閘。
                Serial.printf("[BLEBLOCK] conn=%uus disc_sub=%uus task=%s core=%d\n",
                              (unsigned)conn_us,
                              (unsigned)(micros() - t_disc0_us),
                              pcTaskGetName(nullptr), (int)xPortGetCoreID());
                flightLogPrintf("[BLEBLOCK] conn=%uus disc_sub=%uus task=%s core=%d",
                                (unsigned)conn_us,
                                (unsigned)(micros() - t_disc0_us),
                                pcTaskGetName(nullptr), (int)xPortGetCoreID());
                s_nimbleClientConnected = true;
                s_nimbleClientConnecting = false;
                s_car.isLinked = true;
                s_car.lastUpdateMs = millis();
                m_lastSuccessPacketMs = millis();
                m_bleDiag.attempts = 0;
                diagSetState(BLE_LINKED);
                return;
            }
        }
        // §優化#7 取證： subscribe 失敗 ⇒ 成段阻塞都係白食咗嘅渲染時間，照樣實名計。
        Serial.printf("[BLEBLOCK] conn=%uus disc_sub=%uus (subscribe FAILED) task=%s core=%d\n",
                      (unsigned)conn_us, (unsigned)(micros() - t_disc0_us),
                      pcTaskGetName(nullptr), (int)xPortGetCoreID());
        Serial.println("[TeslaBleHost] Failed to subscribe to characteristic.");
    } else {
        // 連線都無效 ⇒ 只有 conn 一段；下面嘅結尾 `disconnect()` 都係阻塞呼叫，
        //   一併計低（呢條係「最壞情況塞咗幾耐」嘅完整帳，唔准只量成功路徑）。
        Serial.printf("[BLEBLOCK] connect FAILED after %uus task=%s core=%d\n",
                      (unsigned)conn_us, pcTaskGetName(nullptr), (int)xPortGetCoreID());
        Serial.println("[TeslaBleHost] Connect failed.");
    }

    // 失敗結尾一律釋放物理連接先返 FAILED——發射器只容一個 central，
    //   掛住舊 link 會令下一輪掃描連新目標都即刻 busy。
    const uint32_t t_release0_us = micros();
    if (s_titaNimbleClient && s_titaNimbleClient->isConnected()) {
        s_titaNimbleClient->disconnect();
    }
    Serial.printf("[BLEBLOCK] release_disconnect=%uus\n",
                  (unsigned)(micros() - t_release0_us));
    s_nimbleClientConnected = false;
    s_nimbleClientConnecting = false;
    diagSetState(BLE_FAILED, BLE_ERR_CONN_REJECT);
}

// V1.70 notify 內容＝76-byte 二進位原始幀（解碼一律走 Raw76Codec／ingestRaw76）。
//   呢度只做「長度分流 ＋ 未知內容取證」；解碼／仲裁／診斷行全部收喺 ingestRaw76。
void TeslaSerial::onNimBleData(const uint8_t* pData, size_t length) {
    if (length == 76) {
        ingestRaw76(pData, length);
        return;
    }

    // 非 76-byte ⇒ 未知內容：≤1 Hz hex 取證（唔推測、唔餵任何文字狀態機 —— 已刪）
    static uint32_t s_lastRawHexMs = 0;
    if ((uint32_t)(millis() - s_lastRawHexMs) >= 1000) {
        s_lastRawHexMs = millis();
        char hex[3 * 24 + 1] = {0};
        size_t take = length < 24 ? length : 24;
        for (size_t i = 0; i < take; i++) {
            snprintf(&hex[i * 3], 4, "%02X ", pData[i]);
        }
        flightLogPrintf("[NIMBLE_RAW] len=%u head=%s%s\n", (unsigned)length, hex,
                        length > take ? "…" : "");
    }
}

void TeslaSerial::onNimBleDisconnect() {
    s_car.isLinked = false;
    s_nimbleClientConnected = false;
    s_nimbleClientConnecting = false;
    diagSetState(BLE_FAILED, BLE_ERR_CONN_NORESP);
}


