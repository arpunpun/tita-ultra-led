// ============================================================================
//  HudPortal.h — §124 手機熱點設定頁 ＋ WiFi OTA（config mode 獨佔）
//  [紅線 §124] config mode **排他**：內部 SRAM 得 ~36 KB，WiFi 棧（esp_wifi＋lwIP＋
//    WebServer）要 40–70 KB 內部 DMA RAM，同 NimBLE host（Core0 pri21）養唔起。
//  進入序（方向盤長按，見 main.cpp）：bleDebugInvalidate → teslaSetRadioPaused →
//    NimBLEDevice::deinit → SoftAP(WPA2＋隨機 PIN) → captive DNS → WebServer → 圓屏 QR。
//  [紅線 §124] save／OTA／超時 ⇒ **一律重啟**；deinit 後 re-init 撞「控制器記憶體已
//    交俾 WiFi」單向閘 ⇒ 唔准設計「退出 config mode 繼續行車」。
//  安全（靠構造）：只有 P 檔＋速 0 准入（行車中唔准斷 BLE 車況鏈）；PIN 隨機只存 RAM
//    （唔入 NVS）；5 分鐘冇 HTTP 自動重啟。OTA 只寫異 app 槽＋Update.end() 驗魔術字／SHA
//    ⇒ 壞 bin 唔 boot；配置喺 NVS 分區 ⇒ 換 bin 唔郁。
//  [紅線 §115] portal task 只郁 WiFi／HTTP／Update／NVS，**唔准碰 LVGL**；畫面靠
//    TaskDisplay 每 tick 讀 hudPortal*() getter（flag→渲染，同 ~SENT／告別圖）。
// ============================================================================
#ifndef TITA_HUD_PORTAL_H
#define TITA_HUD_PORTAL_H

#include <Arduino.h>
#include "HudFeatures.h"

#if HUD_WIFI_CONFIG

struct TeslaCarStatus;   // 只取前向宣告（偵測函式讀欄，唔拖成份 TeslaSerial.h 入嚟）

/** 請求進入 config mode：只設旗標＋原因，真正進入喺 taskReadSerial 頂部；任何核可調。 */
void hudPortalRequest(const char* reason);

/** taskReadSerial 每輪頂部呼叫：有請求就先閂 BLE 鏈、起 AP＋portal task；冇請求成本零。 */
void hudPortalEnterIfNeeded();

/** §124 方向盤長按偵測：taskReadSerial 每輪（未入 config mode）呼叫；食 trig_src（0 右
 *  滾輪／1 右鍵／2 左鍵／3 危險燈）＋trig_code（255＝任一非零）＋trig_hold（秒）；閘＝P＋速0。
 *  ⚠ SWC 碼值語義未實車證實 ⇒ 判據只用「非零／匹配碼」，實車先以 [RAW76] swcL=/swcR= 對帳。 */
void hudPortalTriggerTick(const TeslaCarStatus& car, uint32_t now_ms);

/** 長按進度 0..1000 千分比（俾圓屏畫倒數）；未長按＝0。 */
uint16_t hudPortalHoldPermille();

/** 目前是否處於 config mode（AP＋網頁已活）。 */
bool hudPortalActive();

const char* hudPortalSsid();
const char* hudPortalPin();
uint8_t     hudPortalStationCount();
const char* hudPortalMessage();      // 一行狀態（最後一次動作結果）
bool        hudPortalOtaRunning();
uint32_t    hudPortalOtaWritten();
uint32_t    hudPortalOtaTotal();

/** 超時／手動退出倒數（毫秒）；portal task 自己行，呢度只俾畫面顯示。 */
uint32_t    hudPortalRemainingMs();

#endif  // HUD_WIFI_CONFIG
#endif  // TITA_HUD_PORTAL_H
