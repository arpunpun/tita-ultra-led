#pragma once
// ==============================================================================
// FlightLog — 實車調試的持久化日誌（無需接線）
// ==============================================================================
//
// 為什麼需要
// ----------
// 實車測試時裝置裝在車上、USB 不一定接得到。原本所有診斷（`[BLEDBG]` 狀態機、
// `[Tesla]` 車況、AT 指令往返）都只走 `Serial`（USB CDC）——
// **拔掉線就等於沒有證據**。使用者回報「車上出錯但不知發生什麼」正是此故。
//
// 但這台裝置**沒有 SD 卡槽**，所以改用板載 flash：
// 分區表裡有一塊 **1408 KB 的 `spiffs` 完全閒置**（8 MB flash 已用到 7.94 MB，
// 只剩這塊可用）。日誌寫進這裡，事後接上 USB 用一條指令匯出。
//
// 設計
// ----
// 1. **零侵入。** 專案有 100+ 處 `Serial.*` 呼叫散在多個檔案。與其逐處改寫，
//    本模組提供 `FlightLogSerial` —— 一個行為等價、但會「同時寫 flash」的替身。
//    切換方式是在各 .cpp 的**所有 include 之後**加一行
//    `#define Serial g_FlightLogSerial`（見文末的順序說明），
//    **呼叫點一行都不用改**。
//
// 2. **絕對不能拖慢主迴圈。** 寫 flash 是**非同步**的：呼叫端只把格式化好的
//    文字推進 RingBuffer 就返回（微秒級）。真正的 flash 寫入由低優先權背景任務
//    批次處理。這點是硬需求 —— TeslaSerial::update() 在 Core 1 上跑，
//    而 connectTransmitter() 已是阻塞式（最壞 10s），不能再加負擔。
//
// 3. **斷電安全（§47 取捨）**：背景任務先把批次資料放進 **16 KB RAM staging**，
//    湊滿 12 KB 或 staging 最舊位元組已等超過 20 s 才對 littlefs 呼叫一次
//    write()，之後再依「累積 ≥16 KB 或最舊未落盤 ≥30 s」才 flush 真正觸 flash
//    （門檻的**唯一權威來源是 FlightLog.cpp 的 constexpr**，改那里要同步這裡）。
//    —— 任何 flash 操作期間 cache 暫停會凍結雙核，實證：每 20 ms
//    write() 一次 = fps 2.3，繞過 flash = fps 11.1。
//    突然斷電最多損失最後 ~30 秒；關鍵事件可顯式 flightLogSync() 立即落盤。
//    ★ §75v：每次 write()/flush() 會朝 **USB** 印一行 `[FLLOG] …t=… ms`
//    （事件計數＋耗時），供 `tests/hw_fps_load.py --analyse` 嘅軸③同幀距尖峰對帳。
//    呢行唔經鏡射 ⇒ 唔會入 flash、唔使自己製造停擺；匯出期間（s_dumping）唔印。
//    ★ §75w：因為上面嗰行只出 USB，**實車（冇線）就傾唔到軸③** ⇒ 同一組數字另外
//    攞個窗口計數，由 `flightLogFlashEventsWindow()` 交俾 `[UI]` 行的 `fev=` 欄帶出
//    （`[UI]` 行有鏡射入 flash，事後匯出睇得到）。
//
// 4. **滿了會自動輪替。** 寫到 `LOG_MAX_BYTES` 時改名為 `boot.log.1` 並開新檔，
//    保留**上一輪開機**的日誌 —— 因為「出問題的那次」往往是上一輪。
//
// 用法（main.cpp）
// ----------------
//   flightLogBegin();              // setup() 內，NVS 初始化之後
//   // 之後所有 Serial 輸出都會鏡射到 flash —— 靠的是檔尾說明的巨集切換
//   flightLogDump(stream);         // 事後匯出（由 fetch 腳本觸發）
//   // ⚠ 匯出務必傳**未鏡射**的 stream（用 g_FlightLogSerial.raw()），
//   //   否則會把匯出內容又寫回日誌自己 —— 見 raw() 的說明。
//
// 事後取證：python tools/fetch_flightlog.py --port COM3
// ==============================================================================

#include <Arduino.h>
#include <string.h>   // strlen()：替身喺匯出期間要回傳「假裝寫咗」嘅長度

/** 掛載 SPIFFS、開檔、啟動背景寫入任務。失敗時僅印警告，不影響開機。 */
void flightLogBegin();

/** 寫入一行（自動補 `[T+ss.mmm]` 時戳與換行）。執行緒安全，永不阻塞。 */
void flightLogWrite(const char* text);

/** 同 flightLogWrite，但接受 printf 格式。 */
void flightLogPrintf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

/** 立即把環與 staging 落盤（向背景任務發請求並等待，最壞 ~400 ms）。
 *  僅供關鍵事件／取證匯出使用，**不可**出現在渲染路徑上。 */
void flightLogSync();

bool     flightLogReady();
uint32_t flightLogBytes();
uint32_t flightLogDropped();   /**< 因環滿而丟棄的位元組數 */

/** §75w：取走並清零「自上次呼叫以來」的 littlefs write()/flush() 事件計數。
 *  存在理由：`[FLLOG]` 那幾行只出 USB（本檔不鏡射 Serial），實車冇接線 ⇒ 軸③
 *  「flash 寫入 ↔ 幀距尖峰」喺唯一有問題嘅場景下完全失明。呢個計數由
 *  main.cpp 的 `[UI]` 行以 `fev=<wr>/<fs>/<busy_ms>/<max_ms>` 帶出，而 `[UI]`
 *  行有鏡射入 flash ⇒ 事後 `tools/fetch_flightlog.py` 匯出就攞得到。
 *  ⚠ 取走即清零 ⇒ 只准有一個週期性呼叫點（目前 = `[UI]` 的 2 秒節拍）。
 *  ⚠ 日誌關掉時（`FLIGHTLOG_ENABLE=0`，例如 `-renderdiag-nolog` 對照組）
 *    永遠回 0/0/0/0 —— 呢個正好係「呢支映像真係冇寫 flash」嘅獨立佐證。 */
void flightLogFlashEventsWindow(uint32_t* wr, uint32_t* fs,
                                uint32_t* busy_ms, uint32_t* max_ms);

/** 是否正在匯出日誌（`flightLogDump` 執行期間為 true）。
 *  Serial 替身用嚟喺匯出期間靜默 —— 否則其他任務嘅 `Serial.println` 會同
 *  匯出內容**在 byte 層面交錯**，把 `#FLIGHTLOG BEGIN`／`#=== FILE …` 標記
 *  拆碎，主機端就永遠分唔鐘邊段係歷史日誌（2026-09-25 枱架實測：匯出 987 行、
 *  零個 `[T+…]` 時戳行 ⇒ 全部係即時輸出，真正的 boot.log 冇被辨識）。 */
bool flightLogDumping();

/** 把整份日誌（含輪替檔）輸出到指定 Stream，供 fetch 腳本抓取。
 *  ★ 標記行（`#FLIGHTLOG BEGIN`／`END`）由本函數自己印，呼叫端不要再印 ——
 *    只有喺 `s_dumping` 保護之下先可以保證標記完整。 */
void flightLogDump(Stream* out);

/** 清空所有日誌檔。 */
void flightLogClear();

/** 格式化整個 SPIFFS 分區（**只由 `~F` 指令觸發**，程式路徑不會自動呼叫）。
 *  用途：littlefs 被孤兒頁食滿時（實測 `used≈800 KB` 而日誌只有幾 KB），
 *  `remove()` 收唔返嗰啲頁 ⇒ 得返 format 先清到。日誌係呢個分區入面
 *  唯一嘅嘢，所以後果只係「無舊 log」，但**代價係毀滅性**，故一律
 *  留俾用家喺枱架一手決定，唔放喺自動恢復台階入面。
 *  @param execute  false = 只報告（used／實體日誌位元組），不落刀；
 *                  true  = 真的 `SPIFFS.format()`，即 `~F=GO`。
 *  回傳值：true = format 成功**且**日誌寫入路徑重新可用。 */
bool flightLogFormatPartition(bool execute);

// ==============================================================================
// Serial 替身
// ==============================================================================
// 只實作本專案實際用到的 API（println / printf / print / begin / read /
// available / setTxTimeoutMs）。刻意**不做**完整的 Print 介面 ——
// 有缺就在編譯期發現，好過執行期靜默不輸出。
//
// ★ 為什麼要傳入底層 UART 參考、而不是在類別內寫 `Serial`：
//   本模組的使用方式是把 `g_FlightLogSerial` 當成 `Serial` 來用。
//   若類別內部寫 `Serial`（或 `decltype(Serial)`），一旦外部把 `Serial`
//   巨集化成替身本身，就會遞迴。故底層 UART 一律由建構子明確注入。
//
// ★★ 為什麼底層型別是**模板參數**而不是寫死 HardwareSerial ★★
//   本板 `Serial` 的真實型別是 **HWCDC**（原生 USB-CDC），不是 HardwareSerial ——
//   由 platformio.ini 的 `-DARDUINO_USB_CDC_ON_BOOT=1 -DARDUINO_USB_MODE=1` 決定。
//   寫死 HardwareSerial& 會編譯失敗：
//       no known conversion for argument 1 from 'HWCDC' to 'HardwareSerial&'
//   更關鍵的是 `setTxTimeoutMs()` 只存在於 HWCDC（HardwareSerial 沒有），
//   所以「該不該有這個方法」本身取決於底層型別 —— 範本化才能兩者都對。
//   模板只在**標頭**展開，實例化點在 FlightLog.cpp，不增加任何執行期成本。
template <typename UnderlyingT>
class FlightLogSerialT : public Stream {
public:
    explicit FlightLogSerialT(UnderlyingT& real) : m_u(real) {}

    void begin(unsigned long baud) { m_u.begin(baud); }
    void setTxTimeoutMs(uint32_t ms) { m_u.setTxTimeoutMs(ms); }

    // ★ 匯出期間全部輸出口都要靜默（見 `flightLogDumping()` 說明）。
    //   回傳「假裝寫咗」嘅長度，避免呼叫端因為 print 回傳值而重試／報錯。
    bool quiet() const { return flightLogDumping(); }

    size_t println()                { flightLogWrite("");  if (quiet()) return 2; return m_u.println(); }
    size_t println(const char* s)   { if (s) flightLogWrite(s); if (quiet()) return s ? strlen(s) + 2 : 2; return m_u.println(s); }

    // ★ §47：只寫 USB、**不進 flash 鏡像**的高頻診斷出口。
    //   背景：實車行車時 [Tesla] 行以 20-25Hz 刷新，130 B/行 ⇒ ~3 KB/s，
    //   SPIFFS 寫入與 PSRAM cache 互搶（同一顆 SPI0），量測把 fps 由 17 拖到 2.4。
    //   故高頻行改用本出口走 USB，呼叫端自行決定「有變化或 ≥500ms」才另外
    //   flightLogWrite() 進日誌 —— 證據密度几乎不減，flash 流量降 10 倍以上。
    size_t printlnUSB(const char* s) { if (quiet()) return s ? strlen(s) + 2 : 2; return m_u.println(s); }
    size_t println(const String& s) { return println(s.c_str()); }
    size_t println(char c)          { char b[2] = {c, 0}; flightLogWrite(b); if (quiet()) return 3; return m_u.println(c); }
    size_t println(int v)           { return println(String(v)); }
    size_t println(unsigned v)      { return println(String(v)); }
    size_t println(long v)          { return println(String(v)); }
    size_t println(unsigned long v) { return println(String(v)); }
    size_t println(double v)        { return println(String(v)); }
    size_t println(float v)         { return println(String(v)); }

    size_t print(const char* s)     { if (s) flightLogWrite(s); if (quiet()) return s ? strlen(s) : 0; return m_u.print(s); }
    size_t print(const String& s)   { return print(s.c_str()); }
    size_t print(char c)            { char b[2] = {c, 0}; flightLogWrite(b); if (quiet()) return 1; return m_u.print(c); }
    size_t print(int v)             { return print(String(v)); }
    size_t print(unsigned v)        { return print(String(v)); }
    size_t print(unsigned long v)   { return print(String(v)); }

    // ★ 注意：真正的 printf 實作在 .cpp，且**必須**對應到實例化後的型別。
    //   因此這裡只宣告，定義端用 FlightLogSerialT<UnderlyingT>::printf。
    size_t printf(const char* fmt, ...) __attribute__((format(printf, 2, 3)));

    // Stream 介面（注入路徑會用到）
    int    available() override { return m_u.available(); }
    int    read() override      { return m_u.read(); }
    int    peek() override      { return m_u.peek(); }
    size_t write(uint8_t b) override { if (quiet()) return 1; return m_u.write(b); }
    size_t write(const uint8_t* buf, size_t n) override { if (quiet()) return n; return m_u.write(buf, n); }
    void   flush() override     { if (quiet()) return; m_u.flush(); }

    // ★★ 取用底層真實 stream（**不鏡射**）★★
    //
    //   為什麼需要這個：`flightLogDump()` 匯出日誌時，若走替身
    //   （`flightLogDump(&Serial)` 在巨集生效處＝替身），就會發生**自我污染**：
    //     ① 匯出的每一行又被 flightLogWrite() 寫回 boot.log →
    //        正在讀的檔案同時被寫，日誌無故膨脹、甚至觸發輪替。
    //     ② flightLogWrite() 會給每行補上 `[T+ss.mmm] ` 前綴並在每個 \n 後重蓋，
    //        於是**傾印出來的内容被重新加蓋時戳**，主機端拿到的已不是原始日誌。
    //   故匯出必須**繞過鏡射**，直接寫底層 UART。
    UnderlyingT& raw() { return m_u; }

private:
    UnderlyingT& m_u;
};

// ==============================================================================
// 啟用鏡射：把 Serial 換成替身
// ==============================================================================
// 之所以用巨集：專案內有 100+ 處既有的 `Serial.xxx()` 呼叫，逐處改寫既不現實
// 也容易漏。用巨集可以讓**所有既有呼叫零修改**地同時寫 flash。
//
// ★★ 使用方式（很重要，順序不能顛倒）★★
//   在每個 .cpp 的 **所有 #include 之後**，加入：
//       #if FLIGHTLOG_ENABLE
//       #define Serial g_FlightLogSerial
//       #endif
//
//   為什麼必須在所有 include 之後：Arduino 的 `HardwareSerial.cpp` 內有
//       HardwareSerial Serial;
//   這個**全域物件定義**。若在 include <Arduino.h> 之前就 #define Serial，
//   那行會變成 `HardwareSerial g_FlightLogSerial;` ——
//   與 FlightLog.cpp 的定義**重複**，連結期報 multiple definition。
//
//   （曾考慮用 PlatformIO 的 `-include FlightLog.h` 全專案強制注入，
//     正是死在這個重複定義上。改為逐檔明確加入，順序可控。）
//
// 為什麼是 g_FlightLogSerial 而不是別的變數名：見 FlightLog.cpp 的
// 「單一定義點」說明 —— 全專案只有 FlightLog.cpp 定義它，
// 其餘檔案都靠這裡的巨集或 extern 取得。
//
// ★★ 替身的具體型別怎麼決定（本模組最微妙的一處，請先讀完再改）★★
//
//   困難點：`Serial` 的真實型別不是 HardwareSerial，而是 **HWCDC**
//     （由 platformio.ini 的 -DARDUINO_USB_CDC_ON_BOOT=1 -DARDUINO_USB_MODE=1 決定）。
//   而型別別名必須在某處「看到」真實型別，卻**不能**寫 `decltype(Serial)` ——
//   因為在已套用 `#define Serial g_FlightLogSerial` 的 .cpp 裡，
//   Serial 已經變成替身本身，decltype 會解析成替身 → 自我遞迴。
//
//   解法：在**標頭**用前置巨集判斷直接指定底層型別。
//   這比 decltype 可靠：不隨呼叫端是否套用巨集而改變語意，
//   且在整個專案中只有一個定義，不會出現「不同 TU 看到不同型別」的 ODR 問題。
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
using FlightLogUnderlying = HWCDC;
#else
using FlightLogUnderlying = HardwareSerial;
#endif

using FlightLogSerial = FlightLogSerialT<FlightLogUnderlying>;

extern FlightLogSerial g_FlightLogSerial;
