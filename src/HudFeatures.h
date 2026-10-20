//  HudFeatures.h — 編譯期功能閘（生產面／調試面分離）
//  [紅線 §0] 預設值一定喺呢度寫死，platformio.ini 嘅 `-D` 只用嚟覆寫：`#if HUD_XXX` 對未定義
//    巨集靜靜當 0 ⇒ 一條忘記帶 `-D` 嘅新 env 會起一個冇調試面嘅映像，成輪枱架測試假綠。
//  [紅線 §0] 呢啲旗標唔影響任何訊號解碼／數據層（p[] 照解、FlightLog 照記）；走嘅只係渲染＋調試通道。
//  [紅線 §S3] 旗標 0 ⇒ 成組唔編譯，連 unused function 都唔留，先至量到「同 baseline 逐位相同」。
//
//  HUD_DEBUG_UI  1（預設）：BLE 調試面板＋BleDebug GATT（注入欄位／notify）＋開機假訊號自測
//                 ＋ `~` 串台指令通道。0：以上全部唔編譯。消費者：src/NaviUI.cpp、src/BleDebug.cpp、
//                 src/TeslaSerial.cpp。
//                 ⚠ 0 只喺 `env:esp32-s3-devkitc-1-factory` 編譯過一次 ⇒ 未上車、未實車驗證，
//                 唔好當佢係可直接出貨嘅映像。
//
//  HUD_AUX_BADGES  1：驅動模式徽章（C/S/I）＋底部能耗條；0：兩者都唔建立、唔渲染。消費者：src/NaviUI.cpp。
//                 ⚠ 預設見下方 `#define`：關咗之後舊版講能耗條／徽章座標嘅註解一律唔准再當真相。
//
//  HUD_FSD_GATE_PROBE  1：光毯每 2 秒印一行 `[S134G]`，將「點解呢一幀冇重繪」拆成三道閘嘅
//                 拒収計數：`rmove`＝死區／無移動、`rcad`＝節流、`rdefer`＝數字優先讓位。
//                 只讀計數、唔改任何決策。0（預設）：唔編譯，量測面唔進生產映像。
//                 只准喺 `env:esp32-s3-devkitc-1-probe` 開，其他 env 必須保持 0。
//
//  HUD_WIFI_CONFIG  1：手機連 HUD 熱點改配置＋經 WiFi 推 bin（OTA）。0：`HudPortal` 成段唔編譯
//                 ⇒ 冇 WiFi／WebServer／Update 依賴，方向盤長按唔會進入 config mode（配置仍由 NVS 讀）。
//                 消費者：src/main.cpp、src/HudPortal.cpp。
//  [紅線 §124] 1 ≠「常開熱點」：AP／WebServer 只喺 config mode（方向盤右鍵向左長按 ≥5 秒、P 檔靜止）
//                 先至存在，進入前會 `NimBLEDevice::deinit()` 停 BLE ⇒ 內部 SRAM 得返 ~36 KB，
//                 兩條無線棧同時養唔起；存完配置／OTA 成功即重啟，BLE 隨重啟返還。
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

//  HUD_DRAW_STATS  1：逐物件「渲染畫素」分析器（NaviUI.cpp 嘅 `naviui_attach_draw_stats()`／
//                 `naviui_draw_stats_tick()` ＋ main.cpp 兩處掛鉤）。0（預設）：成組唔編譯。
//                 消費者：src/NaviUI.{h,cpp}、src/main.cpp。
//  [紅線] 呢粒以前完全冇宣告，靠 `#if` 對未定義巨集靜靜當 0 先恰好關咗 ⇒ 檔頭 §0 講嘅就係呢類。
//                 而家 16 條 env 冇一條帶 `-DHUD_DRAW_STATS=1` ⇒ 分析器永遠唔進映像，
//                 要量先臨時落 build flag，唔准當佢已被驗證過。
#ifndef HUD_DRAW_STATS
#define HUD_DRAW_STATS 0
#endif

#ifndef HUD_WIFI_CONFIG
#define HUD_WIFI_CONFIG 1     // §124：熱點 config＋WiFi OTA（僅 config mode 存活）
#endif

//  HUD_UI_SMOOTH  1（預設）：連續量改用 `HudFollow`（按**實際 dt** 嘅指數跟隨，半衰期口徑）＋
//                 `NaviRoll` 整數滾動：pedal 功率帶高度（`s_pedal_layer`）、能耗條寬度
//                 （`s_effort_bar`，只喺 `HUD_AUX_BADGES=1` 存在）、R 檔車速數字（`s_r_speed_roll`）。
//                 0：三處全部退回改動前行為 ⇒ 一條 build flag 做 A/B，唔使改代碼。
//                 消費者：src/NaviUI.cpp。
//  [紅線] 呢個開關唔改變任何寫入節奏：60 ms 節流、`& ~1` 偶數格、gov 降檔閘、`navi_*` 讀回比較、
//                 底色層 `& ~0x1F`＋200 ms 全部照舊 ⇒ `g_navi_fullinv[]` 同 `[FLUSH_STAT]`
//                 嘅計數口徑兩邊可直接對照。
//  [紅線 §7-3] 一律唔准碰 FSD 光毯：`updateFsdGeometry`／插值／局部 memset 冇讀呢個旗標，
//                 也永遠唔准讀。
//  HUD_UI_SMOOTH_ANIM  1（預設）：白名單內嘅**小 bbox** 物件改行 LVGL `lv_anim_t`
//                 （檔位徽章縮放、溫度膠囊槽位 Y 位移）。0：兩處退回牆鐘手砌斜坡 ⇒ A/B 基線。
//                 消費者：src/NaviUI.cpp。
//  [紅線 §94] 黑名單：466×466 全屏層、大 `lv_arc`、canvas、大面積半透明漸變（`opa` 動畫）
//                 一律唔准用 `lv_anim`——full_refresh 之下每一拍都係一筆 434 KB QSPI。
//                 禁令由 `hudAnimAdmit()` 喺 `HUD_DEBUG_UI=1` 時面積守門（超格印 `!!` 並拒絕啟動）。
#ifndef HUD_UI_SMOOTH
#define HUD_UI_SMOOTH 1
#endif

#ifndef HUD_UI_SMOOTH_ANIM
#define HUD_UI_SMOOTH_ANIM 1
#endif

//  HUD_GMETER（D 檔動態 G 值球；純 raw76 推導，冇 IMU）  消費者：src/NaviUI.cpp。
//      1：車速 >25 km/h 嘅 D 檔、且光毯唔喺屏、且左後胎壓膠囊唔喺屏 ⇒ 左下角 72×72 靶心
//         （靜態兩圈＋十字）＋ 8×8 點（唯一動態物件）。0（預設）：成段唔編譯。
//  [紅線 §148] 預設 0 係用家直令（「D檔刪除左下角的 G force」），G 視覺由 HUD_CYBERSTAR 承接；
//      要重開先落 `-DHUD_GMETER=1` 覆寫，而且要連 sim 端一齊修。
//  [紅線] 用家明文「唔准 0–100 計時器」：縱向 G 由整數車速差分得出，天生係階梯 ⇒ 一次樣本只當
//      「衝量」，新鮮期過咗 target 歸零、由 HudFollow 決定幾快返中。
//  [紅線] 讓路閘：`s_fsd_opa != 0` 或 `s_tpms_cap[2]` 可見 ⇒ 唔准上屏；
//      球體必須建立喺 `s_speed_box` 之前 ⇒ 車速數字永遠贏 z 序。
#ifndef HUD_GMETER
#define HUD_GMETER 0
#endif

//  HUD_CYBERSTAR（D 檔背景「賽博空間粒子流」；定點、零 LVGL 物件、零 malloc）
//      1：粒子流上屏（Q8.8 全程整數＋RGB565 雙色 LUT＋中央禁區＋黑像素先寫＋self-erase 保前景）。
//      0（預設）：成組唔編譯 ⇒ 出貨映像零 footprint。消費者：src/CyberStarfield.*。
//  [紅線] 未上枱架、未計入成本：佢每幀 push 一條全寬 Y 帶（`CS_PUSH_MIN_MS` 節流），行數聯集
//      同 FSD 光毯同級 ⇒ 開閘前必須先量 `[FRAMESTAT]` render p50／`[FLUSH_STAT]`，唔准目測拍板。
//  [紅線 §152] 直寫場一定要 self-erase（上幀意圖＋精確色匹配擦除＋待擦∪待畫帶聯集），
//      否則持久鏡像入面嘅舊粒子永遠冇人清。
//      接線：flush 三掛鉤 composite()（main.cpp）＋ g_NaviUI 段尾 tick／Port attach；枱架 env ＝ `-cs`。
#ifndef HUD_CYBERSTAR
#define HUD_CYBERSTAR 0
#endif

//  HUD_BLEGALAXY（P 檔背景「藍牙星系粒子流＋脈衝衝擊波」；定點、零 LVGL 物件、零 malloc）
//      1：P 檔星系上屏（軌道粒子池、RSSI→半徑、開普勒角速度、品牌色 LUT＋sin 表、血紅脈衝環）。
//      0（預設）：成組唔編譯 ⇒ 出貨映像零 footprint。消費者：src/BleGalaxyRadar.*；枱架 env ＝ `-blegalaxy`。
//  [紅線] **射頻只讀**：絕唔准發偽造配對／Continuity 廣播包（向隔籬陌路人手機派配對彈窗＝
//      對第三方設備嘅無差別騷擾）；觀察窗必須由 **TeslaSerial 唯一嗰份 scan callback** 起，
//      唔准開第三條掃描路 ⇒ 車況鏈匹配／燈帶順風車／scanCount 診斷照餵。
//  [紅線] 未上枱架、未計入成本：開閘前必須先量 `[FRAMESTAT]` render p50／`[FLUSH_STAT]`；
//      落刀次序 `BG_PUSH_MIN_MS` 降頻 → `BG_MAX_NODES` 減粒 → `BG_TRAIL_N` 減尾。
//      池本身屬 DRAM ⇒ 上板睺 `[MEM]` max_used（§21 閘 <32 KB 照守）。
//  [紅線 §152/§153] self-erase 唔准省：持久鏡像（s_panelShadow／整屏 draw buffer）入面舊星像素
//      永遠冇人清 ⇒ 要用「上幀意圖＋精確色匹配擦除＋待擦∪待畫帶聯集」，每粒幾十位元組簿記。
//      黑像素先寫閘要求環帶底係真 0x0000，否則構造上把雷達彈走。
#ifndef HUD_BLEGALAXY
#define HUD_BLEGALAXY 0
#endif

//  HUD_CHARGE_FIELD（充電狀態全屏「能量向心匯聚粒子流」；定點、零 LVGL 物件、零 malloc）
//      1：充電版面背景上屏（向心螺旋場、Q8 半徑＋Q16 角全程整數、AC／DC 雙色表、核心能量環、
//         幾何環帶閘＋黑像素先寫閘＋self-erase 閉環）。
//      0（預設）：成組唔編譯 ⇒ 出貨映像零 footprint。消費者：src/ChargeEnergyField.*；枱架 env ＝ `-charge`。
//  [紅線] **AC／DC 冇總線載體**：raw76 冇「充電電流類型」欄 ⇒ 只能用功率作代理（見 HUD_DC_PROXY_KW）；
//      呢條係文書假設、唔係實證 ⇒ 11 kW 三線慢充同 21 kW 單相照落同一張色表。
//  [紅線] 未上枱架、未計入成本：場鋪滿環帶 ⇒ `present()` 帶聯集行數可接近全高（~26 ms 級）；
//      開閘前必須先量 `[FRAMESTAT]` render p50／`[FLUSH_STAT]`，
//      落刀次序 `CF_PUSH_MIN_MS` 降頻 → `CF_MAX_PARTICLES` 減粒 → `CF_TAIL_MAX` 減尾。
//  [紅線] **P 檔仲裁**：HUD_BLEGALAXY 同開時雷達 want-on 必須食 `(gear=='P' && !充電中)`
//      ⇒ 入電即讓路，雷達用自己既成 level→0 淡出＋self-erase 收场。
//  [紅線] 環帶底必須係真 0x0000（P 檔背景車身圖唔准放回環帶底），否則黑像素先寫閘冇嘢可寫。
#ifndef HUD_CHARGE_FIELD
#define HUD_CHARGE_FIELD 0
#endif

//  HUD_DC_PROXY_KW（AC／DC 代理線：**一個數字、兩個消費者**）
//      raw76 冇「充電電流類型」欄 ⇒ 全倉只能用功率作代理。呢粒係唯一真相：
//        · src/ChargeEnergyField.h `CF_DC_KW_Q8` ＝ 背景場揀冰青／霓虹綠色表；
//        · src/NaviUI.cpp 前景功率副行＋「km」＋SOC 環刻記嘅**顏色標記**。
//  [紅線] 唔准喺任何一邊另寫 25／30／11：兩份閾值會喺 21 kW 慢充嗰類功率上分化 ⇒
//      睇落「場係青、字係綠」（第二份真相）。
//      實車 AC 若上到 >25 kW，判詞要照上枱架嘅 `[CF] kw=` 同充電樁實數改呢一粒，唔准改渲染層。
#ifndef HUD_DC_PROXY_KW
#define HUD_DC_PROXY_KW 25
#endif

#endif  // TITA_HUD_FEATURES_H
