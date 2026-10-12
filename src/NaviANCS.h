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

// 行車閘：true ⇒ 唔准发起 scan/connect。
// 點解必须：本模組嘅 tick 掛喺 `taskReadSerial`（Core 1），而 connect() 係
// **阻塞**呼叫——一发起就釘住車況佇列唯一餵食點，畫面凍喺最後一幀。
// 口徑同 `ledLinkSetDriveGate()`：只有泊定先准郁 radio。
void naviAncsSetDriveGate(bool driveBusy);

bool naviAncsIsReady();                // 已連上並訂閱成功
bool naviAncsIsConnected();
const NaviLite& naviAncsLast();        // 最近一次解析結果（保鮮判由呼叫端做）
uint32_t naviAncsLastUpdateMs();       // 0 = 從未收過；5 s 無更新視為離開導航
uint32_t naviAncsNotifCount();         // 收過幾多則通知（取證用：有冇食到嘅分界線）

// 枱架注入：走**生產同一路徑**（同一個解析器），唔使 iPhone 都可验解析。
// 由 `~NAVA=<utf8 文字>` 調用（TeslaSerial 調試通道）。
void naviAncsInjectTestText(const char* text);

#endif  // TITA_NAVI_ANCS_H
