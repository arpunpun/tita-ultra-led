#include "TeslaSerial.h"
#include "BleDebug.h"      // 無線注入通道（BLE 可寫特徵）與結果行回傳
#include "HudFeatures.h"   // §71(b)：HUD_DEBUG_UI 決定 `~` 指令通道有冇編譯入產品
#include "NaviUI.h"        // §67c：~SEAM 撕裂光學探針（實作喺 main.cpp，喺渲染迴圈度行）
#include <time.h>
#include <ctype.h>         // toupper()：除錯指令大小寫不拘
#include <NimBLEDevice.h>
#include "FlightLog.h"
#include "Raw76Codec.h"   // §79：V1.70 原生 notify（76-byte raw76）VDF 解碼器

// FlightLog：Serial 輸出同時鏡射到 flash。必須在所有 #include 之後（見 FlightLog.h）
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

TeslaSerial g_TeslaSerial;

static TeslaCarStatus s_car;

// ==============================================================================
// 原生 NimBLE BLE 主機連線（TeslaBleHost）—— §80 起唯一車況鏈路
// ------------------------------------------------------------------------------
// ESP32 內建 NimBLE Central 掃描車上 "TITA" 發射器，GATT 連線後訂閱 V1.70 自建
// 服務（4fafc201-…／beb5483e-…，§82 計劃：FFE0/FFE1、FFF0/FFF1 屬已刪除嘅
// CH9141 透明鏈路，後備查詢整組移除）收 76-byte raw76 幀，交 Raw76Codec 解碼。
// 舊 CH9141 UART 橋＋TS$ 文字狀態機已整組刪除。
// ==============================================================================

static bool s_nimbleClientConnected = false;
static bool s_nimbleClientConnecting = false;
static uint32_t s_lastNimbleScanMs = 0;
static NimBLEClient* s_titaNimbleClient = nullptr;
static NimBLEAddress s_targetNimbleAddress;
static volatile bool s_pendingNimbleConnect = false;

const char* const STOCK_TX_NAMES[] = {
    STOCK_TX_NAME_TITA,
    STOCK_TX_NAME_TITA_ULTRA,
    STOCK_TX_NAME_TITA_SENDER
};
const size_t STOCK_TX_NAMES_COUNT = sizeof(STOCK_TX_NAMES) / sizeof(STOCK_TX_NAMES[0]);

// ★ 2026-09-22 修正：原廠只有 3 個寫死 MAC（05:DF:39:4C:99:B4 / …B5 / E4:DE:9F:A7:14:54），
//   故前綴只保留這兩個。舊版陣列含自創的 "7C:C8:84" 與 "93:05:ED"
//   —— 全映像掃描證實那兩個字串不存在於原廠韌體任何位置。
const char* const STOCK_TX_MAC_PREFIXES[] = {
    TITA_TX_MAC_PREFIX,     // "05:DF:39" ← 05:DF:39:4C:99:B4 / 05:DF:39:4C:99:B5
    STOCK_TX_MAC_E4DE9F     // "E4:DE:9F" ← E4:DE:9F:A7:14:54
};
const size_t STOCK_TX_MAC_PREFIXES_COUNT = sizeof(STOCK_TX_MAC_PREFIXES) / sizeof(STOCK_TX_MAC_PREFIXES[0]);

bool isStockTransmitterHit(const char* name, const char* mac, const char* rawStr, const char* targetMac) {
    // 1. 防禦性自身廣播過濾：排除 HUD 自己嘅廣播 ("TITA-HUD-NAVI")
    //    §71(d) 註：呢個名稱 historically 因為 iPhone ANCS 導航而叫 "NAVI"，導航已刪；
    //    名稱本身未改（改要連 HudBleServer.cpp:15-18 同下面三條比對一次過改），
    //    所以過濾照舊要留 —— 冇咗佢 HUD 會把自己當原廠發射器。
    if (name && (strcasestr(name, "-HUD-NAVI") != nullptr || strcasestr(name, "HUD-NAVI") != nullptr)) return false;
    if (rawStr && (strcasestr(rawStr, "-HUD-NAVI") != nullptr || strcasestr(rawStr, "HUD-NAVI") != nullptr)) return false;

    // 2. 目標 MAC 比對 (若有指定且非空)
    if (targetMac && targetMac[0] != '\0') {
        if (mac && strcasestr(mac, targetMac) != nullptr) return true;
        if (rawStr && strcasestr(rawStr, targetMac) != nullptr) return true;
    }

    // 3. 原廠發射器已知 MAC 前綴比對（目前只有 "05:DF:39" 與 "E4:DE:9F"）
    //    ★ 2026-09-22：舊註解列了 4 個前綴（含 "7C:C8:84" / "93:05:ED"），
    //      那兩個是全映像 0 命中的自創值，已於 §32 移除，註解同步更正。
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

        // 1. 微信小程式 (wx_毛豆_TITA) 地面真相：優先精確比對廣播服務 UUID 4fafc201-1fb5-459e-8fcc-c5c9c331914b
        bool isHit = false;
        if (dev->isAdvertisingService(NimBLEUUID(TITA_V170_SERVICE_UUID))) {
            isHit = true;
        } else if (isStockTransmitterHit(name.c_str(), addr.c_str(), nullptr, tgtMac)) {
            isHit = true;
        }
        // §82b 實車 log 否證＋計劃收口：舊 FFE0/FFF0 後備分支屬於已刪除嘅 CH9141
        //   透明鏈路，而附近**手機**都愛廣播 FFE0 ⇒ 佢會抢先 MATCH FOUND 鎖死錯目標
        //   （實測 noname cc:ba:97… 搶走真 TITA c8:17… 嘅連線窗口）。呢條流只認
        //   4fafc201／已知名稱／已知 MAC，FFEx 分支整組刪除。

        g_TeslaSerial.addScanDiag(name.c_str(), addr.c_str(), (int16_t)rssi, isHit);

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
// BLE 連線診斷實作（2026-09-20）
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
    // 同 MAC 去重（AT+SCAN 會持續回報同一裝置，去重才看得出「有幾個不同裝置」）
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
    // ★ §49 流暢度：掃描明細行**只走 USB、不入 flash**。
    //   取證（本輪 A/B，同條件 40 s 動態注入）：同一版韌體把 FlightLog 的
    //   SPIFFS 寫入關掉，466x466 全屏 flush 由 91 ms（0.42 µs/px，最差 210 ms）
    //   降到 **25.5 ms（0.117 µs/px，離散度消失）**，lv_timer_handler 由 193.7 ms
    //   降到 41.9 ms，動態 fps 由 4.30 升到 14.95。
    //   原因：littlefs 的 commit（含偶發 4 KB sector erase）會**關閉 cache**，
    //   而 PSRAM 绘制緩衝與 flash 上的 LVGL 字型**共用同一個 cache** ⇒
    //   每一次日誌寫入都把渲染與推屏同時拖慢 3–8 倍。
    //   因此體積最大的掃描明細（每次掃描 8–9 行、約 600–700 B/s）不再入檔；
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
    // 2026-09-21（§27）：setup() 不再同步連線，改由 update() 做「開機首次嘗試」。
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
// §80：'~' 文字命令（調試用）。出廠版一律吃掉不解析（§71b）。
//   調試通道（USB Serial／BLE 寫特徵）只認 '~' 命令 ＋ A5A55A 二進位信封，
//   舊 TS$ 45-byte 文字流已整條刪除 —— 呢度唔會再同任何幀解析搶位元組。
// ==========================================================================
static bool teslaHandleCommandChar(uint8_t c) {
#if !HUD_DEBUG_UI
    (void)c;
    return false;
#else
    static char s_cmdBuf[24];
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
                // §67：`~F` 只報告 used vs 實體日誌位元組；`~F=GO` 先真落刀
                //   （抹分區不可逆，一定要用家明確批准）。
                const bool go = (strstr(name, "=GO") != nullptr);
                flightLogFormatPartition(go);
            } else if (strcmp(name, "SEAM") == 0 ||
                       strncmp(name, "SEAM=", 5) == 0) {
                // §67c：撕裂「移動縫」光學探針（P 檔静止限定；行車中即時自動退出）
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
            } else {
                Serial.printf("[TeslaSerial] cmd: unknown '~%.16s' "
                              "(known: ~R, ~D, ~L, ~C, ~F[=GO], "
                              "~SEAM[=<秒>|=OFF])\n", name);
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
// §80：調試通道路由器（USB Serial ＋ BLE 寫特徵共用）。
//   '~' 文字命令只喺 IDLE 認前綴；其餘位元組行 0xA5 0xA5 0x5A ＋
//   76-byte 信封狀態機。信封點解要有：二進位 raw76 幀入面可以有
//   '~'/'T'/'S'/'$' 任何 byte，無信封就無法同文字命令可靠分流。
//   100ms 位元組間逾時：半截封包唔好卡死路由器。
// ==========================================================================
// §91④（2026-10-10）：**同位元組補返第三粒 0x5A**（本檔 407 行一直寫「A5A55A 信封」、
//   TeslaSerial.h:491 註解都寫「已見 A5A5 等 5A」，但實作由 §80 起就冇check過 0x5A
//   ⇒ 註解同代碼漂移）。枱架取證（`pedal_ramp` log 行 193-216）：2 s 診斷行爆发期間
//   USB CDC 漏咗一粒 byte ⇒ 下一幀解析 window 移位 1 byte ⇒ `raw76Extract` 照過
//   （timeStamp 單調閘只講時序，唔講欄位對唔對得切）⇒ 成幀欄位全部錯位：
//   `[Tesla] Speed: 380 … RawGear: 0 … Basis: OVR-SPEED` ＋ `[DISP] … ls=1 dp=0 br=0`
//   （380 正係注入嘅 uiRange ⇒ 呢個就係 §5.8 追咗兩輪嘅「欄位竄入」根因）。
//   補 0x5A 之後：漏 byte ⇒ window 移位 ⇒ 嗰度讀到嘅「第三粒」唔再係 0x5A ⇒ 丟幀並
//   重新對齊，唔會渲染錯位欄位；偽同機率由 2 粒特定 byte（1/65,536）降到 3 粒
//   （1/16,777,216）。⚠ 只影響 **USB 調試通道**：實車 BLE notify 直入 `ingestRaw76`，
//   唔經呢部狀態機 ⇒ 車上路徑零改動。工具端同步改 `hud_simulator.py` 嘅 `ENVELOPE`。
// ==========================================================================
void TeslaSerial::processStreamByte(uint8_t c) {
    if (teslaHandleCommandChar(c)) return;

    // §80a（2026-10-08）逾時時間戳武裝：舊寫法 m_streamLastByteMs 只喺 state2 成功
    //   收 byte 後先寫，而寫入又要先過下面條逾時檢查 ⇒ 初值 0 一過開機 100ms 就永遠
    //   過唔到檢查，第一粒 payload byte 必被判逾時丟走、時間戳永遠冇機會刷新，
    //   A5A5 信封通道成條死（chicken-and-egg）。修法：信封首 byte（入 state1）同
    //   state1 出口都刷新時間戳 ⇒ 逾時語義變成「信封內相鄰 byte 間隔 >100ms 就丟」。
    // 狀態：0 IDLE ／ 1 已見 A5 ／ 2 已見 A5A5（等 0x5A，§91④）／ 3 收 76-byte payload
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
    // §91④ state 2：等第三粒同位 byte。逾時照樣返 IDLE（半截信封唔准卡死路由器）。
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

// §80：76-byte raw76 幀唯一入口（BLE notify 同調試通道 A5A55A 信封共用）。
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
        // §81（2026-10-08）：dp=／br= 之後原本直接跟 br=%u/%u（第二個 br= 其實
        //   食咗 tempIdx，temperatureRaw 懸空）⇒ 改名 tmp=，並加 steer=（§64
        //   舵角 0.1°/tic raw，實車對帳用）＝ 28 格式符對 28 參數。
        flightLogPrintf("[RAW76] ts=%u gear=%u spd=%u u=%d hold=%d P=%u/%u kWraw "
                        "V=%u I=%d soc=%u rng=%u ap=%u ho=%u chg=%u hz=%u "
                        "L=%u R=%u bL=%u bR=%u dr=%02X light=%u/%u/%u dp=%d br=%u steer=%d tmp=%u/%u\n",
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
                        (unsigned)s_snap.tempIdx, (unsigned)s_snap.temperatureRaw);
    }
}

// §80：[Tesla] 診斷行 —— tools/hw_ts_injection.py RESULT_RE 嘅工具契約，
//   格式字串一字唔准改（唔准拆字面量拼接）。狀態有變即刻印；
//   純速度變化 100ms 節流。
void TeslaSerial::emitTeslaDiagLine(const char* basis, uint8_t rawGear, uint8_t doors) {
    static uint32_t s_last_diag_ms = 0;
    static int s_last_speed = -1;
    static char s_last_gear = 0;
    static bool s_last_hold = false;
    static uint8_t s_last_doors = 0xFF;
    const uint32_t now_ms = millis();
    const bool state_changed = (s_car.speed != s_last_speed || s_car.gear != s_last_gear ||
                                s_car.isHold != s_last_hold || doors != s_last_doors);
    if (state_changed || (now_ms - s_last_diag_ms >= 100)) {
        s_last_diag_ms = now_ms; s_last_speed = s_car.speed; s_last_gear = s_car.gear;
        s_last_hold = s_car.isHold; s_last_doors = doors;
        char line[256];
        snprintf(line, sizeof(line), "[Tesla] Speed: %d km/h | Gear: %c | HOLD: %d | Unit: %s | Doors: %02X | Range: %d km | SOC: %d%% | Time: %02d:%02d | RawGear: %d | Basis: %s | Turn: L%dR%d", s_car.speed, s_car.gear, s_car.isHold ? 1 : 0, s_car.unitIsMph ? "MPH" : "KM/H", (unsigned)doors, s_car.remainRangeKm, s_car.batterySoc, s_car.hour, s_car.minute, (int)rawGear, basis, s_car.isTurnLeft ? 1 : 0, s_car.isTurnRight ? 1 : 0);
#if FLIGHTLOG_ENABLE
        {   // §47：事件立即入檔；純速度變化每 500ms 取樣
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
    //（§75n：一定要用 hud_elapsed_ms，裸減會喺 millis 回捲時誤判）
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
    // §80 單一重連引擎：native NimBLE 掃描（非阻塞，3s @ 10% 佔空比）。
    //   斷線或開機重連：縮短退避至 2000ms（對齊微信小程式 startTimer 2e3 ms）。
    // ==========================================================================
    if (m_bootConnectPending && !s_car.isLinked) {
        m_bootConnectPending = false;
        m_lastReconnectAttemptMs = now;
        Serial.println("[TeslaSerial] Initial connect attempt (post-boot, non-blocking setup)...");
        startNimBleFallbackScan();
        return;
    }

    const bool forceAttempt = m_forceReconnect;   // 手動 ~R 無條件生效（§39）
    if (forceAttempt
        || (!s_car.isLinked
            && now - m_lastReconnectAttemptMs > 2000u)) {
        m_forceReconnect = false;
        m_lastReconnectAttemptMs = now;
        if (forceAttempt
            || hud_elapsed_ms(m_lastSuccessPacketMs, now) > 3000) {
            Serial.printf("[TeslaSerial] Reconnect attempt (%s)...\n",
                          forceAttempt ? "manual ~R" : "watchdog");
            startNimBleFallbackScan();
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
    // §39 教訓：手動重連唔准俾掃描器內部 15s 節流靜默吞掉（假確認）
    s_lastNimbleScanMs = 0;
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

// §80：呢條係唯一車況鏈路。低占空比掃描（100ms 間隔 / 50ms 窗口 × 3s）；
// §82 計劃：斷線／失敗重試間隔縮至 **2 秒**（對齊小程序 startTimer 2e3 ms），
// 兼顧連線成功率與渲染效能。
void TeslaSerial::startNimBleFallbackScan() {
    if (s_nimbleClientConnected || s_nimbleClientConnecting) return;

    uint32_t now = millis();
    if (now - s_lastNimbleScanMs < 2000) return;
    s_lastNimbleScanMs = now;

    if (!NimBLEDevice::getInitialized()) {
        NimBLEDevice::init("TITA-HUD-NAVI");
        NimBLEDevice::setMTU(512);
    }

    diagSetState(BLE_SCANNING);
    Serial.println("[TeslaBleHost] Native NimBLE active scanning for 'TITA' transmitter (3s)...");
    NimBLEScan* pScan = NimBLEDevice::getScan();
    pScan->setAdvertisedDeviceCallbacks(new TITAAdvertisedDeviceCallbacks(), false);
    pScan->setActiveScan(true);
    pScan->setInterval(160);   // 100 ms (unit 0.625 ms)
    pScan->setWindow(80);      // 50 ms
    pScan->start(3, nullptr, false);
}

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

    // §82b 實車 log 抓出嘅重連死鎖根因：subscribe 失敗／断線後舊连接路徑從未
    //   disconnect()，NimBLE 棧掛住舊连接（"Client busy, connected to …, id=3"）
    //   ⇒ 之後每次 connect() 即刻假失敗，掃描循環永遠連唔返。連線前強制清殘留。
    if (s_titaNimbleClient->isConnected()) {
        Serial.println("[TeslaBleHost] Stale connection found -> forced disconnect");
        s_titaNimbleClient->disconnect();
    }

    if (s_titaNimbleClient->connect(targetAddr, false)) {
        Serial.println("[TeslaBleHost] Connected! Discovering V1.70 (4fafc201...) service...");
        // 微信小程式地面真相：只連接 4fafc201 服務與 beb5483e 特徵（§82 計劃：
        //   FFE0/FFE1、FFF0/FFF1 屬已刪除嘅 CH9141 透明鏈路服務，呢條流永遠收
        //   唔到 76-byte raw76，多餘往返查詢整組移除；保留最後两道列舉兜底）。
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
        Serial.println("[TeslaBleHost] Failed to subscribe to characteristic.");
    } else {
        Serial.println("[TeslaBleHost] Connect failed.");
    }

    // §82b：失敗結尾一律釋放物理連接先返 FAILED——發射器只容一個 central，
    //   掛住舊 link 會令下一輪掃描連新目標都即刻 busy。
    if (s_titaNimbleClient && s_titaNimbleClient->isConnected()) {
        s_titaNimbleClient->disconnect();
    }
    s_nimbleClientConnected = false;
    s_nimbleClientConnecting = false;
    diagSetState(BLE_FAILED, BLE_ERR_CONN_REJECT);
}

// §80：V1.70 notify 內容＝76-byte 二進位原始幀（§79 定案：Raw76Codec 正路解碼）。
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


