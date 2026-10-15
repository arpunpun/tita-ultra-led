// ==============================================================================
// BleDebug.cpp — 無線調試通道實作（詳見 BleDebug.h 的設計說明）
// ==============================================================================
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

// 緩衝大小：一幀約 70 bytes；工具以 ≤50 Hz 送，taskReadSerial 每 10 ms 排空一次
// → 峰值需求約 350 bytes。2048 留足餘裕，並可容忍一次連送多幀。
#define BLE_DEBUG_RX_BUF 2048

static StreamBufferHandle_t s_rx = nullptr;
static NimBLECharacteristic* s_notify = nullptr;
static volatile uint32_t s_rxBytes = 0;
static volatile uint32_t s_rxDropped = 0;
static volatile uint32_t s_subscribed = 0;

// ------------------------------------------------------------------------------
// §優化#7 通知出口（渲染任務 ⇒ Queue ⇒ Core 0 任務 ⇒ NimBLE）
// ------------------------------------------------------------------------------
// 點解要第三隻任務：`notify()` 係同步入 BLE 棧（分配 mbuf、可能要等 controller
//   返還）。以往 TaskDisplay（Core 1／pri 4）每 2 s 直接叫佢 ⇒ 棧一塞就凍屏，
//   同 §115 點解要將 nimble_host 釘去 Core 0 係同一條理由。而 taskReadSerial 都係
//   Core 1（pri 5）⇒ 放去嗰度等於換咗一個會搶渲染嘅任務，唔算修法。
// 口徑：調試流幀永遠允許丟（丢咗最多係主機端少一行取證，唔會錯）⇒
//   **非阻塞** `xQueueSend(..., 0)`，Queue 長 4，超出就累加 `s_tx_dropped`。
//   固定大小 slot（而唔係 StreamBuffer）係刻意：逐 byte 流要自己處理分幀，
//   而分幀錯位會令主機收到半行 ⇒ 對帳時最難查嘅一種假象。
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

// ------------------------------------------------------------------------------
// 特徵層 callbacks
// ------------------------------------------------------------------------------
// ⚠ 只掛在特徵上，不動 NimBLEServer 的 callbacks（後者屬於 HudBleServer）。
class BleDebugCharCB : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* chr) override {
        std::string v = chr->getValue();
        if (v.empty() || s_rx == nullptr) return;
        // 不等待：滿了就丟，並累計丟棄量（幀是自帶結尾的，部分丟棄會由
        // 幀同步狀態機自然復原 —— 見 TeslaSerial::processChar 的 'T'/'S'/'$' 重同步）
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

// ------------------------------------------------------------------------------
// §優化#7 出口任務：唯一會喺呢度叫同步 `bleDebugNotify()` 嘅地方。
//   佢行喺 Core 0、pri 1 ⇒ 永遠俾 nimble_host(pri 21) 同 taskReadSerial 壓住，
//   但**永遠唔會 occupy Core 1** ⇒ 渲染任務交完行字就返去畫下一幀。
//   portMAX_DELAY 阻塞：無通知時零 CPU（任務永远喺 Blocked）。
// ------------------------------------------------------------------------------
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

// ------------------------------------------------------------------------------
void bleDebugBegin(NimBLEServer* server) {
#if !HUD_DEBUG_UI
    // 出廠版不建立 BLE 調試服務（可寫特徵 = 無線注入通道）。
    //   呢個係**唯一**的總閘：服務唔存在 ⇒ bleDebugRead 永遠回 0、
    //   bleDebugNotify 因為 s_notify==nullptr 而自己唔發出，串列/渲染兩邊
    //   都唔需要各自再判一次旗標。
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

    // 可寫特徵：WRITE（需回應）與 WRITE_NR（無回應）都接受。
    // 刻意**不**加 *_ENC / *_AUTHEN 旗標 —— 否則 Windows 必須先配對才能寫入，
    // 而本通道是桌上型調試用，不該有配對門檻。
    NimBLECharacteristic* wr = svc->createCharacteristic(
        BLE_DEBUG_WRITE_UUID,
        NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
    wr->setCallbacks(new BleDebugCharCB());

    s_notify = svc->createCharacteristic(BLE_DEBUG_NOTIFY_UUID, NIMBLE_PROPERTY::NOTIFY);
    s_notify->setCallbacks(new BleDebugCharCB());

    svc->start();

    // §優化#7：起 Core 0 嘅通知出口任務（失敗唔影響主功能，只是通知退回「無出口」）。
    //   先起 Queue 再起任務 ⇒ 任務一入場就一定有嘢等，唔會見到 nullptr。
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
    // 單次通知上限 = ATT_MTU - 3。MTU 由 HudBleServer 設為 247 → 244 bytes。
    // 超過就截斷：寧可少一段，也不要讓 notify() 因長度不合法而失敗。
    if (len > 244) len = 244;
    s_notify->setValue(reinterpret_cast<const uint8_t*>(text), len);
    s_notify->notify();
}

bool bleDebugSubscribed() { return s_subscribed != 0; }

// ------------------------------------------------------------------------------
// §優化#7 非阻塞出口（渲染任務專用；口徑見 BleDebug.h 同上面出口任務註解）
// ------------------------------------------------------------------------------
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
        // Queue 滿 ⇒ 丟，並攞一個**限流**嘅警告出去（唔准每丢一行就叫一次 Serial：
        //   本函式喺渲染任務，Serial.println 又係 Core 1 ⇒ 同病未医）。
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

// §124：見 BleDebug.h 註解——一定要喺 NimBLEDevice::deinit() 之前清，
//   否則 s_notify 變 dangling pointer，而 notify 使用點（diag 行、[Tesla] 行）
//   喺 config mode 照跑，就會喺完全唔相關嘅渲染路徑上當機。
void bleDebugInvalidate() {
    s_notify = nullptr;
    s_subscribed = 0;
}

void bleDebugStats(uint32_t* rxBytes, uint32_t* rxDropped) {
    if (rxBytes)   *rxBytes = s_rxBytes;
    if (rxDropped) *rxDropped = s_rxDropped;
}
