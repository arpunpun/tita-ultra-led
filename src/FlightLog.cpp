// ==============================================================================
// FlightLog — 實車調試的持久化日誌（實作）；設計理由見 FlightLog.h，此處只講取捨：
// [紅線] 寫日誌絕唔准阻塞呼叫端：任何 flash 操作期間 SPI0 cache 暫停 ⇒ 雙核凍結，
//   Core 0 渲染由 5–7 ms 劣化到 50–250 ms。故呼叫端只入環（µs 級），背景任務才落盤。
// · 背景任務綁 Core 1、優先權 1 ＝ 同 taskReadSerial 同核同級、時間切片輪替唔搶佔。
// · staging 湊滿 12 KB 或最舊 >20 s 先 write()；flush 門檻 ≥16 KB 或最舊 ≥30 s
//   （唯一權威來源係下方 constexpr）。瓶頸係**呼叫頻率**唔係流量 ⇒ 寧一批大、莫頻繁。
// · 代價：斷電最壞損 ~30 s 未落盤日誌；關鍵事件用 flightLogSync() 即時落盤。
//
// ==============================================================================
// ★★★ 容量預算（本檔最重要嘅事）★★★
// spiffs @ 0x690000 size 0x160000 = 1,441,792 B；實測 block=4096 B（★唔係 64 KB）、
// 16 頁/塊、每塊第 0 頁係查找表（256 B）⇒ 可用資料頁 352×15 = 5,280 × 256 = 1,351,680 B。
// [紅線] 雙檔輪替（boot.log + boot.log.1）總上限必须 ≤ 可用容量一半 ⇒ 320 KB × 2 = 640 KB，
//   餘 53% 留俾 GC：SPIFFS 寫入先配新頁、舊頁先標 deleted，空間不足時 rename 只改索引會成功，
//   但之後 open("/boot.log", "a") 配唔到頁 → ENOSPC → s_ready = false。
// 兩條衍生硬規則：① 分區滿時 `FILE_APPEND`（"a"）唔會建檔 ⇒ 先用 `FILE_WRITE` 建、再 APPEND 開；
//   ② `File::write()` 嘅回傳值必須檢查，否則 `s_bytes` 照累加而位元組早已丟失。
// ==============================================================================

#include "FlightLog.h"

// [紅線] 替身定義必須排喺 `#define Serial g_FlightLogSerial` 生效**之前**，否則建構子食到替身自己（遞迴）。
//   本檔**唔**定義該巨集 ⇒ 這裡嘅 `Serial` 仍係真正 USB CDC（HWCDC）；順序理由見 FlightLog.h 文末。
FlightLogSerial g_FlightLogSerial(Serial);

#include <SPIFFS.h>
#include <stdarg.h>
#include <string.h>

namespace {

constexpr const char* LOG_PATH      = "/boot.log";
constexpr const char* LOG_PREV_PATH = "/boot.log.1";

// ★ 320 KB —— 理由見檔首「容量預算」（雙檔輪替上限必須 ≤ 可用容量一半）。
constexpr size_t      LOG_MAX_BYTES = 320 * 1024;

constexpr size_t      RING_SIZE     = 16384;          // 環形緩衝（吸收開機／掃描期的輸出暴衝）
constexpr uint32_t    FLUSH_POLL_PERIOD = 50;        // 巡迴週期 (ms)，環空轉時用
constexpr uint32_t    STAGE_POLL_PERIOD = 20;        // 巡迴週期 (ms)，有資料時用
// [紅線] staging 嘅存在理由 = 降低 littlefs write() 的**呼叫頻率**（唔係流量）：每次 write() 都可能觸發
//   頁寫入／元資料 RMW ⇒ SPI0 cache 暫停、PSRAM（LVGL 繪圖緩衝）凍結 ⇒ Core 0 渲染被打斷。
//   環同 staging 都 16 KB，令「一次 12 KB 大寫」期間呼叫端仍唔會溢出丟日誌。
constexpr size_t      STAGE_SIZE    = 16384;         // RAM staging（內部 SRAM，不走 SPI0）
constexpr size_t      STAGE_MIN_BYTES = 12 * 1024;   // staging 達此量才 write()
constexpr uint32_t    STAGE_MAX_AGE_MS = 20000;      // staging 最舊位元組超過此齡即 write()
constexpr size_t      FLUSH_MIN_BYTES   = 16 * 1024; // 累積達此量才 flush 落盤
constexpr uint32_t    FLUSH_MAX_AGE_MS  = 30000;     // 再舊的未落盤位元組強制 flush
constexpr uint32_t    RETRY_PERIOD  = 10000;         // 無檔案時的恢復重試週期 (ms)

// ---- 環形緩衝 ---- 生產者 = 任何 flightLogWrite 呼叫端（多個），消費者 = 背景任務（一個）。
// 多生產者只用 portENTER_CRITICAL 護寫入索引（極輕量）；唔准換成會阻塞嘅 mutex。
portMUX_TYPE  s_mux = portMUX_INITIALIZER_UNLOCKED;
char          s_ring[RING_SIZE];
volatile size_t s_head = 0;      // 寫入位置（生產者）
volatile size_t s_tail = 0;      // 讀出位置（消費者）
volatile uint32_t s_dropped = 0; // 環滿或落盤失敗時丟棄的位元組數

volatile bool     s_ready = false;
// [紅線] 匯出期間嘅「靜默旗標」：`flightLogDump` 由設到清其間，代理唔准再往 USB 印即時行、鏡像環都暫停入環
//   （否則即時行喺 byte 層面插進匯出中間 ⇒ 標記碎晒，主機端分唔清邊段係歷史日誌）。
//   背景任務睺住呢旗標自願讓路；繼續入環只會把 `s_dropped` 灌水，令判讀誤以為「環永遠爆」。
volatile bool     s_dumping = false;
volatile uint32_t s_dumpSuppressed = 0;   // 靜默期間被放棄嘅行數（隨 header 報出）
File              s_file;
uint32_t          s_bytes = 0;       // 目前檔案已寫入位元組數
TaskHandle_t      s_task = nullptr;
uint32_t          s_nextRetryMs = 0; // 下次允許嘗試恢復的時間點

// ---- RAM staging ----
// [紅線] 只有背景任務碰 littlefs 寫路徑（見 requestFlushAndWait）；呢度放檔案層級係為了俾 sync/dump/fallback 共用。
char              s_staging[STAGE_SIZE];
size_t            s_stage_n     = 0;
uint32_t          s_stage_since = 0;
size_t            s_pendingFlushBytes = 0;   // 已 write()、尚未 flush() 落盤的位元組
uint32_t          s_lastFlushMs = 0;

// ---- littlefs 事件計數（要喺**冇 USB** 都睇到）----
//   `[FLLOG]` 只出 USB ⇒ 實車匯出冇呢啲行 ⇒ 同一組數字做個窗口計數（取走即清零），由 main.cpp 嘅
//   `[UI]` 行帶出（`[UI]` 有鏡射入 flash）。計數本身唔印嘢唔碰 flash，成本四次 32-bit 加數。
volatile uint32_t s_evt_wr = 0;         // write() 次數
volatile uint32_t s_evt_fs = 0;         // flush() 次數
volatile uint32_t s_evt_busy_ms = 0;    // 窗口內「cache 暫停」總時數
volatile uint32_t s_evt_max_ms = 0;     // 窗口內單次最長

// ---- 同步請求（單向 handshake，避免兩路徑同時寫 littlefs）----
//   呼叫端（flightLogSync / flightLogDump）只遞增 s_flushReq 再等 s_flushDone 追上；write()/flush() 一律由背景任務做。
volatile uint32_t s_flushReq  = 0;
volatile uint32_t s_flushDone = 0;

// ---- 內部：把一個位元組放入環（呼叫端須自行進入臨界區） ----
inline void ringPut(char c) {
    size_t next = (s_head + 1) % RING_SIZE;
    if (next == s_tail) {
        s_dropped++;                 // 環滿：丟棄（絕不阻塞呼叫端）
        return;
    }
    s_ring[s_head] = c;
    s_head = next;
}

// ---- 內部：存在才刪（SPIFFS.remove 對不存在的檔會印 error，很吵） ----
void removeIfExists(const char* path) {
    if (SPIFFS.exists(path)) SPIFFS.remove(path);
}

// ---- 內部：確保 LOG_PATH 存在（硬規則① 的落點）----
// ★ `FILE_APPEND`（"a"）看起來會建檔，但 VFSFileImpl 喺「stat 失敗＋建立失敗」時只印 `fopen(...) failed`
//   就放棄（vfs_api.cpp:332）—— 分區滿行嘅就係呢條路 ⇒ 先用 `FILE_WRITE`（"w"）明確建檔，建／加分開。
bool ensureLogFile() {
    if (SPIFFS.exists(LOG_PATH)) return true;
    File f = SPIFFS.open(LOG_PATH, FILE_WRITE);
    if (!f) return false;
    f.close();
    return true;
}

// ---- 內部：輪替 boot.log → boot.log.1 ----
// 先刪 .1（否則 rename 因目標存在而失敗）再改名；改名失敗就直刪舊檔 —— 開機必須繼續。
void rotateLog() {
    if (s_file) s_file.close();
    removeIfExists(LOG_PREV_PATH);
    if (SPIFFS.exists(LOG_PATH)) {
        if (!SPIFFS.rename(LOG_PATH, LOG_PREV_PATH)) {
            SPIFFS.remove(LOG_PATH);
        }
    }
}

// ---- 內部：回收空間（清掉兩個日誌檔）----
void reclaimLogs() {
    if (s_file) s_file.close();
    removeIfExists(LOG_PATH);
    removeIfExists(LOG_PREV_PATH);
}

// ---- 內部：開新檔（先把現有檔輪替為 .1）---- 失敗先試回收空間，仍失敗回 false 俾背景任務按 RETRY_PERIOD 自恢。
bool openFresh();

// ---- 內部：恢復用「不輪替」開啟 ----
// [紅線] 恢復唔准借用 openFresh()：佢第一步就 rotateLog() ⇒ 本次開機未寫入（檔 0 B）時會無條件刪走上一程留低嘅 /boot.log.1（證據消失），
//   而且每 RETRY_PERIOD（10 s）做一輪 remove+rename+create 元資料提交 ⇒ 食晒可用頁 ⇒ 更頻密 ENOSPC（惡性循環）。恢復只准「攞返可寫 handle」。
bool reopenForRecovery() {
    if (!ensureLogFile()) {
        // 真的無空間建新檔時才犧牲日誌（本身已是最後手段）
        reclaimLogs();
        if (!ensureLogFile()) return false;
    }
    s_file = SPIFFS.open(LOG_PATH, FILE_APPEND);
    if (!s_file) s_file = SPIFFS.open(LOG_PATH, FILE_WRITE);
    s_bytes = s_file ? (uint32_t)s_file.size() : 0;
    return (bool)s_file;
}

// 恢復連續失敗次數（只有背景任務會碰）
// [紅線] 「不輪替」嘅恢復一定要有升級台階：孤兒頁食到冇頁可配時會「檔存在但 open() 一直失敗」、成個 boot bytes=0，
//   reopenForRecovery() 自己走唔出 ⇒ 連續 3 次轉「輪替後再試」（留低 .1），再 3 次轉「清兩個日誌檔」（最後手段）；每級各一行 USB 輸出做事後憑證。
uint32_t s_recovery_fails = 0;

// ---- 開機狀態：先記低，等日誌通道可用時補寫落 flash ----
// [紅線] 本檔唔鏡射 ⇒ `flightLogBegin()` 嘅 `[FlightLog] …` 行用真正 HWCDC 印，而開機首 1 秒 USB 未列舉完（成行會被截）；
//   「開唔到檔」嗰次更加係兩個通道同時失效 ⇒ 故把 used/total/失敗原因存喺度，恢復成功嗰刻補落 log，`~L` 匯出先睇到「點解開唔到檔」。
char   s_begin_status[160];
bool   s_begin_status_logged = false;

void setBeginStatus(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_begin_status, sizeof(s_begin_status), fmt, ap);
    va_end(ap);
    s_begin_status_logged = false;
}

void logBeginStatus() {
    if (s_begin_status_logged || s_begin_status[0] == '\0') return;
    s_begin_status_logged = true;
    flightLogPrintf("%s", s_begin_status);
}

// staging 寫入失敗會回頭呼叫 openFresh ⇒ 旗標擋重入（否則「先倒 staging 再輪替」與「寫失敗就輪替」無限互呼叫）。
bool s_inOpenFresh = false;

// ---- 內部：把 staging 一次寫進 littlefs ----
// [紅線] write() 每呼叫一次就可能觸發一頁 flash 程式寫入（期間 SPI0 cache 暫停、雙核凍結）⇒ 非 force 時要湊滿
//   STAGE_MIN_BYTES、或 staging 最舊位元組已等超過 STAGE_MAX_AGE_MS，先真的呼叫一次 write()。
size_t stagingFlush(bool force) {
    if (s_stage_n == 0 || !s_file) return 0;
    if (!force && s_stage_n < STAGE_MIN_BYTES &&
        (uint32_t)(millis() - s_stage_since) < STAGE_MAX_AGE_MS) return 0;

    size_t n = s_stage_n;
    // ★ 儀表：write() 期間 SPI0 cache 暫停＝雙核凍結（「偶發半秒」頭號候選）⇒ 每次事件＋耗時直接印出，用嚟對帳尖峰有冇同事件對齊。
    //   事件密度低係設計使然（門檻：STAGE_MIN_BYTES 12 KB／齡 20 s）。
    //   [紅線] 本檔冇 `#define Serial g_FlightLogSerial` ⇒ 呢行只出 USB、**唔會入 flash**；亦唔准改做 flightLogPrintf（＝自我污染）。
    const uint32_t t_wr = micros();
    size_t w = s_file.write((const uint8_t*)s_staging, n);
    const uint32_t d_wr_ms = (uint32_t)(micros() - t_wr) / 1000u;
    // 照樣計數（`s_dumping` 期間都計）：cache 凍結真係發生咗，被靜默嘅只係 USB 嗰一行。
    s_evt_wr++;
    s_evt_busy_ms += d_wr_ms;
    if (d_wr_ms > s_evt_max_ms) s_evt_max_ms = d_wr_ms;
    s_stage_n = 0;
    s_stage_since = millis();

    if (w == n) {
        s_bytes += (uint32_t)n;
        s_pendingFlushBytes += n;
    } else {
        // [紅線] 必須檢查回傳值：分區滿時 write() 會短寫或回 0 ⇒ 唔檢查就 s_bytes 照累加、位元組早已丟失。
        s_dropped += (uint32_t)(n - w);
        if ((int32_t)(millis() - s_nextRetryMs) >= 0) {
            s_nextRetryMs = millis() + RETRY_PERIOD;
            if (!openFresh()) s_ready = false;
        }
    }
    if (!s_dumping) {
        Serial.printf("[FLLOG] wr n=%u t=%u ms%s\n", (unsigned)n, (unsigned)d_wr_ms,
                      w == n ? "" : "  <== SHORT WRITE");
    }
    return w;
}

// ---- 內部：真正落盤（flush() 先係唯一真正觸 flash 的時刻，含偶發 sector erase）----
void fileFlushNow() {
    // flush 同 write 一樣會關 cache；呢度照樣只印 USB，令「事件密度＋耗時」變可判嘅數。
    const uint32_t t_fs = micros();
    if (s_file) s_file.flush();
    const uint32_t d_fs_ms = (uint32_t)(micros() - t_fs) / 1000u;
    s_evt_fs++;                        // flush 先係真正觸 flash（含偶發 sector erase）
    s_evt_busy_ms += d_fs_ms;
    if (d_fs_ms > s_evt_max_ms) s_evt_max_ms = d_fs_ms;
    s_pendingFlushBytes = 0;
    s_lastFlushMs = millis();
    if (!s_dumping) {
        Serial.printf("[FLLOG] fs t=%u ms\n", (unsigned)d_fs_ms);
    }
}

bool openFresh() {
    if (!s_inOpenFresh) {           // 先把 staging 倒進「舊檔」，再輪替
        s_inOpenFresh = true;
        stagingFlush(true);
        s_inOpenFresh = false;
    }
    if (s_file) s_file.close();

    rotateLog();

    s_file = SPIFFS.open(LOG_PATH, FILE_WRITE);
    if (!s_file) {
        // 空間不足是唯一合理的失敗原因 ⇒ 清掉全部日誌再試一次
        reclaimLogs();
        s_file = SPIFFS.open(LOG_PATH, FILE_WRITE);
    }
    s_bytes = 0;
    return (bool)s_file;
}

// ---- 背景任務：環 → RAM staging → littlefs ----
// ★ 為什麼要有一層 staging：差異唔係「寫咗幾多位元組」而係「呼叫 littlefs 嘅頻率」——每次 write() 都可能觸發快程回寫／元資料
//   RMW，而任何 flash 操作期間 SPI0 cache 暫停 ⇒ 雙核凍結，Core 0 嘅 lv_timer_handler 由 5–7 ms 劣化成 50–250 ms。
//   做法：湊滿 STAGE_MIN_BYTES 或最舊位元組 ≥ STAGE_MAX_AGE_MS 先**一次** write()；flush 門檻再放寬到 ≥FLUSH_MIN_BYTES／≥FLUSH_MAX_AGE_MS。
// [紅線] littlefs 嘅寫路徑**只由本任務執行**（單寫者）：需要立即落盤嘅人（flightLogSync / flightLogDump）用 s_flushReq 計數器提出請求
//   並輪詢等待，唔自己動 s_file，避免兩條路徑交錯寫同一個 File。
void flightLogTask(void*) {
    static char buf[512];
    s_stage_since = millis();
    s_lastFlushMs = millis();

    for (;;) {
        // ★ [紅線] 匯出期間要「自願讓路」，唔准 vTaskSuspend：本任務可能正揸住 littlefs 嘅 FS mutex 喺 write()/flush() 中途，
        //   凍結佢喺鎖嘅持有區 ⇒ dump 下次 SPIFFS 呼叫永遠等唔到鎖（徵狀：印咗 `#FLIGHTLOG bytes=…` 之後永久靜止 —— 死鎖，唔係截斷）。
        //   自願讓路冇呢個窗口：只在完全離開檔案系統嘅空檔檢查旗標（期間 flightLogWrite 已暫停入環，冇資料要排）。
        if (s_dumping) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }

        // ★ [紅線] 冇可用檔案（開機時空間不足）就要週期性嘗試恢復：冇呢段，一次 ENOSPC 會令日誌永久失效到下次重開機。
        //   用 reopenForRecovery() 而**唔係** openFresh()（見該處紅線：輪替會刪走上一程嘅 .1，仲每 10 s 震盪一次元資料）。
        if (!s_file) {
            if ((int32_t)(millis() - s_nextRetryMs) >= 0) {
                s_nextRetryMs = millis() + RETRY_PERIOD;
                bool ok = reopenForRecovery();
                if (!ok && s_recovery_fails >= 2) {
                    // 第 3 次起：輪替（把舊檔留低做 .1）後再試
                    Serial.println("[FlightLog] retry: rotating log to recover write path");
                    ok = openFresh();
                }
                if (!ok && s_recovery_fails >= 5) {
                    // 第 6 次起：最後手段——兩個日誌檔都清，換回「有日誌」
                    Serial.println("[FlightLog] retry: reclaiming both log files");
                    reclaimLogs();
                    ok = openFresh();
                    s_recovery_fails = 0;      // 用過最後手段就重新計
                }
                if (ok) {
                    s_recovery_fails = 0;
                    s_ready = true;
                    Serial.println("[FlightLog] Recovered: log file re-created.");
                    logBeginStatus();          // 把開機時攞到嘅實況補落 log
                } else {
                    s_recovery_fails++;
                    Serial.printf("[FlightLog] recovery FAILED #%u (SPIFFS %u/%u B,"
                                  " /boot.log exists=%d)\n",
                                  (unsigned)s_recovery_fails,
                                  (unsigned)SPIFFS.usedBytes(),
                                  (unsigned)SPIFFS.totalBytes(),
                                  SPIFFS.exists(LOG_PATH) ? 1 : 0);
                }
            }
        }

        size_t drained = 0;

        // 環 → staging：一次把整環排空（最多 RING_SIZE），令 write() 次數只決於 staging 水位、唔決於巡迴次數。
        // ★ [紅線] 但 `!s_file` 時**完全唔准排空**：stagingFlush() 喺 `!s_file` 直接回 0 ⇒ 倒進 staging 就永遠排唔空，後備環一滿
        //   就喺下面把整批 `s_dropped += n` 即棄。留喺環裡先係最優：環滿策略係「丟新留舊」（見 ringPut）⇒ 保住最早嘅開機證據。
        for (;;) {
            if (!s_file) break;
            size_t n = 0;
            portENTER_CRITICAL(&s_mux);
            while (s_tail != s_head && n < sizeof(buf) - 1) {
                buf[n++] = s_ring[s_tail];
                s_tail = (s_tail + 1) % RING_SIZE;
            }
            portEXIT_CRITICAL(&s_mux);
            if (n == 0) break;
            drained += n;

            if (s_stage_n + n > sizeof(s_staging)) stagingFlush(true);
            if (s_stage_n + n <= sizeof(s_staging)) {
                memcpy(&s_staging[s_stage_n], buf, n);
                s_stage_n += n;
            } else {
                // 走到這裡＝檔喺度但 force write 之後仍然放不下（短寫／剛失效）⇒ 只能棄，絕不溢出緩衝。
                s_dropped += (uint32_t)n;
            }
            // 送件門檻只准存在於 stagingFlush 內部一處（水位 12 KB／齡 20 s）；唔准喺呢度再加外層門檻 ⇒ 兩套數字會互相矛盾。
            stagingFlush(false);
        }

        // 有同步請求（flightLogSync / ~L 匯出）⇒ 先把 staging 寫進 littlefs 並 flush 落盤，然後才回報「done」。
        // ★ [紅線] 環空轉時唔准順手 force write：空轉即 force ＝每 FLUSH_POLL_PERIOD（50 ms）觸一次 littlefs write()
        //   ⇒ staging 白做、渲染照塌。送件只認水位（12 KB / 20 s）與明確請求。
        const bool flush_requested = (s_flushReq != s_flushDone);
        if (flush_requested) {
            stagingFlush(true);
            if (s_file) fileFlushNow();
            s_flushDone = s_flushReq;
        } else if (s_pendingFlushBytes >= FLUSH_MIN_BYTES ||
                   (uint32_t)(millis() - s_lastFlushMs) >= FLUSH_MAX_AGE_MS) {
            fileFlushNow();      // 落盤：累積夠多，或尾貨等太久
        }

        // 滿了就輪替，避免無限成長撐爆分區
        if (s_bytes >= LOG_MAX_BYTES) {
            if (!openFresh()) s_ready = false;
        }

        // 讓出 CPU，避免在同核上餓死 taskReadSerial
        vTaskDelay(pdMS_TO_TICKS(drained ? STAGE_POLL_PERIOD : FLUSH_POLL_PERIOD));
    }
}

}  // namespace

// ---- 公開介面 ----

namespace {

// ---- 內部：向背景任務要一次「立即落盤」，並等它做完 ----
// [紅線] 唔准喺呼叫端直接寫 littlefs：背景任務同 AT 處理任務同核同優先權 ⇒ 交錯執行會搞亂同一個 File 的寫入次序。
bool requestFlushAndWait(uint32_t timeout_ms) {
    if (!s_task) return false;
    const uint32_t seq      = ++s_flushReq;
    const uint32_t deadline = millis() + timeout_ms;
    while (s_flushDone != seq && (int32_t)(millis() - deadline) < 0) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return s_flushDone == seq;
}

}  // namespace

void flightLogBegin() {
    // ---- 1. 掛載 ----
    if (!SPIFFS.begin(true)) {          // true = 掛載失敗時自動格式化
        Serial.println("[FlightLog] WARNING: SPIFFS mount failed; flash logging disabled.");
        s_ready = false;
        return;
    }

    // ---- 2. 診斷：先印檔案系統實況 ⇒ 令「分區滿」下次一眼睇到，唔係只淨返一句 fopen failed ----
    {
        size_t total = SPIFFS.totalBytes();
        size_t used  = SPIFFS.usedBytes();
        Serial.printf("[FlightLog] SPIFFS: %u/%u B used, free %u B (cap %u B/file)\n",
                      (unsigned)used, (unsigned)total,
                      (unsigned)(total > used ? total - used : 0),
                      (unsigned)LOG_MAX_BYTES);
        // 同一份資料記低，等日誌通道可用時補落 flash（見 setBeginStatus 註解）
        setBeginStatus("[FlightLog] boot: SPIFFS %u/%u B used, cap %u B/file",
                       (unsigned)used, (unsigned)total, (unsigned)LOG_MAX_BYTES);
    }

    // ---- 3. 輪替（既有檔已達上限時）----
    if (SPIFFS.exists(LOG_PATH)) {
        File existing = SPIFFS.open(LOG_PATH, FILE_READ);
        size_t sz = existing ? existing.size() : 0;
        if (existing) existing.close();
        if (sz >= LOG_MAX_BYTES) {
            rotateLog();
        }
    }

    // ---- 4. 確保檔案存在，再以 APPEND 開啟 ----
    if (!ensureLogFile()) {
        Serial.println("[FlightLog] no space for log file; reclaiming and retrying...");
        reclaimLogs();
        if (!ensureLogFile()) {
            Serial.printf("[FlightLog] WARNING: cannot open log file "
                          "(SPIFFS %u/%u B); will retry in background.\n",
                          (unsigned)SPIFFS.usedBytes(), (unsigned)SPIFFS.totalBytes());
            s_ready = false;
            s_nextRetryMs = millis() + RETRY_PERIOD;
            // ★ 仍然建立背景任務 —— 讓它在空間釋出後自行恢復
            xTaskCreatePinnedToCore(flightLogTask, "flightLog", 4096, nullptr, 1, &s_task, 1);
            return;
        }
    }

    s_file = SPIFFS.open(LOG_PATH, FILE_APPEND);
    if (!s_file) {
        // APPEND 不成立就退回截斷模式（至少讓本次開機有日誌）
        s_file = SPIFFS.open(LOG_PATH, FILE_WRITE);
    }
    if (!s_file) {
        Serial.printf("[FlightLog] WARNING: cannot open log file "
                      "(SPIFFS %u/%u B); will retry in background.\n",
                      (unsigned)SPIFFS.usedBytes(), (unsigned)SPIFFS.totalBytes());
        setBeginStatus("[FlightLog] boot: OPEN FAILED (SPIFFS %u/%u B, exists=%d) -> retrying",
                       (unsigned)SPIFFS.usedBytes(), (unsigned)SPIFFS.totalBytes(),
                       SPIFFS.exists(LOG_PATH) ? 1 : 0);
        s_ready = false;
        s_nextRetryMs = millis() + RETRY_PERIOD;
        xTaskCreatePinnedToCore(flightLogTask, "flightLog", 4096, nullptr, 1, &s_task, 1);
        return;
    }
    s_bytes = s_file.size();
    s_ready = true;
    setBeginStatus("[FlightLog] boot: OK, %s = %u B, SPIFFS %u/%u B",
                   LOG_PATH, (unsigned)s_bytes,
                   (unsigned)SPIFFS.usedBytes(), (unsigned)SPIFFS.totalBytes());
    logBeginStatus();     // 呢次開機順利 ⇒ 即刻補落 log（後人先睇到實況）

    // 背景任務綁 Core 1、優先權 1 —— 與 taskReadSerial 同級，不搶佔
    BaseType_t ok = xTaskCreatePinnedToCore(
        flightLogTask, "flightLog", 4096, nullptr, 1, &s_task, 1);

    size_t total = SPIFFS.totalBytes();
    size_t used  = SPIFFS.usedBytes();
    Serial.printf("[FlightLog] Ready: %s (%u B on disk), SPIFFS %u/%u B, task=%s\n",
                  LOG_PATH, (unsigned)s_bytes, (unsigned)used, (unsigned)total,
                  (ok == pdPASS) ? "OK" : "FAIL");
    Serial.println("[FlightLog] All Serial output is now mirrored to flash.");
    Serial.println("[FlightLog] Fetch later: python tools/fetch_flightlog.py --port COM3");
}

void flightLogWrite(const char* text) {
    if (!s_ready || !text) return;
    if (s_dumping) { s_dumpSuppressed++; return; }   // 匯出期間暂停鏡像，見 s_dumping 註解

    // 時戳 [T+ss.mmm] 用開機相對時間：裝置冇 wall clock，而「開機後多久」對定位問題比絕對時間有用。
    char stamp[24];
    uint32_t ms = millis();
    snprintf(stamp, sizeof(stamp), "[T+%u.%03u] ",
             (unsigned)(ms / 1000), (unsigned)(ms % 1000));
    const size_t stamp_len = strlen(stamp);

    // ★★ [紅線] 整筆原子性：環不夠位就**整列丟棄**，絕唔准寫半截 ★★
    //   逐位元組 ringPut() 喺環滿時會由中間切斷時戳／內文 ⇒ 事後取證分不清「冇發生」定「被丟咗」；日誌同理：缺整行比半行有價值。
    size_t text_len = strlen(text);
    size_t extra    = 0;                    // 內文每个 \n 之後要補一條時戳
    for (const char* p = text; *p; ++p) if (*p == '\n') extra += stamp_len;
    const size_t need = stamp_len + text_len + extra + 1;   // +1 = 收尾換行

    portENTER_CRITICAL(&s_mux);
    const size_t used_bytes = (s_head + RING_SIZE - s_tail) % RING_SIZE;
    if (need > (RING_SIZE - 1) - used_bytes) {
        s_dropped += (uint32_t)need;        // 成筆作廢，並如實計數
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    for (const char* p = stamp; *p; ++p) ringPut(*p);
    for (const char* p = text; *p; ++p) {
        ringPut(*p);
        if (*p == '\n') {           // 換行後補時戳，讓每行都有時間
            for (const char* q = stamp; *q; ++q) ringPut(*q);
        }
    }
    ringPut('\n');
    portEXIT_CRITICAL(&s_mux);
}

void flightLogPrintf(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    flightLogWrite(buf);
}

void flightLogSync() {
    if (!s_ready) return;
    // 正常路徑：請背景任務把「環 → staging → littlefs → flash」一口氣推完
    if (requestFlushAndWait(400)) return;

    // 保險：背景任務未起（s_task==nullptr）時由呼叫端自己走一次 —— 冇第二個寫者 ⇒ 唔會競爭。
    if (!s_file) return;
    static char buf[512];
    for (;;) {
        size_t n = 0;
        portENTER_CRITICAL(&s_mux);
        while (s_tail != s_head && n < sizeof(buf) - 1) {
            buf[n++] = s_ring[s_tail];
            s_tail = (s_tail + 1) % RING_SIZE;
        }
        portEXIT_CRITICAL(&s_mux);
        if (n == 0) break;
        if (s_stage_n + n > sizeof(s_staging)) stagingFlush(true);
        if (s_stage_n + n <= sizeof(s_staging)) {
            memcpy(&s_staging[s_stage_n], buf, n);
            s_stage_n += n;
        } else {
            s_dropped += (uint32_t)n;
        }
    }
    stagingFlush(true);
    fileFlushNow();
}

bool     flightLogReady()   { return s_ready; }
uint32_t flightLogBytes()   { return s_bytes; }
uint32_t flightLogDropped() { return s_dropped; }

// 取走並清零「呢一段窗口」嘅 littlefs 事件計數，供 `[UI]` 行嘅 `fev=` 欄使用。
// ⚠ [紅線] 「取走即清零」⇒ 只准有一個週期性呼叫點（TaskDisplay／Core 0 每 2 s，屬讀取路徑、唔喺渲染臨界區內）；兩處呼叫會互相吞數。
// ⚠ 計數端（Core 1）嘅 max 係非原子 read-modify-write，同讀清交錯最壞係一次耗時滑落下一窗口 ⇒ 對「密度／有冇對齊尖峰」判讀冇影響，唔值得加鎖。
void flightLogFlashEventsWindow(uint32_t* wr, uint32_t* fs,
                                uint32_t* busy_ms, uint32_t* max_ms) {
    uint32_t r_wr, r_fs, r_busy, r_max;
    portENTER_CRITICAL(&s_mux);
    r_wr = s_evt_wr; r_fs = s_evt_fs; r_busy = s_evt_busy_ms; r_max = s_evt_max_ms;
    s_evt_wr = 0; s_evt_fs = 0; s_evt_busy_ms = 0; s_evt_max_ms = 0;
    portEXIT_CRITICAL(&s_mux);
    if (wr) *wr = r_wr;
    if (fs) *fs = r_fs;
    if (busy_ms) *busy_ms = r_busy;
    if (max_ms) *max_ms = r_max;
}

bool     flightLogDumping() { return s_dumping; }

void flightLogDump(Stream* out) {
    if (!out) return;
    // ★ [紅線] 先把 staging 與「已 write 未 flush」嘅尾貨推到 flash 先讀檔，否則匯出少掉最後一段（最壞一個 STAGE_MAX_AGE／FLUSH_MAX_AGE 窗口）。
    // ★ 等待窗口俾滿 2 s（requestFlushAndWait）：請求只係遞增計數器，背景任務未及處理就讀檔會攞到舊檔案。
    //   更要緊係把結果如實寫落 header：`flushed=0` ⇒ 下面 `#=== FILE (n B)` 只係已落盤嘅部分，唔准解讀成「成程日誌都喺度」。
    const bool flushed = requestFlushAndWait(2000);

    // ★★★ [紅線] 匯出期間嘅「靜默旗標」—— 一定要喺印 BEGIN 之前立起 ★★★
    //   困難點：`out` 係**未鏡射**嘅底層 UART（呼叫端傳 raw() 進來），但其他任務（渲染／BLE／TeslaSerial）照常用 `Serial`＝已被巨集換成替身
    //   ⇒ 最終都寫同一條 HWCDC：即時行會以位元組為單位插進匯出內容中間，連 `#FLIGHTLOG BEGIN` 嘅「#」都會被插隊字元吃掉。
    //   故靜默期間 ① flightLogWrite() 唔再進環（唔污染檔案）② 替身嘅 USB 輸出全部吞掉（唔污染匯出）；
    //   RAII 保證任何 return 路徑都解除靜默 —— 忘記解除＝裝置永久啞巴。
    s_dumping = true;
    s_dumpSuppressed = 0;
    struct DumpGuard { ~DumpGuard() { s_dumping = false; } } dump_guard;

    // 唔准 vTaskSuspend 寫者任務（凍結喺 littlefs 中途＝本函式 SPIFFS 死鎖，見 flightLogTask 頂部紅線）；靠 s_dumping 自願讓路。

    // 先印統計，俾主機端知道完整性。
    // ★ [紅線] BEGIN 必須由本函式喺 s_dumping 保護之下印，唔准交俾呼叫端：立旗標之前印出嘅標記仍會被插隊字元吃掉「#」。
    out->println("#FLIGHTLOG BEGIN");
    out->printf("#FLIGHTLOG bytes=%u dropped=%u ready=%d flushed=%d\n",
                (unsigned)s_bytes, (unsigned)s_dropped, s_ready ? 1 : 0,
                flushed ? 1 : 0);
    out->printf("#SPIFFS used=%u total=%u\n",
                (unsigned)SPIFFS.usedBytes(), (unsigned)SPIFFS.totalBytes());

    const char* files[] = { LOG_PREV_PATH, LOG_PATH };   // 舊的在前，時間順序
    for (const char* path : files) {
        if (!SPIFFS.exists(path)) continue;
        File f = SPIFFS.open(path, FILE_READ);
        if (!f) continue;
        out->printf("#=== FILE %s (%u B) ===\n", path, (unsigned)f.size());
        // ★★ [紅線] 節流係必需、唔係禮貌：main.cpp 把 USB CDC 設成 `setTxTimeoutMs(0)`（非阻塞、環滿即丟）⇒ 一次性灌 256 B 進已滿嘅 TX
        //   環，位元組直接喺裝置端消失（缺嘅係中段）。每塊寫完就 flush ＋讓出 2 ms ⇒ 速率壓到約 128 KB/s：640 KB 上限約 5 s，主機端逾時 180 s。
        while (f.available()) {
            uint8_t chunk[256];
            size_t n = f.read(chunk, sizeof(chunk));
            if (n == 0) break;
            out->write(chunk, n);
            out->flush();
            vTaskDelay(pdMS_TO_TICKS(2));
        }
        f.close();
        out->println();
    }
    out->printf("#FLIGHTLOG suppressed=%u\n", (unsigned)s_dumpSuppressed);
    out->println("#FLIGHTLOG END");
    out->flush();
}

void flightLogClear() {
    // ★ [紅線] 呢支同時係「空間耗盡後嘅復原指令」：清掉兩個日誌檔 ⇒ 即刻釋出空間 ⇒ 下次 openFresh() 就會成功；
    //   staging 屬「被清掉的內容」⇒ 一併作廢（呼叫端明確要求抹除）。
    // ⚠ 「清檔就騰到空間」只對**檔案本身佔用**有效，對 littlefs **孤兒頁**無效（元資料頁刪唔甩）⇒ 嗰種狀態下 `~C` 唔係解藥，得返 `~F`。
    s_stage_n = 0;
    s_pendingFlushBytes = 0;
    reclaimLogs();
    s_file = SPIFFS.open(LOG_PATH, FILE_WRITE);
    s_bytes = 0;
    s_lastFlushMs = millis();
    s_stage_since = millis();
    s_ready = (bool)s_file;
    if (!s_ready) s_nextRetryMs = millis() + RETRY_PERIOD;
}

bool flightLogFormatPartition(bool execute) {
    // [紅線] 輸出必須走**未鏡射**嘅底層 UART：本指令通常喺「寫唔到 log」嗰陣先用，改用鏡射 `Serial` 就因冇檔可寫而永遠睇唔到
    //   「format 之前嘅實況」—— 而嗰一行正正係用家決定值唔值得落刀嘅依據。
    FlightLogUnderlying& out = g_FlightLogSerial.raw();

    const uint32_t used_before = (uint32_t)SPIFFS.usedBytes();
    const uint32_t total       = (uint32_t)SPIFFS.totalBytes();
    uint32_t on_disk = 0;
    const char* paths[] = { LOG_PATH, LOG_PREV_PATH };
    for (const char* path : paths) {
        if (!SPIFFS.exists(path)) continue;
        File f = SPIFFS.open(path, FILE_READ);
        if (f) { on_disk += (uint32_t)f.size(); f.close(); }
    }
    out.printf("[FlightLog] ~F: SPIFFS %u/%u B used, log content only %u B\n",
               (unsigned)used_before, (unsigned)total, (unsigned)on_disk);
    // ⚠ used 遠大過 content ⇒ 分區俾 littlefs 孤兒頁食滿（`~C` 清檔收唔返）；呢個亦係唯一睇得出孤兒頁嘅方法（littlefs 冇暴露孤兒頁數）。
    if (!execute) {
        // `~F`（冇參數）＝只報告唔落刀：format() 抹走成個分區嘅日誌、不可逆 ⇒ 一定要用家明確送 `~F=GO` 先做。
        out.println("[FlightLog] ~F: 只做報告，無格式化（要落刀請送 ~F=GO）");
        return false;
    }

    s_stage_n = 0;
    s_pendingFlushBytes = 0;
    if (s_file) s_file.close();
    const bool ok = SPIFFS.format();
    s_bytes = 0;

    // ★ format() 之後 FS 仲 mount 住冇？唔好假設：本專案嘅 SDK 係預編譯 lib，睇唔到 `LittleFSFS::format()` 會唔會 remount
    //   ⇒ 用**量度**代替斷言：即場再開一次檔，成功與否同埋 used 有冇跌落嚟，一併印俾用家。
    const bool reopened = reopenForRecovery();
    s_ready = reopened;
    s_recovery_fails = 0;
    s_nextRetryMs = millis() + RETRY_PERIOD;
    out.printf("[FlightLog] ~F: format %s, write path %s, SPIFFS %u/%u B used\n",
               ok ? "OK" : "FAILED", reopened ? "alive" : "DEAD (等下次開機)",
               (unsigned)SPIFFS.usedBytes(), (unsigned)total);
    if (reopened) logBeginStatus();
    return ok && reopened;
}

// ---- FlightLogSerial::printf ----
// ★ [紅線] varargs 只能被消費一次（va_list 已被第一個 vsnprintf 走訪過）⇒ 只准**格式化一次**，再分別「寫 flash」與「把已組好嘅字串印到 uart」。
// ★ 型別係**模板參數**：成員函式定義喺 .cpp 時，模板類別成員必須寫成 `FlightLogSerialT<UnderlyingT>::printf`；
//   呢度用具名別名 FlightLogSerial（= FlightLogSerialT<FlightLogUnderlying>）嘅展開形式，同時保留模板寫法，令任何實例化都能連結。
template <typename UnderlyingT>
size_t FlightLogSerialT<UnderlyingT>::printf(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return 0;

    flightLogWrite(buf);
    // 匯出期間吞掉 USB 輸出（否則呢條即時行會插進 dump 嘅位元組流）；回傳格式化長度＝「假裝寫咗」，呼叫端長度判斷行為不變。
    if (flightLogDumping()) return (size_t)n;
    return m_u.print(buf);   // 不重複格式化，直接輸出已組好的字串
}

// 明確實例化 —— 讓上述定義真的被產出（否則連結期找不到 printf 符號）。
template class FlightLogSerialT<FlightLogUnderlying>;
