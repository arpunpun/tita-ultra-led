// ============================================================================
//  NaviANCS.h — iPhone ANCS 導航通知接收端（GATT client／central）
//  ============================================================================
#ifndef TITA_NAVI_ANCS_H
#define TITA_NAVI_ANCS_H

#include <Arduino.h>
#include "NaviText.h"

// ⚠ 全部符號只喺 `HUD_NAV_ANCS=1` 時存在（呼叫點一律自己包 `#if HUD_NAV_ANCS`，
//   同 `ENABLE_LED_LINK` 嘅處理口徑一致）；預設 0 ⇒ 日常 env 零符號、零體積。
//
// 角色（呢個係舊版用實機證偽過嘅重點）：ANCS 要 HUD 做 GATT **client**，
// 主動掃＋連 iPhone＋**訂閱**佢嘅 Notification Source。舊版把 HUD 當 server、
// 將 ANCS UUID 放入自己廣播 ⇒ 實機列舉證實裝置 GATT 只有 0x1800/0x1801，
// iPhone 連上嚟無嘢可訂閱，條鏈實質不通。唔好再行返 Server 路。

void naviAncsBegin();                  // 必須喺 NimBLEDevice::init() 之後調
void naviAncsTick();                   // 非阻塞狀態機推進一步（內部 100 ms 節拍）

// 行車閘：true ⇒ 唔准發起 scan/connect。
// 點解必須：本模組嘅 tick 掛喺 `taskReadSerial`（Core 1），而 connect() 係
// **阻塞**呼叫——一發起就釘住車況佇列唯一餵食點，畫面凍喺最後一幀。
// 口徑同 `ledLinkSetDriveGate()`：只有泊定先准郁 radio。
void naviAncsSetDriveGate(bool driveBusy);

bool naviAncsIsReady();                // 已連上並訂閱成功
bool naviAncsIsConnected();
const NaviLite& naviAncsLast();        // 最近一次解析結果（保鮮判由呼叫端做）
uint32_t naviAncsLastUpdateMs();       // 0 = 從未收過；5 s 無更新視為離開導航
uint32_t naviAncsNotifCount();         // 收過幾多則通知（取證用：有冇食到嘅分界線）

// 枱架注入：走**生產同一路徑**（同一個解析器），唔使 iPhone 都可驗解析。
// 由 `~NAVA=<utf8 文字>` 調用（TeslaSerial 調試通道）。
void naviAncsInjectTestText(const char* text);

// 車主簡報（功能三）：mailbox 三口徑——seq 變號＝有新簡報；UI 每次 tick 自取。
// 由 `~HUDB=<[HUD] 26°C 多雲 | 15:30 專案會議>` 調用同一條生產解析路徑。
void naviAncsInjectBriefTest(const char* text);
const NaviBrief& naviAncsBrief();
uint32_t naviAncsBriefSeq();        // 0 = 從未收過
uint32_t naviAncsBriefUpdateMs();   // millis；停留計時由 UI 自己計

// ============================================================================
// 功能一：AMS（Apple Media Service／Now Playing）媒體快照——**同一條 s_client**
// ----------------------------------------------------------------------------
// 口徑同 ANCS：BLE 回調（Core 0 nimble_host）只寫呢個靜態快照，渲染端（Core 1）
//   喺 `NaviUI::update` 讀回 ⇒ 冇 queue、冇新任務、冇喺渲染路徑入面叫 NimBLE。
//   （§143 #7 條教訓：喺渲染路徑中央阻塞等 mbuf＝螢幕凍喺上一幀。）
// ⚠ 內容全部係「冇就係冇」：`seq==0` ⇒ 從未收過；`title[0]=='\0'` ⇒ 而家冇曲。
//   渲染端唔准自己砌佔位文字（HUD 寧缺勿誤）。
// ============================================================================
struct NaviMedia {
    char    title[96];        // UTF-8，截到字元邊界
    char    artist[64];
    char    album[64];
    int32_t durationSec;      // -1 = 冇資料
    int32_t elapsedSec;       // -1 = 冇資料（Progress arc 嘅分子；1 Hz 先更新）
    uint8_t status;           // 0 未知 / 1 播放 / 2 暫停 / 3 停止（EPM bitfield 低位）
    uint8_t rate;             // EPM playbackRate 原值（只取證，唔渲染）
    bool    trackHit;         // 本輪真係收過 track 欄位（區分「冇講」定「講咗空字串」）
    bool    truncated;        // 任何一條字串被 EPM 截斷 ⇒ UI 照顯示短版，補讀在途
};

// 枱架注入：`~MEDIA=<歌名>|<歌手>|<時長秒>|<狀態 0..3>[|<已播秒>]`，同 BLE 入口同一個落快照函式。
//   ⚠ 五欄**全部**用 `|` 分隔（無第二種分隔符）；分隔符一旦寫成 `,`，時長／狀態會讀唔到。
//   ⚠ 空段照留（`~MEDIA=歌名||240|1` ＝冇歌手）⇒ 本函式逐 `|` 手分段，唔准用
//     `strtok_r`：佢吞掉連續分隔符，會把「時長」讀成「歌手」，枱架判詞直接失真。
void naviAmsInjectTest(const char* line);

const NaviMedia& naviAmsLast();     // 靜態快照（引用，唔准存指針跨任務）
uint32_t naviAmsSeq();              // 每次內容變更 +1（UI 判「切歌／狀態變」）
uint32_t naviAmsUpdateMs();         // millis；0 = 從未
bool naviAmsReady();                // 已訂閱 AMS 特徵（探過但對方冇服務 ⇒ false）

#endif  // TITA_NAVI_ANCS_H
