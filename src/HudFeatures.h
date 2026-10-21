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
//        (379..423) 之間嘅真空槽（角 r≈183 ≤215），唔撞任何帶。
//        （2026-10-19 用家「D 檔外框向下 1px」⇒ 徽章 −44→−43、帶 378..422→379..423，
//         同能耗條 361..377 之間嘅縫由 1px 變 2px。）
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
//  HUD_GMETER（D 檔動態 G 值球；純 raw76 推導，冇 IMU）
//      ⚠ §148（2026-10-18）用家直令「D檔刪除左下角的 G force」⇒ 預設改 **0**，
//        靶心成組唔編譯（閘 0＝逐位相同，同 §24④ 量過嘅冪等口徑一致）；
//        G 視覺由 HUD_AERO_GYRO 姿態環承接（§172；此前係 HUD_CYBERSTAR 粒子流，已全面刪除）。
//        用家話「simulator 嘅 G force 好似有問題」屬**撤回設計**唔係修 bug——
//        要重開先至落 `-DHUD_GMETER=1` 覆寫，同時要返先至要修 sim 端（見下）。
//      1        ：車速 >25 km/h 嘅 D 檔、且光毯唔喺屏、且左後胎壓膠囊唔喺屏 ⇒
//                 左下角 72×72 靶心（靜態兩圈＋十字）＋ 8×8 點（唯一動態物件）。
//      0（預設）：成段唔編譯 ⇒ 版面同 §143 逐位相同。
//      ⚠ 用家明文「唔准 0–100 計時器」：縱向 G 由整數車速差分得出，天生係階梯 ⇒
//        一次樣本只當「衝量」，新鮮期過咗 target 歸零、由 HudFollow 決定幾快返中。
//      ⚠ 讓路紅線（任務書紅線 1）：`s_fsd_opa != 0` 或 `s_tpms_cap[2]` 可見 ⇒ 唔准上屏；
//        球體建立喺 s_speed_box 之前 ⇒ 車速數字永遠贏 z 序。
//
#ifndef HUD_GMETER
#define HUD_GMETER 0
#endif

//
//  HUD_AERO_GYRO（D 檔「戰鬥機陀螺儀姿態環」；定點、零 LVGL 物件、零 malloc）
//      §172（2026-10-20）用家直令「賽博粒子流全面刪除，G force 改為 html 中嘅戰鬥機
//      陀螺儀姿態環」⇒ 本粒就係承接 G 視覺嘅**唯一**模組（HUD_GMETER 已 §148 撤回）。
//      0（預設）：成組唔編譯 ⇒ 出貨映像零 footprint（閘 0 連 unused function 都唔留）。
//      1        ：規格書＝ /Users/arpunpun/Downloads/esp32_466x466_g_force_hud.html 嘅
//                 `drawMode7AeroGyro()`。分工（構造上三口徑互唔串線）：
//                   橫向 G → 成個刻度盤繞圓心旋轉（−g_lat·0.45 rad，±1.5 G 鉗）；
//                   縱向 G → 俯仰梯沿旋轉後嘅豎軸平移（g_lon·55 px）；
//                   |G|²   → 色表翻檔（青／綠回收／琥珀／紅，HTML auto 閘值原樣）；
//                   車速   → **唔係輸入**（mode 7 冇食 speed，唔准私自補假輸入）。
//                 無粒子池：成幀形態係 f(bank,pitch,level,fam) 嘅純函數 ⇒ self-erase 憑證
//                 16 B（CS 嗰份係 52×28＝1.46 KB）；中央閱讀區由「幾何淨空 86 px」＋
//                 「黑像素先寫」兩條獨立閘夾住，唔靠遮罩、唔靠 alpha。
//      ⚠ 未上枱架、未計入成本：圓環恆跨行 27..439 ⇒ 單次推送 413 行＝~24.8 ms（§131
//        模型），同 CS（413..461）／CF（345..427）同級；開閘前必須先量 [FRAMESTAT]
//        render p50／[FLUSH_STAT]，唔准目測拍板。
//      接線：flush 三掛鉤 composite()（main.cpp）＋ tick／Port attach（NaviUI.cpp＋main.cpp）；
//        出货 env 恒 0，枱架 env ＝ `-gyro`／`-gyro-rdiag`（platformio.ini）。
//
#ifndef HUD_AERO_GYRO
#define HUD_AERO_GYRO 0
#endif

//
//  HUD_BLEGALAXY（P 檔背景「藍牙星系粒子流＋脈衝衝擊波」；定點、零 LVGL 物件、零 malloc）
//      0（預設）：成組唔編譯 ⇒ 出貨映像零 footprint（照 §S3／§146 口徑：閘 0 時連
//                 unused function 都唔留，先至量到「同 baseline 逐位相同」）。
//      1        ：P 檔星系上屏——36 粒軌道池、RSSI→半徑（Q4 EMA）、開普勒角速度
//                 （8 桶，T∝R^1.5）、5 品牌×6 級 RGB565 實色 LUT＋256 點 sin 表、
//                 5 秒一次血紅脈衝環（波前 60→225 px，掃過嘅粒子閃白）。
//      ⚠ **射頻只讀**：本模組絕唔發偽造配對／Continuity 廣播包（向隔籬陌路人手機派
//        配對彈窗係對第三方設備嘅無差別騷擾，屬功能紅線，規格書 §3 嗰半段已整條移除）；
//        觀察窗亦由 **TeslaSerial 唯一嗰份 scan callback** 起，唔開第三條掃描路
//        ⇒ 車況鏈匹配／燈帶順風車／scanCount 診斷喺窗入面照餵（§25 四條根因唔准翻生）。
//      ⚠ 未上枱架、未計入成本：36 粒分佈滿環帶＋脈衝接近全高 ⇒ 單次 present 照 §131
//        模型 ~20 ms 級；開閘前必須先量 [FRAMESTAT] render p50／[FLUSH_STAT]，
//        落刀次序 BG_PUSH_MIN_MS 降頻 → BG_MAX_NODES 減粒 → BG_TRAIL_N 減尾。
//        池本身 ≈ 2.3 KB DRAM ⇒ 上板睺 [MEM] max_used（§21 閘 <32 KB 照守）。
//      ⚠ **前置依賴（§153，唔係作風問題）**：P 檔背景車圖 `lv_bg_neon_car` 必須以
//        `--black-point 8` 重焗（環境漸層底 G≤8/255 ⇒ 真正 0x0000）。舊 asset 有
//        67.5% 嘅環帶像素非黑 ⇒ 閘 ②「黑像素先寫」構造上把雷達彈走，P 檔就係
//        「冇顯示雷達」呢個症狀（實測：143,516 粒環帶像素中 96,906 粒被蓋死）。
//        重焗之後仍餘 40.6% 被車身實際筆畫蓋住＝**應該**蓋住（粒子永遠喺最底）。
//      ⚠ §153 self-erase：持久鏡像（s_panelShadow／整屏 draw buffer）入面舊星像素
//        永遠冇人清 ⇒ 照 §152 星場嗰套「上幀意圖＋精確色匹配擦除＋待擦∪待畫帶聯集」，
//        每粒多 40 B 簿記（36 粒 ⇒ +1,312 B DRAM，本次實測）。
//      消費者見 src/BleGalaxyRadar.*；枱架 env ＝ `-blegalaxy`（platformio.ini）。
//
#ifndef HUD_BLEGALAXY
#define HUD_BLEGALAXY 0
#endif

//
//  HUD_CHARGE_FIELD（充電狀態全屏「能量向心匯聚粒子流」；定點、零 LVGL 物件、零 malloc）
//      0（預設）：成組唔編譯 ⇒ 出貨映像零 footprint（照 §S3／§146 口徑：閘 0 時連
//                 unused function 都唔留，先至量到「同 baseline 逐位相同」）。
//      1        ：充電版面背景上屏——40 粒向心螺旋場（r 212→90）、Q8 半徑＋Q16 角全程
//                 整數、RGB565 16 級**雙色表**（DC 冰青 0x0125→0x4FFF／AC 霓虹綠
//                 0x0161→0x27F0）、核心呼吸能量環（r 93±2 中點圓）、
//                 90²≤r²≤216² 幾何環帶閘＋黑像素先寫閘＋§152 self-erase 閉環。
//      ⚠ **AC／DC 無總線載體**：raw76 冇「充電電流類型」欄（§25⑦ 形態），本模組用
//        **功率 ≥ 25 kW 作 DC 代理**（src/ChargeEnergyField.h CF_DC_KW_Q8）。呢條係
//        文書假設、唔係實證 ⇒ 11 kW 三線慢充照綠表、21 kW 單相照綠表（唔好當「AC 上限 11」）。
//      ⚠ 未上枱架、未計入成本：場鋪滿 90..216 環帶 ⇒ present() 帶聯集行數可接近
//        433 行（§131 模型 0.06 ms/行 ⇒ ~26 ms）；開閘前必須先量 [FRAMESTAT] render
//        p50／[FLUSH_STAT]，落刀次序 CF_PUSH_MIN_MS 降頻 → CF_MAX_PARTICLES 減粒 →
//        CF_TAIL_MAX 減尾。池 40×28 B＝1,120 B DRAM＋弦表 2 KB（共用，見 HudSincos）。
//      ⚠ **P 檔仲裁**：HUD_BLEGALAXY 同開時，雷達 want-on 改食 `(gear=='P' && !充電中)`
//        ⇒ 入電即讓路（用家 2026-10-19 拍板），雷達用自己既成 level→0 淡出＋self-erase 收场。
//      ⚠ 前置（構造性，唔係作風）：P 檔背景車身圖已喺 2026-10-19 刪除 ⇒ 環帶底係真 0x0000，
//        黑像素閘先至有嘢可寫（§153 嗰场 `--black-point 8` 教訓同一條根）。
//      消費者見 src/ChargeEnergyField.*；枱架 env ＝ `-charge`（platformio.ini）。
//
#ifndef HUD_CHARGE_FIELD
#define HUD_CHARGE_FIELD 0
#endif

//
//  HUD_SLEEP_BACKOFF（§178 S1「熄屏射頻退避」——休眠路線第一刀，只動重連節流）
//      分析見 docs/sleep-mode-analysis.md：關屏而家嘅大頭電唔喺面板（0x28 已熄），
//      喺「未連線时每 2 s 起一輪 3 s 主動掃描」⇒ 射頻佔空比構造上 ≈100%。
//      0（預設）：成組唔編譯，`teslaScanAttemptGapMs()` 恆返 2000 ⇒ 重連節流同今日
//                 逐位相同（閘 0 零 footprint 口徑同 §24／HUD_AERO_GYRO）。
//      1        ：面板熄屏邊沿（`panel_off_request`，即告別圖跑完之後）喂一個旗俾
//                 車況鏈，未連線時嘅重連起掃間隔照階梯退避 2→4→8→10 s（上限
//                 `HUD_SLEEP_BACKOFF_MAX_MS`）。
//      ⚠ 呢條階梯**只影響未連線**嗰段（已連線 ⇒ 重連引擎構造上唔起掃，退避零作用）；
//        手動 `~R`（`requestReconnect()`）照舊穿透，枱架永远叫得醒。
//      ⚠ 唯一用家拍板項＝喚醒延遲：熄屏＋未連線時「上車到屏亮」最壞係階梯上限
//        （10 s）＋連結後首幀。分析報告原本提案 30 s，本批刻意收細到 10 s 先落，
//        板上量到 `wake=` 實數、用家拍板之後先准抬。
//      ⚠ 唔做嘅兩件事（各有各單）：面板 0x10 Sleep In 屬未驗硬件行為，挂 S2；
//        LedLink／debug 廣告退避屬第二條刀，唔准同本批混做一體（判詞會归唔到冧）。
//      取證行：`[SLEEP]`（格式字串只寫一次，USB＋FlightLog 兩路共用）。
//      枱架 env ＝ `-sleep`（platformio.ini）；出货 env 恒 0。
//
#ifndef HUD_SLEEP_BACKOFF
#define HUD_SLEEP_BACKOFF 0
#endif

#ifndef HUD_SLEEP_BACKOFF_MAX_MS
#define HUD_SLEEP_BACKOFF_MAX_MS 10000
#endif

//
//  HUD_DC_PROXY_KW（AC／DC 代理線：**一個數字、兩個消費者**）
//      raw76 冇「充電電流類型」欄 ⇒ 全倉只能用功率作代理。呢粒係唯一真相：
//        · src/ChargeEnergyField.h `CF_DC_KW_Q8` ＝ 背景場揀冰青／霓虹綠色表；
//        · src/NaviUI.cpp 前景功率副行＋「km」＋SOC 環刻記嘅**顏色標記**。
//      ⚠ 唔准喺任何一邊另寫 25／30／11——兩份閾值就會喺 21 kW 慢充嗰類功率上分化，
//        睇落「場係青、字係綠」（§25⑦ 形態嘅第二份真相）。
//      ⚠ 呢條係文書假設、唔係實證：實車 AC 若上到 >25 kW（11 kW 三線係常態），
//        判詞要照上枱架嘅 [CF] kw= 同充電樁實數改呢一粒，唔准改渲染層。
//
#ifndef HUD_DC_PROXY_KW
#define HUD_DC_PROXY_KW 25
#endif

#endif  // TITA_HUD_FEATURES_H
