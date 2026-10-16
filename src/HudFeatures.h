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
//  HUD_FSD_GATE_PROBE（§134，純取證）
//      0（預設）：唔編譯，量測面唔進生產映像。
//      1          ：光毯每 2 秒印一行 `[S134G]`，將「點解呢一幀冇重繪」拆成
//                 三道閘各自嘅拒収計數（`rmove` 死區／無移動、`rcad` 節流、
//                 `rdefer` 數字優先讓位）。**只讀計數，唔改任何決策**。
//                 只喺 `env:esp32-s3-devkitc-1-probe` 開，其他 env 必須保持 0。
//
//  HUD_WIFI_CONFIG（§124）
//      1（預設）：手機連 HUD 熱點改配置＋經 WiFi 推 bin（OTA）。
//      0          ：`HudPortal` 成段唔編譯 ⇒ 冇 WiFi／WebServer／Update 依賴，
//                 方向盤長按唔會進入 config mode（配置仍由 NVS 讀，讀到預設值）。
//      ⚠ 1 唔係「常開熱點」：AP／WebServer 只喺 config mode（方向盤右鍵向左長按
//        ≥5 秒、P 檔靜止）先至存在，而且进入前會 `NimBLEDevice::deinit()` 停 BLE
//        ——內部 SRAM 得返 ~36 KB（main.cpp taskReadSerial 上方註解），兩條無線棧
//        同時養唔起。存完配置／OTA 成功即重啟，BLE 隨重啟返還。
// ============================================================================
#ifndef TITA_HUD_FEATURES_H
#define TITA_HUD_FEATURES_H

#ifndef HUD_DEBUG_UI
#define HUD_DEBUG_UI 1        // 預設＝開發／枱架配置
#endif

#ifndef HUD_AUX_BADGES
#define HUD_AUX_BADGES 0      // 關閉：能耗條＋驅動模式徽章（用家要求刪除）
#endif

#ifndef HUD_FSD_GATE_PROBE
#define HUD_FSD_GATE_PROBE 0  // §134：光毯閘門計數取證，只喺 -probe env 開
#endif

#ifndef HUD_WIFI_CONFIG
#define HUD_WIFI_CONFIG 1     // §124：熱點 config＋WiFi OTA（僅 config mode 存活）
#endif

//  HUD_UI_SMOOTH（渲染優化 Batch 2／提議 #6）
//      1（預設）：連續量改用 `HudFollow`（按**實際 dt** 嘅指數跟隨，半衰期口徑），
//                 同 `NaviRoll`（整數數字滾動，已係 wall-clock 節拍）合作：
//                 · pedal 功率帶高度（`s_pedal_layer`）
//                 · 能耗條寬度（`s_effort_bar`，只喺 `HUD_AUX_BADGES=1` 存在）
//                 · R 檔車速數字（新增 `s_r_speed_roll`，對齊 D 檔滾動口徑）
//      0        ：三處全部退回改動前行為（pedal 由「寫入拍 ×0.45」EMA、能耗條逐值直落、
//                 R 檔 `snprintf` 直寫）⇒ 一條 build flag 做 A/B，唔使改代碼。
//      ⚠ 本開關**唔改變任何寫入節奏**：60 ms 節流、`& ~1` 偶數格、gov 降檔閘、
//        `navi_*` 讀回比較、底色層 `& ~0x1F`＋200 ms 全部照舊 ⇒
//        `g_navi_fullinv[]` 同 `[FLUSH_STAT]` 嘅計數口徑兩邊可直接對照。
//      ⚠ 一律唔碰 FSD 光毯（§7 紅線 3）：`updateFsdGeometry`／插值／局部 memset
//        冇讀呢個旗標，也永遠唔准讀。
//
//  HUD_UI_SMOOTH_ANIM（渲染優化 Batch 2／提議 #8）
//      1（預設）：白名單內嘅**小 bbox** 物件改行 LVGL `lv_anim_t`
//                 （檔位徽章縮放 48×44、溫度膠囊槽位 Y 位移 88×26）。
//      0        ：兩處退回牆鐘手砌斜坡／一次性 align ⇒ A/B 基線。
//      ⚠ 黑名單（§94 教訓，用家明令）：466×466 全屏層、大 `lv_arc`、canvas、
//        大面積半透明漸變（`opa` 動畫）一律唔准用 `lv_anim`——合併推送之下
//        每一拍都係一筆 434 KB QSPI。呢條禁令由 `hudAnimAdmit()` 喺
//        `HUD_DEBUG_UI=1` 時**面積守門**（超格直接印 `!!` 並拒絕啟動）。
#ifndef HUD_UI_SMOOTH
#define HUD_UI_SMOOTH 1
#endif

#ifndef HUD_UI_SMOOTH_ANIM
#define HUD_UI_SMOOTH_ANIM 1
#endif

//
//  HUD_NAV_ANCS（iPhone ANCS 導航接收＋AMS 媒體；只經 NaviANCS 一條 BLE 鏈）
//      0（預設）：`NaviANCS.cpp` 成段唔編譯 ⇒ 零符號零體積，日常映像一個 bit 冇改。
//      1          ：HUD 做 BLE central 掃＋連 iPhone，訂閱 ANCS；本批起 AMS
//                   （Now Playing）照樣複用**同一條 s_client**，唔准另起 scan/connect。
//      ⚠ 只喺 `env:esp32-s3-devkitc-1-navi` 開。落日常 env 的先決條件同 §71(d)：
//        iPhone 端到端證據（state=READY＋NOTIF 有文案／媒體有曲）＋30 分鐘雙角色壓測。
//      ⚠ scan/connect 掛 taskReadSerial 且 connect() 阻塞 ⇒ 必須食行車閘＋讓路，
//        否則釘住車況餵食點＝畫面凍喺最後一幀（NaviANCS.cpp 檔頭有完整原因）。
//
#ifndef HUD_NAV_ANCS
#define HUD_NAV_ANCS 0        // 出廠預設關；只有 navi env 用 -D 開
#endif

//
//  HUD_GMETER（D 檔動態 G 值球；純 raw76 推導，冇 IMU）
//      1（預設）：車速 >25 km/h 嘅 D 檔、且光毯唔喺屏、且左後胎壓膠囊唔喺屏 ⇒
//                 左下角 72×72 靶心（靜態兩圈＋十字）＋ 8×8 點（唯一動態物件）。
//      0        ：成段唔編譯 ⇒ 版面同 §143 逐位相同。
//      ⚠ 用家明文「唔准 0–100 計時器」：縱向 G 由整數車速差分得出，天生係階梯 ⇒
//        一次樣本只當「衝量」，新鮮期過咗 target 歸零、由 HudFollow 決定幾快返中。
//      ⚠ 讓路紅線（任務書紅線 1）：`s_fsd_opa != 0` 或 `s_tpms_cap[2]` 可見 ⇒ 唔准上屏；
//        球體建立喺 s_speed_box 之前 ⇒ 車速數字永遠贏 z 序。
//
#ifndef HUD_GMETER
#define HUD_GMETER 1
#endif

//
//  HUD_GHOST_RADAR（P 檔近場 BLE 觀測面＋自家身份單次廣播 burst）
//      0（預設）：`HudRadar.cpp`／`RadarUI.cpp` 成段唔編譯 ⇒ 零符號零體積。
//      1          ：第四個 `NimBLEScan` 消費者上場（泊車閘開先郁 radio），
//                   左上角 104×104 雷達面由 `~RD=1` 武裝。
//      ⚠ 掃描回調喺 nimble_host（core0）、排程 tick 喺 taskReadSerial（core1）、
//        渲染喺 TaskDisplay（core1）：三者之間只有 `hudRadarSnapshot()` 一條微秒級
//        臨界區通道 ⇒ 渲染路徑冇任何 NimBLE 呼叫（§優化#7 紅線）。
//      ⚠ 必須同 `HUD_DEBUG_UI=1` 一齊開：指令通道（`~`）同廣播單例都喺度嗰邊，
//        出廠映像（HUD_DEBUG_UI=0）開住呢個旗標等於「冇入口但有 radio 行為」。
//      ⚠ burst 得「自家身份、單次、≤250 ms、冷卻 2 s」四重閘，並且構造上拒收
//        任何非自家 company id（HudRadar.cpp `radarAdvCompanyGuard()`）。
//        冒充他方近場配對提示＝對車外陌生手機彈系統級視窗，本倉唔准實作。
//      ⚠ 得 `env:esp32-s3-devkitc-1-radar` 開；唔落日常 env（同 §71(d) 口徑：
//        冇實機證據唔准把 radio 行為帶入出貨映像）。
//
#ifndef HUD_GHOST_RADAR
#define HUD_GHOST_RADAR 0
#endif

#endif  // TITA_HUD_FEATURES_H
