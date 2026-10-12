// ============================================================================
//  HudPortal.h — §124 手機熱點設定頁 ＋ WiFi OTA（config mode 獨佔）
//  ----------------------------------------------------------------------------
//  做咩要「獨佔」：
//    內部 SRAM 只剩 ~36 KB（main.cpp taskReadSerial 上面嗰段實測註解），WiFi 棧
//    （esp_wifi＋lwIP＋WebServer）要 40–70 KB **內部 DMA RAM**，同 NimBLE host
//    （Core 0, pri 21）同時養唔起。所以 config mode 係**排他模式**：
//      觸發（方向盤長按，見 main.cpp）→ bleDebugInvalidate → teslaSetRadioPaused
//      → NimBLEDevice::deinit → 起 SoftAP(WPA2＋本屆隨機 PIN) → DNSServer captive
//      → WebServer → 圓屏 QR＋PIN → 改完 save／OTA 完／超時 ⇒ **一律重啟**
//    重啟係唯一被證實可以返還 BLE 鏈嘅路徑（deinit 之後重新 init 會撞
//    「控制器記憶體已交俺 WiFi」呢個單向閘）⇒ 唔好設計「退出 config mode 繼續行車」。
//
//  安全邊界（唔靠自覺，靠構造）：
//    · 只有 **P 檔＋速 0** 先准進入（行車中唔准斷 BLE 車況鏈）；
//    · 熱點 WPA2，PIN 每次進入隨機、只存 RAM（唔入 NVS），圓屏同時顯示明文；
//    · 5 分鐘冇任何 HTTP 請求 ⇒ 自動重啟返正常模式；
//    · OTA 只寫另一條 app 槽＋`Update.end()` 會驗映像魔術字／SHA ⇒ 壞 bin 唔會
//      boot 得入（esp_ota 保留舊槽），配置喺 NVS 分區、同 app 槽無關 ⇒ 換 bin 唔郁配置。
//
//  跨核紀律（同 §115 口徑）：
//    portal task 只准郁 WiFi／HTTP／Update／NVS，**唔准碰 LVGL**；畫面一律靠
//    TaskDisplay 每個 tick 读本檔嘅 hudPortal*() getter（flag→渲染，同 ~SENT／
//    告別圖同一個模式）。
// ============================================================================
#ifndef TITA_HUD_PORTAL_H
#define TITA_HUD_PORTAL_H

#include <Arduino.h>
#include "HudFeatures.h"

#if HUD_WIFI_CONFIG

struct TeslaCarStatus;   // 只取前向宣告（偵測函式讀欄，唔拖成份 TeslaSerial.h 入嚟）

/** 請求進入 config mode：只設旗標＋原因，真正進入喺 taskReadSerial 頂部執行。
 *  任何任務／任何核都可以呼叫。 */
void hudPortalRequest(const char* reason);

/** taskReadSerial 每輪頂部呼叫：有請求就先閂 BLE 鏈、起 AP＋portal task。
 *  冇請求時係一次 bool 讀，成本零。 */
void hudPortalEnterIfNeeded();

/** §124 方向盤長按偵測：taskReadSerial 每輪（未入 config mode 時）呼叫。
 *  食 `trig_src`（0 右滾輪／1 右鍵／2 左鍵／3 危險燈原因碼）＋`trig_code`
 *  （255＝該欄任一非零）＋`trig_hold`（秒）；安全閘＝P 檔＋速 0。
 *  ⚠ SWC 碼值語義未實車證實 ⇒ 判據只用「非零／匹配碼」，實車要先用 [RAW76]
 *    嘅 swcL=/swcR= 對帳，再喺 config 頁揀啱嗰格（用家口徑「向右滾」先設 255）。 */
void hudPortalTriggerTick(const TeslaCarStatus& car, uint32_t now_ms);

/** 長按進度 0..1000 千分比（俾圓屏畫倒數）；未長按＝0。 */
uint16_t hudPortalHoldPermille();

/** 目前是否處於 config mode（AP＋網頁已活）。 */
bool hudPortalActive();

// ---- 只讀狀態（俾 NaviUI 喺 TaskDisplay 畫 QR／PIN／進度）----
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
