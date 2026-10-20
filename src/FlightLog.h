#pragma once
// ==============================================================================
// FlightLog — 實車調試的持久化日誌（無需接線）。
// 實車時裝置喺車上、USB 未必接得到，而所有診斷（`[BLEDBG]`／`[Tesla]`／AT 往返）只走 `Serial`（USB CDC）⇒ 拔線就冇證據。
// 本板冇 SD 卡槽 ⇒ 改用板載 flash：分區表嗰塊 1408 KB `spiffs` 完全閒置，日誌寫入呢度，事後接 USB 一條指令匯出。
// · 零侵入：專案有 100+ 處 `Serial.*` 呼叫，逐處改寫唔現實 ⇒ 提供行為等價、會同時寫 flash 嘅替身 `FlightLogSerial`，
//   靠各 .cpp **所有 include 之後**嘅 `#define Serial g_FlightLogSerial` 切換（見文末），呼叫點一行都不用改。
// · [紅線] 絕對唔准拖慢主迴圈：寫 flash 係**非同步** —— 呼叫端只把文字推入 RingBuffer 就返回（微秒級），真正寫入由低優先權
//   背景任務批次處理。TeslaSerial::update() 喺 Core 1，而 connectTransmitter() 已係阻塞式（最壞 10 s），唔准再加負擔。
// · 斷電取捨：批次資料先进 16 KB RAM staging，湊滿 12 KB 或最舊位元組 >20 s 先對 littlefs 呼叫一次 write()，再依「累積 ≥16 KB
//   或最舊未落盤 ≥30 s」先 flush 真正觸 flash（門檻唯一權威來源＝FlightLog.cpp 嘅 constexpr，改嗰度要同步呢度）⇒ 突然斷電最壞損
//   最後 ~30 秒；關鍵事件顯式 flightLogSync() 立即落盤。任何 flash 操作期間 cache 暫停會凍結雙核 ⇒ 寫入頻率要壓到最低。
// · 每次 write()/flush() 朝 **USB** 印一行 `[FLLOG] …t=… ms`（事件計數＋耗時，供同幀距尖峰對帳）；呢行唔經鏡射 ⇒ 唔入 flash、
//   唔使自己製造停擺、s_dumping 期間唔印。實車冇線就睇唔到 ⇒ 同一組數字做窗口計數，由 `flightLogFlashEventsWindow()` 交俾
//   `[UI]` 行嘅 `fev=` 欄帶出（`[UI]` 有鏡射入 flash ⇒ 事後匯出睇得到）。
// · 寫到 `LOG_MAX_BYTES` 就輪替做 `boot.log.1` 再開新檔，保留**上一輪開機**嘅日誌 —— 出問題嗰次往往係上一輪。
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
uint32_t flightLogDropped();   /**< 因環滿或落盤短寫而丟棄的位元組數 */

/** 取走並清零「自上次呼叫以來」嘅 littlefs write()/flush() 事件計數。存在理由：`[FLLOG]` 嗰幾行只出 USB（本檔不鏡射 Serial），
 *  實車冇接線 ⇒ 「flash 寫入 ↔ 幀距尖峰」完全失明；呢組數由 main.cpp 嘅 `[UI]` 行以 `fev=<wr>/<fs>/<busy_ms>/<max_ms>` 帶出
 *  （`[UI]` 有鏡射入 flash ⇒ 事後匯出攞得到）。⚠ 取走即清零 ⇒ 只准一個週期性呼叫點（目前＝`[UI]` 2 秒節拍）。
 *  ⚠ `FLIGHTLOG_ENABLE=0` 時永遠回 0/0/0/0 ＝「呢支映像真係冇寫 flash」嘅獨立佐證。 */
void flightLogFlashEventsWindow(uint32_t* wr, uint32_t* fs,
                                uint32_t* busy_ms, uint32_t* max_ms);

/** 是否正在匯出日誌（`flightLogDump` 執行期間為 true）。Serial 替身用嚟喺匯出期間靜默：否則其他任務嘅即時行會同匯出內容
 *  **在 byte 層面交錯**，把 `#FLIGHTLOG BEGIN`／`#=== FILE …` 標記拆碎，主機端永遠分唔鐘邊段係歷史日誌。 */
bool flightLogDumping();

/** 把整份日誌（含輪替檔）輸出到指定 Stream，供 fetch 腳本抓取。
 *  ★ [紅線] 標記行（`#FLIGHTLOG BEGIN`／`END`）由本函數自己印、呼叫端唔准再印：只有喺 `s_dumping` 保護之下先可以保證標記完整。 */
void flightLogDump(Stream* out);

/** 清空所有日誌檔。 */
void flightLogClear();

/** 格式化整個 SPIFFS 分區（**只由 `~F` 指令觸發**，程式路徑唔會自動呼叫）。
 *  用途：littlefs 俾孤兒頁食滿時 `remove()` 收唔返嗰啲頁 ⇒ 得返 format 先清到。日誌係呢個分區入面唯一嘅嘢，但代價毀滅性，
 *  故一律留俾用家喺枱架一手決定，唔放喺自動恢復台階入面。
 *  @param execute false = 只報告（used／實體日誌位元組），不落刀；true = 真係 `SPIFFS.format()`，即 `~F=GO`。回傳 true＝format 成功**且**寫入路徑重新可用。 */
bool flightLogFormatPartition(bool execute);

// ==============================================================================
// Serial 替身
// ==============================================================================
// 只實作本專案實際用到嘅 API（println / printf / print / begin / read / available / setTxTimeoutMs）；
// 刻意唔做完整 Print 介面 —— 有缺就喺編譯期發現，好過執行期靜默唔輸出。
// ★ 底層 UART 一律由建構子明確注入：類別內部唔准寫 `Serial`（或 `decltype(Serial)`），否則外部把 `Serial` 巨集化成替身之後就會遞迴。
// ★★ 底層型別係**模板參數**而唔係寫死 HardwareSerial：本板 `Serial` 嘅真實型別係 **HWCDC**（原生 USB-CDC），由 platformio.ini 嘅
//   `-DARDUINO_USB_CDC_ON_BOOT=1 -DARDUINO_USB_MODE=1` 決定；寫死 HardwareSerial& 會編譯失敗，而 `setTxTimeoutMs()` 只存在於 HWCDC
//   ⇒ 「該唔該有呢個方法」本身取決於底層型別，範本化先兩者都啱。模板只在**標頭**展開、實例化點喺 FlightLog.cpp ⇒ 零執行期成本。
template <typename UnderlyingT>
class FlightLogSerialT : public Stream {
public:
    explicit FlightLogSerialT(UnderlyingT& real) : m_u(real) {}

    void begin(unsigned long baud) { m_u.begin(baud); }
    void setTxTimeoutMs(uint32_t ms) { m_u.setTxTimeoutMs(ms); }

    // ★ 匯出期間全部輸出口都要靜默（見 `flightLogDumping()`）；回傳「假裝寫咗」嘅長度，避免呼叫端因為 print 回傳值而重試／報錯。
    bool quiet() const { return flightLogDumping(); }

    size_t println()                { flightLogWrite("");  if (quiet()) return 2; return m_u.println(); }
    size_t println(const char* s)   { if (s) flightLogWrite(s); if (quiet()) return s ? strlen(s) + 2 : 2; return m_u.println(s); }

    // ★ [紅線] 只寫 USB、**唔進 flash 鏡像**嘅高頻診斷出口：實車行車時 [Tesla] 行以 20-25Hz 刷新、130 B/行 ⇒ ~3 KB/s，
    //   SPIFFS 寫入同 PSRAM cache 互搶（同一顆 SPI0）⇒ 高頻行走呢個出口，呼叫端自己決定「有變化或 ≥500ms」先另外 flightLogWrite() 入日誌。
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

    // ★ printf 嘅定義喺 .cpp、而且必須對應實例化後嘅型別（FlightLogSerialT<UnderlyingT>::printf）⇒ 呢度只准宣告。
    size_t printf(const char* fmt, ...) __attribute__((format(printf, 2, 3)));

    // Stream 介面（注入路徑會用到）
    int    available() override { return m_u.available(); }
    int    read() override      { return m_u.read(); }
    int    peek() override      { return m_u.peek(); }
    size_t write(uint8_t b) override { if (quiet()) return 1; return m_u.write(b); }
    size_t write(const uint8_t* buf, size_t n) override { if (quiet()) return n; return m_u.write(buf, n); }
    void   flush() override     { if (quiet()) return; m_u.flush(); }

    // ★★ [紅線] 取用底層真實 stream（**唔鏡射**）：`flightLogDump()` 若走替身（巨集生效處嘅 `flightLogDump(&Serial)` 就係替身）會自我污染 ──
    //     ① 匯出嘅每一行又被 flightLogWrite() 寫返入 boot.log ⇒ 正在讀嘅檔同時俾人寫，日誌無故膨脹、甚至觸發輪替；
    //     ② flightLogWrite() 會喺每行補 `[T+ss.mmm] ` 前綴並喺每個 \n 後重蓋 ⇒ 傾印出嚟嘅內容已唔係原始日誌。
    //   故匯出必須**繞過鏡射**，直接寫底層 UART。
    UnderlyingT& raw() { return m_u; }

private:
    UnderlyingT& m_u;
};

// ==============================================================================
// 啟用鏡射：把 Serial 換成替身
// ==============================================================================
// 用巨集而唔逐處改寫：專案內 100+ 處 `Serial.xxx()` ⇒ 巨集令**所有既有呼叫零修改**地同時寫 flash。
// ★★★ [紅線] 使用方式（順序唔准顛倒）：每個 .cpp 必須喺**所有 #include 之後**先發：
//       #if FLIGHTLOG_ENABLE
//       #define Serial g_FlightLogSerial
//       #endif
//   點解：Arduino 嘅 `HardwareSerial.cpp` 有全域物件定義 `HardwareSerial Serial;` ⇒ 若喺 include <Arduino.h> **之前**就 #define Serial，
//   嗰行會變 `HardwareSerial g_FlightLogSerial;`，與 FlightLog.cpp 嘅定義**重複** ⇒ 連結期 multiple definition（順序錯＝鏡射靜食咗／爆定義）。
//   全專案只有 FlightLog.cpp 定義 g_FlightLogSerial，其餘檔案靠呢度嘅巨集或 extern 取得。
// ★ [紅線 §98] FLIGHTLOG_ENABLE 净系喺 `-lean` env 定義 ⇒ 其餘 15 條 env 入面呢條 Serial 鏡射同 flightLogBegin() 俾编译器靜靜削走
//   （`Serial` 照用真正 HWCDC、flash 日誌完全冇）：見到 `[FLUSH_STAT]`／`fev=` 寫落空，先查呢條旗標；唔准擅自喺 default 補返。
// ★★ 替身嘅具體型別點樣決定：`Serial` 嘅真實型別係 **HWCDC**（由 -DARDUINO_USB_CDC_ON_BOOT=1 -DARDUINO_USB_MODE=1 決定），但喺已套用
//   `#define Serial g_FlightLogSerial` 嘅 .cpp 寫 `decltype(Serial)` 會解析成替身本身 → 自我遞迴；故標頭用前置巨集判斷直接指定底層型別
//   （喺整個專案只有一個定義 ⇒ 唔會出現「不同 TU 睇到不同型別」嘅 ODR 問題）。
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
using FlightLogUnderlying = HWCDC;
#else
using FlightLogUnderlying = HardwareSerial;
#endif

using FlightLogSerial = FlightLogSerialT<FlightLogUnderlying>;

extern FlightLogSerial g_FlightLogSerial;
