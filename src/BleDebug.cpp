// BleDebug.cpp — 無線調試通道實作（設計紅線詳見 BleDebug.h 檔頭）
#include "BleDebug.h"
#include "HudFeatures.h"   // HUD_DEBUG_UI = 出廠版唔建立無線調試服務的總閘

#include <NimBLEDevice.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/stream_buffer.h>
#include <freertos/queue.h>      // §優化#7 通知出口 Queue
#include "FlightLog.h"

// FlightLog：Serial 輸出同時鏡射到 flash（見 FlightLog.h）
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

// 自訂 UUID（非標準、不與 SIG 服務衝突）
#define BLE_DEBUG_SERVICE_UUID "7a1b0001-6c3d-4e5f-9a8b-1c2d3e4f5061"
#define BLE_DEBUG_WRITE_UUID   "7a1b0002-6c3d-4e5f-9a8b-1c2d3e4f5061"
#define BLE_DEBUG_NOTIFY_UUID  "7a1b0003-6c3d-4e5f-9a8b-1c2d3e4f5061"

// 緩衝 2048 B：一幀~70B、工具 ≤50Hz、taskReadSerial 每 10ms 排空 ⇒ 峰值~350B，留餘裕容忍連送多幀。
#define BLE_DEBUG_RX_BUF 2048

static StreamBufferHandle_t s_rx = nullptr;
static NimBLECharacteristic* s_notify = nullptr;
static volatile uint32_t s_rxBytes = 0;
static volatile uint32_t s_rxDropped = 0;
static volatile uint32_t s_subscribed = 0;

// §優化#7 通知出口（渲染任務 ⇒ Queue ⇒ Core 0 任務 ⇒ NimBLE）
// 點解要第三隻任務：notify() 同步入 BLE 棧（分配 mbuf、可能等 controller 返還）；TaskDisplay 若直接叫 ⇒ 棧一塞就凍屏 ⇒ 挪去 Core 0（同 BleDebug.h 核隔離紅線）。taskReadSerial 都係 Core 1，放去嗰度唔算修法。
// 口徑：調試流幀永遠允許丟 ⇒ 非阻塞 xQueueSend(…,0)，Queue 長 4、超出累加 s_tx_dropped；用固定大小 slot（唔係 StreamBuffer）係刻意——逐 byte 流要自己分幀，分幀錯位會令主機收到半行＝最難查嘅假象。
#if HUD_DEBUG_UI
#define BLE_DEBUG_TX_LINE_MAX   245u   // 244 B payload（= ATT_MTU 247 − 3）＋ NUL
#define BLE_DEBUG_TXQ_DEPTH     4u
#define BLE_DEBUG_TX_TASK_STACK 3072u
#define BLE_DEBUG_TX_TASK_PRIO  1
#define BLE_DEBUG_TX_TASK_CORE  0      // 紅線 4：BLE 工作一律留喺 Core 0
struct BleNotifyMsg { char text[BLE_DEBUG_TX_LINE_MAX]; };
static QueueHandle_t s_txq = nullptr;
static TaskHandle_t s_tx_task = nullptr;
static volatile uint32_t s_tx_dropped = 0;
#endif

// 特徵層 callbacks：⚠ 只掛喺特徵上，唔准動 NimBLEServer 嘅 callbacks（server 層歸 HudBleServer）。
class BleDebugCharCB : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* chr) override {
        std::string v = chr->getValue();
        if (v.empty() || s_rx == nullptr) return;
        // 唔等：滿即丟並累計丟棄；幀自帶結尾，部分丟棄由 processChar 嘅 'T'/'S'/'$' 狀態機自然重同步。
        size_t sent = xStreamBufferSend(s_rx, v.data(), v.size(), 0);
        s_rxBytes += (uint32_t)sent;
        if (sent < v.size()) {
            s_rxDropped += (uint32_t)(v.size() - sent);
        }
    }

    void onSubscribe(NimBLECharacteristic* chr, ble_gap_conn_desc* desc,
                     uint16_t subValue) override {
        (void)chr; (void)desc;
        s_subscribed = (subValue & 0x01) ? 1u : 0u;
        Serial.printf("[BLEDBG] notify %s\n", s_subscribed ? "subscribed" : "unsubscribed");
    }
};

// §優化#7 出口任務：唯一喺呢度叫同步 bleDebugNotify() 嘅地方。
//   佢行 Core 0/pri1 ⇒ 永遠俾 nimble_host(pri21) 壓住、唔 occupy Core 1 ⇒ 渲染任務交字就返去畫下一幀；portMAX_DELAY ⇒ 無通知時零 CPU。
#if HUD_DEBUG_UI
static void bleNotifyTxTask(void *) {
    BleNotifyMsg m;
    for (;;) {
        if (xQueueReceive(s_txq, &m, portMAX_DELAY) == pdTRUE) {
            m.text[BLE_DEBUG_TX_LINE_MAX - 1] = '\0';   // 入隊端已截斷，呢度只兜底
            bleDebugNotify(m.text);
        }
    }
}
#endif

void bleDebugBegin(NimBLEServer* server) {
#if !HUD_DEBUG_UI
    // 出廠版唔建 BLE 調試服務（可寫特徵＝無線注入通道）。呢個係唯一總閘：服務唔存在 ⇒ bleDebugRead 回 0、bleDebugNotify 因 s_notify==nullptr 自己唔發出 ⇒ 串列/渲染兩邊唔使各自再判旗標。
    (void)server;
    return;
#else
    if (server == nullptr) {
        Serial.println("[BLEDBG] !! no BLE server; wireless injection disabled");
        return;
    }

    s_rx = xStreamBufferCreate(BLE_DEBUG_RX_BUF, 1);
    if (s_rx == nullptr) {
        Serial.println("[BLEDBG] !! StreamBuffer alloc failed");
        return;
    }

    NimBLEService* svc = server->createService(BLE_DEBUG_SERVICE_UUID);
    if (svc == nullptr) {
        Serial.println("[BLEDBG] !! createService failed");
        return;
    }

    // 可寫特徵：WRITE + WRITE_NR 都接受。
    // ⚠ 唔准加 *_ENC / *_AUTHEN 旗標——否則 Windows 要先配對先寫到；本通道係桌上型調試用、唔該有配對門檻。
    NimBLECharacteristic* wr = svc->createCharacteristic(
        BLE_DEBUG_WRITE_UUID,
        NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
    wr->setCallbacks(new BleDebugCharCB());

    s_notify = svc->createCharacteristic(BLE_DEBUG_NOTIFY_UUID, NIMBLE_PROPERTY::NOTIFY);
    s_notify->setCallbacks(new BleDebugCharCB());

    svc->start();

    // §優化#7：起 Core 0 通知出口任務（失敗只係通知退回「無出口」）；先起 Queue 再起任務 ⇒ 任務一入場一定有嘢等，唔會見 nullptr。
    s_txq = xQueueCreate(BLE_DEBUG_TXQ_DEPTH, sizeof(BleNotifyMsg));
    if (s_txq == nullptr) {
        Serial.println("[BLEDBG] !! notify queue alloc failed (async notify disabled)");
    } else {
        BaseType_t ok = xTaskCreatePinnedToCore(bleNotifyTxTask, "hudBleNotify",
                                                BLE_DEBUG_TX_TASK_STACK, nullptr,
                                                BLE_DEBUG_TX_TASK_PRIO, &s_tx_task,
                                                BLE_DEBUG_TX_TASK_CORE);
        if (ok != pdPASS) {
            vQueueDelete(s_txq);
            s_txq = nullptr;
            Serial.println("[BLEDBG] !! notify task create failed (async notify disabled)");
        }
    }

    Serial.printf("[BLEDBG] wireless injection ready\n");
    Serial.printf("[BLEDBG]   service %s\n", BLE_DEBUG_SERVICE_UUID);
    Serial.printf("[BLEDBG]   write   %s\n", BLE_DEBUG_WRITE_UUID);
    Serial.printf("[BLEDBG]   notify  %s\n", BLE_DEBUG_NOTIFY_UUID);
#endif  // HUD_DEBUG_UI
}

size_t bleDebugRead(uint8_t* dst, size_t maxLen) {
    if (s_rx == nullptr) return 0;
    return xStreamBufferReceive(s_rx, dst, maxLen, 0);
}

void bleDebugNotify(const char* text) {
    if (s_notify == nullptr || s_subscribed == 0 || text == nullptr) return;
    static uint32_t s_last_notify_ms = 0;
    uint32_t now = millis();
    // 限制通知發送頻率不超過 ~12.5Hz (最小間隔 80ms)，防止 BLE 協定棧 mbuf 記憶體池耗盡造成死機
    if (now - s_last_notify_ms < 80) return;
    s_last_notify_ms = now;

    size_t len = strlen(text);
    if (len == 0) return;
    // 單次通知上限 244 B；超過就截斷：寧少一段，都唔好俾 notify() 因長度不合法而失敗。
    if (len > 244) len = 244;
    s_notify->setValue(reinterpret_cast<const uint8_t*>(text), len);
    s_notify->notify();
}

bool bleDebugSubscribed() { return s_subscribed != 0; }

// §優化#7 非阻塞出口（渲染任務專用；口徑見 BleDebug.h 同上面出口任務註解）
void bleDebugNotifyAsync(const char* text) {
#if !HUD_DEBUG_UI
    (void)text;                    // 出廠版：無線調試服務根本唔存在 ⇒ 空函数
    return;
#else
    if (text == nullptr) return;
    // 未訂閱 ⇒ 連入隊都唔使（同同步版嘅早退條件一致，唔准雨邊口徑唔同）
    if (s_notify == nullptr || s_subscribed == 0 || s_txq == nullptr) return;

    BleNotifyMsg m;
    size_t len = strlen(text);
    if (len == 0) return;
    if (len > BLE_DEBUG_TX_LINE_MAX - 1) len = BLE_DEBUG_TX_LINE_MAX - 1;  // 244 B
    memcpy(m.text, text, len);
    m.text[len] = '\0';
    if (xQueueSend(s_txq, &m, 0) != pdTRUE) {
        // Queue 滿 ⇒ 丟並攞一個限流警告（唔准每丢一行就叫 Serial：本函式喺渲染任務、Serial.println 又喺 Core 1 ⇒ 同病未医）。
        const uint32_t d = ++s_tx_dropped;
        static uint32_t s_last_warn_ms = 0;
        const uint32_t now = millis();
        if (d == 1 || now - s_last_warn_ms >= 5000) {
            s_last_warn_ms = now;
            Serial.printf("[BLEDBG] notify queue full, dropped=%u\n", (unsigned)d);
        }
    }
#endif
}

uint32_t bleDebugNotifyDrops() {
#if !HUD_DEBUG_UI
    return 0;
#else
    return s_tx_dropped;
#endif
}

// §124：一定要喺 NimBLEDevice::deinit() 之前清 s_notify，否則佢變 dangling 而 notify 使用點（diag／[Tesla] 行）喺 config mode 照跑 ⇒ 喺唔相關渲染路徑當機。
void bleDebugInvalidate() {
    s_notify = nullptr;
    s_subscribed = 0;
}

void bleDebugStats(uint32_t* rxBytes, uint32_t* rxDropped) {
    if (rxBytes)   *rxBytes = s_rxBytes;
    if (rxDropped) *rxDropped = s_rxDropped;
}
