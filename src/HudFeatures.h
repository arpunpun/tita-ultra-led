// ============================================================================
//  HudFeatures.h — 編譯期功能閘（生產面／調試面分離）
//  ----------------------------------------------------------------------------
//
//  做咩要用檔頭而唔係直接喺各 .cpp 寫 `#ifdef`：
//    LVGL/C++ 嘅 `#if HUD_DEBUG_UI` 對**未定義**嘅巨集係「靜靜當 0」——
//    唔會報錯、唔會警告，只會起一個冇 BLE 面板、冇 `~` 通道嘅映像。
//    本專案嘅枱架流程（`hw_ble_cmd --via-ble`、seam 探針、`~SEAM` 目視）
//    全部靠呢啲調試面；一條忘記帶 `-D` 嘅新 env 就會令成輪測試假綠／全紅，
//    而且根本睇唔出係邊度出事。⇒ 預設值**一定要喺呢度寫死**，
//    `platformio.ini` 嘅 `-D` 只係用來覆寫（特別係 factory env 覆寫做 0）。
//
//  HUD_DEBUG_UI
//      1（預設）：BLE 調試面板 + BleDebug GATT（注入欄位／notify）
//                 + 開機 1.5 秒假訊號自測 + `~` 串台指令通道
//                 （`~R`／`~D`／`~F=GO`／`~SEAM`／`~LIGHT`）。
//      0          ：以上全部唔編譯。消費者見 src/NaviUI.cpp（面板建立＋渲染呼叫）、
//                 src/BleDebug.cpp（`bleDebugBegin()` 入口）、
//                 src/TeslaSerial.cpp（`handleCommandChar` lambda 入口）。
//                 ⚠ 0 只喺 `env:esp32-s3-devkitc-1-factory` 用過一次（編譯通過），
//                   **未上車、未實車驗證** ⇒ 唔好當佢係可直接出貨嘅映像。
//
//  HUD_AUX_BADGES
//      1（預設）：渲染驅動模式徽章（C/S/I）＋底部能耗條（effort bar）。
//      0        ：兩者都唔建立、唔渲染。
//      能耗條位置：222×16 @ BOTTOM_MID(0,-89)，嵌喺警告膠囊 (330..360) 同檔位徽章
//        (378..422) 之間嘅 18px 真空槽（角 r≈183 ≤215），唔撞任何帶。
//        能耗條係小程序嘅招牌元素，「顯示做完」必需佢。
//
//  ⚠ 呢啲旗標都唔影響任何訊號解碼／數據層：p[] 照解、FlightLog 照記，
//    走嘅只係「渲染」同「調試通道」。
//
//  HUD_WIFI_CONFIG（§124）
//      1（預設）：手機連 HUD 熱點改配置＋經 WiFi 推 bin（OTA）。
//      0          ：`HudPortal` 成段唔編譯 ⇒ 冇 WiFi／WebServer／Update 依賴，
//                 方向盤長按唔會進入 config mode（配置仍由 NVS 讀，讀到預設值）。
//      ⚠ 1 唔係「常開熱點」：AP／WebServer 只喺 config mode（方向盤右鍵向左長按
//        ≥5 秒、P 檔靜止）先至存在，而且进入前會 `NimBLEDevice::deinit()` 停 BLE
//        ——內部 SRAM 得返 ~36 KB（main.cpp taskReadSerial 上方註解），兩條無線棧
//        同時養唔起。存完配置／OTA 成功即重啟，BLE 隨重啟返還。
//
//  HUD_NAV_ANCS（iPhone ANCS 導航接收；只取證、唔渲染）
//      0（預設）：`NaviANCS.cpp` 成段唔編譯 ⇒ 零符號零體積，日常映像一個 bit 冇改。
//      1          ：HUD 做 BLE central 掃＋連 iPhone，訂閱 ANCS，解析後只落日誌。
//      ⚠ 而家只喺 `env:esp32-s3-devkitc-1-navi` 開。要落日常 env 的先決條件係攞到
//        iPhone 端到端證據（state=READY ＋ NOTIF 有高德文案）＋30 分鐘雙角色壓測
//        ——舊版（§71(d) 刪除）就係死喺呢格從未閉環。
//      ⚠ scan/connect 掛 taskReadSerial 且 connect() 阻塞 ⇒ 必須食行車閘＋讓路，
//        否則釘住車況餵食點＝畫面凍喺最後一幀（NaviANCS.cpp 檔頭有完整原因）。
// ============================================================================
#ifndef TITA_HUD_FEATURES_H
#define TITA_HUD_FEATURES_H

#ifndef HUD_DEBUG_UI
#define HUD_DEBUG_UI 1        // 預設＝開發／枱架配置
#endif

#ifndef HUD_AUX_BADGES
#define HUD_AUX_BADGES 0      // 關閉：能耗條＋驅動模式徽章（用家要求刪除）
#endif

#ifndef HUD_WIFI_CONFIG
#define HUD_WIFI_CONFIG 1     // §124：熱點 config＋WiFi OTA（僅 config mode 存活）
#endif

#ifndef HUD_NAV_ANCS
#define HUD_NAV_ANCS 0        // 出廠預設關；只有 navi env 用 -D 開
#endif

#endif  // TITA_HUD_FEATURES_H
