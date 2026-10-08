// ============================================================================
//  HudFeatures.h — 編譯期功能閘（生產面／調試面分離）
//  ----------------------------------------------------------------------------
//  ★ 2026-10-04 §71(b)（依 `docs/COMPLEXITY_AUDIT_71.md` §2.3 嘅建議落地）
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
//      ★ §82b（2026-10-08）預設由 0 恢復為 1：§71 當年關閉係因為 148px 條同
//        Z3 帶冇位；§82 條已量新位——222×16 @ BOTTOM_MID(0,-89)，嵌入警告膠囊
//        (330..360) 同檔位徽章 (378..422) 之間嘅 18px 真空槽（角 r≈183 ≤215），
//        唔再撞任何帶。能耗條係小程序嘅招牌元素，用家目標「顯示做完」必需佢。
//
//  ⚠ 呢兩組旗標都唔影響任何訊號解碼／數據層：p[] 照解、FlightLog 照記，
//    走嘅只係「渲染」同「調試通道」。
// ============================================================================
#ifndef TITA_HUD_FEATURES_H
#define TITA_HUD_FEATURES_H

#ifndef HUD_DEBUG_UI
#define HUD_DEBUG_UI 1        // 預設＝開發／枱架配置
#endif

#ifndef HUD_AUX_BADGES
#define HUD_AUX_BADGES 1      // §82b 預設開（新位 -89 已解 §71 嘅空間衝突）
#endif

#endif  // TITA_HUD_FEATURES_H
