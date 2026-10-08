// ==============================================================================
// FlightLog — 實車調試的持久化日誌（實作）
// ==============================================================================
// 設計理由見 FlightLog.h 的檔首說明。此處只補充實作層面的取捨：
//
// · **為什麼用 RingBuffer 而不是直接寫檔**：SPIFFS 寫入會做 flash 抹除，
//   單次可達數十毫秒。若在 Serial.println 的呼叫點同步寫檔，等於在
//   taskReadSerial（Core 1, Pri 1）上插入數十毫秒延遲 —— 而該任務正在
//   與 CH9141 的 10 秒阻塞探測賽跑。故必須「呼叫端只入環，背景才落盤」。
//
// · **為什麼背景任務優先權是 1 且綁 Core 1**：與 taskReadSerial 同核同優先權，
//   由 FreeRTOS 時間切片輪替，不會搶佔。日誌可以延遲，車況解析不行。
//
// · **flush 節流（§47 改）**：累積 ≥4 KB 或最舊未落盤 ≥10 s 才 flush。
//   舊版「每批都 flush」等於每秒觸一次 flash —— 分頁寫入暫停 cache、
//   凍結雙核，造成 Core 0 每秒 ~1 s 渲染尖峰（fps 0.4）。代價：斷電
//   最壞損失約 10 秒日誌（關鍵事件仍可用 flightLogSync() 立即落盤）。
//
// · **littlefs write() 也要節流（§47 再改，實測證明才是主因）**：環排空
//   不再直接 write()，而是先進 4 KB RAM staging，湊滿 2 KB 或滿 4 s 才
//   寫一次。實測同一負載下「每 20 ms write 一次」= fps 2.3、
//   「完全不寫 flash」= fps 11.1 ⇒ 瓶頸是**呼叫頻率**而非流量。
//   細節與數據見 flightLogTask 上方註解。
//
// ==============================================================================
// ★★★ 容量預算（2026-09-22 §38 修）—— 這一段是這個檔案最重要的事
// ------------------------------------------------------------------------------
// 症狀：實機每次開機都印
//     [E][vfs_api.cpp:332] VFSFileImpl(): fopen(/spiffs/boot.log) failed
//     [FlightLog] WARNING: cannot open log file; flash logging disabled.
//   連續 8 次開機無一例外 ⇒ 持久化日誌完全失效。
//
// 取證（唯讀傾印裝置 SPIFFS 分區，esptool read_flash 0x690000 0x160000）：
//   partitions_ota.csv  spiffs = 0x690000, 0x160000 = 1,441,792 B（1408 KB）
//   由裝置實際佈局解出：block = 4096 B（★不是 64 KB）、16 頁/塊、
//                        每塊第 0 頁是物件查找表（256 B）、其餘 15 頁是資料頁。
//     ⇒ 352 塊 × 16 頁 = 5,632 頁；可用資料頁 = 352 × 15 = 5,280 頁
//     ⇒ **可用資料容量只有 5,280 × 256 = 1,351,680 B（1.29 MB）**
//       查找表本身就吃掉 352 × 256 = 90,112 B。
//
//   實測（同一份傾印）：
//     free    =    29 頁 =   7,424 B（0.55%）   ← 幾乎沒有可用頁
//     deleted =   900 頁 = 230,400 B（17.05%）
//     live    =  4,351 頁 = 1,113,856 B（82.41%）
//     /boot.log   邏輯大小 =   837,759 B
//     /boot.log.1 邏輯大小 = 1,048,891 B   ← 剛好超過舊的 1 MB 上限
//
// ⇒ 根因：**舊的 LOG_MAX_BYTES = 1 MB 與 1408 KB 分區在算術上不相容。**
//   輪替必須同時容納 boot.log + boot.log.1，最壞情況需要 2 MB；
//   而整個檔案系統只有 1.29 MB 的資料容量。單一檔案 1 MB 就已佔掉 76%，
//   SPIFFS 是日誌式檔案系統，寫入需要「先配置新頁、舊頁才標為 deleted」，
//   回收要靠 GC（CONFIG_SPIFFS_GC_MAX_RUNS=10）。空間不足時：
//     rename(boot.log → boot.log.1) 成功（只改索引，頁面全標 deleted）
//     → open("/boot.log", "a") 需要一個全新頁 → 沒有 → ENOSPC
//     → vfs_api.cpp:332 → s_ready = false → 該次開機日誌全失。
//   而這個狀態永遠不會自行改善（分區一直是滿的）⇒ **每次開機都失敗**。
//
// ★ 通則：**在 SPIFFS 上做「雙檔輪替」，兩個檔案的總上限必須 ≤ 可用容量的
//   約一半**，剩下的一半要留給日誌式寫入與 GC。320 KB × 2 = 640 KB（47%），
//   餘下 53%（約 711 KB）作為 GC 餘裕 —— 這是本檔選 320 KB 的理由。
//   以 135 B/s 的日誌速率計，320 KB ≈ 40 分鐘，足夠涵蓋一次實車行程。
//
// ★ 另外兩條由此衍生的硬規則（都已在此檔落實）：
//   ① **`FILE_APPEND`（"a"）在分區滿時不會建立檔案**，必須先確認檔案存在
//      （用 `FILE_WRITE` 建）再以 APPEND 開啟。原程式直接 open(APPEND) 是錯的。
//   ② **寫入失敗不可靜默**：`File::write()` 的回傳值必須檢查，否則
//      `s_bytes` 會繼續累加而實際位元組早已丟失。
// ==============================================================================

#include "FlightLog.h"

// ★ 替身的定義必須在 `#define Serial g_FlightLogSerial` 生效之前 ——
//   否則建構子的引數會拿到替身自己（遞迴）。
//   本檔**不**定義該巨集，故這裡的 `Serial` 仍是真正的 USB CDC（HWCDC）。
//   （巨集只在 main.cpp / TeslaSerial.cpp 等需要鏡射的檔案定義，
//     順序理由見 FlightLog.h 文末。）
FlightLogSerial g_FlightLogSerial(Serial);

#include <SPIFFS.h>
#include <stdarg.h>
#include <string.h>

namespace {

constexpr const char* LOG_PATH      = "/boot.log";
constexpr const char* LOG_PREV_PATH = "/boot.log.1";

// ★ 320 KB —— 理由見檔首「容量預算」。舊值 1 MB 讓輪替必然 ENOSPC。
constexpr size_t      LOG_MAX_BYTES = 320 * 1024;

constexpr size_t      RING_SIZE     = 16384;          // 環形緩衝（吸收開機／掃描期的輸出暴衝）
constexpr uint32_t    FLUSH_POLL_PERIOD = 50;        // 巡迴週期 (ms)，環空轉時用
constexpr uint32_t    STAGE_POLL_PERIOD = 20;        // 巡迴週期 (ms)，有資料時用
// ★ staging 的存在理由 = **降低 littlefs write() 的呼叫頻率**。
//   每次 write() 都可能觸發頁寫入／元資料 RMW，期間 SPI0 cache 暫停、
//   PSRAM（LVGL 的繪圖緩衝就在這裡）一起凍結 ⇒ Core 0 渲染被打斷。
//   A/B 實測（同一負載、同一工具）：
//     · 4 KB 一批（寫得較頻繁）   → 中位 fps 1.80（最差 0.0）
//     · 16 KB 一批（寫得較少）    → 中位 fps 8.25（最好 22.0）
//   ⇒ 頻率才是主因，宁可一批大、也不要頻繁。環同步放大到 16 KB，
//   讓「一次 12 KB 的大寫」期間呼叫端仍不會溢出丟日誌。
constexpr size_t      STAGE_SIZE    = 16384;         // RAM staging（內部 SRAM，不走 SPI0）
constexpr size_t      STAGE_MIN_BYTES = 12 * 1024;   // staging 達此量才 write()
constexpr uint32_t    STAGE_MAX_AGE_MS = 20000;      // staging 最舊位元組超過此齡即 write()
constexpr size_t      FLUSH_MIN_BYTES   = 16 * 1024; // 累積達此量才 flush 落盤
constexpr uint32_t    FLUSH_MAX_AGE_MS  = 30000;     // 再舊的未落盤位元組強制 flush
constexpr uint32_t    RETRY_PERIOD  = 10000;         // 無檔案時的恢復重試週期 (ms)

// ---- 環形緩衝 ----
// 刻意用單一生產者／單一消費者模型，不加鎖：
//   生產者 = 任何呼叫 flightLogWrite 的任務（多個）
//   消費者 = 背景任務（一個）
// 多生產者下用臨界區保護寫入索引即可（ESP32 的 portENTER_CRITICAL 極輕量）。
portMUX_TYPE  s_mux = portMUX_INITIALIZER_UNLOCKED;
char          s_ring[RING_SIZE];
volatile size_t s_head = 0;      // 寫入位置（生產者）
volatile size_t s_tail = 0;      // 讀出位置（消費者）
volatile uint32_t s_dropped = 0; // 環滿或落盤失敗時丟棄的位元組數

volatile bool     s_ready = false;
// ★ 匯出期間嘅「靜默旗標」：`flightLogDump` 由設到清其間，代理（proxy）唔好再往
//   USB 印即時輸出（否則即時行會喺 byte 層面插進匯出內容中間，標記碎晒 ⇒ 主機端
//   分唔清邊段係歷史日誌），鏡像環都同樣暫停（背景任務亦會睺住呢個旗標
//   自願讓路，唔好再碰 littlefs；繼續入環只會把 `s_dropped` 灌水，
//   令下次判讀誤以為「環永遠爆」）。
volatile bool     s_dumping = false;
volatile uint32_t s_dumpSuppressed = 0;   // 靜默期間被放棄嘅行數（隨 header 報出）
File              s_file;
uint32_t          s_bytes = 0;       // 目前檔案已寫入位元組數
TaskHandle_t      s_task = nullptr;
uint32_t          s_nextRetryMs = 0; // 下次允許嘗試恢復的時間點

// ---- RAM staging（§47）----
// ★ 只有背景任務會碰 littlefs 的寫路徑（見下方 requestFlushAndWait 註解）。
//   staging 與之相關計數因此都放在檔案層級，讓 sync/dump 與 fallback 共用。
char              s_staging[STAGE_SIZE];
size_t            s_stage_n     = 0;
uint32_t          s_stage_since = 0;
size_t            s_pendingFlushBytes = 0;   // 已 write()、尚未 flush() 落盤的位元組
uint32_t          s_lastFlushMs = 0;

// ---- §75w 事件計數（軸③要喺**冇 USB** 都睇到）----
//   `[FLLOG]` 只出 USB ⇒ 實車 log（SPIFFS 匯出）入面冇呢啲行，軸③（littlefs 寫入
//   ↔ 幀距尖峰）喺唯一真正有問題嘅場景下失明。故這裡把同一組數字攞個**窗口計數**
//   （取走即清零），由 main.cpp 嘅 `[UI]` 行帶出 —— `[UI]` 行有鏡射入 flash，
//   匯出就攞得到。計數本身唔印嘢、唔碰 flash，成本四次 32-bit 加數。
volatile uint32_t s_evt_wr = 0;         // write() 次數
volatile uint32_t s_evt_fs = 0;         // flush() 次數
volatile uint32_t s_evt_busy_ms = 0;    // 窗口內「cache 暫停」總時數
volatile uint32_t s_evt_max_ms = 0;     // 窗口內單次最長

// ---- 同步請求（單向 handshake，避免兩路徑同時寫 littlefs）----
//   呼叫端（flightLogSync / flightLogDump）只遞增 s_flushReq 並等背景任務把
//   s_flushDone 追上來；真正的 write()/flush() 一律由背景任務執行。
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

// ---- 內部：確保 LOG_PATH 存在 ----
// ★ 這一支是修復的核心。`SPIFFS.open(path, FILE_APPEND)` 底層是
//   fopen(path, "a") ⇒ O_WRONLY|O_CREAT|O_APPEND，看起來會建檔，
//   但 Arduino 的 VFSFileImpl 在「stat 失敗 + 建立失敗」時只印
//   `fopen(...) failed` 就放棄（vfs_api.cpp:332）。分區滿時就是這條路。
//   先以 FILE_WRITE（"w"）明確建立，能把「建檔」與「追加」兩件事分開，
//   失敗點也就可分辨。
bool ensureLogFile() {
    if (SPIFFS.exists(LOG_PATH)) return true;
    File f = SPIFFS.open(LOG_PATH, FILE_WRITE);
    if (!f) return false;
    f.close();
    return true;
}

// ---- 內部：輪替 boot.log → boot.log.1 ----
// 先刪 .1（否則 rename 會因目標存在而失敗），再改名。
// 改名失敗時退而求其次直接刪掉舊檔 —— 日誌不是珍貴資料，開機必須繼續。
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

// ---- 內部：開新檔（必要時先把現有檔輪替為 .1） ----
// ★ 失敗時會先嘗試回收空間再試一次；仍失敗就回 false 並讓背景任務
//   以 RETRY_PERIOD 週期自行恢復（見 flightLogTask）。
bool openFresh();

// ---- 內部：恢復用「不輪替」開啟 ----
// ★ 為什麼恢復不能借用了 openFresh()（實測逼出來嘅改法）：
//   openFresh() 的第一步就是 rotateLog()，而 rotateLog() 先刪掉 /boot.log.1
//   再把 /boot.log 改名。如果本次開機根本未有寫入（檔案 0 B），後果係：
//     · 上一程留低嘅 /boot.log.1 **被無條件刪走**（證據消失），
//     · /boot.log.1 變成一個 0 B 空檔，
//     · 每 RETRY_PERIOD（10 s）重試一次 ⇒ 每 10 s 做一輪 littlefs
//       remove+rename+create 元資料提交。
//   枱架 2026-09-25 三次「重開機 → 70 s → 匯出」實測：`SPIFFS used=708,322`
//   而日誌檔只有 0 B／13 KB ⇒ 分區被元資料震盪食到近乎無頁可分配 ⇒
//   更頻繁 ENOSPC ⇒ 更多輪替 —— 惡性循環。所以恢復只應該「攞返一個可寫
//   嘅 handle」，把舊證據留在原處。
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
// ★ 為什麼「不輪替」的恢復一定要有一個升級台階（2026-09-25 枱架實測）：
//   分區被孤兒頁食到 `used=799,435/1,318,001`（實際日誌只有 90 KB）時，
//   其中一次開機整個 boot 都 `bytes=0 / dropped=21,398` —— 檔案存在但
//   `open()` 一直失敗。呢種情況下 reopenForRecovery() 自己永遠走唔出，
//   而舊寫法之所以「睇落得」係靠 openFresh() 嗰下 **FILE_WRITE 截斷**
//   （間接把條路硬開返，但順手銷毀上一程日誌）。
//   ⇒ 台階：連續 3 次先轉做「輪替後再試」（保留 .1），再 3 次先轉做
//     「清掉兩個日誌檔」（最後手段）。每一級都有自己一行 USB 輸出，
//     事後由 log 本身講出用咗邊一級。
uint32_t s_recovery_fails = 0;

// ---- 開機狀態：先記低，等日誌通道真的可用時補寫落 flash ----
// ★ 困難點：`flightLogBegin()` 用嘅 `[FlightLog] …` 系用**真正嘅 HWCDC** 印
//   （本檔唔鏡射，鏡射反而會造成自我污染），而開機首 1 秒 USB 尚未列舉完成
//   ⇒ 實測成行被截到淨返 `[FlightLog] SPI`。更要命的是「開唔到檔」嗰次
//   根本無 flash 日誌可寫 —— 即係最需要同行證據嗰陣，兩個通道同時失效。
//   所以把開機取得嘅實況（used/total/失敗原因）存喺度，恢復成功嗰一刻
//   先補落 log：咁 `~L` 匯出就一定會見到「嗰陣點解開唔到檔」。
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

// staging 寫入失敗時會回頭呼叫 openFresh ⇒ 用旗標擋住重入
// （否則「輪替前先把 staging 寫進舊檔」與「寫失敗就輪替」會無限互相呼叫）。
bool s_inOpenFresh = false;

// ---- 內部：把 staging 一次寫進 littlefs ----
// ★ 這裡是 §47 流暢度問題的正主：littlefs 的 write() 每呼叫一次，
//   就可能觸發一頁 flash 程式寫入（期間 SPI0 cache 暫停、雙核凍結）。
//   所以非 force 時要湊滿 STAGE_MIN_BYTES、或 staging 裡最舊位元組
//   已等超過 STAGE_MAX_AGE_MS，才真的呼叫一次 write()。
size_t stagingFlush(bool force) {
    if (s_stage_n == 0 || !s_file) return 0;
    if (!force && s_stage_n < STAGE_MIN_BYTES &&
        (uint32_t)(millis() - s_stage_since) < STAGE_MAX_AGE_MS) return 0;

    size_t n = s_stage_n;
    // ★ §75v 儀表（需求② 歸因）：呢一次 write() 期間 SPI0 cache 暫停＝**雙核凍結**，
    //   佢係「偶發半秒」嘅頭號候選，但此前喺 log 面前**完全隱形** ⇒ 判詞只能靠
    //   「換 nolog 版有冇變快」呢種 eyeball 對照，而 40 s 窗構造上得返 ~2 次事件
    //   （門檻：STAGE_MIN_BYTES 12 KB／齡 20 s）。而家把「每次事件＋耗時」直接印出嚟，
    //   歸因就變成「尖峰有冇同事件對齊、密度夾唔夾」呢種可判嘅嘢。
    //   ⚠ 本檔冇 `#define Serial g_FlightLogSerial` ⇒ 呢行只出 USB、**唔會入 flash**
    //     （唔係自己加多一次 cache 停擺）；亦唔准改做 flightLogPrintf（那就係自我污染）。
    const uint32_t t_wr = micros();
    size_t w = s_file.write((const uint8_t*)s_staging, n);
    const uint32_t d_wr_ms = (uint32_t)(micros() - t_wr) / 1000u;
    // §75w：照樣計數（`s_dumping` 期間都計 —— cache 凍結係真發生咗，
    //   被靜默嘅只係 USB 嗰一行，唔係事件本身）。
    s_evt_wr++;
    s_evt_busy_ms += d_wr_ms;
    if (d_wr_ms > s_evt_max_ms) s_evt_max_ms = d_wr_ms;
    s_stage_n = 0;
    s_stage_since = millis();

    if (w == n) {
        s_bytes += (uint32_t)n;
        s_pendingFlushBytes += n;
    } else {
        // ★ 必須檢查回傳值：分區滿時 write() 會短寫或回 0，
        //   若不檢查，s_bytes 會照樣累加而資料早已丟失（舊版的缺陷）。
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

// ---- 內部：真正落盤（flush() 是唯一真正觸 flash 的時刻）----
void fileFlushNow() {
    // ★ §75v：flush() 先係真正觸 flash 嘅時刻（含偶發 sector erase），同 write() 一樣
    //   會關 cache。呢度照樣只印 USB，令「事件密度＋耗時」變成可判嘅數。
    const uint32_t t_fs = micros();
    if (s_file) s_file.flush();
    const uint32_t d_fs_ms = (uint32_t)(micros() - t_fs) / 1000u;
    s_evt_fs++;                        // §75w：flush 先係真正觸 flash（含偶發 sector erase）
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

// ---- 背景任務：把環裡的資料批次寫進 flash ----
// ★★ 2026-09-23（§47 A/B 實測）為什麼要再加一層 RAM staging ★★
//   實測數據（同一注入負載、同一工具、hw_fps_load）：
//     · 每 ~20ms 呼叫一次 s_file.write()（512 B 環排空節奏）→ fps 2.3
//     · 完全繞過 flash 寫入                                → fps 11.1
//   差異不在「寫了多少位元組」，而在「呼叫 littlefs 的頻率」：
//   每次 write() 都可能觸發 littlefs 的快程回寫／元資料 RMW，
//   而**任何 flash 操作期間 SPI0 cache 暫停 → 雙核凍結**，
//   Core 0 的 lv_timer_handler 因此從 5–7 ms 劣化成 50–250 ms。
//   解法：環 → RAM staging（STAGE_SIZE 16 KB），湊滿 STAGE_MIN_BYTES 或最舊位元組
//   ≥ STAGE_MAX_AGE_MS 才**一次** write()；flush 門檻再放寬到
//   ≥ FLUSH_MIN_BYTES / ≥ FLUSH_MAX_AGE_MS。
//   斷電最壞損失：~FLUSH_MAX_AGE_MS（目前 30 s）日誌（取證上可接受，換回渲染流暢度）。
//
// ★ littlefs 的寫路徑**只由本任務執行**（單寫者）。需要立即落盤的人
//   （flightLogSync / flightLogDump）用 s_flushReq 計數器向本任務提出
//   請求並輪詢等待，不自己動 s_file，避免兩條路徑交錯寫同一個 File。
void flightLogTask(void*) {
    static char buf[512];
    s_stage_since = millis();
    s_lastFlushMs = millis();

    for (;;) {
        // ★ 匯出期間「自願讓路」（取代 vTaskSuspend）—— 這是實測逼出來的改法：
        //   dump 會讀 SPIFFS，而本任務可能正**拿著 littlefs 的 FS mutex** 在
        //   write()/flush() 中途。用 vTaskSuspend 把它凍結在鎖的持有區內，
        //   dump 的下一次 SPIFFS 呼叫就永遠等不到鎖 —— 實測徵狀是匯出印到
        //   `#FLIGHTLOG bytes=…` 之後永久靜止（不是截斷，是死鎖）。
        //   自願讓路沒有這個窗口：本任務只在完全離開檔案系統的空檔檢查旗標。
        //   （期間 flightLogWrite 也已暫停入環，所以沒有資料要排。）
        if (s_dumping) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }

        // ★ 若目前沒有可用檔案（開機時空間不足），週期性嘗試恢復。
        //   沒有這段，一次 ENOSPC 就會讓日誌永久失效直到下次重開機。
        //   ★ 用 reopenForRecovery() 而**唔係** openFresh()：見該函式註解
        //     （輪替會刪走上一程嘅 .1，而且每 10 s 製造一次無意義嘅元資料震盪）。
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

        // 環 → staging：一次把整環排空（最多 RING_SIZE），
        // 讓 write() 的次數只取決於 staging 的水位，不取決於巡迴次數。
        // ★ 但 `!s_file` 時**完全唔好排空**（2026-09-25 枱架實測：某次開機
        //   `bytes=0 / dropped=20,937`，即全場日誌一字未落盤）。舊寫法照樣把環
        //   倒進 staging，而 stagingFlush() 在 `!s_file` 時直接回 0 ⇒ staging
        //   永遠排唔空 ⇒ 後備環一滿就在下面把整批 `s_dropped += n` 即棄。
        //   留喺環裡反而係最優選擇：環滿嘅策略係「丟新留舊」（見 ringPut），
        //   所以保住嘅係**最早**嘅開機證據 —— 嗰啲先係真正要睇嘅嘢
        //   （點解無空間、掛載結果、邊一步開始失敗）。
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
                // 走到這裡代表檔案喺，但 force write 之後仍然放不下
                // （短寫／剛失效）⇒ 只能棄，絕不溢出緩衝。
                s_dropped += (uint32_t)n;
            }
            // ★ 送件策略維持「水位 12 KB / 齢 20 s」（stagingFlush 內部把關）。
            //   這裡刻意**不**再加一層外層門檻——實測證明兩者等價，且門檻在
            //   stagingFlush 內部只有一處，較不會出現兩套數字互相矛盾。
            stagingFlush(false);
        }

        // 有同步請求（flightLogSync / ~L 匯出）⇒ 立即把 staging 寫進
        // littlefs 並 flush 落盤，然後才回報「done」。
        // ★ 環空轉時**不能**順手 force write：注入負載下環大部分時刻是空的，
        //   空轉即 force 等於每 50 ms 觸一次 littlefs write()，staging 白做
        //   （實測：這樣仍卡在 2.35 fps，與未分批時同一個數字）。
        //   送件只認水位（12 KB / 20 s）與明確請求。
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

// ------------------------------------------------------------------------------
// 公開介面
// ------------------------------------------------------------------------------

namespace {

// ---- 內部：向背景任務要一次「立即落盤」，並等它做完 ----
// ★ 不在呼叫端直接寫 littlefs：背景任務與 AT 處理任務同核同優先權，
//   交錯執行時兩個寫者會把同一個 File 的寫入次序搞亂。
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

    // ---- 2. 診斷：先把檔案系統實況印出來 ----
    // ★ 這幾行是為了讓「分區滿」這種失效下次能一眼看出，而不是只看到
    //   一句 `fopen failed` 卻無從判斷（§38 花了整整一輪取證才定位）。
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

    // 時戳：[T+ss.mmm]  用開機相對時間（裝置沒有 wall clock，且「開機後多久」
    // 對定位問題比絕對時間更有用 —— 同 §23 螢幕面板的取捨）。
    char stamp[24];
    uint32_t ms = millis();
    snprintf(stamp, sizeof(stamp), "[T+%u.%03u] ",
             (unsigned)(ms / 1000), (unsigned)(ms % 1000));
    const size_t stamp_len = strlen(stamp);

    // ★★ 整筆原子性：環不夠位就**整列丟棄**，絕不寫半截 ★★
    //   舊寫法逐位元組 ringPut()，環一滿就把「時戳／內文」的中間切掉，
    //   留下 `[T+43.4 ` 這種殘行再接下一條 —— 事後取證時根本分不清那是
    //   「沒發生」還是「被丟掉」（實測本輪 62,758 B 被丟 ⇒ 到處都是呢類殘行）。
    //   寧缺勿誤同樣適用於日誌：**缺整行**比**半行**有價值得多。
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

    // 保險：背景任務還沒起來（或卡住）時，由呼叫端自己走一次。
    //   走到這裡代表 s_task==nullptr，不可能有第二個寫者 ⇒ 不會競爭。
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

// §75w：取走並清零「這一段窗口」的 littlefs 事件計數，供 `[UI]` 行的 `fev=` 欄使用。
// 呼叫端 = TaskDisplay（Core 0）每 2 秒一次，屬**讀取路徑**，不在渲染臨界區內。
// ⚠ 只准喺 `[UI]` 嗰種週期性視窗用：佢係「取走即清零」，兩處呼叫會互相吞數。
// ⚠ 計數端（Core 1）嘅 `max` 係非原子 read-modify-write，與這裡的讀清交錯時
//   最壞情況係「一次事件嘅耗時滑落下一個窗口」。對「事件有幾密／有冇同尖峰對齊」
//   呢種判讀無影響，故唔值得為佢加多把鎖。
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
    // ★ §47：先把 staging 與「已 write 未 flush」的尾貨推到 flash 才讀檔，
    //   否則匯出會少掉最後一段（最壞一個 STAGE_MAX_AGE／FLUSH_MAX_AGE 窗口）。
    // ★ 400 ms 實測**唔夠**（2026-09-25 枱架：`bytes=16,510` 但檔案只有
    //   `625 B` ⇒ 背景任務未及處理請求，匯出讀到嘅係舊檔案）。主機端喺呢段
    //   本來就等 180 s，所以俾滿 2 s；更重要的是**把結果如實寫落 header**
    //   （`flushed=0` ⇒ 下面 `#=== FILE (n B)` 只係已落盤嘅部分，
    //   唔准解讀成「成程日誌都喺度」）。寧缺勿誤對統計行同樣適用。
    const bool flushed = requestFlushAndWait(2000);

    // ★★★ 匯出期間的「靜默旗標」—— 一定要在印 BEGIN 之前立起 ★★★
    //   困難點：本函式的 `out` 是**未鏡射**的底層 UART（呼叫端傳 raw() 進來），
    //   但與此同時，其他任務（渲染、BLE、TeslaSerial）照常在用 `Serial`，
    //   而 `Serial` 已被巨集換成替身 ⇒ 替身最終也是寫**同一條 HWCDC**。
    //   於是即時日誌會以位元組為單位插進匯出內容中間 —— 實測 987 行導出
    //   **沒有一行帶 [T+…] 時戳**（＝讀到的唔係檔案內容而係混雜嘅即時行），
    //   且 `#FLIGHTLOG BEGIN` 的「#」會被插隊字元吃掉。
    //   故：靜默期間 ① flightLogWrite() 不再進環（不污染檔案），
    //             ② 替身的 USB 輸出全部吞掉（不污染匯出）。
    //   用 RAII 保證任何 return 路徑都會解除靜默 —— 忘記解除＝裝置永久啞巴。
    s_dumping = true;
    s_dumpSuppressed = 0;
    struct DumpGuard { ~DumpGuard() { s_dumping = false; } } dump_guard;

    // ★ 不再 vTaskSuspend 寫者任務 —— 見 flightLogTask 頂部說明：把它凍結在
    //   littlefs 呼叫中途會讓本函式的 SPIFFS 呼叫死鎖。改成 s_dumping 讓它
    //   自願讓路（期間也沒有新資料要排，因為 flightLogWrite 已暫停入環）。

    // 先印統計，讓主機端知道完整性
    // ★ BEGIN 必須由本函式印（在 s_dumping 保護之下），不能交給呼叫端：
    //   立旗標之前印出的標記仍可能被插隊字元吃掉「#」。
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
        // ★★ 節流是**必需**的，不是禮貌 ★★
        //   main.cpp 把 USB CDC 設成 `setTxTimeoutMs(0)`（非阻塞、環滿即丟），
        //   這是渲染路徑的核心防禦，但對匯出是反效果：一次性灌 256 B 進
        //   已滿的 TX 環 ⇒ 位元組直接在裝置端消失（實測 5,299 B 的檔案只收到
        //   ~1.4 KB，且缺的是**中段**）。故每塊寫完就 flush 並讓出 2 ms，
        //   把速率壓到約 128 KB/s —— 640 KB 上限也只要 ~5 s，主機端逾時 180 s。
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
    // ★ 這一支同時是「空間耗盡後的復原指令」：
    //   清掉兩個日誌檔 ⇒ 立刻釋出空間 ⇒ 下次 openFresh() 就會成功。
    //   staging 屬於「被清掉的內容」⇒ 一併作廢（呼叫端明確要求抹除）。
    //
    // ⚠ 但「清檔就能騰出空間」只對**檔案本身佔用**有效，對 littlefs 的
    //   **孤兒頁**無效：枱架 2026-09-25 實測 `used=835,579 B` 而兩個日誌檔
    //   加起來 ≤40 KB，`reclaimLogs()` 一次只把 used 由 835,579 降到 801,192
    //   （≈34 KB）⇒ 剩低嘅 ~800 KB 係刪唔甩嘅元資料頁。呢種狀態下 `~C`
    //   **唔係**解藥，得返 `~F`（見 flightLogFormatPartition）。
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
    // 輸出走**未鏡射**嘅底層 UART：本指令通常喺「寫唔到 log」嗰陣先用，
    // 若改用鏡射嘅 `Serial`，前兩行（尤其「format 之前嘅實況」）會因為
    // 無檔可寫而永遠睇唔到 —— 而嗰一行正正係用家決定「值唔值得落刀」嘅依據。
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
    // ⚠ used 遠大過 content ⇒ 分區俾 littlefs 孤兒頁食滿，`~C` 清檔收唔返。
    //   呢個係**唯一**睇得出孤兒頁嘅方法（littlefs 冇暴露孤兒頁數）。
    if (!execute) {
        // `~F`（冇參數）= 只報告、不落刀。format() 會抹走成個分區嘅日誌，
        // 而抹完係唔可逆嘅 ⇒ 一定要用家明確送 `~F=GO` 先做。
        out.println("[FlightLog] ~F: 只做報告，無格式化（要落刀請送 ~F=GO）");
        return false;
    }

    s_stage_n = 0;
    s_pendingFlushBytes = 0;
    if (s_file) s_file.close();
    const bool ok = SPIFFS.format();
    s_bytes = 0;

    // ★ format() 之後個 FS 仲 mount 住冇？呢度唔好假設 —— arduino-esp32 嘅
    //   `LittleFSFS::format()` 直接call `esp_littlefs_format()`，本專案用嘅
    //   SDK 係預編譯 lib，睇唔到佢會唔會 remount。所以用**量度**代替斷言：
    //   即場再開一次檔，成功與否同埋 used 有冇跌落嚟，一併印俾用家。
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

// ------------------------------------------------------------------------------
// FlightLogSerial::printf
// ------------------------------------------------------------------------------
// ★ varargs 只能被消費一次 —— 不能「先 vsnprintf 給 flash，再原樣轉發給 uart」，
//   因為 va_list 已經被第一個 vsnprintf 走訪過。正確做法是**只格式化一次**，
//   再分別「寫 flash」與「把已組好的字串印到 uart」。
//
// ★ 型別是**模板參數**：成員函式定義在 .cpp 時，模板類別的成員必須寫成
//   `FlightLogSerialT<UnderlyingT>::printf`。這裡直接用具名別名
//   FlightLogSerial（= FlightLogSerialT<FlightLogUnderlying>）的展開形式，
//   同時保留模板寫法，讓任何實例化都能連結到。
template <typename UnderlyingT>
size_t FlightLogSerialT<UnderlyingT>::printf(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return 0;

    flightLogWrite(buf);
    // 匯出期間要吞掉 USB 輸出，否則這條即時行會插進 dump 的位元組流中；
    // 回傳格式化長度（「假裝寫咗」），讓呼叫端的長度判斷行為不變。
    if (flightLogDumping()) return (size_t)n;
    return m_u.print(buf);   // 不重複格式化，直接輸出已組好的字串
}

// 明確實例化 —— 讓上述定義真的被產出（否則連結期找不到 printf 符號）。
template class FlightLogSerialT<FlightLogUnderlying>;
