// ==============================================================================
// TITA HUD Ultra — 主程式（無 WiFi / Web / OTA，車況鏈經 CH9141 UART）
// ==============================================================================
//
// 架構定位
// --------
// 本版冇 WiFi / SoftAP / WebServer / WebOTA。資料來源只有一條：
//
//   車況（速度/檔位/里程/電量…）— 與原廠一致
//     CH9141 BLE 發射器 → UART2 (RX:5 / TX:4) → TeslaSerial 解析 TS$ 幀
//     另可經 USB CDC 注入同格式幀，供無車實測
//
//   冇導航版面（轉向/距離/路名／限速牌顯示）：導航資料源係手機通知（ANCS），
//     實車 TS$ 訊號冇對應欄位 ⇒ 冇替代來源；限速牌喺 NaviUI 恆隱藏，
//     解碼欄（car.speedLimitKmh／car.speeding）照留。
//     BLE 骨幹由 src/HudBleServer.cpp 持有（BleDebug／LedLink／發射器後備掃描靠佢）。
//
// 執行模型（比照原廠 ELF 的雙核配置）
// ----------------------------------
//   Core 0  NimBLE host     (Pri 21, 钉死 core 0) — §115：Core 0 專留蓝牙棧
//   Core 1  TaskDisplay     (Stack 8192, Pri 4) — 取用最新車況，LVGL 渲染
//   Core 1  taskReadSerial  (Stack 6144, Pri 5) — 讀取並解析車況，覆寫佇列
//     §115 調度改動：TaskDisplay 由 Core 0 移入 Core 1，同通訊鏈共核；
//     taskReadSerial 優先級 1→5（>**渲染任務**）⇒ 佇列唯一餵食點永遠唔會俾
//     渲染長突發餓死。串口/ notify 數據由 UART ISR＋BLE host 緩衝，任務嘅
//     每輪工作有界（drain available + 非阻塞 tick）， Blocking BLE 呼叫喺
//     Blocked 狀態唔食 CPU ⇒ 搶返嚟嘅係 µs 級時間片，唔傷 62.5Hz 幀距。
//   兩者以深度 1 的 xQueue 通訊（永遠只保留最新一筆，避免畫面落後）
//
// 明確不在架構內（勿重新引入）
// --------------------------
//   WiFi / WebServer / DNSServer / HTTPClient / ArduinoOTA / Update
//   → 呢啲網路／OTA 元件一律唔准再出現在建置
//
//   注意：<Preferences.h> 仍在架構內（僅用於讀取發射器 MAC），
//   它只是 ESP-IDF NVS 的封裝，不會拉入網路棧。
//
// ==============================================================================

#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include "Tita_CO5300.h"
#include <lvgl.h>
#include "HudBleServer.h"
#include "TeslaSerial.h"
#include "NaviUI.h"
#include "AeroGyro.h"        // HUD_AERO_GYRO 姿態環模組（§172；flag 0 時係空頭，零 footprint）
#include "BleGalaxyRadar.h"   // §151 HUD_BLEGALAXY P 檔星系雷達（flag 0 時零 footprint）
#include "ChargeEnergyField.h" // §170 HUD_CHARGE_FIELD 充電向心能量場（flag 0 時零 footprint）
#include "BleDebug.h"
#include <Preferences.h>
#include <esp_heap_caps.h>
#include "HudConfig.h"    // §124 用家設定（NVS）＋ config 頁資料源
#include "HudPortal.h"    // §124 熱點 config＋OTA（HUD_WIFI_CONFIG=0 時成段唔編譯）
#include "FlightLog.h"
#include "lv_bg_farewell.h"   // §96② 落車告別圖素材（§101③ 365×446 RGB565，crop 起點見此 .h）
// 版本／建置編號：讀取映像內 app_desc.version（格式 `<version>+b<build>`，
// 由建置程序寫入固定偏移 0x30）。見下方 setup() 的開機橫幅。
#include <esp_ota_ops.h>

// ------------------------------------------------------------------------------
// FlightLog：把後續所有 Serial 輸出同時鏡射到板載 flash（實車調試用）
// ------------------------------------------------------------------------------
// 必須放在**所有 #include 之後**：#include <Arduino.h> 會宣告全域物件
// `HardwareSerial Serial;`，若在此之前就改掉 Serial，那行會變成重複定義。
// 詳細理由見 src/FlightLog.h 的「使用方式」。
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

// LVGL 實際推送到面板嘅**筆數**（pushes）同完整螢幕幀計數（frames）—— 供 [UI]／喚醒閘量測。
// g_lvFlushCount: **真係推出去**嘅筆數（§99 口徑變更，唔再係 QSPI 分塊 chunks）
//   · 非合併模式：每區一筆 ⇒ 同舊版「flush_cb 呼叫次數」一致。
//   · HUD_MERGED_FLUSH=1：一幀只喺 `is_last` 推一筆 bbox ⇒ 每幀 +1；中途抄檔入陰影
//     而冇推送嘅區 **+0**。呢個先係 §97 喚醒閘（「有冇新幀真係上屏」）要嘅語義。
// g_lvFrameCount: 完整螢幕幀刷新次數（frames，透過 lv_disp_flush_is_last 判定）
static volatile uint32_t g_lvFlushCount = 0;
static volatile uint32_t g_lvFrameCount = 0;

#define SCREEN_WIDTH  466
#define SCREEN_HEIGHT 466

// ==============================================================================
// 1:1 逆向自原廠韌體 ELF (0x42011f17..0x42011f55 / 0x420151b0 / 0x42014ea8)
// ==============================================================================
#define AMOLED_PWR_PIN 18  // 螢幕供電/背光開關 (原廠: 0x420151b2)
#define AMOLED_RST_PIN 9   // 螢幕硬體復位 RST (原廠: 0x42011f4d)
#define AMOLED_CS_PIN  14  // QSPI 片選 CS (原廠: 0x42011f23)
#define AMOLED_SCK_PIN 7   // QSPI 時鐘 SCK (原廠: 0x42011f21)
#define AMOLED_D0_PIN  8   // QSPI 數據 D0 (原廠: 0x42011f1f)
#define AMOLED_D1_PIN  13  // QSPI 數據 D1 (原廠: 0x42011f1d)
#define AMOLED_D2_PIN  6   // QSPI 數據 D2 (原廠: 0x42011f1b)
#define AMOLED_D3_PIN  12  // QSPI 數據 D3 (原廠: 0x42011f17)

#define PAIR_BTN_PIN   47  // 配對/重置按鍵 (原廠: 0x42014e60)

Arduino_DataBus *bus = new Arduino_ESP32QSPI(AMOLED_CS_PIN, AMOLED_SCK_PIN, AMOLED_D0_PIN, AMOLED_D1_PIN, AMOLED_D2_PIN, AMOLED_D3_PIN);
// 1:1 原廠 ELF (0x42011f3c / 0x42011f55): col_offset1 = 6, row_offset1 = 0
Arduino_GFX *gfx = new Tita_CO5300(bus, AMOLED_RST_PIN, 0 /* rotation */, false, SCREEN_WIDTH, SCREEN_HEIGHT, 6, 0, 0, 0);


// LVGL 雙緩衝顯存 (配置在 8MB Octal PSRAM 中)
static lv_disp_draw_buf_t draw_buf;
static lv_color_t *buf1;
static lv_color_t *buf2;

// 0 = 預設（PSRAM 滿屏雙緩衝）；>0 = 強制內部 SRAM 繪圖緩衝、指定行數（A/B 量測用）
#ifndef HUD_DRAW_BUF_LINES
#define HUD_DRAW_BUF_LINES 0
#endif

// ★ 殘影驗證器（ghost verifier）：1 = 在 PSRAM 另外維護一份「影子面板」，
//   由每次 flush 的區域重組出「我們認為面板現在長什麼樣子」，並在輸入靜音
//   （車輛狀態 500 ms 沒變）時**強制整屏重繪**取得真值，逐像素比對兩者。
//   目的：把「縮小 invalidated 區域」這條優化從「必須用眼睛看螢幕」變成
//   「`[INVCHK] diff=0` 才算過」的機器守衛——任何漏繪都會以**座標**形式露出來。
//   成本只活在驗證版：影子面板 2 × 434 KB PSRAM ＋每秒一次全屏重繪。
#ifndef HUD_INV_VERIFY
#define HUD_INV_VERIFY 0
#endif

// ==============================================================================
// §99 「一幀一筆 bbox」合併推送（`HUD_MERGED_FLUSH`）
// ------------------------------------------------------------------------------
// 痛點兩條，唔係同一件事，唔准用同一招混住解：
//   (1) 撕裂／拼接：`HUD_FULL_REFRESH=0` 時 LVGL 8.3 係「渲染完一區即刻推一區」
//       （`lv_refr_join_area` **只合併互相重疊嘅區**，唔重疊就分幾筆推），
//       枱架實測 1.28 筆/幀、區間渲染等待（面板「A 新 B 舊」同時可見嘅窗口）
//       中位 22–23 ms、最大 492 ms。
//   (2) 花屏（碎塊／雜色噪點）：呢個同撕裂無關——見下方「前提②」。
//
// 做法（唔改 LVGL 源碼，喺我哋嘅 flush_cb 度做）：
//   ① 每區照舊由 LVGL 渲染落 draw buffer（區起點對齊）；我哋喺 flush_cb 將佢
//      **原樣抄入 PSRAM 陰影全幅圖**（= 我哋認為面板而家應該長嘅樣子），
//      再將該區併入本幀外接矩形；
//   ② 只有 `lv_disp_flush_is_last()`（本幀最後一區）先真係推**一次**，推嘅係 bbox；
//      其餘區即刻 `lv_disp_flush_ready()` 令 LVGL 繼續渲染下一區（抄檔係 memcpy，
//      唔使等匯流排）。
//   ⇒ 一幀**只有一筆**推送 ⇒ 構造上冇拼接窗口（同 full_refresh 一樣嘅保證）；
//     而推送面積 = 本幀所有髒區嘅外接矩形 ⇒ 局部變動先至有得慳。
//
// ⚠ 硬件層嘅硬限制（唔知就當自己「一幀一筆」咁報，係假報）：
//   CO5300 收到 0x2C（RAMWR）之後，面板指標由視窗左上開始**逐像素自動遞增**，
//   行尾直接落去下一行同一個 x。所以「一個視窗 ＋ 一段連續記憶體」先係真正一筆；
//   而陰影圖嘅行距係 466（全幅），bbox 窄過 466 時嗰段記憶體**唔連續**
//   （每行之間夾住 466−bw 個屬於視窗以外嘅像素）⇒ 只能：
//     · 全寬（bw==466）：視窗一次＋`draw16bitRGBBitmap` 一筆過 ⇒ 同今日全刷一樣平；
//     · 其他：視窗一次＋**逐行** `writePixels`（行數＝bh，每行一次 CS＋cmd/addr）。
//   逐行有固定開銷（枱架要量：`rows=` 欄），所以 bbox 唔係越小越抵——
//   `mf_push_bbox()` 因此有第三條出路：面積大過全屏 60% 就索性推**成個屏**
//   （一筆過、零逐行開銷），慳唔到就唔好賠上額外成本。
//   ⚠ 呢個都係点解 §99-B（canvas 收細到實際幾何、唔好成日弄污 466×466）先至係
//     真正嘅槓桿：光毯條帶係「全高 × 窄」，逐行推送開銷最大、面積慳最少嘅形態。
//
// 前提（缺一不可，唔准只改旗標）：
//   ① 陰影圖要容得下一整屏 ⇒ 434 KB PSRAM。攞唔到 ⇒ 自動退回 `full_refresh=1`
//      並喺開機印一行（唔准靜默降級）。
//   ② **每個髒區必須可以獨立由零重建** ⇒ 屏底要唔透明。若屏底 `bg_opa=TRANSP`，
//      髒區內冇物件覆蓋嘅像素會讀到 buffer 入面「上一區留低喺同一塊緩衝、
//      但對應唔同螢幕位置」嘅像素 ⇒ 就係用家見到嘅碎塊／雜色。
//      見 `NaviUI::init()` 嗰行顯式 `lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0)`。
//      （`full_refresh=1` 之所以「睜眼睇住都冇事」，係因為佢每幀都重建成幅畫面，
//        緩衝內容永遠係完整一幀 ⇒ 呢類依賴舊像素嘅 bug 被掩蓋咗。）
//   ③ 全幅物件（466×466 光毯 canvas、背景圖）喺 visible 時會把 bbox 撐到接近整屏，
//      所以真正收益要等 §99-B「canvas 收細到實際幾何 bbox」落地；
//      `[FSD86] bb=` 就係為呢一步取實數（枱架預測：光毯實際幾何只係 37.1%–68.5% 全屏，
//      而且 y 恒全高 ⇒ 收嘅係寬度，466→173 最斜／319 最壞，唔係「收成一细塊」）。
//   ④ 量測口徑要改：`[FLUSH_STAT]` 嘅 `n=`／`px_sum=` 而家計「真係推出去」嘅筆數
//      同一筆嘅面積，`reg=`／`regmax=` 先係本幀區數 ⇒ 同 full_refresh 版直接比較；
//      `rows=` 係逐行推送嘅行數（每行一次 CS ⇒ 開銷可见）、`all=` 係「估到逐行唔抵，
//      索性推成個屏」嘅幀數；`[FR_FRAME] gap_max` 應該恒 0（一幀一筆 ⇒ 冇區間等待）。
//      呢個「0」就係冇撕裂嘅正面證據，唔使靠肉眼。
//   ⑤ ⚠ 陰影抄檔本身有代價，唔計佢就係自欺：每一區要 PSRAM→PSRAM memcpy
//      （讀 draw buffer ＋寫陰影 = **2×bytes** 行車在同一條 OPI PSRAM 總線上）。
//      以本板 PSRAM 實際複製吞吐 ~20 MB/s 計（保守值，同 `t_sum` 一齊校），
//      再擺 `tools/fsd_bbox_sim.py` 實測嘅光毯幾何 bbox（y 恒 0..465 = 全高，
//      x 由 147 漲到 319，即 173×466 最斜 ～ 319×466 最壞）：
//        · 整屏一幀：434 KB×2 ⇒ 抄檔 ~43 ms ＋推送 ~11–27 ms ⇒ **比今日 full_refresh 貴**；
//        · 最斜 173×466＝80,618 px（37.1% 全屏）：抄檔 ~16 ms；推送按成本模型行 C 逐行
//          （466 行 × ~15 µs ＋ 80,618×2 B ÷ 20 MB/s ≈ 15 ms）⇒ 合計 **~31 ms**，
//          而今日 full_refresh 只係推送 ~21.7 ms（無抄檔）⇒ **仍然貴**；
//        · 300°/360°（68.5%）模型直接判 B「索性全屏」⇒ 抄檔＋全幅推送，更貴。
//      ⇒ 換言之：合并推送慳到嘅係「推送」嗰截，但佢要拿「抄檔」嗰截去換，而本板
//        兩截同量級 ⇒ 呢條路而家**唔係省電招，係結構招**（見下面 (a)(b)）。
//      ⇒ 所以 `HUD_MERGED_FLUSH` **預設 0**，呢條路只喺台架用 mf env 量，
//        唔准未有數就當優化交付。佢真正嘅價值有兩樣：
//          (a) 令 `full_refresh=0` 都**構造上唔會拼接**（撕裂同花屏分家處理）；
//          (b) 提供「陰影 == 面板」呢個不變量，日後要落地面板局部更新（真省電）就一定要有。
//        而「省電」呢條槓桿本身仍然係 §99-B：**唔好把 466×466 全幅物件弄污**
//        （光毯 canvas／背景圖收到實際幾何、`bb=`／`bbw=` 取實數），
//        因為 reg/幀≈1 ＋ 面積細 ⇒ 現行逐區推送已經係一幀一筆，根本唔使合併。
// ==============================================================================
// ==============================================================================
// §107 時間維度：合併推送＋rounder 全寬鎖 ⇒ 局部刷新正式接管（2026-10-11）
//   §99 時 mf 只係台架結構招（partial-X bbox 有凹口風險、抄檔成本又抵返）。
//   §106g/h 定咗治理規則（**所有直接推送必須 X=0..465 全寬，只准裁 Y**）之後，
//   rounder_cb 將每個髒區鎖成全寬＋偶數 Y：
//     · 推送形態 ≡ §106h Y-band（陰影行距 466 == 區寬 ⇒ 天然連續、免 staging）；
//     · 一幀一筆嘅構造保證唔變（係 is_last 先推合併 bbox）；
//     · 渲染成本由「整屏 217k px（~116 ms）」跌到「全寬 h 行」⇒ 功率帶／AP 頂帶
//       等低频跳色嘅更新從「每秒幾步」升到同 LVGL 節拍同步（60Hz 結構上可达）。
//   full_refresh=1 保留作降級路徑（陰影攞唔到／`HUD_MERGED_FLUSH=0` env 重編）。
// ==============================================================================
#ifndef HUD_MERGED_FLUSH
#define HUD_MERGED_FLUSH 1
#endif

// ==============================================================================
// §127 Exp-A：`HUD_SHADOW_DIRECT`——陰影面板 = LVGL 唯一 draw buffer（direct_mode）
// ------------------------------------------------------------------------------
// 痛點：合併推送（§99/§107）每幀要付「陰影抄檔」——LVGL 渲染入 draw buffer，
//   flush_cb 再逐區 memcpy 入陰影（讀＋寫 2×bytes 行同一條 OPI PSRAM 總線，
//   全屏 ~43 ms）。但 draw buffer 而家已經係**整屏大細**（466 行雙緩衝 868 KB），
//   陰影再佔 434 KB ⇒ 1.3 MB PSRAM 做緊兩份重疊職責。
// 做法（LVGL 8.3 原生 `direct_mode`，唔改 LVGL 源碼；源碼實證）：
//   · `lv_refr.c:638-652`：direct_mode 之下 `buf_area`=整屏、`clip_area`=髒區
//     ⇒ 渲染**直接寫入緩衝嘅絕對座標**（像素 (x,y) 就係 buf[y*466+x]）；
//   · ⇒ draw_buf 直接指陰影（單緩衝 buf2=NULL）、full_refresh=0、rounder 照鎖全寬；
//   · flush_cb 抄檔循環整個消失：is_last 時由 `inv_areas`（join 後嘅本幀髒區清單）
//     反推 bbox，寫回 DCache 後照 `mf_push_bbox` 推一筆（推嘅本來就係陰影 ⇒ 零改）。
// ⚠ 坑（全部有源碼根據，唔係推測）：
//   ① direct_mode 之下 flush_cb 收到嘅 `area` 恒係**整屏**、`color_p` 恒係**基址**
//      （lv_refr.c:1302 傳 `draw_ctx->buf_area`/`draw_ctx->buf`）⇒ 舊「逐區 join bbox」
//      口徑失效，bbox 一定要從 inv_areas 反推，唔准用 area 參數（用咗就恒全屏）。
//   ② `_lv_inv_area`（lv_refr.c:212）喺渲染期間拒絕任何髒區修改 ⇒ inv_areas
//      喺 flush 時就係本幀完整清單，冇「渲染中補髒」漏網（LVGL 會 log error，
//      我哋嘅代碼本来就要遵守呢條紀律）。
//   ③ 髒區清單溢出（>LV_INV_BUF_SIZE）時 LVGL 直接落**整屏**一條（:255-257）
//      ⇒ 反推出嚟嘅 bbox 自動變全屏，推送與陰影同步降級，唔會推少。
//   ④ 單緩衝 ⇒ 渲染下一區前要等上一筆 flush 返嚟（lv_refr.c:709）；我哋 flush_cb
//      係同步推送＋即刻 `lv_disp_flush_ready` ⇒ 構造上唔會 deadlock。
//   ⑤ 充電環（canvas 已摘走、LVGL 唔畫）保護要改時機：舊路徑喺抄檔**前**複寫入
//      區 buffer；direct 無抄檔 ⇒ 改喺 is_last 推送**前**將環像素複寫入陰影 bbox 行，
//      再寫回、再推（§106b 教訓平移，唔准省略）。
// 紅線自查：一幀一筆構造唔變（紅線 1）；只推全寬 Y-band／全屏（治理規則照守）；
//   屏底 COVER 前提照用（陰影就係渲染底，花屏風險同 mf 同一個口徑）。
// 對帳口：同 mf env 逐變數對照——`t_sum=`／`px_sum=` 口徑唔變（仍計真推送）；
//   幀時間睇 `[UI] fps=` 同 `[FREEZE]` 嘅 refr 段；`n=` 應該 ≈ mf（一幀一筆）。
// ⚠ 預設 **0**：產線（default／lean／mf／navi）一個 bit 冇改；只喺
//   `env:esp32-s3-devkitc-1-sd` 開。枱架未跑對帳之前，呢條路唔准交付。
// ==============================================================================
#ifndef HUD_SHADOW_DIRECT
#define HUD_SHADOW_DIRECT 0
#endif
#if HUD_SHADOW_DIRECT && !HUD_MERGED_FLUSH
#undef HUD_SHADOW_DIRECT
#define HUD_SHADOW_DIRECT 0
#warning "HUD_SHADOW_DIRECT 係合併推送嘅子模式（靠陰影==面板不變量）；HUD_MERGED_FLUSH=0 時強制熄滅"
#endif
#if HUD_SHADOW_DIRECT && HUD_INV_VERIFY
// 殘影驗證器假設「flush_cb 逐區抄檔」先至守得住 shadow；direct 模式陰影就係渲染底，
// 對帳語義唔同 ⇒ 寧願熄驗證器，唔准靜默半開（同 s_panelTruth 失敗收口同一口徑）。
#undef HUD_INV_VERIFY
#define HUD_INV_VERIFY 0
#warning "HUD_SHADOW_DIRECT 與 HUD_INV_VERIFY 互斥 => INV_VERIFY 強制 0（驗證器要另外改寫先適用 direct）"
#endif

// 合併推送揀邊條推法，用**成本模型**估，唔准用「bbox 細就一定慳」呢種直覺：
//   逐行推送嘅成本 = 行數 × 每行事務開銷 ＋ bytes ÷ 匯流排吞吐
//   成個屏嘅成本　 = 434 KB ÷ 匯流排吞吐（一筆過，冇逐行事務）
//   ⇒ 殺死收益嘅係**行數**（bh），唔係面積：光毯條帶正正係「全高 466 行 × 窄」，
//     行數同全屏一樣多、bytes 又只少一截 ⇒ 逐行反而更貴。所以呢度係估兩條邊平，
//     邊條平行邊條（`mf_push_bbox` 回傳真 bytes，`rows=`／`t_sum=` 落盤對帳）。
//   ⚠ 呢個模型**唔計陰影抄檔**：抄檔係「開咗 HUD_MERGED_FLUSH 就要付」嘅固定成本，
//     同揀邊條推法無關（見上面 ⑤）；呢度只喺「已經要抄檔」嘅前提下選推送形態。
// ⚠ 呢兩個數係**起手 estimate**，唔係實測：
//   · HUD_MERGED_BUS_BYTES_PER_US：QSPI 4 線 @80 MHz 理論 40 MB/s，但本板實測
//     一筆全屏 27–170 ms（遠大於 10.9 ms 硬下限）⇒ 實際有效吞吐俾 PSRAM 讀＋
//     每 1024 px 一次 DMA 釘死。用 20（即 20 MB/s）做保守值，枱架用 `t_sum` 校。
//   · HUD_MERGED_ROW_XACT_US：一行 = 一次 CS＋cmd/addr＋DMA poll。冇計時器量過，
//     依 15 µs 估（同 2 KB chunk 嘅 poll 同量級）。枱架判詞：`rows=` 大同時 `t_sum=`
//     比 default 大 ⇒ 估低咗，調高呢個數（或乾脆停用路徑 C）。
#ifndef HUD_MERGED_BUS_BYTES_PER_US
#define HUD_MERGED_BUS_BYTES_PER_US 20u
#endif
#ifndef HUD_MERGED_ROW_XACT_US
#define HUD_MERGED_ROW_XACT_US 15u
#endif

// 本幀**髒區數**（`reg=`）：兩條模式都要計，唔准只喺合併模式先有呢欄。
// 點解呢個數最要緊：佢決定 §99 有冇存在價值——
//   · reg/幀 ≈ 1 ⇒ 現行逐區推送本來就係「一幀一筆」，冇拼接窗口 ⇒ 合併推送
//     要付嘅陰影抄檔（見上面 ⑤）根本買唔到嘢，應該停用；
//   · reg/幀 明顯 >1 ⇒ 先有「A 新 B 舊」窗口，先值得為一幀一筆付抄檔代價。
// ⇒ 所以量產路徑都留緊呢個計數（一次 `++` 加一次 min/max，成本可忽略），
//   判詞唔使改旗標、用 default 映像插線睇 `[FLUSH_STAT] reg=` 就讀到。
static uint32_t s_reg = 0, s_reg_sum = 0, s_reg_max = 0;
#define MF_REG_SUM ((unsigned)s_reg_sum)
#define MF_REG_MAX ((unsigned)s_reg_max)

#if HUD_MERGED_FLUSH
// 本幀外接矩形（空＝x2<x1；LVGL 每幀最後一區推完必須清返空）
static lv_area_t s_mf_bbox = {0, 0, -1, -1};
// 逐行開銷／降返全屏嘅計數（窗口累加，1 s 一行讀完清零）
static uint32_t  s_mf_rows = 0, s_mf_rows_sum = 0, s_mf_all = 0;
#define MF_ROWS_SUM ((unsigned)s_mf_rows_sum)
#define MF_ALL_N    ((unsigned)s_mf_all)
#else
// 冇合併：`rows=`／`all=` 恒 0，意即「呢條映像唔適用呢欄」——
// 留低欄位而唔係用 #if 拆兩份格式字串，避免兩條映像嘅日誌口徑唔同、
// 主機端對帳腳本要寫兩個 branch。
#define MF_ROWS_SUM 0u
#define MF_ALL_N    0u
#endif

// 合併推送嘅判詞欄（`reg=`／`rows=`／`all=`）要睇到，就得靠 `[FLUSH_STAT]` 呢行。
// ⚠ §98 已證：`FLIGHTLOG_ENABLE` 喺 default／mf env 都**冇定義** ⇒ 呢行預設嗰條
//   `flightLogPrintf` 係啞嘅（編譯期就冇掛），USB 端自然乜都睇唔到。
//   唔准為咗睇數而喺 default env 補 `-DFLIGHTLOG_ENABLE=1`（flash 寫入正正係卡屏嫌疑人，
//   補落去 default vs lean 呢輪 A/B 即刻報銷）。
// ⇒ 所以用**獨立旗標**將呢一行多照一份去 Serial：預設跟 `HUD_MERGED_FLUSH`
//   （只有 mf 條映像會鏡像），default／lean 行為逐位元唔變。
//   代價要寫明：呢個 1 Hz 寫入喺渲染路徑（flush_cb 內）。本專案已
//   `Serial.setTxTimeoutMs(0)`（main.cpp:1858）⇒ 環滿即**丟行**，唔會 stall 任務；
//   所以風險係「呢行偶爾唔齊」，唔係「卡屏」。要最乾淨嘅 `t_sum=` 對照就唔好插 USB，
//   或者改睇 flash 版（`-DFLIGHTLOG_ENABLE=1`）。
#ifndef HUD_FLUSH_STAT_SERIAL
#define HUD_FLUSH_STAT_SERIAL HUD_MERGED_FLUSH
#endif

// ============================================================================
// §優化#4 渲染量測基建（2026-10-14 Batch 1）
// ----------------------------------------------------------------------------
// 動機（審計 P-5）：現有取證全部係「每秒彙總」＋「最差一筆」⇒ 只能回答
//   「平均幾貴」同「最壞幾長」，答唔到流暢度真正嘅問題「分佈點喺邊」。
//   實例：§141 嘅 default vs `-sd` 對帳用 114/123/141 ms 三個樣本講 −24%，
//   而 [FREEZE] 只喺 ≥300 ms 先開口 ⇒ 中段（60–200 ms）嗰一大段完全係黑盒。
// 本節加兩條分佈＋一條「真幀率」：
//   ① render=  每**有畫嘅**一輪 `lv_timer_handler()` 耗時 µs 直方圖（p50/p95/max/mean）
//              —— 呢個先係「UI 任務食咗幾多 CPU」嘅直接量化（用家方向 #4 原話）。
//   ② period=  相鄰兩次「真係推出去嘅幀」之間嘅 ms 直方圖 ⇒ 面板實際更新間距，
//              「掉幀／卡一格」喺呢度現形（亦係提議 #3 消除節拍 aliasing 嘅判詞欄）。
//   ③ miss33=  period >33 ms 嘅幀數（即低于 30 fps 嘅帧距），一個數就係流暢度評分。
// 口徑定義（唔准同其他欄混淆）：
//   · 「有畫嘅一輪」= 本輪 LVGL 有髒區、行咗 `_lv_disp_refr_timer()` 並回過
//     `monitor_cb`（`lv_refr.c:351` 只喺 `inv_p!=0` 先回呼 ⇒ 唔會將「空轉」計入 p50）。
//   · render 嘅分佈窗口係 `lv_timer_handler()` 全程（含 flush_cb 內嘅抄檔＋推送），
//     所以佢 ≥ [FLUSH_SEG] 嘅 copy+push 總和；blit 段要用 `render − copy − push` 反推
//     （§131 已經噉做，呢度唔重複拆段，只補分佈）。
//   · 空轉輪（冇 monitor_cb 回呼）另外計 `idle_n=`：佢哋代表「tick 有跑但冇嘢畫」，
//     idle_n 大而 fr 細 ⇒ 遞交端冇嘢俾 LVGL（查 NaviUI 閘／[S134G]），唔係渲染慢。
// ⚠ 治理：直方圖樣本本身只係「一次 micros() − 一次比較 ＋ 一次自增」（每幀 <1 µs），
//   但**印行**係 USB 寫入 ⇒ 全部收喺 `HUD_FRAME_STAT`，預設跟 `HUD_RENDER_DIAG`
//   （出廠 default／lean／mf／sd／gov 五條 env 全 0 ⇒ 編譯期就冇呢段代碼）。
//   百份位係**桶邊界**（對數級距，唔係線性插值）⇒ 讀作「p50 ∈ (前一格, 呢格]」，
//   唔准當精確值同別人嘅毫秒位對齊。要更幼就加桶，唔准改口徑。
// ============================================================================
#ifndef HUD_RENDER_DIAG
#define HUD_RENDER_DIAG 0
#endif
#ifndef HUD_FRAME_STAT
#define HUD_FRAME_STAT HUD_RENDER_DIAG
#endif

// 陰影面板：合并推送靠佢維持「面板而家應該係乜」呢個不變量，
// 殘影驗證器靠佢做逐像素對帳 ⇒ 邊個要就分配，兩邊共用同一塊（唔准分兩次 malloc）。
#if HUD_INV_VERIFY || HUD_MERGED_FLUSH
static uint16_t *s_panelShadow = nullptr;   // flush 區域重組 → 我們以為面板的樣子
#define PANEL_PX (SCREEN_WIDTH * SCREEN_HEIGHT)
#endif
#if HUD_INV_VERIFY
static uint16_t *s_panelTruth = nullptr;    // 強制全屏重繪之後的樣子（真值）
static bool s_primed = false;               // 影子是否已被一次全屏重繪填滿
#endif

// FreeRTOS 雙核通訊佇列 (比照原廠 0x3fca93c8)
static QueueHandle_t s_telemetryQueue = nullptr;

// TS$ 套用節流（跳幀／合併）：
//   連續數值（speed / radarDistanceM / steeringAngle / SOC…）最快每 HUD_TELEM_APPLY_MIN_MS
//   才套用一次到 UI；其間到達的更新封包被佇列覆寫合併，只保留最新值。
//   效果：把「25 Hz 車速流逐個數值失效重繪」壓到 ≤20 Hz 資料驅動重繪，
//   直接降低 QSPI 推屏頻率（全螢幕 434 KB @ 80 MHz 有 ~43 ms 硬下限）。
//   事件欄位（檔位／HOLD／車門／轉向／AP／連線／單位／錯誤碼）不受限，即時套用——
//   呢啲先係安全相關、而且本身already觸發大面積層切換。
//   §124：呢個節拍（預設 50 ms）升做 NVS 設定 `telem_ms` ⇒ 使用點食
//         `hudCfgTelemApplyMinMs()`；其餘節拍檔（P 檔／充電／熄屏）照舊寫死。

// 「一幀一推」＝**預設開**：
//   開：同一幀幾個不相交髒區合併做一筆整屏推送 ⇒ Δflush/Δframes 恆等 1.000，
//       構造上唔可能出现「面板上 A 區新、B 區舊」嘅撕裂。
//   關（逐區推送）：枱架實測同一場景平均 1.28 次 flush/幀，區間渲染等待
//       （面板上「A 新 B 舊」同時可見嘅時間）中位 22–23 ms、最大 492 ms，
//       超過一個掃描週期嘅屬肉眼可見撕裂；fps 差異則喺量測噪音內
//       （兩者都俾 ~1 Mpx/s 嘅渲染＋推屏吞吐上限釘住）。
//   要對比量測：`-DHUD_FULL_REFRESH=0`。
#ifndef HUD_FULL_REFRESH
#define HUD_FULL_REFRESH 1
#endif

// ==============================================================================
// 顯示電源政策：熄屏／喚醒／日夜亮度
// ------------------------------------------------------------------------------
//   常數以本檔為單一真相；亮度／門檻一律喺度改。
//   四條熄屏證據（全部都要「P 檔＋速 0」或「完全無封包 ≥3 min」呢類正向證據，
//   行車中永不熄屏 —— 安全紅線）：
//     ① 斷流 ≥8 s ＋ P 檔静止              → 離車／發射器断电
//     ② 完全無封包 ≥180 s（唔使等 P 證據） → 車輛已休眠、殘值過期
//     ③ 封包照送但**內容指紋凍結 ≥120 s** ＋ P 檔静止
//        → 車機螢幕關咗但 App 仍喺背景輪詢同一份快照相
//     ④ 見過「開門→全部關門」嘅落車邊沿，之後 ≥45 s 冇再開門、
//        一直 P 檔靜止、內容指紋亦冇變 → 判定人已離開、車輛進入待機（③ 嘅快速版）
//   喚醒硬性條件：封包仲 fresh 而門開住 ⇒ **永不熄屏**（上車／落貨／等人）。
//   亮度：大燈亮起（car.isHeadlightOn／lightSwitch，來源 raw76）或夜間時間窗 → 75；
//   白天無大燈 → 200；熄屏 → 0 ＋ 面板 Display OFF(0x28)。
//   車機螢幕 fresh 時用**車燈＋車機主題**分早／晚兩個模式（§93）：
//   晚上（亮燈 OR isDarkMode）＝車機亮度 ×2、托底 75；早上＝車機亮度 ×2 **+56**、托底 200。
//   取證行加 `ls=`（lightSwitch 原值）＋`dm=`／`su=`（§93 判據來源欄）。
// ==============================================================================
// §124：以下旋鈕由 `#define` 升做 NVS 設定（src/HudConfig.cpp 係**單一真相**，
//   含每項嘅 min/max/預設）。預設值逐項等於原本寫死嘅數 ⇒ 新板行為零變化。
//   生效時機＝開機（config 頁 save 完即重啟），使用點一律食 hudCfg()／helper。
#define HUD_DISP_MODE_LOG_MIN_MS 1000u  // 淨日夜判據邊沿（亮度冇變）嘅 [DISP] 行節流

// ==============================================================================
// §96 落車告別圖（熄屏前 5 秒）
// ------------------------------------------------------------------------------
//   口徑：**熄屏嘅「決定」一字不改**——上面四條證據＋`displayOn` 閘照原樣跑，
//   只係将「熄屏嘅動作」（0x51=0 ＋ 0x28）延後 5 秒，期間擺一張告別圖。
//   方向性：告別階段只准**延後**熄屏，唔准提早；期間任何喚醒證據
//     （`screen_off` 變 false：開門／封包先返／檔位郁／§95 哨兵閃動）⇒ 即時取消，
//     螢幕即刻返還正式 UI。
//   安全：告別圖只喺「已经判定要熄屏」之後出現，而熄屏本身有「行車中永不熄屏」
//     紅線撐住 ⇒ 行車中結構上睇唔到告別圖。
//   一次性：一次「亮屏→熄屏」只 show 一次（`s_farewell_armed`）⇒ 5 秒完結後
//     照原路徑落熄屏指令，唔會循環重show、把面板永久拖喺亮。
//   素材：src/lv_bg_farewell.c（§118 換圖：新 neon 側視車身，430×325 RGB565 TRUE_COLOR，
//     279,500 B flash；舊 §101③ 365×446／325,580 B）。來源
//     `assets/farewell_neon_v2_src.png`（1536²，近黑底）→ LANCZOS 0.28 → 近黑地板
//     （max<28 ⇒ 純黑，令圓幕無縫＋俾 bake 工具削邊）→ 無損 crop（起點 x=0,y=105）
//     ⇒ 擺位 (18,78)：車身帶中心 y≈232 ≈ 屏心 233，左右各留 18 px 圓幕餘量。
//   §120 動畫（用家規格；v2 按「彩色外框好卡～吾用 24 段的方法～參考充電動畫」重做）：
//     ① **彩色外框＝連續掃描**（同充電環彗星同一節奏口徑：填滿邊緣每 tick 連續推进，
//        唔係逐段「啪」）：sweep_end = 270° + _elapsed×360°/5000 ms_ ⇒ 16 ms tick
//        每幀 ~1.15°（r232 周長上 ~4.7 px 步），5000 ms 恰好填滿一圈 ⇒ **填滿即熄屏**。
//        色相由 72 片×5° 切片分擔（0°→360° 一圈彩虹；5° 色阶肉眼唔會睇到格），
//        每片一個**只佔自身外接矩形**嘅自繪 box（create_arc_helper 口徑）＋
//        DRAW_MAIN lv_draw_arc(start..live_end)：每 tick 淨得「頭片」live_end 變
//        ⇒ 只髒佢幾十×十幾 px，其他 71 片寫入為零（寫只變更紅線）。
//        外緣 r=232、筆畫帶 [224,232]（紅線：唔准超出圓幕，同充電環 R_OUT 232 黐邊）。
//        ⚠ live_end<=start 嘅空切片必須早退：LVGL 8 把 start==end 當**整圈**畫。
//        ⚠ 節拍：告別期 park_idle 恆真 ⇒ 冇豁免就跌入 P 檔 50 ms 檔（每步 ~11°，
//          正係 v1 被鬧卡嘅元兇之一）⇒ hudFarewellActive() 加入 anim_must_be_smooth。
//     ② **中間圖片 1 秒漸入**：`img_opa` 由 TRANSP 16 級量化升到 COVER（每 ~62 ms
//        寫一級，寫只變更；全 1 秒 ⇒ 16 次局部渲染，每次 430×325）。
//     熄屏判定／一次性／取消語義一字不改（只延後、唔提早）。
// ==============================================================================
#define HUD_FAREWELL_MS        5000u  // 告別圖停留時長＝彩框填滿時長（用家指定 5 秒，填滿即熄屏）
#define FAREWELL_IMG_X           18   // §118 換圖：crop 起點(0,105)＋畫布(18,−27)
#define FAREWELL_IMG_Y           78
#define FAREWELL_FADE_IN_MS    1000u  // §120②：中間圖片漸入時長
#define FAREWELL_RING_SEGS       72   // §120v2：色相切片數（360/72 = 5°/片；只作分色，填滿邊緣由 sweep 連續推进）
#define FAREWELL_RING_R         232   // 外緣（筆畫帶 [R−W, R] = [224,232]）
#define FAREWELL_RING_W           8   // 圈寬（用家規格 8 px）
#define FAREWELL_SEG_MARGIN       2   // 外接矩形掩碼餘量（同 ARC_BAND_MARGIN 口徑）

// ==============================================================================
// §97 渲染節拍自適應（P 檔／熄屏降頻）＋喚醒出幀次序
// ------------------------------------------------------------------------------
//   成本模型：`full_refresh=1` ⇒ **任何一次失效就係一筆整屏 434 KB QSPI 推送**
//   （枱架實測 27–170 ms）。所以省電嘅杠桿唔係「畫得靚啲」，而係
//   「邊一幀值得推」⇒ 閒置時把失效頻率壓落去。
//   分檔（事件欄位照舊經 `telemEventKey()` 直通，降頻只影響連續數值）：
//     行車      16 ms / 50 ms —— 流暢度紅線，唔准动
//     P 檔靜止  50 ms / 400 ms —— 用家所報「P 檔想慳電」
//     P 檔充電  33 ms / 150 ms —— 充電環有流水動畫，压太盡就變卡
//     熄屏     100 ms / 1000 ms —— 只留「偵測喚醒」所需嘅心跳
//   喚醒次序：面板由熄轉亮時**先推一幀新內容上 GRAM、後落 0x29**，
//     否則用家會先見到瞓前嗰幀殘影（§97 把 update() 喺熄屏期間停咗）。
//     逾時上限係安全網：寧可見到一幀舊內容，都唔准出現「叫唔醒嘅黑屏」。
// ==============================================================================
#define HUD_TICK_DRIVE_MS        16u
#define HUD_APPLY_DRIVE_MS  hudCfgTelemApplyMinMs()  // §124：食 NVS `telem_ms`（預設 50）
#define HUD_TICK_P_IDLE_MS       50u
#define HUD_APPLY_P_IDLE_MS     400u
#define HUD_TICK_P_CHARGE_MS     33u
#define HUD_APPLY_P_CHARGE_MS   150u
#define HUD_TICK_PANEL_OFF_MS   100u
#define HUD_APPLY_PANEL_OFF_MS 1000u
#define HUD_WAKE_FRAME_MAX_MS   500u   // 喚醒等首幀上屏嘅上限（逾時照樣點亮）

// ==============================================================================
// §98 卡屏／黑屏取證（用家所報：落車再上車、敲檔時屏幕凍住，亦有過黑屏）
// ------------------------------------------------------------------------------
//   用家嘅假設係「除錯工具太多」。呢個唔係靠討論定案嘅嘢，要靠**兩條映像 A/B**
//   （`env:esp32-s3-devkitc-1` フル調試面 vs `env:esp32-s3-devkitc-1-lean` 精簡面），
//   而兩條映像都要輸出**同一組**取證行，先至分得到「邊個食咗 CPU」。
//   所以呢度加嘅全部係「超過門檻先印一行」嘅事件行，閒時零流量：
//
//   ① `[FREEZE]`（渲染任務，§115 起喺 Core 1）：一次迭代超過 `HUD_FREEZE_MS` ⇒ 印出
//      分段耗時（政策／update／lv_timer_handler＝渲染＋推屏）＋當時面板狀態。
//      呢條回答「凍嘅嗰陣，渲染核究竟喺邊一步、定根本冇被排到」。
//      ⚠ 特別要睇 `nh_prio=`／`nh_core=`：NimBLE host 任務由
//        `.pio/libdeps/.../nimble_port_freertos.c:67` 以
//        `configMAX_PRIORITIES-4`（=21）**钉死喺 core 0**（`CONFIG_BT_NIMBLE_PINNED_TO_CORE`
//        預設 0）。§98 嗰陣 TaskDisplay 仲喺 core 0 pri **4** ⇒ 任何一次 BLE 掃描／連線
//        活動都會把渲染任務完全壓住 ⇒ 「敲檔凍喺最後一幀」呢個症狀結構上成立，
//        呢個正正係 §115 把渲染任務移去 Core 1 嘅原因（`self_core=` 應該恒 1）。
//        呢個唔係推測：`nh_=` 就係喺卡住嗰一刻讀返嚅嘅事實。
//   ② `[RXSTALL]`（Core 1 通訊任務）：`g_TeslaSerial.update()` 或 `ledLinkTick()`
//      任何一步超過 `HUD_RXSTALL_MS` ⇒ 印行。為什麼要獨立一條：呢兩行
//      （update／xQueueOverwrite）係佇列唯一嘅餵食點，一旦阻塞，渲染任務就
//      「照渲染但永遠食唔到新值」＝畫面凍住；而 `startNimBleFallbackScan()`
//      （3 s active scanning）／`connect()`（低頻但阻塞）正正喺呢兩行入面。
//      落車再上車嗰陣發射器未連返 ⇒ 重連引擎每 2 s 起一輪掃描 ⇒ 命中窗口最大。
//   ③ `[DISP] … why=`：熄屏係邊條證據判嘅（ev1_link／ev2_nopkt／ev3_frozen／
//      ev4_egress／raw76_off）。黑屏最容易分唔清嘅就係「政策判熄」定「面板死咗」，
//      呢一格將兩者分開；`wake=` 欄再講「喚醒等唔等到首幀」。
//   安全紅線：呢三行全部只讀＋只喺事件發生時印，唔改任何決策路徑。
// ==============================================================================
#define HUD_FREEZE_MS          300u   // 渲染任務（Core 1，§115）單次迭代超過 ⇒ [FREEZE]
#define HUD_FREEZE_LOG_MIN_MS 1000u   // [FREEZE] 節流（持續慢就用 n= 累計，唔刷屏）
#define HUD_RXSTALL_MS         200u   // 通訊任務（Core 1）單步超過 ⇒ [RXSTALL]
#define HUD_RXSTALL_LOG_MIN_MS 1000u

// 階段標記：只係一個指針赋值（常量字串），成本可忽略；俾 [FREEZE] 講得出
//   「上一輪停喺邊一步」。⚠ `volatile` 修飾嘅係**指針本身**（跨迭代共享嘅标记），
//   唔係字串內容 ⇒ 讀出嚟就係普通 `const char*`，可以直接俾 `%s` 食。
//   只喺渲染任務（§115 起 Core 1）寫、同一任務讀 ⇒ 唔使鎖。
static const char* volatile s_hud_phase = "boot";
static inline void hudPhase(const char* p) { s_hud_phase = p; }
static inline const char* hudPhaseGet()    { return s_hud_phase; }

// `nimble_host` 任務嘅優先級／綁定核——**編譯期事實**，唔靠運行期掃任務表：
//   `.pio/libdeps/esp32-s3-devkitc-1/NimBLE-Arduino/src/nimble/porting/npl/
//    freertos/src/nimble_port_freertos.c:67`
//     xTaskCreatePinnedToCore(host_task, "nimble_host", …,
//                             (configMAX_PRIORITIES - 4), &host_task_h, NIMBLE_CORE);
//   `…/src/nimconfig.h:170` ⇒ `CONFIG_BT_NIMBLE_PINNED_TO_CORE` 未覆寫時 = **0**
//   `…/include/esp_additions/freertos/FreeRTOSConfig.h:81` ⇒ configMAX_PRIORITIES = 25
//   ⇒ nimble_host ＝ core 0、優先級 21。§98 嘅診斷期 TaskDisplay 仲同佢哋擠
//     core 0（pri 4），「任何 BLE 活動都會把渲染任務完全壓住」係結構性事實；
//     §115 已把 TaskDisplay 移去 **core 1**，Core 0 專留蓝牙棧。
//   ⚠ 點解唔掃任務表：`uxTaskGetSystemState()`／`TaskStatus_t` 需要
//     `CONFIG_FREERTOS_USE_TRACE_FACILITY`，而本 package 嘅預-build SDK
//     （tools/sdk/esp32s3/qio_opi/include/sdkconfig.h）**冇**開呢條 ⇒ 行到都係
//     「查唔到」。改用 `self_prio=`／`self_core=` 做運行期交叉核對
//     （`uxTaskPriorityGet` 唔使 trace facility，任何配置都可用）：§115 起應該
//     恒 4／1，若某日唔係，就係有人改咗建檔順序。
static void hudBleHostInfo(uint8_t* nh_prio, int8_t* nh_core,
                           uint8_t* self_prio, int8_t* self_core) {
    *nh_prio = (uint8_t)(configMAX_PRIORITIES - 4);
#if defined(CONFIG_BT_NIMBLE_PINNED_TO_CORE)
    *nh_core = (int8_t)CONFIG_BT_NIMBLE_PINNED_TO_CORE;
#else
    *nh_core = 0;   // nimconfig.h 嘅 #ifndef 兜底值
#endif
    *self_prio = (uint8_t)uxTaskPriorityGet(NULL);
    *self_core = (int8_t)xPortGetCoreID();
}

#if HUD_MERGED_FLUSH
// 推一筆「本幀外接矩形」——三條出路，揀邊條以**實際 bytes＋事務開銷**為準：
//   A. 全寬（bw==466）：陰影嗰段記憶體本来就連續 ⇒ `draw16bitRGBBitmap` 一筆過。
//   B. bbox 太大（> 全屏 60%）：索性推成個屏 ⇒ 都係一筆過，零逐行開銷。
//   C. 其餘：視窗一次 ＋ 逐行 `writePixels`（面板指標自動跨行；唔准逐行重设視窗，
//      因為 0x2C 會將指標 reset 返視窗左上 ⇒ 行行重疊＝畫面變一條橫帶）。
// ⚠ `writeAddrWindow`／`writePixels` 係 `Arduino_TFT` 層嘅 public 方法（見
//   lib/Arduino_GFX/src/Arduino_TFT.h:21,38），`gfx` 嘅靜態類型係 `Arduino_GFX*`
//   ⇒ 一定要 cast，唔准喺 Arduino_GFX 上搵呢兩個名（搵唔到就_compile 唔過_，
//   唔會靜默行錯路徑，呢個 cast 就係唯一出入口）。
// 回傳：**實際落匯流排嘅畫素數**（路徑 B 會大過 bbox ⇒ 統計一定要用回傳值，
//   唔准照 bbox 面積報，否則 `px_sum=` 就係假綠）。
static uint32_t mf_push_bbox(const lv_area_t *bb) {
    Arduino_TFT *tft = static_cast<Arduino_TFT *>(gfx);
    const int16_t  x1 = bb->x1, y1 = bb->y1;
    const uint16_t bw = (uint16_t)(bb->x2 - bb->x1 + 1);
    const uint16_t bh = (uint16_t)(bb->y2 - bb->y1 + 1);

    const uint32_t bb_px   = (uint32_t)bw * bh;
    const uint32_t full_px = (uint32_t)SCREEN_WIDTH * SCREEN_HEIGHT;

    // 成本估算（µs）：兩條都係「bytes ÷ 有效吞吐」，逐行嗰條先加事務開銷。
    //   整數除唔使放大：呢度數值都係千級，誤差 <1 µs 可以忽略。
    const uint32_t est_full_us = (full_px * 2u) / (uint32_t)HUD_MERGED_BUS_BYTES_PER_US;
    const uint32_t est_bbox_us = (uint32_t)bh * (uint32_t)HUD_MERGED_ROW_XACT_US
                                 + (bb_px * 2u) / (uint32_t)HUD_MERGED_BUS_BYTES_PER_US;

    // 路徑 A：全寬 ⇒ 陰影嗰一段本来就連續（行距 466 == 視窗寬）⇒ 一筆過，
    //   而且真係只推 bh 行 ⇒ 垂直方向嘅變動一定慳得到（冇逐行事務）。
    if (bw == SCREEN_WIDTH) {
        gfx->draw16bitRGBBitmap(0, y1, &s_panelShadow[(uint32_t)y1 * SCREEN_WIDTH],
                                SCREEN_WIDTH, bh);
        return bb_px;
    }
    // 路徑 B：估到「逐行買唔返」⇒ 索性推成個屏（一筆過、零逐行）。呢幀算
    //   「合併無效」，`all=` 計低 ⇒ 枱架就用呢欄睇「全幅物件幾常將 bbox 撐爆」。
    if (est_bbox_us >= est_full_us) {
        s_mf_all++;
        gfx->draw16bitRGBBitmap(0, 0, &s_panelShadow[0], SCREEN_WIDTH, SCREEN_HEIGHT);
        return full_px;
    }
    // 路徑 C：視窗一次 ＋ 逐行 `writePixels`（面板指標自動跨行；唔准逐行重设視窗，
    //   因為 0x2C 會將指標 reset 返視窗左上 ⇒ 行行重疊＝畫面變一條橫帶）。
    tft->startWrite();
    tft->writeAddrWindow(x1, y1, bw, bh);       // 0x2A/0x2B ＋ 一次 0x2C（指標歸零）
    for (uint16_t r = 0; r < bh; r++) {
        // 行距 466、視窗寬 bw ⇒ 每次俾一行，面板自己行落下一行嘅 x1
        tft->writePixels(&s_panelShadow[(uint32_t)(y1 + r) * SCREEN_WIDTH + x1], bw);
    }
    tft->endWrite();
    s_mf_rows += bh;                            // 逐行事務數＝開銷嘅直接觀測量
    return bb_px;
}
#endif  // HUD_MERGED_FLUSH

#if HUD_SHADOW_DIRECT
// §127 Exp-A：由 LVGL 內部「本幀髒區清單」反推外接矩形。
//   direct_mode 之下 flush_cb 嘅 area 參數恒係整屏（見上面坑①），真髒區只喺
//   `lv_disp_t.inv_areas[]`（public struct：hal/lv_hal_disp.h:186-188）。
//   flush 回調發生喺 `refr_invalid_areas()` 迴圈內 ⇒ 清單尚未清（lv_refr.c:344），
//   `lv_refr_join_area()` 已將重疊區合併進非 joined 嘅條目 ⇒ 取 all non-joined
//   嘅外接矩形，正好等於本幀實際渲染範圍（溢出降整屏嘅場景自動包含，坑③）。
//   ⚠ `_lv_refr_get_disp_refreshing()` 係 lv_refr.h 嘅內部符號（LVGL 自帶 driver
//     example 都用佢）；呢度只讀欄位、唔改任何清单內容。
extern "C" lv_disp_t * _lv_refr_get_disp_refreshing(void);

static bool sd_frame_bbox(lv_area_t *out) {
    lv_disp_t *d = _lv_refr_get_disp_refreshing();
    if (!d || d->inv_p == 0) return false;
    bool found = false;
    lv_area_t acc = {0, 0, -1, -1};
    for (uint16_t i = 0; i < d->inv_p; i++) {
        if (d->inv_area_joined[i]) continue;      // 已被合併吸收
        const lv_area_t *a = &d->inv_areas[i];
        if (!found) { acc = *a; found = true; }
        else {
            if (a->x1 < acc.x1) acc.x1 = a->x1;
            if (a->y1 < acc.y1) acc.y1 = a->y1;
            if (a->x2 > acc.x2) acc.x2 = a->x2;
            if (a->y2 > acc.y2) acc.y2 = a->y2;
        }
    }
    if (!found) return false;
    *out = acc;
    return true;
}
#endif  // HUD_SHADOW_DIRECT

#if HUD_MERGED_FLUSH
// §107 全寬鎖：LVGL 8.3 喺 `_lv_inv_area`（partial 模式）對每個髒區呼叫 rounder，
//   再喺 `get_max_row` 用同一 rounder 校行數 ⇒ 函數必須純幾何、冪等、唔准讀外部狀態。
//   做法：x 鎖死 0..465（治理規則：partial-X 窗口遇 0x3C 分塊 ⇒ CO5300 column
//   counter 行內折返＝黑凹口源頭，§106h 用家實證）、Y 向外擴到偶數界
//   （y1 取偶、y2 取奇 ⇒ 對齊 GRAM 32-bit 字，外擴行內容照舊正確）。
static void disp_rounder_fullwidth(lv_disp_drv_t *drv, lv_area_t *area) {
    (void)drv;
    area->x1 = 0;
    area->x2 = SCREEN_WIDTH - 1;
    area->y1 &= ~1;
    area->y2 |= 1;
    if (area->y2 >= SCREEN_HEIGHT) area->y2 = SCREEN_HEIGHT - 1;
}
#endif

// ---- §106c DCache 寫回：CPU 寫入（composite／repaint 鏡像）行 DCache，----
//   整屏推送嘅 SPI 交易若直接讀 PSRAM，會讀到**未落盤**嘅舊內容 ⇒ 剛寫過嘅環形段
//   推唔上屏（用家所見「隨住亮帶走嘅黑凹口」）。ROM 函數，S3 專屬。
#include "esp32s3/rom/cache.h"

// ---- §106 充電環直寫推送 API（俾 NaviUI；理由／讓位規則見 NaviUI.h CHARGE_RING 段）----
//   s_ringFlushFb = 最近一次**整屏推上面板**嗰塊 draw buffer ⇒「面板所見」。
//   §107 起 mf 模式都准直寫：嗰陣鏡像係陰影面板（見 s_ringMirrorShadow），
//   兩邊都攞唔到 ⇒ NaviUI 退回 canvas 弄污路徑（唔准靜默半直寫）。
static uint16_t* s_ringFlushFb = nullptr;
// §107：mf（局部刷新）模式底下嘅「面板所見」就係陰影面板（shadow==面板 invariant
//   由 flush 維持），環直寫鏡像改指佢；full_refresh 降級路徑仍用整屏 draw buffer。
static bool s_ringMirrorShadow = false;
// §106c 臨時 A/B 探針（`~RG=0/1`）：0 ⇒ hudRingPushRect 變 no-op，環只靠
//   整屏 composite 更新（~2 fps、內容啱）；用家目測凹口會唔會跟住消失。
//   Phase A 定案（2026-10-11）：OFF 時凹口消失、帶一卡一卡 ⇒ 元兇係 60Hz 逐行
//   rect 寫同面板掃描赛跑（無 TE）。对策見下面嘅單筆 staging；探針保留待定案。
// §106h 推送模式（`~RG=<0..3>`）：
//   1 = bbox（變化像素矩形——partial-X 窗口，黑凹口源頭）
//   2 = 全幀漸進（X=0..465 全寬由上推落；bench 實測 pu=27.5 ms、~25 Hz、零凹口）
//   3 = 全寬 Y-band（§106h 用家提議）：X 鎖死 0..465、只裁變動 Y 區 ⇒ 同 2 一樣
//       行內連續零折返風險，但 fb 內存段直接指過去（免 staging memcpy），高度
//       ~80–120 行 ⇒ 預算 5–7 ms/幀，60Hz 有數。
//   用家物理分析（2026-10-11）：相鄰幀 95% 重疊，純 Tear 解釋唔到「綠色亮帶中間
//   嘅純黑凹口」；27.5 ms 全屏每幀必被掃描追尾卻零凹口 ⇒ 元兇係 partial-X 窗口
//   遇 0x3C 分塊時 CO5300 column counter 行內折返/錯位，將背景黑像素寫入弧線區。
enum { RG_OFF = 0, RG_BBOX = 1, RG_FULLFRAME = 2, RG_YBAND = 3 };
static uint8_t s_rg_mode = RG_YBAND;   // §106h 默認 baked Y-band（port 一開就 reset，runtime 指令留唔住）
static inline bool rg_push_on(void) { return s_rg_mode != RG_OFF; }
void hudRingPushSetMode(uint8_t m) {
    static const char *const names[] = {
        "OFF（環只靠整屏 composite）", "BBOX（變化像素，partial-X）",
        "FULL（整屏一筆，行漸進）", "YBAND（X=0..465 全寬，只裁 Y）" };
    if (m > RG_YBAND) m = RG_YBAND;
    s_rg_mode = m;
    Serial.printf("[RG] 推送模式 = %u：%s\n", (unsigned)m, names[m]);
}
void hudRingPushSetEnabled(bool on) {
    hudRingPushSetMode(on ? (s_rg_mode == RG_OFF ? RG_FULLFRAME : s_rg_mode) : RG_OFF);
}
void hudRingPushSetFullframe(bool on) {
    hudRingPushSetMode(on ? RG_FULLFRAME : RG_BBOX);
}
// §106c rect 單筆 staging：將 rect 歸併成一筆推（內部 RAM，行內連續）。
static uint16_t s_rg_scratch[9216];   // 18 KB：夠最壞 136×135，實測最大 ~8.7k px
static uint32_t s_rg_push_us_max = 0; // §106d 臨時探針：本窗口單筆 push 最大耗時 µs

// ---- §106f Route A：CO5300 0x45 Get Scanline 閘 --------------------------------
//   Phase A 實證：黑凹口＝rect 寫窗（~0.4–1.4 ms）被面板掃描（無 TE）撞中半寫狀態。
//   修法：推送前讀掃描線，若佢喺 [y0-GUARD, y1+GUARD] 內就等佢出行先推；
//   等唔使犧牲 60Hz（區高 ~40–90 行 ⇒ 典型等待 1.5–3 ms，封頂 2 幀 = 34 ms 強推）。
//   讀路徑係 TITA patch：Arduino_ESP32QSPI::readDcs4line（0x33 4-4-4 表頭）。
//   證據先決：頭 8 次原始讀入 [SLRD] log；讀唔到（恆 0/0xFFFF/不變）⇒ 自動 dead，
//   退回無閘推送，唔會卡死。`~SL=0/1` 做 A/B（默認 baked ON）。
#define SL_GUARD_ROWS 24
static bool s_sl_gate_enabled = false;   // §106f A/B：默認 OFF——閘碼變死碼，測注入是否照樣死（環境定韌體）
static bool s_sl_dead = false;
static bool s_sl_inited = false;
// 讀幀格式（`~SLF=<hdrcmd hex>,<addrmode 0..6>,<dummy bits 0..16>[,<dcs hex>]` 可即時改）：
//   addrmode：0=c<<8（mid，鏡照 0x02 寫幀）1=(c<<1)<<8 2=(c<<1)<<16 3=c<<16
//             4=(c<<8)|1（W/R#=讀）5=((c<<1)<<8)|1 6=(c<<8)|0x80
static uint8_t  s_sl_cmd = 0x33;
static uint8_t  s_sl_addrmode = 0;
static uint8_t  s_sl_dummy = 8;
static uint8_t  s_sl_dcs = 0x45;   // §106f sweep7：探測目標寄存器（默認 GETSL）
static uint32_t s_sl_bad_n = 0;       // 連續不合理讀數
static uint32_t s_sl_samples = 0;
static uint16_t s_sl_last = 0xFFFF;
static bool     s_sl_changed = false;
static uint8_t  s_sl_log_left = 8;    // 尚餘原樣列印次數（每次 rearm 設 8）
static uint32_t s_sl_gate_n = 0;      // 本窗口被延遲嘅 push 數（[UI] 讀後清）
static uint32_t s_sl_wait_us_max = 0; // 本窗口單次最長等待 µs（[UI] 讀後清）
static bool hudRingScanline(uint16_t *v) {
    if (s_sl_dead) return false;
    if (!s_sl_inited) {
        s_sl_inited = true;
        bus->beginWrite();
        bus->writeCommand(0x47);   // CO5300 SPI read ON（0x46 為 off；默認組合唔定）
        bus->endWrite();
    }
    uint8_t rx[2] = {0xFF, 0xFF};
    const uint32_t dcs = s_sl_dcs;   // 默認 0x45 GETSL；~SLF 第 4 欄可改探測目標（0x04/0x0A 等）
    // §106f sweep6：MIPI DBI-2 QSPI 表頭低字節嘅 bit0 = **W/R#**（寫交易 addr=(c<<8)
    //   所以 bit0 恒 0）。之前 7 組 framing 全部 bit0=0 ⇒ 面板當寫處理、永不驅動
    //   MISO ⇒ 全部 floating 0xEEEE。am4/am5 先係真正嘅讀表頭。
    const uint32_t addr24 =
        (s_sl_addrmode == 0) ? (dcs << 8) :
        (s_sl_addrmode == 1) ? ((dcs << 1) << 8) :
        (s_sl_addrmode == 2) ? ((dcs << 1) << 16) :
        (s_sl_addrmode == 3) ? (dcs << 16) :
        (s_sl_addrmode == 4) ? ((dcs << 8) | 0x01u) :
        (s_sl_addrmode == 5) ? (((dcs << 1) << 8) | 0x01u) :
                               ((dcs << 8) | 0x80u);
    static_cast<Arduino_ESP32QSPI *>(bus)
        ->readDcs4line(s_sl_cmd, addr24, rx, 2, s_sl_dummy);
    const uint16_t val = ((uint16_t)rx[0] << 8) | rx[1];
    if (s_sl_log_left > 0u) {
        s_sl_log_left--;
        Serial.printf("[SLRD] hdr=%02X am=%u dm=%u dcs=%02X raw=%02X %02X v=%u t=%u\n",
                      s_sl_cmd, (unsigned)s_sl_addrmode, (unsigned)s_sl_dummy,
                      (unsigned)s_sl_dcs, rx[0], rx[1], (unsigned)val,
                      (unsigned)(millis() % 100000u));
    }
    if (val > (SCREEN_HEIGHT + 14u)) {   // 面板內部 480 行，超過即錯幀
        if (++s_sl_bad_n >= 32u) {
            s_sl_dead = true;
            Serial.printf("[SLGATE] 0x45 讀唔通（恆 >480/垃圾）⇒ 自動關閘，退回無閘推送\n");
        }
        return false;
    }
    s_sl_bad_n = 0;
    if (val != s_sl_last) s_sl_changed = true;
    s_sl_last = val;
    if (s_sl_samples >= 128u && !s_sl_changed) {
        s_sl_dead = true;
        Serial.printf("[SLGATE] 0x45 讀到死值 %u（128 次冇變）⇒ 自動關閘\n", (unsigned)val);
        return false;
    }
    s_sl_samples++;
    *v = val;
    return true;
}
void hudRingScanGateSetEnabled(bool on) {
    s_sl_gate_enabled = on;
    Serial.printf("[SLGATE] 掃描線閘 = %s（~SL A/B；dead 狀態下閘恒 OFF）\n",
                  on ? "ON" : "OFF");
}
// §106f 幀格式掃描（`~SLF`）：換組合即時重試，免逐個組合重燒。
void hudRingScanGateSetFraming(uint8_t cmd, uint8_t addrmode, uint8_t dummy, uint8_t dcs) {
    s_sl_cmd = cmd;
    s_sl_addrmode = addrmode;
    s_sl_dummy = dummy;
    if (dcs) s_sl_dcs = dcs;
    s_sl_gate_enabled = true;   // rearm 亦要開閘（SLF 存在嘅目的就是試讀）
    s_sl_dead = false;
    s_sl_bad_n = 0;
    s_sl_samples = 0;
    s_sl_last = 0xFFFF;
    s_sl_changed = false;
    s_sl_log_left = 8;
    Serial.printf("[SLGATE] framing = hdr=%02X addrmode=%u dummy=%u dcs=%02X（rearm 重試）\n",
                  cmd, (unsigned)addrmode, (unsigned)dummy, (unsigned)s_sl_dcs);
}
static uint16_t* hudRingFb(void) {
#if HUD_MERGED_FLUSH
    return s_ringMirrorShadow ? s_panelShadow : s_ringFlushFb;   // §107：mf 模式鏡像＝陰影
#else
    return s_ringFlushFb;
#endif
}
static void hudRingPushRect(int x0, int y0, int x1, int y1) {
    if (!rg_push_on()) return;        // §106c A/B（~RG=0）
    uint16_t *fb = hudRingFb();
    if (!fb) return;
    if (x0 < 0 || y0 < 0 || x1 < x0 || y1 < y0) return;
    if (x1 >= SCREEN_WIDTH || y1 >= SCREEN_HEIGHT) return;
    // §106g 全幀漸進推送（~RG=2）：Route A（0x45 掃描線閘）已被實測判死——
    //   21 組 framing × 探測寄存器（04/0A/45）讀值只隨主機 dummy/opcode 變、
    //   永不隨目標寄存器變 ⇒ 面板永不驅動讀線，無從知掃描相位。
    //   實證旁證：LVGL 整屏推送（2–3 fps）從冇凹口，rect 推送有 ⇒ 整屏由上推到落
    //   嘅漸進寫法同掃描方向同质，old/new 縫只有帶位移 ~1 px，視覺唔見。
    //   呢度把 ring 嘅 bbox 推擴成成屏（fb 本来就係全屏），行漸進 1024px 一筆。
    // §106h 全寬 Y-band（~RG=3，用家提議＋目測實證）：X 鎖 0..465、只裁 Y 區。
    //   用家矛盾分析：相鄰幀 95% 重疊，純 Tear 頂多錯位 1–2 px，切唔出「純黑凹口」；
    //   反觀 27.5 ms 全幀每幀必被掃描追尾卻零凹口 ⇒ 元兇係 partial-X 窗口遇 0x3C
    //   分塊交易時 CO5300 column counter 行內折返／錯位，把背景黑像素寫入弧線區。
    //   全寬行內連續 ⇒ 同全幀一樣免疫；又因為 fb 行距==寬（466），Y-band 内存段
    //   天然連續 ⇒ 免逐行 memcpy staging，直接指過去；80–120 行 ≈ 全屏 1/4
    //   ⇒ 預算 5–7 ms/幀，60Hz 同零凹口兼得。
    if (s_rg_mode == RG_FULLFRAME) {
        x0 = 0; y0 = 0; x1 = SCREEN_WIDTH - 1; y1 = SCREEN_HEIGHT - 1;
    } else if (s_rg_mode == RG_YBAND) {
        x0 = 0; x1 = SCREEN_WIDTH - 1;   // 全寬
        // §106h 用家公式：Y 偶數對齊（y1 向下取偶、y2 向上取奇）——外擴行取自 fb
        //   真相源，推出去嘅內容照舊正確，同 2px padding 一樣無害。
        y0 &= ~1;
        y1 |= 1;
        if (y1 >= SCREEN_HEIGHT) y1 = SCREEN_HEIGHT - 1;
    }
    // §106 用家指令：推**變化咗嘅像素**（本幀 bbox），唔准由上推到落。
    // ⚠ writeAddrWindow/writePixels 係 Arduino_TFT 層方法，`gfx` 靜態類型
    //   Arduino_GFX* ⇒ 一定要 cast（同 mf_push_bbox 同一出入口）。
    Arduino_TFT *tft = static_cast<Arduino_TFT *>(gfx);
    // §106d CO5300 偶數對齊：GRAM 以 32-bit 字（2 px）為最小寫入單位 ⇒ odd x0／odd 寬
    //   令成行內容錯位半字 ⇒ 弧邊「垂直梳齒黑紋＋斜向錯位」（實拍覆核所見）。
    //   整屏推送之所以冇事：視窗 0,0,466,466 天然全偶。向外擴到偶數；多出嘅像素取自
    //   fb 鏡像（同樣係真相）⇒ 推出去都係正確內容，無害。
    if (x0 & 1) { if (x0 > 0) x0--; else x1++; }
    if ((x1 - x0 + 1) & 1) { if (x1 + 1 < SCREEN_WIDTH) x1++; else if (x0 > 0) x0--; }
    if (x0 < 0 || x1 >= SCREEN_WIDTH || x1 < x0) return;
    const uint16_t w = (uint16_t)(x1 - x0 + 1);
    const uint16_t h = (uint16_t)(y1 - y0 + 1);
    const uint32_t npx = (uint32_t)w * h;
    // §106f 掃描線閘：等面板掃描行离开 [y0-GUARD, y1+GUARD] 先開寫窗（撞中＝黑凹口）。
    //   封頂 2 幀（34 ms）強推：寧可極低概率赛跑，不可凍住推送。
    if (s_sl_gate_enabled && !s_sl_dead) {
        const uint32_t t_gate0 = micros();
        bool deferred = false;
        for (;;) {
            uint16_t sl;
            if (!hudRingScanline(&sl)) break;   // 讀唔到／已 dead ⇒ 唔阻推送
            if ((int)sl < (int)y0 - SL_GUARD_ROWS || (int)sl > (int)y1 + SL_GUARD_ROWS) break;
            deferred = true;
            if (micros() - t_gate0 > 34000u) break;
        }
        if (deferred) {
            s_sl_gate_n++;
            const uint32_t w_us = micros() - t_gate0;
            if (w_us > s_sl_wait_us_max) s_sl_wait_us_max = w_us;
        }
    }
    const uint32_t t_push = micros();
    tft->startWrite();
    tft->writeAddrWindow(x0, y0, w, h);
    if (s_rg_mode == RG_FULLFRAME) {
        // §106g：fb 本来就係行-major 全屏緩衝 ⇒ 整屏一次過交俾 writePixels
        //   （內部 1024px 一筆、WRMC 指標自增，同 LVGL 整屏 flush 同一條路）。
        tft->writePixels(fb, (uint32_t)SCREEN_WIDTH * SCREEN_HEIGHT);
    } else if (s_rg_mode == RG_YBAND) {
        // §106h：全寬 ⇒ 帶內 h 行喺 fb 完全連續（行距==寬）⇒ 唔使 staging，
        //   直接交段指針俾 writePixels（同上，1024px 一筆、WRMC 指標自增）。
        tft->writePixels(&fb[(uint32_t)y0 * SCREEN_WIDTH], npx);
    } else if (npx <= (uint32_t)(sizeof(s_rg_scratch) / sizeof(s_rg_scratch[0]))) {
        // §106c：逐行推送＝每行一次交易（~25 µs 頭＋POLL），h 行拉長成 ~2–3 ms
        //   寫窗 ⇒ 面板掃描（無 TE）经常撞入半寫好嘅帶：帶頭已亮、帶尾未清（或反
        //   返）嘅混合態被掃出嚟，就係跟住亮帶走嘅黑凹口（Phase A 實證）。
        //   歸併一筆之後寫窗只剩資料時間（典型 875 px ≈ 0.1–0.2 ms），撞中概率
        //   同縫長同時縮细 ⇒ 凹口變成唔察覺。
        for (uint16_t r = 0; r < h; r++) {
            memcpy(&s_rg_scratch[(uint32_t)r * w],
                   &fb[(uint32_t)(y0 + r) * SCREEN_WIDTH + x0],
                   (size_t)w * sizeof(uint16_t));
        }
        tft->writePixels(s_rg_scratch, npx);
    } else {
        // 超大 rect（理論上唔會：實測 w×h ≤ ~8.7k px）：退回逐行，視窗一次唔重设
        //   （0x2C 重设指標返左上 ⇒ 行行重疊變橫帶，舊教訓照守）。
        for (uint16_t r = 0; r < h; r++) {
            tft->writePixels(&fb[(uint32_t)(y0 + r) * SCREEN_WIDTH + x0], w);
        }
    }
    tft->endWrite();
    // §106d 臨時探針：單筆 push 實測耗時（驗證「寫窗 0.1–0.2 ms」假設，commit 前刪）
    {
        const uint32_t dt_us = micros() - t_push;
        if (dt_us > s_rg_push_us_max) s_rg_push_us_max = dt_us;
    }
}
static NaviUIRingDirect s_ring_direct_api = { hudRingFb, hudRingPushRect };

// §131 幀成本三段歸因（量測手，預設 env 生效、唔改任何行為）：
//   copy=「抄陰影＋DCache 寫回」逐區累計；push=is_last 推送累計＋最差一筆；
//   blit 屬 LVGL 內部冇計時點 ⇒ 用 `refr − copy − push` 反推（refr 見 [PERF]）。
//   目的：光毯幁 500–650 ms 得返 canvas 14 ms 認咗帳，剩低嘅未歸因段一直係推測；
//   §129／§130 兩刀都押錯位（拆矩形／減段數），要實數先定得到下一刀落喺 blit 定 push。
static uint32_t s_s131_copy_us = 0, s_s131_copy_max = 0, s_s131_copy_px = 0;
static uint32_t s_s131_push_us = 0, s_s131_push_max = 0, s_s131_push_n = 0;
static uint32_t s_s131_push_px = 0;
static uint32_t s_s131_refr_us = 0;   // 本窗口最差一輪 `lv_timer_handler()`（渲染＋推送全程）

#if HUD_FRAME_STAT
// ───────────────────────────────────────────────────────────────────────────
// §優化#4 分佈量測（詳盡口徑見上面 `HUD_FRAME_STAT` 段）
//   樣本源只有兩條，全部零堆分配、全靜態：
//     · `disp_monitor_stat()` ＝ LVGL `monitor_cb` ⇒ 「本幀真係推完並清咗髒區」呢個事件
//       （`lv_refr.c:351`，只喺 inv_p≠0 先回呼 ⇒ 天然過濾空轉）＋ 本幀重繪畫素數。
//     · `hudFrameStatSample()` ＝ TaskDisplay 每輪 `lv_timer_handler()` 之後喂一次耗時。
//   百份位用「桶上界（ms）」，唔做線性插值：插值會俾到人「p95=47.3 ms」呢種假精確，
//   而桶嘅存在本身就係分佈形狀嘅取證（印行時附上 `hist=` 縮寫）。
// ───────────────────────────────────────────────────────────────────────────
// render 桶上界（ms）：1/2/5/10/15/20/30/40/60/80/120/160/250/400，第 15 桶 = >400
static const uint32_t s_fs_render_edges[] = {1, 2, 5, 10, 15, 20, 30, 40, 60, 80, 120, 160, 250, 400};
// period 桶上界（ms）：8/12/16/20/25/33/50/70/100/150/250/500，第 13 桶 = >500
static const uint32_t s_fs_period_edges[] = {8, 12, 16, 20, 25, 33, 50, 70, 100, 150, 250, 500};
#define FS_RENDER_BUCKETS (sizeof(s_fs_render_edges) / sizeof(s_fs_render_edges[0]) + 1u)
#define FS_PERIOD_BUCKETS (sizeof(s_fs_period_edges) / sizeof(s_fs_period_edges[0]) + 1u)
#define FS_PCT_SENTINEL   999u   // 百份位落入溢位桶 ⇒ 印 999（真正嘅尾數睇 max=）

static uint32_t s_fs_render_hist[FS_RENDER_BUCKETS];
static uint32_t s_fs_period_hist[FS_PERIOD_BUCKETS];
static uint32_t s_fs_fr_n = 0, s_fs_fr_sum_us = 0, s_fs_fr_max_us = 0;
static uint32_t s_fs_period_n = 0;          // period 樣本數（恆 = fr_n−1；獨立計，唔借 fr_n 算百份位）
static uint32_t s_fs_idle_n = 0;            // 空轉輪（tick 有跑但 LVGL 冇畫）
static uint32_t s_fs_miss33 = 0;            // period >33 ms 嘅幀距數（<30 fps 嘅格）
static uint32_t s_fs_px_sum = 0;            // 本窗口 LVGL 上報嘅重繪畫素總數
static uint32_t s_fs_last_mon_us = 0;       // 上一次的「真幀提交」時刻
static uint32_t s_fs_win_ms = 0;            // 窗口起點（millis）
static volatile bool s_fs_mon_this_call = false;  // monitor_cb 喺本輪 handler 有冇回呼

static uint8_t fs_bucket_idx(const uint32_t *edges, uint8_t n_edges, uint32_t v_ms) {
    for (uint8_t i = 0; i < n_edges; i++) {
        if (v_ms <= edges[i]) return i;
    }
    return n_edges;                    // 溢位桶
}

/** 桶上界形式嘅百份位：傳返「累計到 pct% 嗰桶嘅上界（ms）」；溢位桶返 sentinel 999。 */
static uint32_t fs_percentile_ms(const uint32_t *hist, uint8_t nb,
                                 const uint32_t *edges, uint8_t n_edges,
                                 uint32_t total, uint8_t pct) {
    if (total == 0) return 0;
    // 向上取整：p95 至少要有 ceil(0.95*total) 個樣本喺頭面 ⇒ 唔會因樣本少而低估尾
    const uint32_t want = (total * (uint32_t)pct + 99u) / 100u;
    uint32_t acc = 0;
    for (uint8_t i = 0; i < nb; i++) {
        acc += hist[i];
        if (acc >= want) {
            return (i < n_edges) ? edges[i] : FS_PCT_SENTINEL;
        }
    }
    return FS_PCT_SENTINEL;
}

static void disp_monitor_stat(lv_disp_drv_t *drv, uint32_t time_ms, uint32_t px_num) {
    (void)drv; (void)time_ms;          // LVGL 自報嘅 elaps 係 ms 級（太幼），一律唔采信
    const uint32_t now_us = micros();
    s_fs_mon_this_call = true;
    s_fs_px_sum += px_num;
    if (s_fs_last_mon_us) {
        const uint32_t period_ms = (now_us - s_fs_last_mon_us) / 1000u;
        s_fs_period_hist[fs_bucket_idx(s_fs_period_edges,
                                       (uint8_t)(sizeof(s_fs_period_edges) / sizeof(uint32_t)),
                                       period_ms)]++;
        s_fs_period_n++;
        if (period_ms > 33u) s_fs_miss33++;
    }
    s_fs_last_mon_us = now_us;
}

/** TaskDisplay 每輪 `lv_timer_handler()` 之後喂一次；1 s 窗口到點就自報一行並清零。 */
static void hudFrameStatSample(uint32_t handler_us, uint32_t now_ms) {
    if (s_fs_mon_this_call) {
        s_fs_mon_this_call = false;
        s_fs_fr_n++;
        s_fs_fr_sum_us += handler_us;
        if (handler_us > s_fs_fr_max_us) s_fs_fr_max_us = handler_us;
        s_fs_render_hist[fs_bucket_idx(s_fs_render_edges,
                                       (uint8_t)(sizeof(s_fs_render_edges) / sizeof(uint32_t)),
                                       handler_us / 1000u)]++;
    } else {
        s_fs_idle_n++;
    }

    if (s_fs_win_ms == 0) { s_fs_win_ms = now_ms; return; }
    const uint32_t win = now_ms - s_fs_win_ms;
    if (win < 1000u) return;
    s_fs_win_ms = now_ms;

    const uint8_t re = (uint8_t)(sizeof(s_fs_render_edges) / sizeof(uint32_t));
    const uint8_t pe = (uint8_t)(sizeof(s_fs_period_edges) / sizeof(uint32_t));
    // hist= 七格代表區（併桶順序，15 桶全覆盖、無重疊）：
    //   <=5ms | <=15 | <=30 | <=60 | <=120 | <=250 | >250
    //   目的係一眼睇到「雙峰定長尾」；完整 15 桶表留咗喺記憶體，要晒細就匯出 flash。
    Serial.printf("[FRAMESTAT] fr=%u idle=%u win=%ums fps=%.1f"
                  " | render p50=%u p95=%u mean=%u max=%u ms hist=%u,%u,%u,%u,%u,%u,%u"
                  " | period p50=%u p95=%u miss33=%u px=%u\n",
                  (unsigned)s_fs_fr_n, (unsigned)s_fs_idle_n, (unsigned)win,
                  s_fs_fr_n ? (float)s_fs_fr_n * 1000.0f / (float)win : 0.0f,
                  (unsigned)fs_percentile_ms(s_fs_render_hist, FS_RENDER_BUCKETS,
                                             s_fs_render_edges, re, s_fs_fr_n, 50),
                  (unsigned)fs_percentile_ms(s_fs_render_hist, FS_RENDER_BUCKETS,
                                             s_fs_render_edges, re, s_fs_fr_n, 95),
                  s_fs_fr_n ? (unsigned)(s_fs_fr_sum_us / s_fs_fr_n / 1000u) : 0u,
                  (unsigned)(s_fs_fr_max_us / 1000u),
                  (unsigned)(s_fs_render_hist[0] + s_fs_render_hist[1] + s_fs_render_hist[2]),
                  (unsigned)(s_fs_render_hist[3] + s_fs_render_hist[4]),
                  (unsigned)(s_fs_render_hist[5] + s_fs_render_hist[6]),
                  (unsigned)(s_fs_render_hist[7] + s_fs_render_hist[8]),
                  (unsigned)(s_fs_render_hist[9] + s_fs_render_hist[10]),
                  (unsigned)(s_fs_render_hist[11] + s_fs_render_hist[12]),
                  (unsigned)(s_fs_render_hist[13] + s_fs_render_hist[14]),
                  (unsigned)fs_percentile_ms(s_fs_period_hist, FS_PERIOD_BUCKETS,
                                             s_fs_period_edges, pe, s_fs_period_n, 50),
                  (unsigned)fs_percentile_ms(s_fs_period_hist, FS_PERIOD_BUCKETS,
                                             s_fs_period_edges, pe, s_fs_period_n, 95),
                  (unsigned)s_fs_miss33, (unsigned)s_fs_px_sum);

    memset(s_fs_render_hist, 0, sizeof(s_fs_render_hist));
    memset(s_fs_period_hist, 0, sizeof(s_fs_period_hist));
    s_fs_fr_n = s_fs_fr_sum_us = s_fs_fr_max_us = 0;
    s_fs_period_n = s_fs_idle_n = s_fs_miss33 = s_fs_px_sum = 0;
}
#endif  // HUD_FRAME_STAT


void my_disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
    // Xtensa 記憶體屏障：確保 CPU 渲染寫入已完全 Commit
    __asm__ __volatile__ ("memw" : : : "memory");

    const uint32_t t0 = micros();
    const uint32_t w = (area->x2 - area->x1 + 1);
    const uint32_t h = (area->y2 - area->y1 + 1);
    const bool     is_last = lv_disp_flush_is_last(disp);
    s_reg++;                        // 本幀區數（兩條模式都計；判詞見 `MF_REG_SUM`）
    // ★ §99 統計口徑：一律以「真係推出去」為準（pushed/push_px/dt_flush_us）。
    //   合併推送模式下面對好多區，但只推一筆 ⇒ 用 flush_cb 呼叫次數計會假報。
    uint32_t dt_flush_us = 0;
    uint32_t push_px = 0;
    bool     pushed = false;

#if HUD_MERGED_FLUSH
    if (s_panelShadow) {
#if HUD_SHADOW_DIRECT
        // §127 Exp-A（direct_mode）：LVGL 已將每區渲染入陰影嘅**絕對座標**
        //   ⇒ 冇抄檔、冇逐區 bbox join（呢度收到嘅 area 恒係整屏，見旗標段坑①）。
        //   中間區只 `lv_disp_flush_ready()` 放行；唯一一筆推送喺 is_last：
        //   由 inv_areas 反推本幀真髒區 → 複寫充電環行（坑⑤）→ DCache 寫回（§106c）
        //   → `mf_push_bbox`（推嘅本來就係陰影 ⇒ 同 mf 共用，零改）。
        //   ⚠ inv_p 溢出降整屏（坑③）／rounder 失效冇全寬 ⇒ mf_push_bbox 自有
        //     三條出路兜底，呢度唔准自作聰明收窄。
        if (is_last) {
            lv_area_t bb;
            if (sd_frame_bbox(&bb)) {
                if (bb.x1 == 0 && bb.x2 == (lv_coord_t)(SCREEN_WIDTH - 1)) {
                    // 全寬帶 ⇒ 環行複寫＋寫回都係一段連續位址
                    naviui_ring_composite_rows(&s_panelShadow[(uint32_t)bb.y1 * SCREEN_WIDTH],
                                               bb.y1, bb.y2);
#if HUD_AERO_GYRO
                    // §172：姿態環複寫夾喺環複寫之後、寫回之前 ⇒ 環像素一併落 PSRAM，
                    //   且黑像素閘天然贏唔過環／前景（模組鐵律 4）。
                    AeroGyro::composite(&s_panelShadow[(uint32_t)bb.y1 * SCREEN_WIDTH],
                                        bb.y1, bb.y2);
#endif
#if HUD_BLEGALAXY
                    // §151：星系雷達同姿態環食同一個切片口徑（P／D 檔構造上唔會同屏，
                    //   順序只決定誰先佔黑像素；兩者都受「黑像素先寫」閘約束）。
                    BleGalaxyRadar::composite(&s_panelShadow[(uint32_t)bb.y1 * SCREEN_WIDTH],
                                              bb.y1, bb.y2);
#endif
#if HUD_CHARGE_FIELD
                    // §170：充電能量場照抄同一對參數（行距 466、只複寫 [y1,y2]）。
                    //   ⚠ 次序一定係**環複寫 → 場複寫 → 寫回**：場嘅黑像素先寫閘要读到
                    //   已經喺 buffer 入面嘅環／前景像素，排喺寫回之後就變咗「擦 PSRAM、
                    //   閘食 cache 舊值」，同一格可以兩邊都畫（§106c 教訓嘅另一面）。
                    ChargeEnergyField::composite(&s_panelShadow[(uint32_t)bb.y1 * SCREEN_WIDTH],
                                                 bb.y1, bb.y2);
#endif
                    Cache_WriteBack_Addr((uint32_t)&s_panelShadow[(uint32_t)bb.y1 * SCREEN_WIDTH],
                                         (uint32_t)(bb.y2 - bb.y1 + 1) * SCREEN_WIDTH * sizeof(uint16_t));
                } else {
                    // 唔該但唔明：rounder 失守（正常唔會發生）⇒ 保守寫回成個屏，
                    //   推送形態交返 mf_push_bbox 成本模型揀（寧貴唔錯）。
                    Cache_WriteBack_Addr((uint32_t)&s_panelShadow[0],
                                         (uint32_t)PANEL_PX * sizeof(uint16_t));
                }
                const uint32_t t_push = micros();
                push_px     = mf_push_bbox(&bb);
                dt_flush_us = micros() - t_push;
                pushed      = true;
            }
        }
#else
        const uint16_t *src = (const uint16_t *)&color_p->full;
        // §107：direct 模式下 LVGL 唔畫環（canvas 已摘走）⇒ 任何同環帶重疊嘅區
        //   未複寫就抄陰影，會用「冇環嘅背景」抹走環像素（§106b 教訓喺 mf 模式移植）。
        //   rounder 已鎖 x=0..465 ⇒ 區 buffer 行距 == 466 == 全屏行距，直接當切片複寫。
        //   （x 唔全寬嘅話 buffer 行距係 w，切片假設唔成立 ⇒ 寧願唔複寫，
        //     由 is_last 後嘅環 tick 自行補返。）
        if (area->x1 == 0 && area->x2 == SCREEN_WIDTH - 1) {
            naviui_ring_composite_rows((uint16_t *)&color_p->full, area->y1, area->y2);
#if HUD_AERO_GYRO
            // §172：同上行距 466 切片口徑；之後①段「抄檔＋寫回」自然帶埋姿態環像素入陰影。
            AeroGyro::composite((uint16_t *)&color_p->full, area->y1, area->y2);
#endif
#if HUD_BLEGALAXY
            // §151：同上——行距 466 切片，只覆寫 [y1,y2]，唔碰 x（§106g 全寬紅線）。
            BleGalaxyRadar::composite((uint16_t *)&color_p->full, area->y1, area->y2);
#endif
#if HUD_CHARGE_FIELD
            // §170：同上——切片口徑；之後①段「抄檔＋寫回」自然帶埋場像素入陰影。
            ChargeEnergyField::composite((uint16_t *)&color_p->full, area->y1, area->y2);
#endif
        }
        // §131 量測手：以下「抄檔＋DCache 寫回＋is_last 推送」分段計時（只累加唔印，
        //   判詞行喺 [FLUSH_SEG]）——blit 屬 LVGL 內部、唔能直接包圈，用
        //   `refr − copy − push` 反推。幀成本归因呢家先有三段實數。
        const uint32_t t_seg0 = micros();
        // ① 本區原樣抄入陰影（陰影 = 我哋認為面板而家應該係嘅完整內容）
        //   §優化#2：rounder 已鎖 X=0..465 ⇒ **全寬係常態**，而全寬時區 buffer 嘅
        //   行距（w=466）正好等於陰影行距（SCREEN_WIDTH=466）⇒ h 行喺兩邊都係
        //   同一段連續位址，一条 memcpy 就係整區（舊寫法逐 row call 466 次 memcpy：
        //   每次 ~932 B，函式開銷＋指針重算同數據本身同量級，屬純浪费）。
        //   ⚠ 呢個等價性只喺「全寬」成立：x1≠0 或 w≠466 時 buffer 行距係 w、
        //     陰影行距係 466 ⇒ 必須照舊逐行抄（下方 else）。
        const bool full_row_pitch = (area->x1 == 0 && w == SCREEN_WIDTH);
        if (full_row_pitch) {
            memcpy(&s_panelShadow[(uint32_t)area->y1 * SCREEN_WIDTH],
                   src, (size_t)h * SCREEN_WIDTH * sizeof(uint16_t));
        } else {
            for (uint32_t row = 0; row < h; row++) {
                memcpy(&s_panelShadow[(uint32_t)(area->y1 + row) * SCREEN_WIDTH + area->x1],
                       &src[row * w], (size_t)w * sizeof(uint16_t));
            }
        }
        // §107 DCache 寫回：抄檔係 CPU 寫，而推送由陰影讀起（§106c 教訓）⇒
        //   推之前把本區涉及嘅陰影行全部落盤。全寬下就係一段連續位址。
        if (full_row_pitch) {
            Cache_WriteBack_Addr((uint32_t)&s_panelShadow[(uint32_t)area->y1 * SCREEN_WIDTH],
                                 (uint32_t)h * SCREEN_WIDTH * sizeof(uint16_t));
        }
        {   // §131：本區「抄檔＋寫回」段累計（含未全寬而跳過寫回嘅區）
            static uint32_t s131_copy_us = 0, s131_copy_max = 0, s131_px = 0;
            const uint32_t dseg = micros() - t_seg0;
            s131_copy_us += dseg;
            if (dseg > s131_copy_max) s131_copy_max = dseg;
            s131_px += w * h;
            s_s131_copy_us = s131_copy_us; s_s131_copy_max = s131_copy_max; s_s131_copy_px = s131_px;
        }
        // ② 併入本幀外接矩形（手動 min/max：LVGL 8.3 嘅 `_lv_area_join` 係內部符號，唔准靠）
        if (s_mf_bbox.x2 < s_mf_bbox.x1) {
            s_mf_bbox = *area;
        } else {
            if (area->x1 < s_mf_bbox.x1) s_mf_bbox.x1 = area->x1;
            if (area->y1 < s_mf_bbox.y1) s_mf_bbox.y1 = area->y1;
            if (area->x2 > s_mf_bbox.x2) s_mf_bbox.x2 = area->x2;
            if (area->y2 > s_mf_bbox.y2) s_mf_bbox.y2 = area->y2;
        }
        // ③ 一幀一筆：只有本幀最後一區先推（推法見 `mf_push_bbox`：三條出路）
        if (is_last) {
            const uint32_t t_push = micros();
            push_px     = mf_push_bbox(&s_mf_bbox);
            dt_flush_us = micros() - t_push;
            pushed      = true;
            s_mf_bbox.x1 = 0; s_mf_bbox.y1 = 0; s_mf_bbox.x2 = -1; s_mf_bbox.y2 = -1;
            {   // §131：本幀推送段累計（一幀一筆）
                s_s131_push_us += dt_flush_us;
                if (dt_flush_us > s_s131_push_max) s_s131_push_max = dt_flush_us;
                s_s131_push_n++;
                s_s131_push_px += push_px;
            }
        }
#endif  // HUD_SHADOW_DIRECT
    } else
#endif
    {
        // 逐區直推：`full_refresh=1` 之下每幀只有一區（=整屏），所以都係一幀一筆
        // §106b：推送之前先把充電環（direct 模式底下 LVGL 冇畫）複寫入呢幀 buffer
        //   ⇒ 整屏幀永遠帶住環嘅最新位置，唔會拿舊環位扯走而家嘅彗星帶（撕裂）。
        // §106c：複寫行 CPU→DCache，而整屏推送讀嘅係 PSRAM ⇒ 唔寫回就推舊內容，
        //   啱啱寫過嘅環形段食正 miss ⇒ 「隨住亮帶走」嘅黑凹口（用家實見）。
        if (w == SCREEN_WIDTH && h == SCREEN_HEIGHT) {
            naviui_ring_composite((uint16_t *)&color_p->full);
#if HUD_AERO_GYRO
            // §172：整屏幀路徑（full_refresh=1）—複寫喺寫回之前，姿態環像素同幀上屏。
            AeroGyro::composite((uint16_t *)&color_p->full, 0, SCREEN_HEIGHT - 1);
#endif
#if HUD_BLEGALAXY
            // §151：整屏幀路徑——複寫必須喺 Cache_WriteBack_Addr 之前，否则推上去係舊內容。
            BleGalaxyRadar::composite((uint16_t *)&color_p->full, 0, SCREEN_HEIGHT - 1);
#endif
#if HUD_CHARGE_FIELD
            // §170：整屏幀路徑——同上（複寫喺寫回之前，場像素同幀上屏）。
            ChargeEnergyField::composite((uint16_t *)&color_p->full, 0, SCREEN_HEIGHT - 1);
#endif
            Cache_WriteBack_Addr((uint32_t)&color_p->full,
                                 (uint32_t)SCREEN_WIDTH * SCREEN_HEIGHT * sizeof(uint16_t));
        }
        gfx->draw16bitRGBBitmap(area->x1, area->y1, (uint16_t *)&color_p->full, w, h);
        // §105：整屏一筆之後先至有「面板所見」嘅完整座標系——記低呢塊 buffer
        if (w == SCREEN_WIDTH && h == SCREEN_HEIGHT) {
            s_ringFlushFb = (uint16_t *)&color_p->full;
        }
        dt_flush_us = micros() - t0;
        push_px     = w * h;
        pushed      = true;
    }

    // 幀尾歸檔（一定要喺推送**之後**：合併模式嘅 `mf_push_bbox` 係喺上面先加 `s_mf_rows`）
    if (is_last) {
        if (s_reg > s_reg_max) s_reg_max = s_reg;
        s_reg_sum += s_reg;
        s_reg = 0;
#if HUD_MERGED_FLUSH
        s_mf_rows_sum += s_mf_rows;
        s_mf_rows = 0;
#endif
    }

#if HUD_INV_VERIFY && !(HUD_MERGED_FLUSH)
    // 影子面板：把這一次推的區域原樣抄進「我們認為面板現在的樣子」。
    // 只在驗證版存在（交付版 HUD_INV_VERIFY=0 ⇒ 整段不存在，零開銷）。
    // ⚠ 合併推送模式已經喺上面抄過一次（同一塊 s_panelShadow），唔准抄兩次——
    //   第二次會以「區對齊嘅起點」覆蓋第一次嘅絕對座標，陰影即刻變錯。
    if (s_panelShadow) {
        const uint16_t *src = (const uint16_t *)&color_p->full;
        for (uint32_t row = 0; row < h; row++) {
            memcpy(&s_panelShadow[(uint32_t)(area->y1 + row) * SCREEN_WIDTH + area->x1],
                   &src[row * w], (size_t)w * sizeof(uint16_t));
        }
    }
#endif

    static uint32_t s_last_flush_log = 0;
    // ★ 以「每秒彙總」統計 flush（唔係每秒取樣一條）：
    //   單睇一條 flush 無法回答「每秒到底推咗幾多像素」，亦無法區分
    //   「1 條全屏」與「4 條小區域」（兩者畫素可能相同）。
    //   流暢度嘅成本模型係 `Σ 區域畫素 × 每畫素匯流排時間`，所以要嘅係加總量。
    //   ⚠ §99：n=/px_sum= 計嘅係**真係推出去**嘅筆數與面積（合併模式一幀一筆），
    //   reg_sum/reg_max 先係「本幀有幾多個髒區」⇒ 兩組一齊睇先分得開
    //   「合併有效（reg 大而 n 細）」定「根本冇得合併（reg≈n）」。
    static uint32_t s_fs_n = 0, s_fs_full = 0, s_fs_px = 0, s_fs_px_max = 0;
    static uint32_t s_fs_t = 0, s_fs_t_max = 0;
    uint32_t now = millis();
    if (pushed) {
        s_fs_n++;
        s_fs_px += push_px;
        s_fs_t += dt_flush_us;
        if (push_px > s_fs_px_max) s_fs_px_max = push_px;
        if (dt_flush_us > s_fs_t_max) s_fs_t_max = dt_flush_us;
        // 「全屏」判據用面積：bbox 可能唔係方方正正 466×466，但像素數一樣就一樣貴
        if (push_px == (uint32_t)(SCREEN_WIDTH * SCREEN_HEIGHT)) s_fs_full++;
    }
    if (now - s_last_flush_log >= 1000) {
        s_last_flush_log = now;
        // ★ 流暢度：呢行預設「只進 FlightLog 環」（微秒級、不碰 USB）——
        //   若無條件走 `Serial.printf`，等於喺**渲染路徑正中央**做 USB CDC 輸出。
        //   本專案已經 `Serial.setTxTimeoutMs(0)`（main.cpp:1858）⇒ 環滿即丟行、唔會
        //   stall 任務，但丟行就等于「呢個判詞冇數」⇒ 所以照舊唔准無條件印。
        //   要線上串流除錯：`-DHUD_RENDER_DIAG=1`；
        //   只要呢一行可见（合併推送嘅判詞）：`-DHUD_FLUSH_STAT_SERIAL=1`
        //   （預設已經跟住 `HUD_MERGED_FLUSH`，即 mf env 天然可见、default／lean 唔印）。
#if HUD_RENDER_DIAG || HUD_FLUSH_STAT_SERIAL
        Serial.printf("[FLUSH_STAT] n=%u full=%u px_sum=%u px_max=%u t_sum=%u us t_max=%u us reg=%u/%u rows=%u all=%u src=bg%u,show%u,flash%u,arc%u\n",
                      (unsigned)s_fs_n, (unsigned)s_fs_full, (unsigned)s_fs_px,
                      (unsigned)s_fs_px_max, (unsigned)s_fs_t, (unsigned)s_fs_t_max,
                      MF_REG_SUM, MF_REG_MAX, MF_ROWS_SUM, MF_ALL_N,
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_BG],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_SHOW],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_FLASH],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_ARCOPA]);
#else
        flightLogPrintf("[FLUSH_STAT] n=%u full=%u px_sum=%u px_max=%u t_sum=%u us t_max=%u us reg=%u/%u rows=%u all=%u src=bg%u,show%u,flash%u,arc%u",
                      (unsigned)s_fs_n, (unsigned)s_fs_full, (unsigned)s_fs_px,
                      (unsigned)s_fs_px_max, (unsigned)s_fs_t, (unsigned)s_fs_t_max,
                      MF_REG_SUM, MF_REG_MAX, MF_ROWS_SUM, MF_ALL_N,
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_BG],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_SHOW],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_FLASH],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_ARCOPA]);
#endif
        s_fs_n = s_fs_full = s_fs_px = s_fs_px_max = s_fs_t = s_fs_t_max = 0;
        s_reg_sum = s_reg_max = 0;              // 區數：兩條模式都計 ⇒ 無條件清
#if HUD_MERGED_FLUSH
        s_mf_rows_sum = 0;
        s_mf_all = 0;
#endif
        for (int i = 0; i < NAVI_FULLINV_N; i++) g_navi_fullinv[i] = 0;
#if HUD_MERGED_FLUSH
        // §131 三段歸因（1 s 一條，同 [FLUSH_STAT] 同窗）：
        //   refr=本窗最差一輪 lv_timer_handler()（渲染＋推送全程）；
        //   copy=抄檔＋寫回累計 µs／最差區／累計 px；push=推送筆數／累計 µs／最差筆／px。
        //   blit＝refr−copy−push（LVGL 內部逐區渲染冇計時點，只能反推；canvas 14 ms 喺 blit 內）。
        Serial.printf("[FLUSH_SEG] refr=%u us | copy=%u us max=%u us px=%u | push n=%u sum=%u us max=%u us px=%u\n",
                      (unsigned)s_s131_refr_us,
                      (unsigned)s_s131_copy_us, (unsigned)s_s131_copy_max,
                      (unsigned)s_s131_copy_px, (unsigned)s_s131_push_n,
                      (unsigned)s_s131_push_us, (unsigned)s_s131_push_max,
                      (unsigned)s_s131_push_px);
        s_s131_refr_us = 0;
        s_s131_copy_us = s_s131_copy_max = s_s131_copy_px = 0;
        s_s131_push_us = s_s131_push_max = s_s131_push_n = s_s131_push_px = 0;
#endif
    }

#if HUD_RENDER_DIAG || HUD_MERGED_FLUSH
    // 每幀嚴格歸因（renderdiag env ＋ §99 合併推送 env）：
    //   FLUSH_STAT 以「每秒」彙總，分不清「同一幀 2 區＝拼接窗口」與「兩幀各 1 區」。
    //   `lv_disp_flush_is_last` 畀咗每幀邊界 ⇒ 逐幀統計：r=區數、push=真推送筆數、
    //   px=幀推送總面積、bus=推送總時間、
    //   gap_max=**同一幀內**對上筆推送完 → 下一筆推送開始嘅間隔
    //   （即面板上「A 新 B 舊」同時可見嘅窗口，呢個先係多區拼接嘅直接觀測量）。
    //   ⚠ 幀邊界一定要清 `s_fr_prev_end`：合併推送模式一幀只有一筆，
    //     唔清就會將「幀同幀之間嘅空閒」誤報成撕裂窗口（假紅）。
    //   判詞：合併版應該 `r>=2`（有得合併）而 `push=1`、`gap_max=0` ⇒ 拼接窗口構造上唔存在。
    //   ⚠ 印行節流：合併推送（冇 renderdiag）之下每幀都印會講緊 20–60 行/秒，
    //     USB 端一定丟行、渲染路徑又多一份工作量 ⇒ 每 1 s 至多一條（照樣計全所有幀，
    //     呢行變唔再係「呢一幀」而係「呢 1 s 內 r>=2 嘅幀」嘅最差值）。
    static uint32_t s_fr_r = 0, s_fr_push = 0, s_fr_px = 0, s_fr_bus = 0,
                    s_fr_gap_max = 0, s_fr_prev_end = 0;
    static uint32_t s_fr_multi = 0;             // 本窗口 r>=2 嘅幀數
    static uint32_t s_fr_last_log = 0;
    s_fr_r++;                                   // 區數：每呼叫一次 flush_cb 就係一區
    if (pushed) {
        if (s_fr_prev_end) {
            uint32_t gap = t0 - s_fr_prev_end;  // micros 單調（同 dt_flush_us 同一 wrap 假設）
            if (gap > s_fr_gap_max) s_fr_gap_max = gap;
        }
        s_fr_push++;
        s_fr_px += push_px;
        s_fr_bus += dt_flush_us;
        s_fr_prev_end = micros();               // 呢筆真係推完嘅時刻
    }
    g_lvFlushCount += pushed ? 1u : 0u;
    if (is_last) {
        g_lvFrameCount++;
#if HUD_DEBUG_UI
        naviui_speed_lag_pixel_75i(millis());   // 數字到呢一刻先至真係上咗屏
#endif
        if (s_fr_r >= 2) {
            s_fr_multi++;
#if HUD_RENDER_DIAG
            Serial.printf("[FR_FRAME] r=%u push=%u px=%u bus=%u gap_max=%u us\n",
                          (unsigned)s_fr_r, (unsigned)s_fr_push, (unsigned)s_fr_px,
                          (unsigned)s_fr_bus, (unsigned)s_fr_gap_max);
            s_fr_multi = 0;
#else
            const uint32_t frm_now = millis();
            if (frm_now - s_fr_last_log >= 1000) {
                s_fr_last_log = frm_now;
                Serial.printf("[FR_FRAME] r=%u push=%u px=%u bus=%u gap_max=%u us n2=%u\n",
                              (unsigned)s_fr_r, (unsigned)s_fr_push, (unsigned)s_fr_px,
                              (unsigned)s_fr_bus, (unsigned)s_fr_gap_max,
                              (unsigned)s_fr_multi);
                s_fr_multi = 0;
            }
#endif
        }
        s_fr_r = s_fr_push = s_fr_px = s_fr_bus = s_fr_gap_max = s_fr_prev_end = 0;
    }
#else
    // ★ §99 口徑：`g_lvFlushCount` = **真推送筆數**（合併模式一幀一筆），
    //   唔再係「flush_cb 被呼叫幾次」。§97 喚醒閘門（`s_wake_flush_base` 比對佢）
    //   靠嘅就係「有冇一幀真係落咗 GRAM」，所以呢度必須用推送事件、唔准用呼叫事件。
    g_lvFlushCount += pushed ? 1u : 0u;
    if (is_last) {
        g_lvFrameCount++;
#if HUD_DEBUG_UI
        naviui_speed_lag_pixel_75i(millis());   // 數字到呢一刻先至真係上咗屏
#endif
    }
#endif
    lv_disp_flush_ready(disp);
}

// §115：taskReadSerial 留喺 Core 1、優先級 1→**5**（>TaskDisplay 嘅 4）：
//   佢同渲染任務共核之後，佇列唯一餵食點唔可以再俾渲染長突發餓死。
//   開銷可控：每輪只做「drain 已buffer嘅 bytes＋非阻塞 tick」，解碼 79 B 幀
//   係 µs 級；掃描／連線阻塞時本任務入 Blocked 狀態，CPU 立刻返俾渲染。
// 原設計 Core 1 串口與藍牙通訊任務: taskReadSerial (Stack 6144, Pri 5, Core 1)
#ifdef ENABLE_LED_LINK
#include "LedLink.h"
#endif

void taskReadSerial(void *pvParameters) {
    Serial.println("[FreeRTOS] taskReadSerial started on Core 1");
    TeslaCarStatus lastSentStatus;
    // §98 [RXSTALL] 窗口統計：只有超標嗰輪先结算，1 s 最多一行 ⇒ 閒時零流量。
    static uint32_t s_stall_n = 0, s_stall_max_us = 0, s_stall_last_log = 0;

    while (true) {
        const uint32_t t_iter0_us = micros();
        g_TeslaSerial.update();
        const uint32_t t_upd_us = micros() - t_iter0_us;

        TeslaCarStatus currentStatus = g_TeslaSerial.getStatus();
        if (s_telemetryQueue != nullptr) {
            // 發送至顯示佇列，覆寫舊數據
            xQueueOverwrite(s_telemetryQueue, &currentStatus);
        }

#if HUD_WIFI_CONFIG
        // §124 config mode 生命週期（兩步都喺本任務、Core 1 行）：
        //   ①enterIfNeeded：有請求 ⇒ 閂 BLE 鏈 → 起 AP／DNS／網頁／portal task
        //   ②triggerTick：方向盤鍵長按偵測（已入 mode 就自己唔做）
        //   ⚠ 位置紅線：一定要排喺 xQueueOverwrite **之後**——進入 config mode 會
        //     deinit 成個 NimBLE，呢一刻佇列照舊有完整副本 ⇒ TaskDisplay 唔會食到
        //     半截狀態；反之若喺 update() 中間做就會喺回調裡碰到已釋放嘅特徵物件。
        hudPortalEnterIfNeeded();
        hudPortalTriggerTick(currentStatus, millis());
#endif

#ifdef ENABLE_LED_LINK
        // LED 燈帶（TL$）：BLE client 狀態機＋信號→燈效映射。
        // 掛本任務而非開新任務：內部 SRAM 只剩 ~36 KB，再養一支 6 KB 棧嘅任務會
        // 擠迫 xTaskCreate；tick 本身非阻塞（connect 除外，低頻）。
        // ⚠ connect／掃描喺本任務內係**阻塞**呼叫 ⇒ 一发起，上面嗰兩行
        //   （update／xQueueOverwrite）就停擺，畫面凍喺最後一幀。行車／倒車期間
        //   先把「发起權」閂咗（燈帶照推送，唔中斷）：只有 P 檔泊定
        //   （或未接到車況）先准扫描/重連。
        const bool led_drive_busy = currentStatus.isLinked &&
            (currentStatus.gear == 'R' || currentStatus.gear == 'D' ||
             currentStatus.speed > 0);
        // §124 `led_on`：0 ⇒ 燈帶 BLE client 成段唔跑（唔 scan、唔連、唔推送效果）。
        //   配置只喺開機套用 ⇒ 唔會發生「連住燈帶中途熄」，所以唔使補發 FX_OFF。
        //   顺便攞返一條實車痛點：呢度嘅 scan/connect 係本任務內嘅**阻塞**呼叫。
        //   ⚠ 第二條閘（結構性、唔係偏好）：config mode 已 `NimBLEDevice::deinit()`
        //     ⇒ 燈帶 client 攞住嘅全部係已釋放物件，呢度唔准再 tick。
        const bool led_enabled = (hudCfg().led_enabled != 0)
#if HUD_WIFI_CONFIG
                                 && !hudPortalActive()
#endif
            ;
        uint32_t t_led_us = 0;
        if (led_enabled) {
            ledLinkSetDriveGate(led_drive_busy);
            // §180 第二格門：**射頻擁有權**（判據唯一真相喺 TeslaSerial::carLinkWantsRadio）。
            //   上面嗰條 `led_drive_busy` 食嘅係 `isLinked`，而呢格要嘅係「封包一靜就讓路」
            //   ——`isLinked` 仲係 true 嘅嗰 12 s 空窗正正係「上車敲檔屏幕凍住」嘅時段：
            //   車況鏈已經斷線想重連，燈帶卻因為「未標行車」而照掃照連。
            ledLinkSetCarRadioPriority(g_TeslaSerial.carLinkWantsRadio());
            const uint32_t t_led0 = micros();
            ledLinkTick();
            t_led_us = micros() - t_led0;
            ledLinkMapSignals(currentStatus);
        }
#else
        const uint32_t t_led_us = 0;
#endif

#if HUD_BLEGALAXY
        // §151 星系雷達射頻窗：掛**本任務**（Core 1／taskReadSerial）而唔係渲染任務——
        //   起掃食嘅係車況鏈嗰份 NimBLEScan 單例＋同一把射頻治理，兩邊要喺同一支任務
        //   先至冇 race；start(...,nullptr,false) 本身非阻塞。
        //   ⚠ 呢度**唔另設 config mode 閘**：paused 判據嘅真相係 TeslaSerial 嗰份
        //     s_radioPaused（§124），requestObservedScanWindow 內部已經呢條閘拒絕 —— 抄第二份
        //     就係 §25⑦ 講嘅分岔缺陷。
        BleGalaxyRadar::radioTick((uint8_t)currentStatus.gear, (uint32_t)millis());
#endif

        // ---- §98 [RXSTALL]：Core 1 有任何一步超過 HUD_RXSTALL_MS ⇒ 印一行 -------------
        //   呢條先係「落車再上車、敲檔屏幕凍住」嘅**頭號嫌疑人**：本任務係佇列唯一
        //   餵食點，`g_TeslaSerial.update()` 入面埋咗重連引擎（每 2 s 起一輪 3 s active
        //   scanning）＋`connect()`，`ledLinkTick()` 入面埋咗燈帶 client 嘅 scan/connect；
        //   呢啲呼叫一旦阻塞，渲染任務就「照渲染但食唔到新值」＝畫面凍喺最後一幀，
        //   而且 P 檔係 LED gate 開住嘅狀態 ⇒ 落車再上車嗰陣命中窗口最大。
        //   判讀：
        //     upd= 大 ⇒ 車況鏈自己阻塞（掃描／連線／UART AT 往返）
        //     led= 大 ⇒ 燈帶 client 阻塞（lean 映像冇 LED_LINK，直接對證）
        //     兩段都細但 iter 大 ⇒ §115 後本任務（pri5）已壓住渲染（pri4），仲搶唔到
        //     CPU 即有更短命高優先級任務／中斷臨界區 ⇒ 同時間核對 [FREEZE] 嘅 upd=/refr= 邊步肥
        {
            const uint32_t iter_us = micros() - t_iter0_us;
            if (iter_us >= (HUD_RXSTALL_MS * 1000u)) {
                s_stall_n++;
                if (iter_us > s_stall_max_us) s_stall_max_us = iter_us;
                const uint32_t now = millis();
                if (now - s_stall_last_log >= HUD_RXSTALL_LOG_MIN_MS) {
                    s_stall_last_log = now;
                    Serial.printf("[RXSTALL] core1 iter=%ums upd=%ums led=%ums n=%u max=%ums "
                                  "link=%d gear=%c spd=%d\n",
                                  (unsigned)(iter_us / 1000u), (unsigned)(t_upd_us / 1000u),
                                  (unsigned)(t_led_us / 1000u), (unsigned)s_stall_n,
                                  (unsigned)(s_stall_max_us / 1000u),
                                  currentStatus.isLinked ? 1 : 0, currentStatus.gear,
                                  currentStatus.speed);
                    flightLogPrintf("[RXSTALL] core1 iter=%ums upd=%ums led=%ums n=%u max=%ums "
                                    "link=%d gear=%c",
                                    (unsigned)(iter_us / 1000u), (unsigned)(t_upd_us / 1000u),
                                    (unsigned)(t_led_us / 1000u), (unsigned)s_stall_n,
                                    (unsigned)(s_stall_max_us / 1000u),
                                    currentStatus.isLinked ? 1 : 0, currentStatus.gear);
                    s_stall_n = 0;
                    s_stall_max_us = 0;
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

#include <nvs_flash.h>

static void initNVS() {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    if (ret == ESP_OK) {
        Serial.println("[NVS] Flash storage initialized successfully.");
    } else {
        Serial.printf("[NVS] Warning: nvs_flash_init: 0x%x\n", ret);
    }
}

// ==============================================================================
// 開機原因記錄
// ------------------------------------------------------------------------------
// 背景：「系統自動重啟」可以無 panic 痕跡——panic backtrace 由 ESP-ROM 直接寫
//   UART，**唔經 Arduino Serial 物件**，FlightLog 嘅鏡射攔唔到。要判定重啟種類，
//   唯一可靠來源是開機時讀 `esp_reset_reason()`（硬體暫存器，不受前一次當機影響）。
//
// 為什麼要「累計」而不只看單次：單次 `ESP_RST_TASK_WDT` 可能只是偶發；
//   連續多次同一原因 = 穩定重現的缺陷。計數存在 NVS（每次開機最多寫一次）。
//
// ⚠ 順序要求：必須在 FlightLog 掛載之後、且在任何可能失敗的初始化之前呼叫，
//   這樣即使後面的初始化把板子搞掛，日誌尾端仍留有本次開機原因。
// ==============================================================================
#include <esp_system.h>
#include <esp_sleep.h>
#include <rom/rtc.h>

static const char* resetReasonText(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_UNKNOWN:   return "UNKNOWN";
        case ESP_RST_POWERON:   return "POWERON (正常上電)";
        case ESP_RST_EXT:       return "EXT (外部腳位復位)";
        case ESP_RST_SW:        return "SW (軟體呼叫 esp_restart)";
        case ESP_RST_PANIC:     return "PANIC (異常/斷言 → abort)";
        case ESP_RST_INT_WDT:   return "INT_WDT (中斷看門狗)";
        case ESP_RST_TASK_WDT:  return "TASK_WDT (任務看門狗)";
        case ESP_RST_WDT:       return "WDT (其他看門狗)";
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP (深睡喚醒)";
        case ESP_RST_BROWNOUT:  return "BROWNOUT (供電電壓不足)";
        case ESP_RST_SDIO:      return "SDIO";
        default:                return "?";
    }
}

static bool resetReasonIsCrash(esp_reset_reason_t r) {
    return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT ||
           r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT;
}

static void logBootCause() {
    esp_reset_reason_t reason = esp_reset_reason();
    // rtc_get_reset_reason 給的是更細的硬體層原因（與上面互補，不是替代）
    uint32_t rtc0 = (uint32_t)rtc_get_reset_reason(0);
    esp_sleep_wakeup_cause_t wake = esp_sleep_get_wakeup_cause();

    Serial.println("-------------------------------------------------------");
    Serial.printf("[BOOT] reset_reason = %d (%s)\n", (int)reason, resetReasonText(reason));
    Serial.printf("[BOOT] rtc_reset_reason(0) = %u | wakeup_cause = %d\n",
                  (unsigned)rtc0, (int)wake);
    Serial.printf("[BOOT] heap free = %u B | min free = %u B\n",
                  (unsigned)esp_get_free_heap_size(),
                  (unsigned)esp_get_minimum_free_heap_size());

    if (resetReasonIsCrash(reason)) {
        Serial.println("[BOOT] *** 上一次執行不是正常結束（當機/看門狗/掉電）***");
        Serial.println("[BOOT] *** 請看本行之前日誌的最後 20 行 = 死亡位置 ***");
    }

    // 累計當機次數（NVS；只在異常復位時 +1，正常上電不動計數）
    // ★ 種類都要同時落 NVS：得返計數嘅話，「異常復位 N 次」永遠分唔到係 TASK_WDT
    //   定 BROWNOUT ⇒ 判唔到「穩定重現」定「一次性供電事故」。種類欄缺紀錄（255）
    //   嘅舊計數查唔返原因，唔好當佢哋有實證。
    Preferences diagPrefs;
    uint32_t lastCrashR    = 255;   // 255 = 無紀錄（唔係任何 esp_reset_reason_t 值）
    uint32_t lastCrashBoot = 0;
    if (diagPrefs.begin("diag", false)) {
        uint32_t crashCnt = diagPrefs.getUInt("crashCnt", 0);
        uint32_t bootCnt  = diagPrefs.getUInt("bootCnt", 0) + 1;
        // 先讀後寫：要嘅係**之前**嗰次嘅種類；本次若係崩潰，下面會即刻覆蓋。
        lastCrashR    = diagPrefs.getUInt("lastCrashR", 255);
        lastCrashBoot = diagPrefs.getUInt("lastCrashBoot", 0);
        if (resetReasonIsCrash(reason)) {
            crashCnt++;
            diagPrefs.putUInt("lastCrashR", (uint32_t)reason);
            diagPrefs.putUInt("lastCrashBoot", bootCnt);
        }
        diagPrefs.putUInt("bootCnt", bootCnt);
        diagPrefs.putUInt("crashCnt", crashCnt);
        diagPrefs.end();
        Serial.printf("[BOOT] 累計開機 %u 次 / 異常復位 %u 次\n",
                      (unsigned)bootCnt, (unsigned)crashCnt);
    } else {
        Serial.println("[BOOT] WARNING: NVS namespace 'diag' 開啟失敗，無法累計當機次數");
    }

    // 上一次異常復位的種類，供跨開機比對（「每次都是 TASK_WDT」= 穩定重現）
    Serial.printf("[BOOT] 本次判定：%s\n", resetReasonIsCrash(reason) ? "異常復位" : "正常開機");
    if (resetReasonIsCrash(reason)) {
        Serial.printf("[BOOT] 本次崩潰種類：%s（已落 NVS，下次開機可追溯）\n",
                      resetReasonText(reason));
    } else if (lastCrashR == 255) {
        Serial.println("[BOOT] 無異常復位類型紀錄（類型欄位為新增；之前嘅計數查唔返原因）");
    } else {
        Serial.printf("[BOOT] 最近一次異常復位：%s（發生喺第 %u 次開機）\n",
                      resetReasonText((esp_reset_reason_t)lastCrashR),
                      (unsigned)lastCrashBoot);
    }
    Serial.println("-------------------------------------------------------");
}

// ============================================================================
// 撕裂「移動縫」光學探針（規格／理由見 NaviUI.h 嗰段註解）
// 狀態全部只喺 TaskDisplay（§115 起 Core 1）用：啟動來自指令任務，但真正改 LVGL 物件
//   一律喺 loop 度做 ⇒ 唔使鎖，亦唔會撞渲染任務。
// ============================================================================
#define HUD_SEAM_BAR_H      6u      // 亮線粗（畫素）
#define HUD_SEAM_STEP_MS    40u     // 移動節拍（推送跟唔上時 LVGL 自然合併）
#define HUD_SEAM_STEP_PX    8u      // 每步下落幾多畫素（466/8 ⇒ 一掃 ~2.3 s）
#define HUD_SEAM_DEF_S      20u     // 預設時長
#define HUD_SEAM_MAX_S      60u     // 上限：唔准无限期佔住畫面

static lv_obj_t* s_seam_dim  = nullptr;   // 壓暗背景（純黑、無閃爍）
static lv_obj_t* s_seam_bar  = nullptr;   // 掃落嘅亮線
static uint32_t  s_seam_until = 0;
static uint32_t  s_seam_next  = 0;
static uint16_t  s_seam_y     = 0;
static uint32_t  s_seam_ticks = 0;
static bool      s_seam_stop_req = false;
static const char* s_seam_stop_why = nullptr;

bool hudSeamProbeActive() {
    // 「已經武装」都算 active：啟動同起物件之間隔住一個 loop，如果只認物件，
    //   探針剛好喺熄屏狀態啟動時會俾熄屏政策慢一步 ⇒ 白掃一秒黑屏。
    return (s_seam_until != 0) && !s_seam_stop_req;
}

void hudSeamProbeStop(const char* why) {
    // 只記「要求」，實際刪除交俾 TaskDisplay：指令任務唔准直接動 LVGL 物件。
    // ⚠ 條件一定要連 `s_seam_until` 一齊睇：物件係**惰性**起（要等渲染迴圈行到
    //   嗰度先起），所以「已武装但未起物件」係一個真實存在嘅中間態。若 guard 只認
    //   `s_seam_bar || s_seam_stop_req`，行車中啟動 `~SEAM` 時，安全紅線嗰次
    //   `hudSeamProbeStop()` 會被 guard 自己吞咗 ⇒ 探針永久卡喺武装狀態，而
    //   `hudSeamProbeActive()` 因為 `(until != 0) && !stop_req` 恆真 ⇒ **熄屏政策被
    //   永久壓住**（熄唔到屏＝AMOLED 烙印＋耗電）；「預設時長完結」同用家嘅
    //   `~SEAM=OFF` 都會同樣被吞，行車期間唯一出路係 reboot。
    if (!s_seam_bar && !s_seam_stop_req && !s_seam_until) return;
    s_seam_stop_req = true;
    s_seam_stop_why = why ? why : "stop";
}

bool hudSeamProbeStart(uint32_t dur_ms) {
    if (dur_ms == 0) dur_ms = HUD_SEAM_DEF_S * 1000u;
    uint32_t secs = (dur_ms + 999u) / 1000u;
    if (secs > HUD_SEAM_MAX_S) secs = HUD_SEAM_MAX_S;
    if (s_seam_bar || s_seam_stop_req) hudSeamProbeStop("重新啟動");
    s_seam_ticks = 0;
    s_seam_y     = 0;
    s_seam_until = millis() + secs * 1000u;
    s_seam_next  = 0;                       // 0 ⇒ 落返 loop 即刻行第一步
    Serial.printf("[SEAM] 探針啟動：%u s。望住螢幕：正常見到**一條**白線由上掃落；"
                  "如果白線**斷成兩條**／有橫跨螢幕嘅移動界線 ⇒ 面板係邊寫邊掃描"
                  "（真・撕裂），請即刻記低時間。\n", (unsigned)secs);
    flightLogPrintf("[SEAM] probe start secs=%u", (unsigned)secs);
    return true;
}

// 喺 lv_timer_handler() 之前呼叫：改物件 ⇒ 同一輪就推出螢幕。
static void hudSeamProbeTick(uint32_t now_ms, const TeslaCarStatus& car) {
    if (s_seam_stop_req) {
        const char* why = s_seam_stop_why ? s_seam_stop_why : "stop";
        s_seam_stop_req = false;
        s_seam_stop_why = nullptr;
        if (s_seam_bar) lv_obj_del(s_seam_bar);
        if (s_seam_dim) lv_obj_del(s_seam_dim);
        s_seam_bar = nullptr;
        s_seam_dim = nullptr;
        s_seam_until = 0;
        Serial.printf("[SEAM] 探針結束：%s（共 %u 步）\n", why, (unsigned)s_seam_ticks);
        flightLogPrintf("[SEAM] probe end: %s ticks=%u", why, (unsigned)s_seam_ticks);
        lv_obj_invalidate(lv_scr_act());    // 交返整屏俾正式 UI
        return;
    }
    if (!s_seam_bar && !s_seam_until) return;

    // 安全紅線：行車中絕對唔准有探針（遮挡行車資訊）⇒ 即時退出，唔使等用家。
    if (car.gear != 'P' || car.speed != 0) {
        hudSeamProbeStop("安全紅線：非 P 檔静止 ⇒ 即時退出");
        return;
    }
    if ((int32_t)(now_ms - s_seam_until) >= 0) {
        hudSeamProbeStop("預設時長完結");
        return;
    }
    if (!s_seam_bar) {
        // 起物件：dim 底（靜態黑、純壓暗，無閃爍）＋亮線。兩者都放 top layer，
        // 建嘅次序即 z 序 ⇒ dim 先起、亮線後起先至會喺最上面。
        s_seam_dim = lv_obj_create(lv_layer_top());
        lv_obj_set_size(s_seam_dim, SCREEN_WIDTH, SCREEN_HEIGHT);
        lv_obj_set_pos(s_seam_dim, 0, 0);
        lv_obj_set_style_radius(s_seam_dim, 0, 0);
        lv_obj_set_style_bg_color(s_seam_dim, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(s_seam_dim, LV_OPA_90, 0);
        lv_obj_set_style_border_width(s_seam_dim, 0, 0);
        lv_obj_clear_flag(s_seam_dim, LV_OBJ_FLAG_SCROLLABLE);

        s_seam_bar = lv_obj_create(lv_layer_top());
        lv_obj_set_size(s_seam_bar, SCREEN_WIDTH, HUD_SEAM_BAR_H);
        lv_obj_set_style_radius(s_seam_bar, 0, 0);
        lv_obj_set_style_bg_color(s_seam_bar, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(s_seam_bar, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_seam_bar, 0, 0);
        lv_obj_set_style_pad_all(s_seam_bar, 0, 0);
        lv_obj_clear_flag(s_seam_bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_y(s_seam_bar, 0);
    }
    if ((int32_t)(now_ms - s_seam_next) < 0) return;
    s_seam_next = now_ms + HUD_SEAM_STEP_MS;
    s_seam_y = (uint16_t)((s_seam_y + HUD_SEAM_STEP_PX) % SCREEN_HEIGHT);
    lv_obj_set_y(s_seam_bar, s_seam_y);
    s_seam_ticks++;
}

// ============================================================================
// §96 落車告別圖（熄屏前 5 秒）
// 物件只喺 TaskDisplay（§115 起 Core 1）建立／刪除，同撕裂探針同一口徑：
//   指令任務只准改旗號，改 LVGL 物件一律留喺渲染迴圈入面。
// ============================================================================
static lv_obj_t*  s_farewell_dim = nullptr;   // 純黑底：盖住凍住嘅正式 UI
static lv_obj_t*  s_farewell_img = nullptr;   // 告別圖（§120②：1 秒 img_opa 漸入）
// §120v2 彩虹外框：72 片×5° 只作**色相分片**；「填滿」由掃描頭 live_end 逐 tick
//   連續推进（同充電環彗星逐幀累積相位同一節奏），唔再逐段 clear HIDDEN 啪跳。
//   start/end＝切片固定邊界；live_end∈[start,end]＝而家填到幾多度。
typedef struct { int16_t start, end, live_end; lv_coord_t x1, y1, x2, y2; } fw_seg_t;
static lv_obj_t*  s_farewell_seg_box[FAREWELL_RING_SEGS];
static fw_seg_t   s_farewell_seg_geom[FAREWELL_RING_SEGS];
static uint8_t    s_farewell_img_opa = 0xFF;     // 上次寫入嘅 img_opa（0xFF=未寫）
static uint32_t   s_farewell_until = 0;       // 0＝唔喺告別階段
static bool       s_farewell_stop_req = false;
static const char* s_farewell_stop_why = nullptr;
static uint32_t   s_farewell_shown_ms = 0;    // 取證用：本段實際停留咗幾耐
static bool       s_farewell_preview = false;  // §96 台架預覽（`~BYE`）：唔使凑落車證據
static bool       s_farewell_armed = true;     // 一次「亮→熄」只准武裝一次（防循環重show）

bool hudFarewellActive() {
    // 「已经武装」都算 active：武装（改旗號）同起物件之間隔住一個 loop，
    //   只認物件會俾熄屏政策慢一步 ⇒ 告別圖永遠遲一幀先出現。
    return (s_farewell_until != 0) && !s_farewell_stop_req;
}

void hudFarewellStart(uint32_t now_ms) {
    if (s_farewell_until) return;             // 已喺階段中：唔准重置倒數
    s_farewell_until = now_ms + HUD_FAREWELL_MS;
    s_farewell_shown_ms = 0;
    Serial.printf("[FAREWELL] 告別圖上路：%u ms 後落熄屏指令（0x51=0 ＋ 0x28）\n",
                  (unsigned)HUD_FAREWELL_MS);
    flightLogPrintf("[FAREWELL] start hold=%ums", (unsigned)HUD_FAREWELL_MS);
}

// 台架／實車預覽：即刻擺 5 秒告別圖，**唔改變**熄屏判定（完結後政策照原樣接管）。
//   為什麼要呢條路徑：告別圖本来要凑齊「落車邊沿＋45 s 冇郁」先睇到，
//   用家喺枱架根本無辦法校圖（位置、有冇被圓邊切走、亮度）。
void hudFarewellPreview() {
    s_farewell_preview = true;
    s_farewell_armed = false;   // 預覽唔准「用完」真·熄屏嗰次武裝 ⇒ 唔該唔到兩輪 5 秒
    hudFarewellStart(millis());
}

void hudFarewellStop(const char* why) {
    // ⚠ guard 一定要睇 `s_farewell_until` 而唔係物件：物件係**惰性**起（等渲染迴圈
    //   行到先起），「已武装但未起物件」係真實存在嘅中間態。若只認物件，呢 5 秒嘅
    //   頭一幀收到喚醒證據時，取消會被 guard 自己吞咗 ⇒ 告別圖卡喺武装狀態、
    //   而熄屏倒數被永久壓住。
    if (!s_farewell_until) return;
    s_farewell_stop_req = true;
    s_farewell_stop_why = why ? why : "stop";
}

// §120 helper：彩虹段外接矩形（口徑同 NaviUI.cpp `arc_band_calc_box`——角度樣本
//   × 筆畫帶 [R−W, R] 嘅點集 bbox，夾 0..465、加 2 px 掩碼餘量）。
static void farewell_seg_calc_box(fw_seg_t* g)
{
    const int steps = (g->end > g->start ? g->end - g->start : g->start - g->end) + 1;
    float xmin = 1e9f, xmax = -1e9f, ymin = 1e9f, ymax = -1e9f;
    const float k = acosf(-1.0f) / 180.0f;
    for (int i = 0; i <= steps; i++) {
        float t = ((float)g->start + ((float)g->end - (float)g->start) * (float)i / (float)steps) * k;
        float sx = cosf(t), sy = sinf(t);
        float xs[2] = { sx * (float)FAREWELL_RING_R, sx * (float)(FAREWELL_RING_R - FAREWELL_RING_W) };
        float ys[2] = { sy * (float)FAREWELL_RING_R, sy * (float)(FAREWELL_RING_R - FAREWELL_RING_W) };
        for (int j = 0; j < 2; j++) {
            float x = 233.0f + xs[j], y = 233.0f + ys[j];
            if (x < xmin) xmin = x;
            if (x > xmax) xmax = x;
            if (y < ymin) ymin = y;
            if (y > ymax) ymax = y;
        }
    }
    int32_t x1 = (int32_t)floorf(xmin) - FAREWELL_SEG_MARGIN;
    int32_t x2 = (int32_t)ceilf(xmax)  + FAREWELL_SEG_MARGIN;
    int32_t y1 = (int32_t)floorf(ymin) - FAREWELL_SEG_MARGIN;
    int32_t y2 = (int32_t)ceilf(ymax)  + FAREWELL_SEG_MARGIN;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > SCREEN_WIDTH  - 1) x2 = SCREEN_WIDTH  - 1;
    if (y2 > SCREEN_HEIGHT - 1) y2 = SCREEN_HEIGHT - 1;
    g->x1 = (lv_coord_t)x1; g->y1 = (lv_coord_t)y1;
    g->x2 = (lv_coord_t)x2; g->y2 = (lv_coord_t)y2;
}

// 自繪回調：同 `arc_band_draw_cb` 一樣，object 只係「塊細窗」，真正畫
//   lv_draw_arc 落絕對座標 (233,233)／r=FAREWELL_RING_R ⇒ clip 自然只留本段。
static void farewell_seg_draw_cb(lv_event_t* e)
{
    lv_obj_t* o = lv_event_get_target(e);
    const fw_seg_t* g = (const fw_seg_t*)lv_event_get_user_data(e);
    if (!g) return;
    // §120v2：畫到 live_end 為止；空切片早退——LVGL 8 把 start==end 當**整圈**畫。
    if (g->live_end <= g->start) return;
    lv_draw_arc_dsc_t dsc;
    lv_draw_arc_dsc_init(&dsc);
    dsc.color   = lv_obj_get_style_arc_color(o, LV_PART_MAIN);
    dsc.width   = (lv_coord_t)FAREWELL_RING_W;
    dsc.rounded = 0;
    dsc.opa     = LV_OPA_COVER;
    lv_point_t center = { 233, 233 };
    lv_draw_arc(lv_event_get_draw_ctx(e), &dsc, &center, FAREWELL_RING_R, g->start, g->live_end);
}

// 喺 lv_timer_handler() 之前呼叫：改物件 ⇒ 同一輪就推出螢幕。
static void hudFarewellTick(uint32_t now_ms) {
    if (s_farewell_stop_req) {
        const char* why = s_farewell_stop_why ? s_farewell_stop_why : "stop";
        const uint32_t shown = s_farewell_shown_ms;
        s_farewell_stop_req = false;
        s_farewell_stop_why = nullptr;
        if (s_farewell_img) lv_obj_del(s_farewell_img);
        for (uint8_t i = 0; i < FAREWELL_RING_SEGS; i++) {
            if (s_farewell_seg_box[i]) { lv_obj_del(s_farewell_seg_box[i]); s_farewell_seg_box[i] = nullptr; }
        }
        if (s_farewell_dim) lv_obj_del(s_farewell_dim);
        s_farewell_img = nullptr;
        s_farewell_img_opa = 0xFF;
        s_farewell_dim = nullptr;
        s_farewell_until = 0;
        s_farewell_shown_ms = 0;
        s_farewell_preview = false;
        Serial.printf("[FAREWELL] 結束：%s（停留 %u ms）\n", why, (unsigned)shown);
        flightLogPrintf("[FAREWELL] end: %s shown=%ums", why, (unsigned)shown);
        lv_obj_invalidate(lv_scr_act());      // 交返整屏俾正式 UI
        return;
    }
    if (!s_farewell_until) return;

    if ((int32_t)(now_ms - s_farewell_until) >= 0) {
        hudFarewellStop("5 秒完結 ⇒ 交返熄屏政策");
        return;
    }
    if (!s_farewell_dim) {
        // dim 底係**純黑不透明**：AMOLED 黑＝熄像素，所以呢一步已經開始慳電，
        //  同時把凍住嘅正式 UI 完全盖住（告別圖 RGB565 無 alpha，角位本来係黑）。
        s_farewell_dim = lv_obj_create(lv_layer_top());
        lv_obj_set_size(s_farewell_dim, SCREEN_WIDTH, SCREEN_HEIGHT);
        lv_obj_set_pos(s_farewell_dim, 0, 0);
        lv_obj_set_style_radius(s_farewell_dim, 0, 0);
        lv_obj_set_style_bg_color(s_farewell_dim, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(s_farewell_dim, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_farewell_dim, 0, 0);
        lv_obj_set_style_pad_all(s_farewell_dim, 0, 0);
        lv_obj_clear_flag(s_farewell_dim, LV_OBJ_FLAG_SCROLLABLE);

        // §120②：圖片直接擺 top layer（不再入漸填容器），img_opa 由 0 漸入。
        s_farewell_img = lv_img_create(lv_layer_top());
        lv_img_set_src(s_farewell_img, &lv_bg_farewell);
        lv_obj_set_pos(s_farewell_img, FAREWELL_IMG_X, FAREWELL_IMG_Y);
        lv_obj_clear_flag(s_farewell_img, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_img_opa(s_farewell_img, LV_OPA_TRANSP, 0);
        s_farewell_img_opa = LV_OPA_TRANSP;

        // §120v2：72 片×5° 彩虹（只作色相分片，填滿邊緣由 sweep 連續推进）。
        //   角度口徑同 NaviUI 環帶：y 向下度數、0=3 點鐘、270=12 點鐘、
        //   **遞增＝視覺順時針**（可跨 360，BSM 弧 310..410 已證）。
        //   建立時全 HIDDEN＋live_end=start（空切片）⇒ 掃描頭跨過先亮相。
        for (uint8_t i = 0; i < FAREWELL_RING_SEGS; i++) {
            fw_seg_t* g = &s_farewell_seg_geom[i];
            g->start    = (int16_t)(270 + 360 * i / FAREWELL_RING_SEGS);
            g->end      = (int16_t)(270 + 360 * (i + 1) / FAREWELL_RING_SEGS);
            g->live_end = g->start;
            farewell_seg_calc_box(g);
            lv_obj_t* box = lv_obj_create(lv_layer_top());
            lv_obj_set_pos(box, g->x1, g->y1);
            lv_obj_set_size(box, g->x2 - g->x1 + 1, g->y2 - g->y1 + 1);
            lv_obj_set_style_radius(box, 0, 0);
            lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(box, 0, 0);
            lv_obj_set_style_pad_all(box, 0, 0);
            lv_obj_set_style_shadow_width(box, 0, 0);
            lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_arc_width(box, FAREWELL_RING_W, LV_PART_MAIN);
            // 色相沿圓週循環一圈：h 0..255（LVGL hsv 口徑）＝0°..360°
            lv_obj_set_style_arc_color(box,
                lv_color_hsv_to_rgb((uint8_t)((uint32_t)i * 256u / FAREWELL_RING_SEGS), 255, 255),
                LV_PART_MAIN);
            lv_obj_add_event_cb(box, farewell_seg_draw_cb, LV_EVENT_DRAW_MAIN, g);
            lv_obj_add_flag(box, LV_OBJ_FLAG_HIDDEN);
            s_farewell_seg_box[i] = box;
        }
    }
    s_farewell_shown_ms = now_ms + HUD_FAREWELL_MS - s_farewell_until;

    // §120② 漸入：頭 1000 ms 分 16 級（~62 ms 一級、寫只變更）——逐幀寫會為咗
    //   淡入反而開 60 個渲染窗口；16 級對 1 秒漸變肉眼仍然連續。
    {
        const uint32_t el = s_farewell_shown_ms;
        const uint8_t want_opa = (el >= FAREWELL_FADE_IN_MS)
                                   ? (uint8_t)LV_OPA_COVER
                                   : (uint8_t)(((el * 16u / FAREWELL_FADE_IN_MS) * 255u) / 16u);
        if (want_opa != s_farewell_img_opa) {
            s_farewell_img_opa = want_opa;
            lv_obj_set_style_img_opa(s_farewell_img, (lv_opa_t)want_opa, 0);
        }
    }

    // §120v2 連續填滿（參考充電環：填滿邊緣逐 tick 推进，唔係逐段啪跳）：
    //   sweep_end = 270 + el×360°/5000 ms（四捨五入 ⇒ el≥4993 就食滿 360°，
    //   倒數到期前一圈必填完）⇒ 16 ms tick 每幀 ~1.15°、r232 上 ~4.7 px 步。
    //   每幺只淨得「頭片」live_end 改變 ⇒ 只髒佢嘅細框（~30×15 px），
    //   其餘切片 ne==live_end ⇒ 零寫入（寫只變更紅線）。
    {
        const uint32_t el = s_farewell_shown_ms;
        const int32_t sweep_end =
            270 + (int32_t)(((uint32_t)el * 360u + HUD_FAREWELL_MS / 2u) / HUD_FAREWELL_MS);
        for (uint8_t i = 0; i < FAREWELL_RING_SEGS; i++) {
            fw_seg_t* g = &s_farewell_seg_geom[i];
            const int16_t ne = (sweep_end >= g->end) ? g->end
                                 : (sweep_end > g->start ? (int16_t)sweep_end : g->start);
            if (ne == g->live_end) continue;
            g->live_end = ne;
            lv_obj_t* b = s_farewell_seg_box[i];
            if (!b) continue;
            if (lv_obj_has_flag(b, LV_OBJ_FLAG_HIDDEN)) {
                lv_obj_clear_flag(b, LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_invalidate(b);   // 細框局部失效（唔會拖全屏重繪）
        }
    }
}

// ============================================================================
// §124 config mode 圓屏畫面：QR（連熱點）＋ SSID ＋ PIN ＋ 網址＋狀態／OTA 進度
// ----------------------------------------------------------------------------
// 跨核紀律：呢度只**讀** HudPortal 嘅 getter（portal task 喺 Core1 pri3 寫），
//   改 LVGL 物件一律喺 TaskDisplay 渲染迴圈內（同告別圖／探針同一個模式）。
// 版面（466 圓幕，y 越大半弦越闊 ⇒ 全部釘喺中下半部）：
//   QR 176² @ (145,58)；SSID 265；PIN 297；網址 322；狀態 348；OTA 372。
//   ⚠ 圓幕約束：y=58 半弦 = √(232²−175²) ≈ 150 ⇒ QR 寬 176（±88）留 62 px 餘量。
// 字體：本專案冇 CJK 點陣字體 ⇒ 屏上字全部 ASCII（狀態行由呢度自己拼，
//   唔准直接把 HudPortal 嘅中文 `s_msg` 落 label，否則食到「冇字形＝空白」）。
// 寫只變更：每格先同上次比對，冇變就零 LVGL 寫入（唔使每 tick 弄污一圈）。
// ============================================================================
#if HUD_WIFI_CONFIG
#define CFG_SCR_QR_SIZE   176
#define CFG_SCR_QR_X      ((SCREEN_WIDTH - CFG_SCR_QR_SIZE) / 2)   // 145
#define CFG_SCR_QR_Y      58

static lv_obj_t* s_cfg_dim  = nullptr;   // 實黑底：盖住行車 UI（config mode 唔准透光）
static lv_obj_t* s_cfg_qr   = nullptr;
static lv_obj_t* s_cfg_ssid = nullptr;
static lv_obj_t* s_cfg_pin  = nullptr;
static lv_obj_t* s_cfg_url  = nullptr;
static lv_obj_t* s_cfg_stat = nullptr;
static lv_obj_t* s_cfg_ota  = nullptr;
static lv_obj_t* s_cfg_hold = nullptr;   // 未入 mode：長按倒數
static char s_cfg_qr_last[96]   = {0};   // 上次編入 QR 嘅內容（唔同先 lv_qrcode_update）
static char s_cfg_ssid_last[96] = {0};
static char s_cfg_pin_last[96]  = {0};
static char s_cfg_url_last[96]  = {0};
static char s_cfg_stat_last[96] = {0};
static char s_cfg_ota_last[96]  = {0};
static char s_cfg_hold_last[96] = {0};

static lv_obj_t* cfgScrLabelCreate(lv_coord_t y, const lv_font_t* font, lv_color_t col)
{
    lv_obj_t* lb = lv_label_create(lv_layer_top());
    lv_label_set_text(lb, " ");
    lv_obj_set_style_text_font(lb, font, 0);
    lv_obj_set_style_text_color(lb, col, 0);
    lv_obj_set_width(lb, SCREEN_WIDTH);
    lv_obj_set_style_text_align(lb, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(lb, 0, y);
    lv_obj_clear_flag(lb, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return lb;
}

// 只在文字真係改變時寫入（同 §112 「write-only-on-change」同一口径）。
//   ⚠ 一定要帶 capacity：前值緩衝大細由呼叫端講，函式自己唔可以寫死 96，
//     否則細緩衝（OTA 嗰啲）會被 snprintf 越界寫爆。
static void cfgScrSetText(char* prev, size_t cap, lv_obj_t* lb, const char* txt)
{
    if (!lb || cap == 0) return;
    if (strncmp(prev, txt, cap - 1) == 0) return;
    snprintf(prev, cap, "%s", txt);
    lv_label_set_text(lb, txt);
}

static void cfgScrDestroy(void)
{
    if (s_cfg_qr)   { lv_obj_del(s_cfg_qr);   s_cfg_qr = nullptr; }
    if (s_cfg_ssid) { lv_obj_del(s_cfg_ssid); s_cfg_ssid = nullptr; }
    if (s_cfg_pin)  { lv_obj_del(s_cfg_pin);  s_cfg_pin = nullptr; }
    if (s_cfg_url)  { lv_obj_del(s_cfg_url);  s_cfg_url = nullptr; }
    if (s_cfg_stat) { lv_obj_del(s_cfg_stat); s_cfg_stat = nullptr; }
    if (s_cfg_ota)  { lv_obj_del(s_cfg_ota);  s_cfg_ota = nullptr; }
    if (s_cfg_dim)  { lv_obj_del(s_cfg_dim);  s_cfg_dim = nullptr; }
    s_cfg_qr_last[0] = s_cfg_ssid_last[0] = s_cfg_pin_last[0] = '\0';
    s_cfg_url_last[0] = s_cfg_stat_last[0] = s_cfg_ota_last[0] = '\0';
}

static void cfgScrCreate(void)
{
    s_cfg_dim = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_cfg_dim, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_pos(s_cfg_dim, 0, 0);
    lv_obj_set_style_radius(s_cfg_dim, 0, 0);
    lv_obj_set_style_bg_color(s_cfg_dim, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_cfg_dim, LV_OPA_COVER, 0);   // 實黑：config mode 唔准透光
    lv_obj_set_style_border_width(s_cfg_dim, 0, 0);
    lv_obj_set_style_pad_all(s_cfg_dim, 0, 0);
    lv_obj_clear_flag(s_cfg_dim, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    s_cfg_qr = lv_qrcode_create(lv_layer_top(), CFG_SCR_QR_SIZE,
                                lv_color_black(), lv_color_white());
    lv_obj_set_pos(s_cfg_qr, CFG_SCR_QR_X, CFG_SCR_QR_Y);

    s_cfg_ssid = cfgScrLabelCreate(265, &lv_font_montserrat_22, lv_color_white());
    s_cfg_pin  = cfgScrLabelCreate(297, &lv_font_montserrat_28, lv_color_hex(0xFFD466));
    s_cfg_url  = cfgScrLabelCreate(330, &lv_font_montserrat_16, lv_color_hex(0x8A939E));
    s_cfg_stat = cfgScrLabelCreate(354, &lv_font_montserrat_16, lv_color_hex(0x6FE3A8));
    s_cfg_ota  = cfgScrLabelCreate(380, &lv_font_montserrat_22, lv_color_hex(0x6FB6FF));
}

static void hudConfigScreenTick(uint32_t now_ms)
{
    const bool active = hudPortalActive();
    const uint16_t hold_p = hudPortalHoldPermille();

    // ① 長按倒數（未入 mode）：一行白字講「仲按幾耐」，用家先知道要hold住。
    if (!active) {
        if (hold_p > 0) {
            if (!s_cfg_hold) {
                s_cfg_hold = cfgScrLabelCreate(196, &lv_font_montserrat_28, lv_color_white());
                s_cfg_hold_last[0] = '\0';
            }
            char t[48];
            const uint32_t need_ms = (uint32_t)hudCfg().trig_hold_s * 1000u;
            const uint32_t left_ms = (hold_p >= 1000u) ? 0u
                                   : (uint32_t)(((1000u - (uint32_t)hold_p) * need_ms) / 1000u);
            snprintf(t, sizeof(t), "CONFIG  %.1fs", (float)left_ms / 1000.0f);
            cfgScrSetText(s_cfg_hold_last, sizeof(s_cfg_hold_last), s_cfg_hold, t);
        } else if (s_cfg_hold) {
            lv_obj_del(s_cfg_hold);
            s_cfg_hold = nullptr;
            s_cfg_hold_last[0] = '\0';
        }
    } else if (s_cfg_hold) {
        lv_obj_del(s_cfg_hold);      // 入 mode 即刻收倒數，交俾下面成組畫面
        s_cfg_hold = nullptr;
        s_cfg_hold_last[0] = '\0';
    }

    // ② 已入 mode：起／更新 QR 畫面。
    //    ⚠ softAP 啟動失敗時 portal 會自己收返 s_active=false ⇒ 呢度跟住清屏，
    //      唔會留一張「睇到 QR 但连唔到」嘅假畫面。
    if (!active) {
        if (s_cfg_dim) cfgScrDestroy();
        return;
    }
    if (!s_cfg_dim) cfgScrCreate();

    // QR 內容：標準 WIFI 解析格式（`WIFI:T:<auth>;S:<ssid>;P:<pin>;H:<hidden>;`）
    //   ⇒ iOS／Android 原生掃描器掃完直接彈「加入此網絡」，手動填都唔使人填。
    //   內容只由 SSID＋PIN 驅動（PIN 每次進入隨機），所以「有冇變」即「PIN 有冇換」，
    //   唔使再拆字串比較。
    char qr[96];
    snprintf(qr, sizeof(qr), "WIFI:T:WPA;S:%s;P:%s;H:false;;",
             hudPortalSsid(), hudPortalPin());
    if (strncmp(s_cfg_qr_last, qr, sizeof(s_cfg_qr_last) - 1) != 0) {
        snprintf(s_cfg_qr_last, sizeof(s_cfg_qr_last), "%s", qr);
        lv_qrcode_update(s_cfg_qr, qr, (uint32_t)strlen(qr));
    }

    char t[96];
    snprintf(t, sizeof(t), "%s", hudPortalSsid());
    cfgScrSetText(s_cfg_ssid_last, sizeof(s_cfg_ssid_last), s_cfg_ssid, t);
    snprintf(t, sizeof(t), "PIN %s", hudPortalPin());
    cfgScrSetText(s_cfg_pin_last, sizeof(s_cfg_pin_last), s_cfg_pin, t);
    snprintf(t, sizeof(t), "http://192.168.4.1");
    cfgScrSetText(s_cfg_url_last, sizeof(s_cfg_url_last), s_cfg_url, t);   // 網址恆定，只寫一次

    // 狀態行：連線數＋倒數（ASCII；5 分鐘冇 HTTP 就自動返行車模式）。
    const uint32_t left_s = hudPortalRemainingMs() / 1000u;
    snprintf(t, sizeof(t), "%u phone  %u:%02u left",
             (unsigned)hudPortalStationCount(), (unsigned)(left_s / 60u),
             (unsigned)(left_s % 60u));
    cfgScrSetText(s_cfg_stat_last, sizeof(s_cfg_stat_last), s_cfg_stat, t);

    // OTA 行：只有真係進行中先佔版面（未開始／完結 ⇒ 空白，寫只變更）。
    char ota[48];
    if (hudPortalOtaRunning()) {
        const uint32_t total = hudPortalOtaTotal();
        const uint32_t done  = hudPortalOtaWritten();
        const uint32_t pct = total ? (done * 100u / total) : 0u;
        snprintf(ota, sizeof(ota), "OTA %u%%", (unsigned)pct);
    } else {
        ota[0] = '\0';
    }
    cfgScrSetText(s_cfg_ota_last, sizeof(s_cfg_ota_last), s_cfg_ota, ota);
    (void)now_ms;   // 狀態由 getter 自己計時，呢度唔使再取樣
}
#endif  // HUD_WIFI_CONFIG

// §115：螢幕渲染任務 TaskDisplay (Stack 8192, Pri 4) — 由原廠 Core 0 移入 **Core 1**，
//   Core 0 專留 nimble_host（pri21），BLE 掃描/連線唔再 preempt 62.5Hz 渲染幀距。
#if HUD_INV_VERIFY
// 殘影驗證器（HUD_INV_VERIFY）。原理：
//   影子面板（由每次 flush 的區域重組）= 「我們認為面板現在的樣子」A
//   強制整屏重繪                     = 真值 B
//   再強制一次                        = 真值 B2（用來辨識「正在動的像素」）
//   ghost    = A≠B 且 B==B2  ⇒ 這個像素在真值裡是**穩定**的，卻和面板上抄到的不一樣
//              ⇒ 元件改了畫面卻沒 invalidate（真正的漏繪／殘影）
//   unstable = B≠B2          ⇒ 這像素本來就在動（雷達掃描、車門弧脈衝…），不列入判定
//   ⇒ 有 unstable 這個遮罩之後，「持續動畫的狀態」（R 檔雷達、開門脈衝）也能受驗；
//     代價是每 1 s 多兩次全屏重繪，且快速往復的動畫可能被誤歸類為 unstable（漏看，
//     不會誤報）。
static void hudInvCheck(uint32_t now_ms) {
    if (!s_panelShadow || !s_panelTruth) return;

    static uint32_t s_lastChk = 0;
    static uint16_t *s_b2 = nullptr;
    if (!s_b2) {
        s_b2 = (uint16_t *)heap_caps_malloc((size_t)PANEL_PX * sizeof(uint16_t),
                                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_b2) { Serial.println("[INVCHK] WARNING: mask alloc failed"); return; }
    }

    if (!s_primed) {
        // 開機時影子面板只被部分區域寫過（邊角從未推過），先強制整屏重繪一次，
        // 讓影子變成完整的一幀，之後的比對才有效。
        lv_obj_invalidate(lv_scr_act());
        lv_refr_now(lv_disp_get_default());
        memcpy(s_panelTruth, s_panelShadow, (size_t)PANEL_PX * sizeof(uint16_t));
        s_primed = true;
        Serial.println("[INVCHK] verifier armed (shadow primed)");
        return;
    }

    if (now_ms - s_lastChk < 1000) return;        // 每 1 s 最多檢查一次
    s_lastChk = now_ms;

    // A：目前認為面板長這樣 → B：第一次真值 → B2：第二次真值
    memcpy(s_b2, s_panelShadow, (size_t)PANEL_PX * sizeof(uint16_t));   // A
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(lv_disp_get_default());                                 // shadow := B
    memcpy(s_panelTruth, s_panelShadow, (size_t)PANEL_PX * sizeof(uint16_t));  // B
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(lv_disp_get_default());                                 // shadow := B2

    uint32_t ghost = 0, unstable = 0;
    int x1 = SCREEN_WIDTH, y1 = SCREEN_HEIGHT, x2 = -1, y2 = -1;
    for (int y = 0; y < SCREEN_HEIGHT; y++) {
        const uint32_t base = (uint32_t)y * SCREEN_WIDTH;
        const uint16_t *bNow = &s_panelShadow[base];   // B2
        const uint16_t *bRef = &s_panelTruth[base];    // B
        const uint16_t *aRef = &s_b2[base];            // A
        for (int x = 0; x < SCREEN_WIDTH; x++) {
            if (bNow[x] != bRef[x]) { unstable++; continue; }   // 正在動 → 不列入判定
            if (bRef[x] == aRef[x]) continue;                   // 面板已經是對的
            ghost++;
            if (x < x1) x1 = x;
            if (x > x2) x2 = x;
            if (y < y1) y1 = y;
            if (y > y2) y2 = y;
        }
    }
    Serial.printf("[INVCHK] ghost=%u unstable=%u bbox=%d,%d-%d,%d\n",
                  (unsigned)ghost, (unsigned)unstable, x1, y1, x2, y2);
}
#endif

// 事件欄位摘要：只有「離散、安全相關、本來就會触发整層切換」的欄位。
//   連續數值（speed/radar/steering/SOC）刻意不入鑰匙——由 HUD_TELEM_APPLY_MIN_MS 節流合併。
static uint32_t telemEventKey(const TeslaCarStatus& c) {
    uint32_t doors = (uint32_t)(c.doorDriverOpen ? 1u : 0u)
                   | (uint32_t)(c.doorPassOpen ? 1u : 0u) << 1
                   | (uint32_t)(c.doorRearLeftOpen ? 1u : 0u) << 2
                   | (uint32_t)(c.doorRearRightOpen ? 1u : 0u) << 3
                   | (uint32_t)(c.frunkOpen ? 1u : 0u) << 4
                   | (uint32_t)(c.trunkOpen ? 1u : 0u) << 5;
    uint32_t k = (uint32_t)(uint8_t)c.gear;
    k |= (uint32_t)(c.isHold        ? 1u : 0u) << 8;
    k |= (uint32_t)(c.isLinked      ? 1u : 0u) << 9;
    k |= (uint32_t)(c.unitIsMph     ? 1u : 0u) << 10;
    k |= (uint32_t)(c.isTurnLeft    ? 1u : 0u) << 11;
    k |= (uint32_t)(c.isTurnRight   ? 1u : 0u) << 12;
    k |= (uint32_t)(c.blindSpotLeft ? 1u : 0u) << 13;
    k |= (uint32_t)(c.blindSpotRight? 1u : 0u) << 14;
    k |= (uint32_t)(c.cornerRadarLeft  ? 1u : 0u) << 15;
    k |= (uint32_t)(c.cornerRadarRight ? 1u : 0u) << 16;
    k |= (uint32_t)(c.apEngaged     ? 1u : 0u) << 17;
    k |= (uint32_t)(c.apAttention   ? 1u : 0u) << 18;
    k |= doors << 20;              // 6 bits → 20..25
    k |= (uint32_t)(c.errorCode & 0x3u) << 26;
    // ★ 即時閘門狀態轉變（telemStale）／RESYNC 事件都要「即時套用」，不受 50ms 節流延後。
    //   epoch 只取低 4 位元（28..31）：两次佇列快照間 jump 16 個 RESYNC 屬不可能。
    k |= (uint32_t)(c.telemStale ? 1u : 0u) << 19;
    // 超速閃爍屬安全提示類閘（同 AP attention 同級）⇒ 轉變即時套用，唔挨 50ms 節流。
    //   其餘欄位（powerBarPx／speedLimitKmh／temps／chargeRemainMin）全部屬
    //   「連續數值」類別，照設計挨 ≤50ms 合併，唔入 key。
    //   ⚠ bit 27 同 errorCode（bit 26..27）重疊：speeding 或 errorCode 高位翻轉
    //     都會觸發即時套用（效果係「更進取」，唔會漏事件）。
    k |= (uint32_t)(c.speeding ? 1u : 0u) << 27;
    k |= (uint32_t)(c.resyncEpoch & 0xFu) << 28;
    return k;
}

void TaskDisplay(void *pvParameters) {
    Serial.println("[FreeRTOS] TaskDisplay render loop started on Core 1");
    TeslaCarStatus car = g_TeslaSerial.getStatus();
    uint8_t lastBrightness = 0xFF; // 強制第一次同步
    // §93：`[DISP]` 嘅「狀態轉換」由「亮度值變」擴到「亮度值變 **或** 日夜判據來源變」。
    //   為什麼必要：深色主題（dm=1）同開大燈（headlight=1）都托底 75 ⇒ **亮度一個 bit 冇變**
    //   ⇒ 舊條件永遠唔印，而 §5.18 實車要收嘅正正係「呢一格靠嗰條腿命中」。
    //   0xFF＝未印過，首輪必印（同 lastBrightness 嘅「強制第一次同步」同一口徑）。
    uint8_t lastDispModeKey = 0xFF;
    uint32_t lastDispModePrintMs = 0;   // 淨判據邊沿嘅行做 1 s 節流（防 ls/su 抖動刷屏）
    // §97 喚醒出幀次序：由熄轉亮嗰一刻先壓住 0x29，等一幀新內容推進 GRAM 先點亮。
    //   （熄屏期間 update() 俾 §97 降頻策略停咗 ⇒ GRAM 一定係瞓前舊幀。）
    bool     s_wake_pending = false;
    uint32_t s_wake_flush_base = 0;
    uint32_t s_wake_deadline = 0;
    uint32_t s_wake_arm_ms = 0;      // §98 `wake=`：由熄轉亮等首幀等咗幾耐（ms）
    uint32_t s_wake_wait_ms = 0;
    bool     s_wake_timeout = false; // §98：true ⇒ 等唔到幀、靠安全網點亮（要查渲染鏈）
    // §97 節拍分檔：本輪結算 ⇒ 下一輪頂部套用＋本輪結尾延時都食呢兩個值。
    uint32_t tick_ms = HUD_TICK_DRIVE_MS;
    uint32_t apply_ms = HUD_APPLY_DRIVE_MS;
    TickType_t xLastWakeTime = xTaskGetTickCount();

    while (true) {
        // 從佇列讀取車輛狀態 —— 事件即時、連續數值 ≤1/`apply_ms` 合併套用。
        //   用 peek 而非 receive：未被套用的快照留在佇列，下一條 TS$ 封包
        //   照样 xQueueOverwrite 覆寫 ⇒ 任何時刻套用的都是「最新值」，
        //   天然合併掉中間跳動（不會堆積、不會用到舊幀）。
        //   ⚠ §97 降頻只動 `apply_ms`（連續數值合併窗口）；`event_ready` 嗰條
        //     直通路徑一行冇改 ⇒ 檔位／車門／轉向／連線／哨兵呢類離散安全欄位
        //     永遠即時套用，P 檔再閒都唔會把「敲檔」延後。
        uint32_t now_ms = millis();
        // §98 取證用：本輪起點（micros）＋階段標記。兩者都係「讀一下／指針赋值」級
        //   成本，唔會改變任何決策；只有超過門檻先至會印一行。
        const uint32_t t_iter0_us = micros();
        hudPhase("policy");
        if (s_telemetryQueue != nullptr) {
            static TeslaCarStatus s_pending;
            static uint32_t s_lastApplyMs   = 0;
            static uint32_t s_lastEventKey  = 0xFFFFFFFF;  // 強制首次套用
            if (xQueuePeek(s_telemetryQueue, &s_pending, 0) == pdTRUE) {
                const uint32_t ev_key = telemEventKey(s_pending);
                const bool event_ready = (ev_key != s_lastEventKey);
                const bool cadence_ready =
                    ((uint32_t)(now_ms - s_lastApplyMs) >= apply_ms);
                if (event_ready || cadence_ready) {
                    car = s_pending;
                    s_lastEventKey = ev_key;
                    // 只在節流窗口到期才重置 lastApplyMs：事件直通不重設窗口，
                    // 令離散欄位高頻翻轉（如轉向燈 1 Hz＋車速流）時，
                    // 連續數值仍嚴格 ≤1/apply_ms。
                    if (cadence_ready) s_lastApplyMs = now_ms;
                }
            }
        }

        // 離車熄屏 + 上車喚醒 + 車機大燈/晝夜自動亮度調整 (Auto Day/Night & Headlight Brightness Sync)
        // 開機尋接階段 (lastUpdateMs == 0) 或連線中/8秒內有數據為活躍狀態；
        // 熄屏另需「最後快照為 P 檔靜止」或「≥3 分鐘完全無封包」的正向證據（見下）。
        const uint32_t t_loop0 = now_ms;   // ★ 防禦：判斷本迭代是否已吃掉整個 16 ms 週期
        // ★ 時間差一律經 `hud_elapsed_ms()`：`car` 係從佇列攞嘅解析端快照，
        //   `lastUpdateMs`／`dataChangedMs` 由**另一顆核**喺本輪 `now_ms` 取樣之後先寫
        //   ⇒ 裸 `now_ms - ts` 會回捲成 ≈49.7 天，即「啱啱收到封包」被讀成
        //   「180 秒完全冇封包」。呢個唔係純觀感問題：`long_dead` 係**唔使 P 檔證據**
        //   嘅熄屏路徑，而 `is_active` 又靠 `isLinked`／`lastUpdateMs` 兩者撐住
        //   ⇒ 行車中理論上可以一次取樣就湊齊 `!is_active && long_dead`，「行車中唔准
        //   全黑」呢條紅線就係靠構造而非概率。
        bool is_active = car.isLinked || (car.lastUpdateMs == 0) ||
                         (hud_elapsed_ms(car.lastUpdateMs, now_ms) < hudCfgLinkIdleOffMs());

        // 安全紅線：熄屏唔能只看 is_active。
        // 為什麼：行車中 BLE 斷流 >8 秒（手機離開、2.4G 干擾、發射器瞬斷）係常見事件，
        //   純 is_active 判定會把「斷流」誤當成「離車」→ 儀表喺行駛中直接全黑，
        //   呢個係行車安全上嘅一票否決級缺陷。故熄屏要「最後一次收到嘅 car 快照」
        //   做正向證據：gear 為 'P'（char 型別，'P'/'R'/'N'/'D'）且 speed（int，
        //   整數值、唔使再四捨五入）為 0，才算「確定停車」，此時斷流熄屏先係預期行為。
        bool park_idle = (car.gear == 'P') && (car.speed == 0);
        // 防呆 fallback：斷流後 gear/speed 是殘值（例如收工流程瞬間檔位殘留非 P），
        //   單靠 park_idle 可能永遠不成立 → 螢幕常亮耗電且 AMOLED 有烙印風險。
        //   ≥180 秒完全無封包 ≈ 車輛已休眠（sleep）、人已離開，此時殘值早已過期不可信，
        //   即便是非 P 殘值也一律允許熄屏省電。門檻取 180s（遠大於 8s 活躍窗口）
        //   是為了排除「行車中偶發長斷流」仍被誤熄的窗口。
        bool long_dead = (car.lastUpdateMs != 0) &&
                         (hud_elapsed_ms(car.lastUpdateMs, now_ms) >= hudCfgNoPktForceOffMs());

        // ★ 第三條熄屏證據：**車機螢幕關／車輛休眠但封包照送**。
        //   熄屏條件本要 `!is_active`，即 BLE 真的靜 >8 s。但發射器由手機 App 餵
        //   （車→App→BLE→發射器），車機螢幕熄咗之後 App 常常仲喺背景輪詢同一份快照相
        //   ⇒ 封包唔會斷 ⇒ 條件永不成立 ⇒ HUD 通宵長亮（AMOLED 烙印＋耗電）。
        //   處理：睇「內容」而唔係「封包」—— TeslaSerial 對記錄做指紋
        //   （剔除時間戳＋輪流/抖動欄位），指紋凍結 ≥120 s ＋ P 檔静止 ⇒ 判定車機已熄屏/休眠。
        //   ⚠ 方向性保守：任何一格真・live 欄位變咗就會喚醒，所以最壞情況係「該熄未熄」，
        //   唔會出現行車中被熄呢種安全問題（同上條「行車中永不熄屏」紅線）。
        bool data_frozen = (car.dataChangedMs != 0) &&
                           (hud_elapsed_ms(car.dataChangedMs, now_ms) >= hudCfgDataFrozenOffMs());
        bool head_unit_off = park_idle && data_frozen;

        // ★ 門訊號：把「人在唔喺車上」呢格用**車門**講清楚，而唔係只等指紋凍結 120 s。
        //   ① `door_open_live`（硬性喚醒）：封包仲 fresh（<8 s）而門開住 ⇒ 永不熄屏。
        //      上車、落貨、等人全部喺呢個窗口內，呢段時間面板必須亮。
        //      ⚠ 只喺「封包 fresh」時可信：斷流後嘅殘值門位一律唔准當「有人開住門」，
        //        否則「收工前最後一個幀剛好開住門」會令 HUD 通宵長亮 —— 正正係證據③
        //        要擋嘅 AMOLED 烙印情境。證據①②本來就要 `!is_active`（封包已靜 >8 s），
        //        所以同呢條喚醒硬性條件結構上唔會衝突。
        //   ② `egress_off`（熄屏證據④）：見過一次「有門開 → 全部關」嘅邊沿（呢一刻記做
        //      落車），之後 45 s 內 ①冇再開門 ②一直 P 檔速 0 ③內容指紋亦冇變
        //      ⇒ 判為「人已離開、車機進入待機」。呢條係證據③嘅**快速版**：泊車時指紋
        //      可以 40 s 零變化，所以「關門後 45 s 完全冇變化」先係「人離開」而唔係
        //      「人坐喺車入面郁嘢」嘅分別點；人坐喺車入面只要掇檔／重新開門／車機有
        //      任何 live 欄位變動，④即刻唔成立。
        //   ⚠ 方向性：兩條規則都只准「延後熄屏／提前喚醒」，非 P 或 speed>0 會把
        //      落車錨點清零 ⇒ 行車中被熄嘅路徑結構上唔存在（安全紅線）。
        bool any_door_open = car.doorDriverOpen || car.doorPassOpen ||
                             car.doorRearLeftOpen || car.doorRearRightOpen;
        bool door_open_live = any_door_open && (car.lastUpdateMs != 0) &&
                              (hud_elapsed_ms(car.lastUpdateMs, now_ms) < hudCfgLinkIdleOffMs());
        static bool s_door_open_seen = false;      // 開住門 ⇒ 未算落車
        static uint32_t s_egress_closed_ms = 0;    // 「門全部關咗」嘅時刻；0＝未構成落車事件
        // §126③：落車錨點要食「行前證」——本次關門之前必須見過一段「非 P 或 speed>0」
        //   （行過車／掇過檔），先至有「落車」語義。舊寫法把「上車關門」嘅開→關邊沿
        //   同樣記做落車 ⇒ 用家稟報「P 檔未落車就自動關屏」：上車坐低、關門、45 s 冇
        //   郁（DisplayKey 冇踩煞欄，輕踩腳煞都不算內容變更）⇒ ④誤判成立。
        //   口徑：行前證**唔係**喺開門嗰刻清（否则「行車→泊→開門落車」呢個正字流程
        //   會俾自己嘅車門邊沿拆撐），而係喺錨點成立嗰刻**消耗**——每個「關門邊沿」
        //   最多食一次行前證。因此：行車→泊 P→開門→關門（落車）錨點成立✓；之後
        //   「再上車坐住不動」嘅第二個開→關邊沿冇行前證可用 ⇒ 唔會誤判落車✓。
        //   方向：只准「延後熄屏」；「上車未行過就直接落車」由 ③指紋凍結 120 s／
        //   ②180 s 無封包／bit64 車機熄 兜底 ⇒ AMOLED 烙印窗口冇重開。
        static bool s_egress_drive_seen = false;   // 見過行駛段 ⇒ 下一個關門邊沿有落車語義
        if (any_door_open) {
            s_door_open_seen = true;
            s_egress_closed_ms = 0;
        } else if (s_door_open_seen) {
            s_door_open_seen = false;
            if (s_egress_drive_seen) s_egress_closed_ms = now_ms;  // 落車邊沿（須行前證）
            s_egress_drive_seen = false;           // §126③ 行前證一次關門邊沿消耗一次
        }
        if (!park_idle) {
            s_egress_closed_ms = 0;                // 郁車／非 P ⇒ 錨點作廢，要重新開門先再成立
            s_egress_drive_seen = true;            // §126③ 記低「行過車」
        }
        bool data_quiet = (car.dataChangedMs != 0) &&
                          (hud_elapsed_ms(car.dataChangedMs, now_ms) >= hudCfgEgressOffMs());
        bool egress_off = park_idle && !any_door_open && (s_egress_closed_ms != 0) &&
                          // ★ 呢度**唔准**經 `hud_elapsed_ms()`：該 helper 專治「時間戳喺
                          //   `now` 取樣**之後**先寫」（跨核佇列／同核後續賦值）⇒ `then > now`
                          //   時裸減法回捲成 ≈49.7 日假「早就過咗」。但落車錨點只喺**同一輪、
                          //   同一個 `now_ms`** 之下寫（上面 `= now_ms`），構造上永遠唔會係
                          //   未來時間戳 ⇒ 裸減法先係正確嘅模運算口徑：錨點喺回捲前、`now_ms`
                          //   喺回捲後時，`now_ms - anchor` 照樣俾返真正經過嘅毫秒數。
                          //   反過嚟用 helper 嘅 `now >= then` 上限位會持續返 0，而且係**返足
                          //   49.7 日**（直到 `now_ms` 再次行到該值）⇒ 證據④條 45 s 快速倒數整個
                          //   死咗（方向只係「該熄未熄」，唔會提早熄 ⇒ 冇碰「行車中永不熄屏」紅線，
                          //   但 ③ 嘅快速路徑會靜靜變成永不成立）。
                          (now_ms - s_egress_closed_ms >= hudCfgEgressOffMs()) && data_quiet;

        // 撕裂光學探針期間唔准熄屏（熄咗就無嘢好望，探針形同白做）。
        //   探針本身只喺 P 檔静止先准運行（見 hudSeamProbeTick 嘅安全紅線），
        //   所以呢條豁免唔會打開「行車中被熄／行車中被遮」嗰條紅線；探針一停
        //   （手停或到時自動收工），下面三條證據即刻恢復原樣。
        //   ⚠ 豁免寫成獨立一行、唔塞入上面嗰個三元運算式：`screen_off` 嘅形狀
        //   `screen_off = !is_active ? (park_idle || long_dead) : standby_off` 係取證
        //   閘門釘住嘅規格（改咗就要過閘門，唔許悄悄繞過）。
        //   standby_off ＝「(③指紋凍結 || ④落車待機) && !門開住」，只准加閘、唔准減閘。
        bool standby_off = (head_unit_off || egress_off) && !door_open_live;
        bool screen_off = !is_active ? (park_idle || long_dead) : standby_off;
        // ★ 斷流窗口唔准憑殘值熄屏：`!is_active` 只要封包靜 >8 s 就成立，而
        //   `park_idle` 係睺**最後一幀殘值**（gear=='P' && speed==0）⇒ 收工時最後一幀
        //   係 P 檔（天天如此）嘅話，隔親早一上車、發射器未 reconnect 就已經
        //   「靜 >8 s ＋殘值 P」＝熄屏；而唯一嘅硬性喚醒 `door_open_live` 要
        //   fresh 封包 ⇒ 開住門都叫唔返 ⇒ 全黑＋零提示＋零自救，要等封包先返嚟。
        //   處理：斷流時只准用證據②（≥180 s 完全冇封包，先係真・車輛休眠）熄屏。
        //   方向性：呢行只准「延後熄屏／提前喚醒」，唔准減閘 ⇒ 冇碰「行車中永不熄屏」
        //   紅線；通宵泊車（封包完全靜）照樣喺 180 s 後熄，證據③／④（有封包但
        //   內容凍結／關門待機）行於 `is_active` 分支，完全唔受影響。
        if (!is_active && !long_dead) screen_off = false;
        if (hudSeamProbeActive()) screen_off = false;
#if HUD_WIFI_CONFIG
        // ★ §124 config mode 豁免：QR＋PIN 就係要喺圓屏睇到，熄屏等于冇入口。
        //   呢條尤其必要：入 mode 之後 BLE 已閂 ⇒ 封包必然靜，180 s 後證據②
        //   （ev2_nopkt）一定成立。口徑同撕裂探針：豁免寫成獨立一行，唔准改
        //   `screen_off` 嘅形狀（取證閘門釘住嘅規格）。
        //   方向：只准「延後熄屏」；portal 结束即 esp_restart ⇒ 唔會永久壓住政策。
        if (hudPortalActive()) screen_off = false;
#endif

        // ★ 車機螢幕狀態 = HUD 待機：raw76 bit64（car.displayOn）==0 ＝ 車機螢幕自己
        //   熄咗 ⇒ HUD 跟住待機。三重閘：封包 fresh（殘值唔算）＋泊車＋冇門開 ——
        //   缺任何一閘都可能行車中熄屏（安全紅線）或開門時黑屏（硬性喚醒優先）。
        //   只做 OFF 方向：bit64==1 唔准叫醒 —— 否則車機任何一次亮屏都壓過證據③
        //   （指紋凍結熄屏），AMOLED 燒屏窗口重開。
        bool raw76_disp_fresh = (car.lastUpdateMs != 0) &&
                                (hud_elapsed_ms(car.lastUpdateMs, now_ms) < hudCfgLinkIdleOffMs());
        if (raw76_disp_fresh && park_idle && !door_open_live && !car.displayOn) screen_off = true;

        // ★ §126② 踩腳煞 = 人在場嘅正向證據（硬性豁免，獨立一行，口徑同探針／哨兵／portal）：
        //   `driverBrake`（raw76 bit159，已證「僅實體踩落先為 1」）喺封包 fresh 時成立 ⇒
        //   唔准熄屏，亦壓過 bit64 強制熄（未踩落車機先熄、跟手一踩 ⇒ 人要嘅係 HUD 即刻返）。
        //   舊政策嘅結構洞：人在車上嘅三大動作（掇檔／開門／踩煞）入面，**踩煞完全唔算數**
        //   ——佢唔喺 DisplayKey（唔渲染）、唔喺任何豁免 ⇒ 「坐低輕踩腳煞試屏」反而俾 ③④
        //   判得更似「人唔喺車」。fresh 閘同 `door_open_live` 同一理由：斷流殘值「最後一幀
        //   剛好踩住煞」唔准撐通宵長亮（AMOLED 烙印窗口）。方向：只准「延後熄屏／提前喚醒」。
        if (raw76_disp_fresh && car.driverBrake) screen_off = false;

        // §95 哨兵閃動期間唔准熄屏：閃動狀態機喺 `NaviUI::update()` 內行，熄屏又會
        //   把 update() 停咗 ⇒ 兩者撞埋就係「請求咗但螢幕冇嘢」。口徑同撕裂探針：
        //   豁免寫成獨立一行，唔准改上面 `screen_off` 嘅形狀（取證閘門釘住嘅規格）。
        //   方向：只准「延後熄屏」；`naviui_sentry_flash_active()` 係自我收結嘅旗
        //   （狀態機跑完 ~0.9 s 就清零），唔會永久壓住熄屏政策。
        //   ⚠ 呢個係**真・哨兵觸發**嘅前提：哨兵模式正正跑喺泊車＋熄屏狀態，
        //     冇呢條豁免，閃動三次永遠睇唔到。觸發語義仍未定案（見 NaviUI.h §95），
        //     所以而家只有 `~SENT` 注入會行到呢度。
        if (naviui_sentry_flash_active()) screen_off = false;

        // §98 取證：`why=` ＝「邊條證據判咗熄屏」。黑屏最難分嘅就係
        //   「政策判熄（正常）」定「面板／渲染死咗（缺陷）」，呢一格一次過講清。
        //   順序要跟閘門本身嘅順序一致：raw76 `displayOn` 係最後強制置 true 嘅一條，
        //   所以佢優先；再落 `!is_active` 分①②，`is_active` 分支分③④。
        const char* off_why = "";
        if (screen_off) {
            if (!car.displayOn && raw76_disp_fresh && park_idle && !door_open_live)
                off_why = "raw76_off";
            else if (!is_active) off_why = long_dead ? "ev2_nopkt" : "ev1_link";
            else off_why = head_unit_off ? "ev3_frozen" : "ev4_egress";
        }

        // §180 `[GEARLAG]`：檔位邊沿一行取證（用家報「P→D 有時卡 20 秒左右」）。
        //   點解要呢一行：呢格嘅滯後有**三條互相掩蓋**嘅可能路，靠 `[RXSTALL]`／`[LED]`
        //   逐條睇分唔到——① 幀根本冇到（射頻俾燈帶窗佔住／發射器未醒）；② 幀到咗但
        //   渲染任務食唔到（佇列餵食點俾阻塞呼叫釘住）；③ 幀到、渲染都冇事，係**熄屏政策**
        //   判住唔醒（`screen_off` 未翻 false ＋ §97 出幀次序要等一等新幀先點亮）。
        //   ⇒ 一行之內把三條各自嘅證據擺埋一齊：`gap=` 講幀有冇到、`radio=/st=` 講射頻
        //   喺邊家手上、`soff=/why=` 講屏點解未亮。檔位邊沿本身先决條件：`telemEventKey`
        //   已包含 gear ⇒ 套用路徑構造上係即時嘅，所以真正要量嘅就係上述三條。
        //   成本：只喺檔位改變嗰一拍印一行（最壞 1 行/敲檔），唔參與任何決策。
        {
            static char s_gearlag_prev = 0;
            if (car.gear != s_gearlag_prev) {
                const BleDiagnostics lag_diag = g_TeslaSerial.getBleDiag();
                Serial.printf("[GEARLAG] %c>%c gap=%ums link=%d ever=%d radio=%d st=%s "
                              "soff=%d why=%s spd=%d\n",
                              (s_gearlag_prev ? s_gearlag_prev : '?'), car.gear,
                              (unsigned)(car.lastUpdateMs ?
                                         hud_elapsed_ms(car.lastUpdateMs, now_ms) : 0xFFFFFFFFu),
                              car.isLinked ? 1 : 0,
                              g_TeslaSerial.hasEverLinked() ? 1 : 0,
                              g_TeslaSerial.carLinkWantsRadio() ? 1 : 0,
                              bleStateNamePublic((uint8_t)lag_diag.state),
                              screen_off ? 1 : 0, (off_why && *off_why) ? off_why : "-",
                              car.speed);
                s_gearlag_prev = car.gear;
            }
        }

        // §96 告別圖：上面所有閘行完先至改「動作」，唔改「決定」。
        //   `panel_lit`：面板而家係咪真係亮住（`lastBrightness`＝上次落給面板嘅 0x51 值；
        //   0xFF＝開機未同步過、0＝熄緊 ⇒ 兩者都唔擺告別圖：開機唔應該有「再見」）。
        const bool farewell_phase = hudFarewellActive();
        const bool panel_lit = (lastBrightness != 0 && lastBrightness != 0xFF);
        if (s_farewell_preview) {
            // 台架預覽（`~BYE`）：唔使凑落車證據，亦唔准因為「螢幕仲亮」就即刻取消。
            //   倒數照 5 s 行；期間 `panel_off_request` 恆 false ⇒ 熄屏指令被hold住。
            if (!farewell_phase) { s_farewell_preview = false; }
        } else if (!screen_off) {
            s_farewell_armed = true;          // 螢幕亮住 ⇒ 下次熄屏可以再 show 一次
            if (farewell_phase) hudFarewellStop("喚醒證據：screen_off 變 false");
        } else if (s_farewell_armed && panel_lit) {
            s_farewell_armed = false;         // 一次「亮→熄」只 show 一次（防循環重show）
            hudFarewellStart(now_ms);
        }
        const bool farewell_now = hudFarewellActive();
        // 真正要落「面板 OFF」嘅只係「熄屏判定成立 **且** 告別階段已完」嘅时候。
        const bool panel_off_request = screen_off && !farewell_now;
#if HUD_SLEEP_BACKOFF
        // §178 S1：熄屏政策係「面板熄咗」呢一個**結果**，射頻退避唔准自己再判一次
        //   「而家係咪瞇緊」（§25⑦ 第二份真相口徑）⇒ 直接把呢條邊沿喂俾車況鏈。
        //   用 `panel_off_request` 而唔用 `screen_off`：告別圖階段面板仲亮、渲染照跑，
        //   嗰 5 s 唔准收慢射頻（否则會喺用家仲睇住「再見」嘅时候先降低重連頻率）。
        //   方向紅線：餵出去嘅旗只有「熄／亮」兩格，任何一條喚醒證據（門開、踩煞、
        //   哨兵、portal）都把佢拉返 active ⇒ 退避構造上只能延後重連，唔准壓住喚醒。
        teslaSetRadioBackoff(panel_off_request);
#endif

        uint8_t targetBrightness = 0;
        // mode 判據要喺 `if` 之外——下面嘅 `[DISP]` 取證行（只喺狀態轉換時印）
        //   都要落 `night=`／`ls=`／`dm=`，放喺 block 內就睇唔到。
        const bool lights_lit = car.isHeadlightOn ||
                                car.lightSwitch == LS_ON ||
                                car.lightSwitch == LS_PARKING;
        // ★ §93 夜間判據：**車燈著** 或 **車機深色主題**（raw76 bit66 `isDarkMode`）。
        //   補嘅係 §91① 嘅洞：夜間行車但冇開大燈（路燈夠、或者撥桿留喺 AUTO／OFF）
        //   ⇒ `lights_lit=false` 會俾成個屏幕食早上政策（+56、托底 200），即用家所報
        //   「晚上喺車上冇開大燈～屏太亮」。深色主題係車機自己講「而家係夜間」，
        //   所以佢有權單獨把 mode 拉返夜間；反之佢唔准把已亮嘅燈推返早上（OR 語義）。
        const bool night_mode = lights_lit || car.isDarkMode;
        // §96：呢度由 `!screen_off` 改成 `!panel_off_request`——告別圖階段照算亮度、
        //   照落 0x51（面板要亮住先睇到圖）；除咗呢個 guard，亮度政策一行冇改。
        if (!panel_off_request) {
            // ★ 車機亮度同步（raw76 bit67，7-bit 0–127）×2 ⇒ 0–254 送 0x51；
            //   晚上（亮燈**或**深色主題）下限 HUD_BRIGHT_NIGHT（75）—— HUD 係行車安全件，車機校到
            //   最暗都唔會暗過夜間值；上限 254（127×2，避免 0xFF 特殊值）。
            //   後備＝時間窗：斷流／車機螢幕熄／bit67=0 時行返夜間 19:00~06:00 政策。
            // ★ **用車燈開關＋車機主題分早／晚**，而唔靠時間窗判「早上」：
            //   早上（冇任何燈著＋開關唔喺 ON／PARKING＋車機唔係深色主題）
            //       ⇒ 車機亮度 ×2 **外加亮**（+HUD_BRIGHT_DAY_BOOST），托底 HUD_BRIGHT_DAY(200)
            //   晚上（亮燈或深色主題）⇒ 車機亮度 ×2、下限 75、上限 254
            //   早上要另設托底＋加亮嘅原因：早上車機通常校到 20–40 ⇒ ×2 得 40–80，
            //   若統一向夜間下限 75 托底，白天實際跑嘅就係夜間亮度（面板推唔推得頂係
            //   另一回事：0x51 係 8-bit，開機寫 0xFF、init 都寫 0xFF，254 只係軟件留底）。
            //   ⚠ 已知取捨：如果車機主題設做**恆深色**（唔跟日夜），白天都會被當夜間
            //   ⇒ 朝早唔再 +56／200。呢條要靠 `dm=`／`su=` 實車取證先定得落（§5.18）。
            //   §124：75／56／200 同夜間時間窗一律食 NVS 設定（HudConfig）。
            const int cfg_bright_day   = (int)hudCfg().bright_day;
            const int cfg_bright_night = (int)hudCfg().bright_night;
            const int cfg_day_boost    = (int)hudCfg().bright_day_boost;
            bool is_night = night_mode ||
                            (car.timestamp > 0 && (car.hour >= hudCfg().night_start_hour
                                                   || car.hour < hudCfg().night_end_hour));
            if (raw76_disp_fresh && car.displayOn) {
                int sync_bright = (int)car.displayBrightness * 2;
                if (night_mode) {
                    if (sync_bright < cfg_bright_night) sync_bright = cfg_bright_night;
                } else {
                    sync_bright += cfg_day_boost;   // 早上外加亮
                    if (sync_bright < cfg_bright_day) sync_bright = cfg_bright_day;
                }
                if (sync_bright > 254) sync_bright = 254;
                targetBrightness = (uint8_t)sync_bright;
            } else {
                targetBrightness = is_night ? (uint8_t)cfg_bright_night
                                            : (uint8_t)cfg_bright_day;
            }
            car.screenBrightness = targetBrightness;
        }

        // §93 判據來源指紋：把「邊條腿把 mode 拉落夜間」變成可印嘅嘢。
        //   `ls` 只有 0–4 ⇒ 取 3 bit；`su`／`dm` 係 bit65／66 原值（su 語義未證，§5.18）。
        const uint8_t disp_mode_key =
            (night_mode ? 0x01u : 0u) | (car.isHeadlightOn ? 0x02u : 0u) |
            (car.isDarkMode ? 0x04u : 0u) | (car.isSunUp ? 0x08u : 0u) |
            ((uint8_t)(car.lightSwitch & 0x07u) << 4);
        const bool bright_changed = (targetBrightness != lastBrightness);
        // 淨判據邊沿（亮度冇變）先至要 1 s 節流：`ls`／`su` 一旦抖動，逐幀印就係刷屏；
        // 亮度真係變咗（要落面板指令）嗰啲照樣即印，唔受節流影響。
        //   ⚠ 呢度用裸減法：`lastDispModePrintMs` 只喺**同一輪、同一個 `now_ms`** 之下寫，
        //   構造上唔係未來時間戳（同證據④錨點同一口徑）。
        const bool mode_only_log = (!bright_changed) && (disp_mode_key != lastDispModeKey) &&
                                   (lastDispModeKey == 0xFF ||
                                    now_ms - lastDispModePrintMs >= HUD_DISP_MODE_LOG_MIN_MS);
        // ---- §97 喚醒出幀次序 ---------------------------------------------------
        //   由熄轉亮（或日夜亮度轉換）嗰一刻：**先推一幀、後點亮**。
        //   為什麼必要：§97 把熄屏期間嘅 `update()` 停咗省推屏 ⇒ GRAM 停在瞓前舊幀；
        //     照原次序（0x29 喺 update 之前）用家會先見到「隔夜嘅檔位／車速」再跳新值，
        //     正正係用家最敏感嘅「卡住／畫面凍咗」觀感。
        //   放行條件用 `g_lvFlushCount` 有冇遞增（＝真係有一幀推進咗 GRAM），
        //     唔靠猜時長；`lv_obj_invalidate(lv_scr_act())` 保證等待期間必然產生整屏推送。
        //   ⚠ 兩條紅線：
        //     ① 未放行之前**唔准**更新 `lastBrightness`——否則「亮屏邊沿」被一次冇發出
        //        嘅指令消費咗，面板永久停喺 OFF，就係用家所報「黑屏叫唔醒」。
        //     ② 逾時上限 HUD_WAKE_FRAME_MAX_MS 係安全網：等唔到幀都照樣點亮，
        //        寧可見到一幀舊內容，都唔准出現無嘢睇嘅黑屏（行車安全件）。
        if (bright_changed && targetBrightness != 0 && !s_wake_pending) {
            s_wake_pending = true;
            s_wake_flush_base = g_lvFlushCount;
            s_wake_deadline = now_ms + HUD_WAKE_FRAME_MAX_MS;
            s_wake_arm_ms = now_ms;             // §98 `wake=` 嘅起點
            s_wake_wait_ms = 0;
            s_wake_timeout = false;
            hudPhase("wake-wait");
            lv_obj_invalidate(lv_scr_act());
        }
        if (targetBrightness == 0) s_wake_pending = false;   // 落緊熄屏：等待即刻作廢
        bool panel_cmd_ready = true;
        if (s_wake_pending) {
            if (g_lvFlushCount != s_wake_flush_base) {
                s_wake_pending = false;                      // 新幀已上 GRAM ⇒ 可以點亮
                s_wake_wait_ms = now_ms - s_wake_arm_ms;     // §98：實際等咗幾耐
            } else if ((int32_t)(now_ms - s_wake_deadline) >= 0) {
                s_wake_pending = false;
                panel_cmd_ready = true;
                s_wake_wait_ms = now_ms - s_wake_arm_ms;
                s_wake_timeout = true;                       // §98：`wake=NNNt`＝等唔到幀
                Serial.println("[DISP] wake: 等首幀逾時 ⇒ 直接點亮（安全網，寧見舊幀唔見黑屏）");
                flightLogPrintf("[DISP] wake frame wait timeout=%ums",
                                (unsigned)HUD_WAKE_FRAME_MAX_MS);
            } else {
                panel_cmd_ready = false;                     // 再等一輪
            }
        }
        if (bright_changed && panel_cmd_ready) {
            Tita_CO5300* co5300 = static_cast<Tita_CO5300*>(gfx);
            // ★ 熄屏 = setBrightness(0) ＋**面板級 Display OFF (0x28)**。
            //   只差一格電流：0x51=0 係 PWM 壓暗、像素驅動照舊（AMOLED 依然有電流、
            //   長時間靜態圖像會烙印）；0x28 先係真正停掉顯示掃描。喚醒時 0x29(Display ON)
            //   再補返 0x51（displayOn() 內含 0xFF），所以要喺佢之後先 setBrightness。
            //   GRAM 唔會因 0x28 清空 ⇒ 面板會留返瞓前嗰幀。⚠ §97 之後熄屏期間
            //   `update()` 係停緊嘅，嗰幀必然係舊 ⇒ 所以唤醒一定要經上面嘅
            //   「先推一幀、後 0x29」次序（`wake=` 欄就係量緊呢一段）。
            if (targetBrightness == 0) {
                co5300->setBrightness(0);
                co5300->displayOff();
            } else {
                // ★ `lastBrightness` 開機初值 0xFF（「強制第一次同步」）：首輪都要當
                //   「由熄屏喚醒」處理，即照發 0x29（呢條指令冪等）。若只喺 `== 0` 邊沿
                //   先發 0x29，第一次同步就會只 setBrightness 而**永遠唔補 Display ON**
                //   —— 一旦面板被任何路徑置成 OFF，就係「板仔活、LVGL 照畫、螢幕全黑」
                //   且冇任何自救邊沿。
                if (lastBrightness == 0 || lastBrightness == 0xFF) co5300->displayOn();
                co5300->setBrightness(targetBrightness);
            }
        }
        // ★ 呢條係「熄屏／喚醒／日夜判據」嘅**取證行**，交付版都要喺車上睇到 ⇒
        //   一定要有一份落 Serial（純靠 FlightLog 唔夠：佢嘅落盤唔可靠，
        //   匯出可以整段丟晒呢啲行，到時冇嘢可對帳）。
        //   一次狀態轉換先印一行（泊車 2 分鐘先至一條），唔屬於渲染路徑正中央
        //   嗰種每秒彙總 ⇒ 唔會拖慢渲染。
        //   格式字串只寫一次，兩路共用（避免 Serial／FlightLog 兩份格式漂移）。
        //   ⚠ §97：`panel_cmd_ready` 都要睇——等待首幀嗰輪會「冇落指令」，若照樣印行＋
        //     更新 `lastBrightness`，邊沿就被假紀錄消費咗 ⇒ 面板永久停喺 OFF（黑屏）。
        if ((bright_changed || mode_only_log) && panel_cmd_ready) {
            char disp_line[176];
            // 欄位預算（可證最壞）：`[DISP] `7 ＋ `OFF`3 ＋ ` bright=254`11 ＋
            //   ` night=1`8 ＋ ` headlight=1`12 ＋ ` ls=4`5 ＋ `(src=1)`7 ＋
            //   ` frozen=4294967295`18 ＋ ` door=1`7 ＋ ` egress=4294967295`18 ＋
            //   ` dp=1`5 ＋ ` br=127`7 ＋ ` dm=1`5 ＋ ` su=1`5 ＋
            //   ` why=raw76_off`14 ＋ ` wake=500t`10 ＋ NUL = **150** ≤ 176。
            //   （§93 加 `dm=`／`su=`＝10 ⇒ 119→129；§98 加 `why=`／`wake=`＝24 ⇒ 129→150，
            //   緩衝 136→176。新加欄要重算呢條數。）
            //   `night=` ＝ **mode 判據本身**（§93 起＝亮燈 OR 深色主題）；
            //   `headlight=` ＝ 淨 `isHeadlightOn`（語義同 §91，冇改）；
            //   `ls=` ＝ raw76 lightSwitch 原值；
            //   `dm=` ＝ isDarkMode 原值、`su=` ＝ isSunUp 原值（⚠ su 語義未證，只准取證）；
            //   `why=` ＝ §98 熄屏證據（ev1_link／ev2_nopkt／ev3_frozen／ev4_egress／
            //            raw76_off；亮住就係空字串）⇒ 黑屏事件一睇就分得到「判熄」定「死機」；
            //   `wake=` ＝ §98 喚醒等首幀用時（ms，尾綴 `t`＝碰過逾時安全網；0＝本次冇等）。
            //   實車早上／夜晚各跑一次先分得到 AUTO 有冇誤判、以及「恆深色」會唔會
            //   將白天拖落夜間亮度（§5.18）。
            snprintf(disp_line, sizeof(disp_line),
                     "[DISP] %s bright=%u night=%d headlight=%d ls=%d(src=%d) frozen=%lus door=%d egress=%lus dp=%d br=%u dm=%d su=%d why=%s wake=%lu%s",
                     targetBrightness == 0 ? "OFF" : "ON",
                     (unsigned)targetBrightness,
                     night_mode ? 1 : 0,
                     car.isHeadlightOn ? 1 : 0, (int)car.lightSwitch, car.headlightSourceSet ? 1 : 0,
                     // 取證行都要用 `hud_elapsed_ms()` helper —— 否則 `frozen=` 會印出
                     //   ≈4,294,967 秒（回捲），而呢行正正係證據③喺實車 log 對帳嘅唯一數字來源。
                     (unsigned long)(car.dataChangedMs ? hud_elapsed_ms(car.dataChangedMs, now_ms) / 1000 : 0),
                     any_door_open ? 1 : 0,
                     // `egress=`：同證據④ —— 自寫自比嘅錨點用裸模減法。經 helper 嘅話，
                     //   跨回捲錨點之後 `egress=` 會印 0 印足 49.7 日（＝「啱啱先關門」講成永久），
                     //   都係假佐證。
                     (unsigned long)(s_egress_closed_ms ? (now_ms - s_egress_closed_ms) / 1000 : 0),
                     // 車機螢幕電源（bit64）＋車機 raw 亮度（bit67，0–127）——
                     //   歸因「車機叫熄／車機亮度幾多」嘅實車 log 來源（同 [RAW76] br= 同義）。
                     car.displayOn ? 1 : 0, (unsigned)car.displayBrightness,
                     // §93：`dm=`／`su=` 係判據來源欄。⚠ 實參一定要同格式串**逐位對齊**：
                     //   得格式冇實參係 UB，板上會印出 `dm=44`（棧垃圾）而唔會報錯。
                     car.isDarkMode ? 1 : 0, car.isSunUp ? 1 : 0,
                     // §98：`why=`（熄屏證據）＋`wake=`（喚醒等首幀用時）。
                     //   `wake=` 只喺「本次就係亮屏邊沿」時先有數，其餘印 0 ⇒
                     //   唔會將上一次嘅等待時間講成這一次。
                     screen_off ? off_why : "",
                     (unsigned)((bright_changed && targetBrightness != 0) ? s_wake_wait_ms : 0),
                     (bright_changed && targetBrightness != 0 && s_wake_timeout) ? "t" : "");
            Serial.println(disp_line);
            flightLogPrintf("%s", disp_line);
            lastBrightness = targetBrightness;
            lastDispModeKey = disp_mode_key;
            if (mode_only_log) lastDispModePrintMs = now_ms;
        }

        // §96/§97 渲染閘門：告別圖階段（底下已被純黑盖住）＋熄屏期間都唔再算正式 UI
        //   ⇒ 直接省掉嗰段時間嘅整幀渲染＋QSPI 推屏（`full_refresh=1`：任何一次失效
        //     ＝一筆 434 KB 推送，27–170 ms）。呢兩個狀態下面係「睇唔到」嘅，推咗都係白推。
        //   復出路徑都有補幀：告別圖結束由 `hudFarewellTick` 做整屏 invalidate；
        //     熄屏→亮屏由上面 §97 嘅 wake 邊沿做，所以唔會見到凍住嘅舊幀。
        //   ⚠ §95 哨兵閃動嘅狀態機住喺 `update()` 內 ⇒ 閃動期間 `screen_off` 俾豁免壓住、
        //     呢度自然放行，唔會出現「請求咗但畫面冇嘢郁」。
        // §98 分段計時：`policy=` 由本輪開頭到呢度（佇列＋熄屏政策＋面板指令），
        //   `upd=` 係 NaviUI 重建失效區，`refr=` 係渲染＋推送。三段加埋就係迭代總耗時，
        //   [FREEZE] 靠呢三個數分得出「慢喺畫、慢喺推、定慢喺等唔到 CPU」。
        hudPhase("update");
        const uint32_t t_policy_us = micros() - t_iter0_us;
        const uint32_t t_upd0 = micros();
#if HUD_WIFI_CONFIG
        // §124：config mode 期間唔跑正式 UI（畫面由下面嘅 QR 畫面全權承載）。
        //   唔係「唔捨得 CPU」咁簡單：NaviUI 嘅充電環有 canvas **直寫像素＋局部推送**
        //   嘅旁路（§106），繞過 LVGL 物件層 ⇒ 留低佢就可能會喺 dim 上面擦出一舊舊
        //   舊像素。呢度同時好处：封包已靜，渲染嘅都係 freeze 內容。
        const bool cfg_mode = hudPortalActive();
        if (!farewell_now && targetBrightness != 0 && !cfg_mode) {
            g_NaviUI.update(car);
        }
#else
        if (!farewell_now && targetBrightness != 0) {
            g_NaviUI.update(car);
        }
#endif
        const uint32_t t_upd_us = micros() - t_upd0;

        // 撕裂光學探針：喺渲染之前改物件 ⇒ 同一輪 lv_timer_handler 就推出螢幕
        hudSeamProbeTick(now_ms, car);

        // §96：告別圖嘅起／删／「5 秒完結」都喺渲染之前處理
        //   ⇒ 完結嗰輪就交返整屏俾正式 UI，下一輪先至真係落熄屏指令。
        hudFarewellTick(now_ms);

#if HUD_WIFI_CONFIG
        // §124：QR／PIN／倒數／OTA 進度同样「改物件 ⇒ 同一輪就推出螢幕」
        hudConfigScreenTick(now_ms);
#endif

        uint32_t t_refr0 = micros();
        hudPhase("refr");
        lv_timer_handler();
        uint32_t t_refr_us = micros() - t_refr0;
        if (t_refr_us > s_s131_refr_us) s_s131_refr_us = t_refr_us;   // §131 歸因用
#if HUD_FRAME_STAT
        // §優化#4：餵分佈樣本（每輪一次；函式自己判「本輪有冇真畫幀」＋自己管 1 s 窗口）。
        //   放喺呢度而唔係 flush_cb：`t_refr_us` 係 handler 全程（渲染＋抄檔＋推送），
        //   同 §131 三段歸因同源 ⇒ p50/p95 可以直接減 copy/push 反推 blit 分佈。
        //   ⚠ 窗口時刻一律現取 `millis()`：本迴圈重幀時 `now_ms` 可以舊到 100+ ms，
        //     用佢會將 1 s 窗口量成 1.1 s ⇒ `fps=` 假低。
        hudFrameStatSample(t_refr_us, millis());
#endif

        // ---- §173 檔位交棒碼表（用家「P 檔掃描時切到 D 檔有 delay」）----------------
        //   三條候选載體各有各嘅時間常数，靠眼分唔到邊條食咗嗰一格：
        //     ① 射頻窗尾——窗一經起身就食足 1 s（§173 已改為離開 P 即刻收窗）；
        //     ② 雷達退場 ramp——BG 12 級/秒、≤6 級 ⇒ 上限 0.5 s；
        //     ③ D 檔入場 ramp——舊值係星場 CS（§173 由 8 抬到 32 級/秒 ⇒ 0.5 s）；§172 星場
        //        全面刪除、承接者係 AeroGyro 姿態環，而 AG 嗰邊係 `AG_FADE_STEP_PER_S 8` ×
        //        `AG_LEVELS 16` ＝**2.0 s** ⇒ §173 對 CS 做過嘅加敏喺接手者身上構造上冇做過，
        //        呢格（`ag=`）就係「交棒 delay 嘅第三條載體假設要唔要照 §173 抬到 32」嘅新判詞。
        //   呢度一次量齊三條，欄位語義：`0`＝到印行嗰刻都未成立、`-1`＝本次唔適用
        //   （未入 D ⇒ 冇入場賬；上一檔唔係 P ⇒ 冇雷達可退）、`≥1`＝由檔位邊沿計嘅 ms
        //   （亞 ms 一律抬做 1，唔准讀做「1 毫米秒嘅真相」）。一行一次、只喺檔位邊沿起手，
        //   3 s 未收齊照印（`n=` 欄冇做：呢條唔准變成長期刷屏，完成即歸零）。
        //   ⚠ 只讀取證：唔改任何決策路徑，亦唔准日後拿呢行去當渲染閘門。
#if HUD_DEBUG_UI
        {
            static char     s_sw_prev = 0, s_sw_old = 0, s_sw_new = 0;
            static uint32_t s_sw_t0 = 0, s_sw_arm = 0, s_sw_flush0 = 0;
            static int32_t  s_sw_first = 0, s_sw_bg = 0, s_sw_ag = 0;
            const uint32_t t_wall = (uint32_t)millis();
            if (car.gear != s_sw_prev) {
                //   開機第一幀（`s_sw_prev == 0`）只係「首次知道檔位」，唔係交棒 ⇒ 唔起手，
                //   否則每粒板都印多一行假嘅 `?>P`，讀嘅人會當佢係真邊沿。
                const bool sw_edge = (s_sw_prev != 0);
                s_sw_old   = s_sw_prev;
                s_sw_prev  = car.gear;
                s_sw_new   = car.gear;
                s_sw_t0    = sw_edge ? t_wall : 0;
                s_sw_arm   = t_wall;
                s_sw_flush0 = g_lvFlushCount;
                s_sw_first = 0;
                //   模組未編入（旗標 0）⇒ 對應欄直接記「唔適用」，唔准為等唔到嘅
                //   ramp 空轉 3 秒，亦唔准喺出貨映像印一行假 0。
#if HUD_BLEGALAXY
                s_sw_bg = (s_sw_old == 'P') ? 0 : -1;
#else
                s_sw_bg = -1;
#endif
#if HUD_AERO_GYRO
                s_sw_ag = (car.gear == 'D') ? 0 : -1;
#else
                s_sw_ag = -1;
#endif
            }
            if (s_sw_t0 != 0 && (s_sw_first == 0 || s_sw_bg == 0 || s_sw_ag == 0)) {
                int32_t el = (int32_t)(t_wall - s_sw_t0);
                if (el <= 0) el = 1;
                if (s_sw_first == 0 && g_lvFlushCount != s_sw_flush0) s_sw_first = el;
#if HUD_BLEGALAXY
                if (s_sw_bg == 0) {
                    BleRadarStats sw_st;
                    BleGalaxyRadar::stats(&sw_st);
                    if (sw_st.pend == 0 && sw_st.pb == 0 &&
                        BleGalaxyRadar::activeNodes() == 0) s_sw_bg = el;
                }
#endif
#if HUD_AERO_GYRO
                if (s_sw_ag == 0 && AeroGyro::level() >= AG_LEVELS) s_sw_ag = el;
#endif
                const bool settled = (s_sw_first != 0 && s_sw_bg != 0 && s_sw_ag != 0);
                if (settled || (uint32_t)(t_wall - s_sw_arm) >= 3000u) {
                    Serial.printf("[SWITCH] %c>%c first=%ld bg=%ld ag=%ld\n",
                                  s_sw_old ? s_sw_old : '?', s_sw_new ? s_sw_new : '?',
                                  (long)s_sw_first, (long)s_sw_bg, (long)s_sw_ag);
                    s_sw_t0 = 0;
                }
            }
        }
#endif  // HUD_DEBUG_UI

        // ---- §98 [FREEZE]：渲染任務單次迭代超過 HUD_FREEZE_MS 先印一行 ----------------
        //   判嘅係「渲染任務本身有冇被排到／有冇食住 CPU」，同用家所報「屏幕凍住」直接對應。
        //   欄位讀法（`idle=` 先係最關鍵嗰格）：
        //     refr= 大 ⇒ 慢喺 LVGL 渲染＋QSPI 推送（幀太大／髒區太多）
        //     upd= 大 ⇒ 慢喺 NaviUI 重建失效區
        //     **idle= 大而三段都細 ⇒ 本任務冇被排到 CPU** ⇒ 就係被人搶：
        //       §115 前係 `nh=21/0` vs `self=4/0` ⇒ 同核、優先級差 17 級，任何 BLE 活動
        //       （掃描／連線／notify）都足以把畫面釘喺最後一幀——呢個正正係 §115 把
        //       渲染移去 core1 嘅原因。今日 `self=4/1` 之下 `idle=` 變大而 refr= 細 ⇒
        //       先睇 core1 有冇 pri>4 嘅嘢（taskReadSerial 而家 pri5，佢自己俾 [RXSTALL]）。
        //     pkt_age 大 + link=0 ⇒ 其實係佇列冇餵新值（去睇 [RXSTALL]）
        //   ⚠ 呢行唔准變成長期刷屏：持續超標時用 `n=`／`max=` 累計，1 s 最多一行。
        {
            const uint32_t iter_us = micros() - t_iter0_us;
            static uint32_t s_frz_n = 0, s_frz_max_us = 0, s_frz_last_log = 0;
            if (iter_us >= (HUD_FREEZE_MS * 1000u)) {
                s_frz_n++;
                if (iter_us > s_frz_max_us) s_frz_max_us = iter_us;
                if ((uint32_t)(now_ms - s_frz_last_log) >= HUD_FREEZE_LOG_MIN_MS) {
                    s_frz_last_log = now_ms;
                    uint8_t nh_prio = 0, self_prio = 0;
                    int8_t  nh_core = -2, self_core = -2;
                    hudBleHostInfo(&nh_prio, &nh_core, &self_prio, &self_core);
                    const uint32_t acct_us = t_policy_us + t_upd_us + t_refr_us;
                    const uint32_t idle_us = (iter_us > acct_us) ? (iter_us - acct_us) : 0;
                    Serial.printf("[FREEZE] iter=%ums policy=%ums upd=%ums refr=%ums idle=%ums "
                                  "n=%u max=%ums phase=%s bright=%u tick=%u link=%d pkt_age=%ums "
                                  "gear=%c nh=%u/%d self=%u/%d heap=%u\n",
                                  (unsigned)(iter_us / 1000u), (unsigned)(t_policy_us / 1000u),
                                  (unsigned)(t_upd_us / 1000u), (unsigned)(t_refr_us / 1000u),
                                  (unsigned)(idle_us / 1000u),
                                  (unsigned)s_frz_n, (unsigned)(s_frz_max_us / 1000u),
                                  hudPhaseGet(), (unsigned)targetBrightness, (unsigned)tick_ms,
                                  car.isLinked ? 1 : 0,
                                  (unsigned)(car.lastUpdateMs
                                              ? hud_elapsed_ms(car.lastUpdateMs, now_ms) : 0),
                                  car.gear, (unsigned)nh_prio, (int)nh_core,
                                  (unsigned)self_prio, (int)self_core,
                                  (unsigned)esp_get_free_heap_size());
                    flightLogPrintf("[FREEZE] iter=%ums policy=%ums upd=%ums refr=%ums idle=%ums "
                                    "n=%u max=%ums phase=%s bright=%u tick=%u link=%d pkt_age=%ums "
                                    "gear=%c nh=%u/%d self=%u/%d",
                                    (unsigned)(iter_us / 1000u), (unsigned)(t_policy_us / 1000u),
                                    (unsigned)(t_upd_us / 1000u), (unsigned)(t_refr_us / 1000u),
                                    (unsigned)(idle_us / 1000u),
                                    (unsigned)s_frz_n, (unsigned)(s_frz_max_us / 1000u),
                                    hudPhaseGet(), (unsigned)targetBrightness, (unsigned)tick_ms,
                                    car.isLinked ? 1 : 0,
                                    (unsigned)(car.lastUpdateMs
                                                ? hud_elapsed_ms(car.lastUpdateMs, now_ms) : 0),
                                    car.gear, (unsigned)nh_prio, (int)nh_core,
                                    (unsigned)self_prio, (int)self_core);
                    s_frz_n = 0;
                    s_frz_max_us = 0;
                }
            }
        }
#if HUD_DRAW_STATS
        naviui_draw_stats_tick(now_ms);   // 內部限速每秒一行，不影響非量測版
#endif
        static uint32_t s_last_refr_log = 0;
        if (now_ms - s_last_refr_log >= 1000 && t_refr_us > 1000) {
            s_last_refr_log = now_ms;
#if HUD_RENDER_DIAG
            Serial.printf("[PERF] lv_timer_handler time = %u us (%.1f ms)\n", (unsigned)t_refr_us, t_refr_us / 1000.0f);
#else
            // 同 [FLUSH_PERF]：渲染迴圈正中央不碰 USB，只進 FlightLog 環
            flightLogPrintf("[PERF] lv_timer_handler time = %u us (%.1f ms)", (unsigned)t_refr_us, t_refr_us / 1000.0f);
#endif
        }

#if HUD_INV_VERIFY
        // 殘影驗證：放在 [PERF] 之後——它自己那次全屏重繪不該計進渲染耗時。
        hudInvCheck(millis());
#endif

        // ---- 渲染診斷（每 2 秒一行）----
        // 為什麼需要：日誌裡的 `[Tesla]` 行只證明「解碼鏈」正確，**不證明渲染鏈有跟上**。
        // 沒有攝影機時，兩者的落差只能靠這行區分：
        //   · 這行有變化 且 flush/frames 遞增 → 渲染層正常，面板應該已經變了
        //   · 這行沒變化                     → NaviUI 沒收到新狀態（queue／update 的問題）
        //   · flush/frames 不遞增           → LVGL 沒有刷新面板（顯示層的問題）
        // 同時以真實幀計數 (frames) 量測實際 FPS，解決分塊傳輸導致 FPS 虛高的問題。
        // ★ §99 口徑：`flush=` 係「真係推出去嘅筆數」（唔再係 flush_cb 呼叫數）。
        //   合併模式下一幀只有一筆 ⇒ `flush`≈`frames`；判「有冇拼接」要睇
        //   `[FLUSH_STAT] reg=`（本幀區數）同 `[FR_FRAME] gap_max`，唔好再靠 flush/frames 比值。
        static uint32_t s_dbg_t0 = 0, s_dbg_frame0 = 0;
        now_ms = millis();
        if (now_ms - s_dbg_t0 >= 2000) {
            uint32_t f = g_lvFlushCount;
            uint32_t frames = g_lvFrameCount;
            uint32_t dt = now_ms - s_dbg_t0;
            float fps = (s_dbg_t0 == 0 || dt == 0)
                            ? 0.0f : (float)(frames - s_dbg_frame0) * 1000.0f / (float)dt;
            uint32_t rx = 0, drop = 0;
            bleDebugStats(&rx, &drop);
            // 緩衝預算（可證最壞）：512 ＝ 基底格式 297 ＋ `lag_suf` 130 ＋ `fev_suf` 48
            //   ＋ NUL ＝ 476。`snprintf` 先寫基底、兩段 `strncat` 再補後綴，若緩衝
            //   只夠「而家冇截到」而非「構造上冇得截」：一旦 `flush=`／`frames=`
            //   累計到 8–10 位數，被截走嘅正正係行尾嘅 `fev=`。
            //   ⚠ 新加欄要重算呢條數，並保持 `fev=` 唔喺 `#if HUD_DEBUG_UI` 範圍內。
            //     §128／§128b 加 `gov=<降檔幀>/<壓住寫入數>`／`gap=`（最壞 +42 B：19 個
            //     `%u` ×10 位 ＋ 標籤 59 B ⇒ `lag_suf` 實需 250 B）⇒ lag_suf 272→312、
            //     ui_line 512→640，
            //     新算式：297 基底 + 312 lag_suf + 48 fev_suf + NUL = 658 ⇒ 640 仍係
            //     「極端 10 位數計數器先會截尾」，正常窗口（計數器每秒清零）離封頂好遠。
            char ui_line[640];
            snprintf(ui_line, sizeof(ui_line),
                     "[UI] gear=%c speed=%d hold=%d soc=%d%% range=%d "
                     "ap=%d/%d gate=%d park=%d mode=%d linked=%d "
                     "| flush=%u frames=%u fps=%.1f | bleRx=%u drop=%u",
                     car.gear, car.speed, car.isHold ? 1 : 0,
                     car.batterySoc, car.remainRangeKm,
                     car.apStateCode, car.apMainState,
                     car.apDisplayGate ? 1 : 0, car.autoParkFlag ? 1 : 0,
                     car.driveMode, car.isLinked ? 1 : 0,
                     (unsigned)f, (unsigned)frames, fps, (unsigned)rx, (unsigned)drop);
#if HUD_DEBUG_UI
            // 車速顯示延遲後綴：`lag=` 依序係 max/avg/n，`t=` 係段內最大落後
            //   格數，`o=` 係「未收結段已經飄咗幾耐」，`c=` 係目前重繪節拍、
            //   `f=` 係光毯透明度、`p=` 係本窗口最大幀距（`NaviUI::update()` 之間）
            //   ⇒ 一眼分得出慢喺邊一層。
            //   ⚠ `lag` 係端到端（資料抵達→畫出），但注入同渲染喺同一個 iteration
            //     排空時佢只會淨低幀內幾十 ms；真正嘅等待喺 `p=`。兩個一齊睇先至唔會假綠。
            //   `q=` 係抵達→**真係推完上屏**（用家個眼到嘅延遲），
            //   `w=` 係呢個窗口有幾多次數字更新真係上咗屏（q 冇樣本就係量測冇蓋到）。
            //   用 strncat 而唔改上面嗰個 snprintf：產品版一行字都唔多印，調試版先加後綴。
            //   `lag_suf[192]` ＝全部 `%u` 取 10 位數嘅最壞長度（175+1），即「字串構造上
            //     唔會俾人截短」⇒ 後面嘅 `fev=` 唔會因為前面爆位而消失。
            //   ⚠ `fev=`（見下面獨立區塊）唔准放返入呢個 `#if`。
            {
                uint32_t lag_max = 0, lag_avg = 0, open_ms = 0, cad_ms = 0, fsd_opa = 0, tick_ms = 0;
                uint32_t pix_max = 0;
                uint16_t lag_n = 0, lag_trail = 0, pix_n = 0;
                naviui_speed_lag_read_75i(now_ms, &lag_max, &lag_avg, &lag_n,
                                          &lag_trail, &open_ms, &cad_ms, &fsd_opa, &tick_ms,
                                          &pix_max, &pix_n);
                // §106 `rg=`：本窗口充電環直寫推送次數／單次最大推送**邊長**——直接係
                //   「環郁緊無、推幾多」嘅實數（60 fps 目標下 rg-n≈50-60/s）。
                uint32_t rg_n = 0, rg_rows_max = 0, rg_comp = 0;
                naviui_ring_stat(&rg_n, &rg_rows_max, &rg_comp);
                const uint32_t rg_push_us = s_rg_push_us_max;   // §106d（印完即清）
                s_rg_push_us_max = 0;
                // §106f 掃描閘量測：本窗口被延遲嘅 push 數／單次最長等待 µs（印完即清）
                const uint32_t slg_n = s_sl_gate_n, slg_wait = s_sl_wait_us_max;
                s_sl_gate_n = 0; s_sl_wait_us_max = 0;
                // §128b 幀預算閘：`gov=<降檔幀>/<壓住寫入數>`（窗口累計，印完即清）＋
                //   `gap=` 本窗口最壞 `NaviUI::update()` 間距。⚠ 舊版 `gov=` 印嘅係
                //   **印行嗰一刻**嘅 0/1 ⇒ 光毯段成窗降檔都會被讀成 0（三條場景全部假死），
                //   所以改成累計；預設 env 旗標熄 ⇒ 恆 0/0。
                uint32_t gov_gap = 0, gov_blocked = 0;
                const uint32_t gov_aframes = naviui_gov_stat_128(&gov_gap, &gov_blocked);
                char lag_suf[312];
                snprintf(lag_suf, sizeof(lag_suf),
                         " | lag=%u/%u/%u t=%u o=%u c=%u f=%u p=%u q=%u w=%u rg=%u/%u c=%u pu=%u slg=%u/%uu gov=%u/%uu gap=%u",
                         (unsigned)lag_max, (unsigned)lag_avg, (unsigned)lag_n,
                         (unsigned)lag_trail, (unsigned)open_ms,
                         (unsigned)cad_ms, (unsigned)fsd_opa, (unsigned)tick_ms,
                         (unsigned)pix_max, (unsigned)pix_n,
                         (unsigned)rg_n, (unsigned)rg_rows_max, (unsigned)rg_comp,
                         (unsigned)rg_push_us,
                         (unsigned)slg_n, (unsigned)slg_wait,
                         (unsigned)gov_aframes, (unsigned)gov_blocked,
                         (unsigned)gov_gap);
                size_t used = strlen(ui_line);
                strncat(ui_line, lag_suf, sizeof(ui_line) - used - 1);
            }
#endif
            // `fev=<wr>/<fs>/<busy_ms>/<max_ms>`：本窗口嘅 littlefs write()/flush() 事件數
            //   同「cache 暫停」總/單次最長毫秒——呢兩欄一定要喺 `#if HUD_DEBUG_UI` **之外**：
            //   交貨／出廠版（-DHUD_DEBUG_UI=0）都要有「實車冇 USB 線 ⇒ 匯出 flash 日誌
            //   食 `fev=`」呢條取證路徑，去歸因 flash 寫入 ↔ 幀距尖峰；若放入 debug 塊，
            //   交付版連儀表都唔存在。呢度只多印 4 個 `%u`（可證最壞 49 字）；
            //   `lag=` 嗰啲端到端欄位照舊只喺調試版出（佢哋先係大頭）。
            //   ⚠ `flightLogFlashEventsWindow()` 係**取走即清零** ⇒ 全檔只准呢一個呼叫點，
            //     調試版都唔准喺 `#if` 內再呼叫第二次。
            {
                uint32_t fl_wr = 0, fl_fs = 0, fl_busy = 0, fl_max = 0;
                flightLogFlashEventsWindow(&fl_wr, &fl_fs, &fl_busy, &fl_max);
                char fev_suf[64];
                snprintf(fev_suf, sizeof(fev_suf), " fev=%u/%u/%u/%u",
                         (unsigned)fl_wr, (unsigned)fl_fs,
                         (unsigned)fl_busy, (unsigned)fl_max);
                size_t used = strlen(ui_line);
                strncat(ui_line, fev_suf, sizeof(ui_line) - used - 1);
            }
            Serial.println(ui_line);
            // §優化#7：渲染任務一律走**非阻塞**出口（交俾 Core 0 嘅 hudBleNotify 任務
            //   先至真係入 BLE 棧）。舊寫法直接叫 `bleDebugNotify()` ⇒ `notify()` 一塞
            //   就喺 Core 1/pri 4 阻塞，屏幕凍喺上一幀；呢度就係呢條紅線嘅執行點。
            bleDebugNotifyAsync(ui_line);

            // ---- LVGL 內部堆積水位 ------------------------------------------
            // 為什麼需要：LVGL 嘅靜態堆積 LV_MEM_SIZE（見 src/lv_conf.h） historically
            //   係 DRAM 靜態用量嘅大頭（160 KB／實測峰值 16.6 KB），而「調低佢」係
            //   **零效能代價**換返內部 SRAM 嘅一條路——呢行当初就係畀呢個決策做數據支撐。
            //   §優化#5 已據呢行嘅實數把 LV_MEM_SIZE 收到 48 KB，本行嘅角色由「取證」
            //   升級做「常駐低水位告警」：`max_used` 係歷史峰值、`big=` 係最大連續空塊、
            //   `[MEM!]` 先係會響嗰個（分配失敗本身另有 esp_system_abort，見 lv_conf.h）。
            // 安全性：本行與 update()／lv_timer_handler() 同在 TaskDisplay（§115 起 Core 1）
            //   同一任務內，不與其他核心競爭 LVGL 堆積；且 lv_mem_monitor 是唯讀統計。
            //   LV_MEM_CUSTOM != 0（改用 PSRAM 堆）時 LVGL 會回傳全 0，屬預期行為、不會編譯失敗。
            {
                lv_mem_monitor_t mon;
                lv_mem_monitor(&mon);
                // §優化#5 加欄（一律 append 喺行尾，前面舊欄位順序唔准郁：枱架／
                //   `hw_ble_cmd` 嘅解析器食嘅係前綴次序）：
                //   · `big=`  `free_biggest_size`＝LVGL 堆入面**最大嘅連續空塊**。
                //       點解唔睺 `used=` 就夠：LVGL 呢個堆係 first-fit，碎咗之後
                //       「總空量仲好大但攞唔到一块 4.2 KB」係會發生嘅，而嗰一块
                //       正正係 §優化#8 `transform_zoom` 每拍開嘅 temp layer
                //       （48×44×2 B）⇒ 要睇嘅係「最大塊」唔係「剩幾多」。
                //   · `int_free=`／`int_largest=`／`dma_largest=`＝**系統堆**嘅內部 RAM
                //       口徑（`heap_caps_get_*`，`esp_heap_caps.h:184/214`）。
                //       呢三欄先係 #5 真正要驗嘅嘢：LV_MEM_SIZE 由 160→48 KB 還返嚟
                //       嘅 ~112 KB 就係度；而 §124（WiFi 熱點＋OTA）同 BLE 棧要落
                //       嘅亦係呢度 ⇒ 「LVGL 唔食緊」同「系統攞唔到」係兩個獨立判詞。
                const uint32_t int_free   = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
                const uint32_t int_larges = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
                const uint32_t dma_larges = (uint32_t)heap_caps_get_largest_free_block(
                                                MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
                char mem_line[320];
                snprintf(mem_line, sizeof(mem_line),
                         "[MEM] lv_mem used=%u/%u (%u%%) max_used=%u frag=%u%% "
                         "| int_heap_free=%u min_free=%u "
                         "| big=%u int_free=%u int_largest=%u dma_largest=%u\n",
                         (unsigned)(mon.total_size - mon.free_size), (unsigned)mon.total_size,
                         (unsigned)mon.used_pct, (unsigned)mon.max_used, (unsigned)mon.frag_pct,
                         (unsigned)esp_get_free_heap_size(),
                         (unsigned)esp_get_minimum_free_heap_size(),
                         (unsigned)mon.free_biggest_size,
                         int_free, int_larges, dma_larges);
                Serial.println(mem_line);
                bleDebugNotifyAsync(mem_line);   // §優化#7：同上，唔准喺渲染任務入 BLE 棧

                // 低水位告警：獨立一行 `[MEM!]`（唔污染 `[MEM]` 格式），本行本身
                //   已經係 2 秒一出 ⇒ 天然限速，唔使另加節流。
                //   判詞分兩邊，因為**兩個堆係兩件事**：
                //   · LVGL 側（`lv_big`）：`used_pct≥85`／`frag≥60%`／最大空塊 <6 KB
                //       （6 KB = 4.2 KB temp layer + 餘裕；低過呢度就係下一格 anim
                //        或者下一次 label 重量文字會 OOM 嘅前兆）。
                //     ⚠ `mon.total_size==0` ⇒ LV_MEM_CUSTOM!=0（PSRAM 堆）時 LVGL 回全 0，
                //       屬預期行為，唔准當告警。
                //   · 系統側（`sys`）：內部最大連續塊 <24 KB ⇒ §124 個 config mode
                //       （AP＋WebServer＋Update）開唔到／OTA 写到一半失敗嘅前兆。
                //       24 KB 係「退守線」唔係「而家嘅實況」：#5 之後正常應有 ~100 KB。
                {
                    const bool lv_big = (mon.total_size != 0u) &&
                                        (mon.used_pct >= 85u || mon.frag_pct >= 60u ||
                                         mon.free_biggest_size < 6000u);
                    const bool sys_big = (int_larges < 24u * 1024u);
                    if (lv_big || sys_big) {
                        char warn_line[224];
                        snprintf(warn_line, sizeof(warn_line),
                                 "[MEM!] !! %s%s lv(used=%u%% frag=%u%% big=%u) "
                                 "sys(int_free=%u int_largest=%u dma_largest=%u) "
                                 "-> %s\n",
                                 lv_big ? "LVGL堆" : "", sys_big ? "內部RAM" : "",
                                 (unsigned)mon.used_pct, (unsigned)mon.frag_pct,
                                 (unsigned)mon.free_biggest_size,
                                 int_free, int_larges, dma_larges,
                                 lv_big ? "LV_MEM_SIZE 唔夠：退回 160KB(src/lv_conf.h §優化#5)"
                                        : "內部 RAM 唔夠：HUD_DRAW_BUF_LINES 收返做 0(退回 PSRAM Tier1)");
                        Serial.println(warn_line);
                        bleDebugNotifyAsync(warn_line);
                    }
                }
            }

            // 光毯繪製成本**逐組分解**（quad／edge／center／ruler／arr），2 s 一行：
            //   `[UI]` 只見「光毯幁 143–227 ms」呢個總數，下一刀（削段數、削 round cap、
            //   定削標尺）要知錢花喺邊一組圖元，唔准靠推測 ⇒ 呢行逐組計數。
            //   `cb=` 係本窗口光毯真係被 raster 嘅次數（噪音死區生效時，直線倒車應該
            //   見到 cb 跌到接近 0；如果仲係每幀一次，即死區俾實車抖動穿越 ⇒ 要再收）。
            //   只在 HUD_DEBUG_UI 編譯；出廠映像零變化。
            //   `bb=`/`bbw=`＝§99-B 收細 canvas 嘅取數（外接矩形，含 6 px 餘裕）：
            //     bb= 最後一幀、bbw= 本窗口最壞聯集、bbpx= bbw 面積（k 畫素）。
            //     判詞：buffer 由 466×466（217 kpx）收到 bbw ⇒ 省返嘅就係每次重繪
            //     個 memset＋blit 面積（×3 B/px 先係 PSRAM bytes）。若 bbw 接近全屏，
            //     「收細 canvas」呢一刀根本冇預期收益 ⇒ 老實改打其他方向。
#if HUD_DEBUG_UI
            {
                uint32_t cb_n = 0, q_ms = 0, e_ms = 0, c_ms = 0, r_ms = 0, a_ms = 0, clip_k = 0;
                naviui_fsd_draw_read_86(&cb_n, &q_ms, &e_ms, &c_ms, &r_ms, &a_ms, &clip_k);
                int16_t bbx1 = 0, bby1 = 0, bbx2 = -1, bby2 = -1;
                naviui_fsd_geom_bbox(&bbx1, &bby1, &bbx2, &bby2);
                int16_t w_x1 = 0, w_y1 = 0, w_x2 = -1, w_y2 = -1;
                naviui_fsd_geom_bbox_win_read(&w_x1, &w_y1, &w_x2, &w_y2);
                const uint32_t bbw_px = (w_x2 >= w_x1 && w_y2 >= w_y1)
                                        ? (uint32_t)(w_x2 - w_x1 + 1) * (uint32_t)(w_y2 - w_y1 + 1) / 1000u
                                        : 0u;
                // ⚠ 一律印行（包括 cb=0）：「冇呢行」同「有呢行但 cb=0」係兩個唔同判詞——
                //   前者可能係光毯根本唔喺螢幕上（要配 `[UI]` 嘅 `f=` 透明度先判得到），
                //   後者先係噪音死區生效嘅正面證據。
                {
                    const uint32_t d86 = cb_n ? cb_n : 1u;   // cb=0 唔准除零
                    char fsd_line[224];
                    snprintf(fsd_line, sizeof(fsd_line),
                             "[FSD86] cb=%u ms/cb=%u quad=%u edge=%u ctr=%u rul=%u arr=%u clip=%u"
                             " bb=%d,%d,%d,%d bbw=%d,%d,%d,%d bbpx=%u\n",
                             (unsigned)cb_n,
                             (unsigned)((q_ms + e_ms + c_ms + r_ms + a_ms) / d86),
                             (unsigned)(q_ms / d86), (unsigned)(e_ms / d86),
                             (unsigned)(c_ms / d86), (unsigned)(r_ms / d86),
                             (unsigned)(a_ms / d86),
                             (unsigned)(clip_k / d86),
                             (int)bbx1, (int)bby1, (int)bbx2, (int)bby2,
                             (int)w_x1, (int)w_y1, (int)w_x2, (int)w_y2,
                             (unsigned)bbw_px);
                    Serial.println(fsd_line);
                }
            }
#endif

            s_dbg_t0 = now_ms;
            s_dbg_frame0 = frames;

            // BLE 連線診斷：與螢幕面板同一份資料。
            // 每 2 秒一次，只在未連線時輸出 —— 連上之後就不必再刷。
            // 這條日誌是「實車沒接 USB、事後才插線取證」時唯一能拿到的線索。
            if (!car.isLinked) {
                BleDiagnostics bd = g_TeslaSerial.getBleDiag();
                char ble_line[320];
                snprintf(ble_line, sizeof(ble_line),
                         "[BLEDBG] T+%u.%us state=%s(%u.%us) fail=%s "
                         "tgt=%s scan=%u hit=%d retry=%u/%u\n",
                         (unsigned)(bd.bootMs / 1000), (unsigned)((bd.bootMs % 1000) / 100),
                         bleStateNamePublic((uint8_t)bd.state),
                         (unsigned)(bd.stateElapsedMs / 1000),
                         (unsigned)((bd.stateElapsedMs % 1000) / 100),
                         bleFailNamePublic((uint8_t)bd.lastFail),
                         bd.targetMac[0] ? bd.targetMac : "(none)",
                         (unsigned)bd.scanCount, bd.scanHit ? 1 : 0,
                         (unsigned)bd.attempts, (unsigned)bd.totalAttempts);
                Serial.println(ble_line);
                bleDebugNotifyAsync(ble_line);   // §優化#7：非阻塞出口

                for (uint8_t i = 0; i < bd.scanCount; i++) {
                    char sc[128];
                    snprintf(sc, sizeof(sc), "[BLEDBG]   scan#%u %s %s rssi=%d%s",
                             (unsigned)(i + 1),
                             bd.scan[i].name[0] ? bd.scan[i].name : "(noname)",
                             bd.scan[i].mac, (int)bd.scan[i].rssi,
                             bd.scan[i].matched ? "  <== MATCH" : "");
                    // ⚠ 刻意取捨：呢批明細係**開機期最大嘅日誌流量**
                    //   （每 2 s × 8 條 ≈ 0.9 KB/s），實測會把鏡像環灌到大量丟棄，
                    //   把真正要留證的 [FLUSH_STAT]／[UI] 全擠掉。
                    //   掃描**結果**已經由上面那條 `[BLEDBG] T+…` 摘要行進 flash
                    //   （scan=N hit=…），明細留在 USB 即夠台架除錯 ⇒ 只走 USB。
                    //   代價：實車事後取證看不到「掃到哪些 MAC」。
#if FLIGHTLOG_ENABLE
                    Serial.printlnUSB(sc);
#else
                    // 日誌關閉版（`-DFLIGHTLOG_ENABLE=0`）：`Serial` 未被鏡射成
                    // 替身，就係原生 USB 本體 ⇒ 沒有 flash 鏡像可跳過，直接 println
                    // （原生 HWCDC 冇 printlnUSB 成員）。
                    Serial.println(sc);
#endif
                }
            }
        }

        // ---- §97 節拍分檔（本輪結算 ⇒ 本輪延時＋下一輪佇列套用）----------------
        //   成本模型：`full_refresh=1` ⇒ 一幀＝一筆整屏 434 KB QSPI 推送（27–170 ms），
        //   所以省電嘅杠桿係「邊一幀值得推」，唔係「點畫得平啲」。
        //   分檔：行車 16/50（流暢度紅線，唔准动）→ P 檔充電 33/150（充電環有流水
        //   動畫，壓太盡就變卡）→ P 檔靜止 50/400 → 熄屏 100/1000（只留偵測喚醒嘅心跳）。
        //   ⚠ 只降「連續數值合併窗口」＋「渲染心跳」；事件直通（`telemEventKey`）一行冇改
        //     ⇒ 敲檔／開門／轉向／哨兵仍然係最快一輪就食到，降頻唔會犠牲安全欄位。
        //   充電判準同 NaviUI 嘅充電版面入場判準（`charge_view_active`）保持一致：
        //     `isChargingNow`（raw76 BMS_uiChargeStatus≥2）或官方編號 1–5。
        const bool charge_view_like = car.isChargingNow ||
            (car.chargeStatusCode >= 1u && car.chargeStatusCode <= 5u);
        // 三條「AnimationMustRunFast」豁免：降頻唔准污染呢三個場景
        //   · 撕裂探針測嘅係「一筆整屏推送途中有冇俾掃描 cross 過」⇒ 節拍必須係
        //     正常行車嗰個 16 ms，否則量到嘅幀距係策略造成嘅，唔係面板行為。
        //   · §95 哨兵閃動（3 下、900 ms）係**動畫**，狀態機住喺 update() 內
        //     ⇒ 50 ms 檔會把「閃三下」变成「抖三下」，用家無法判讀。
        //   · §105 用家定案「充電時 P 檔保持 60 fps」：彗星帶掃描照行車檔心跳
        //     （直寫推送繞過整屏重組，見 NaviUI.h；未入電／完成＝靜弧 ⇒ 照落 33 ms 檔）。
        //   · §120v2 告別彩框連續掃描：fill 邊緣每 tick 推进 ~1°，而告別期 park_idle
        //     恆真、亮度又非 0 ⇒ 冇豁免就跌入 P 檔 50 ms 檔（每步 ~11°，正係用家
        //     鬧「好卡」嘅元兇之一）⇒ 照送行車檔 16 ms。
        const bool anim_must_be_smooth = hudSeamProbeActive() || naviui_sentry_flash_active() ||
                                         naviui_charge_ring_animating() || hudFarewellActive();
        if (anim_must_be_smooth || !park_idle) {
            tick_ms = HUD_TICK_DRIVE_MS;       apply_ms = HUD_APPLY_DRIVE_MS;
        } else if (targetBrightness == 0) {
            tick_ms = HUD_TICK_PANEL_OFF_MS;   apply_ms = HUD_APPLY_PANEL_OFF_MS;
        } else if (charge_view_like) {
            // §106 用家重新定義「60fps」：充電時（P 定非 P）都要**全速刷新**，
            //   唔准俾功率檔拖慢 ⇒ 33 ms 檔取消，節拍同行車檔；apply 窗口保留
            //   （只合併連續數值，唔影響動畫節奏）。
            tick_ms = HUD_TICK_DRIVE_MS;       apply_ms = HUD_APPLY_P_CHARGE_MS;
        } else {
            tick_ms = HUD_TICK_P_IDLE_MS;      apply_ms = HUD_APPLY_P_IDLE_MS;
        }

        // 週期節拍跟住上面嘅分檔走（行車 16 ms ⇒ 60~62.5 FPS；閒置／熄屏逐檔放鬆）
        //
        // ★ task_wdt 防禦：vTaskDelayUntil 在本迭代耗時 ≥ 週期時「不讓步直接返回」
        //   （xTicksToDelay==0 分支不調用 vTaskDelay）。若渲染負載連續超過週期
        //   （實測：D 檔穩定態每幀 30–150 ms 重繪 × 連續 5 秒），渲染核嘅 IDLE
        //   將**完全拿不到時間片** ⇒ task_wdt 判 IDLE 餓死 ⇒ abort() 重啟。
        //   所以要：只要本迭代已吃掉整個週期，就顯式 vTaskDelay(1) 強制讓出一格，
        //   IDLE 無論渲染多重都保證 ≥1 kHz 的餵狗窗口。
        //   ⚠ §97 把門檻由常數 16 改成 `tick_ms`：降頻檔（50/100 ms）都得有同樣嘅讓步，
        //     否則「本迭代食咗 60 ms」喺 50 ms 檔會永遠行唔到呢條防線。
        if (millis() - t_loop0 >= tick_ms) {
            vTaskDelay(1);
        }
        hudPhase("delay");   // §98：正常收工嘅標記（[FREEZE] 见到 delay 就係「瞓完醒返」）
        vTaskDelayUntil(&xLastWakeTime, pdMS_TO_TICKS(tick_ms));
    }
}

void setup() {
    Serial.begin(115200);
    Serial.setTxTimeoutMs(0); // 核心防禦：設定 USB CDC 為非阻塞寫入（超時 0ms），緩衝區滿時不卡死 FreeRTOS 任務
    delay(500); // 等待 USB CDC 完成連線枚舉
    Serial.println("\n=======================================================");
    Serial.println("   TITA HUD ULTRA 466x466 (1:1 原廠韌體復刻架構)");
    // 版本 + 建置編號：來源係映像內 app_desc.version（由建置程序寫入）。
    //   放在 FlightLog 掛載**之前**，所以呢一行唔會進 flash 日誌 —— 呢個係刻意安排：
    //   日誌裡查版本請看 flightLogBegin() 之後嗰一行（見下）。
    Serial.printf("   版本 %s\n", esp_ota_get_app_description()->version);
    Serial.println("=======================================================");

    // 2. 面板供電＋CO5300 初始化＋Display ON 放喺 setup() 嘅最前面，喺
    //    NVS／SPIFFS 掛載（flightLogBegin）／NVS 讀取（Preferences 取 MAC）之前完成。
    //    為什麼：面板喺 TaskDisplay 之前一直係「通電但全黑」⇒ 若面板初始化排喺
    //    呢啲步驟之後，任何一步（壞 flash 檔系統、NVS 回讀、Mount 重試）阻塞或
    //    panic 重啟，用家見到嘅都係**純黑**，同「塊板死咗」完全無法區分。
    //    順序放喺最前面：板仔只要跑到 setup() 就必定有點亮嘅螢幕，
    //    跑到呢度但未進 TaskDisplay 就係藍屏（=「活咗但初始化卡住」），
    //    「一次點亮」就係構造性保證。
    //    ⚠ 開機畫面唔准用 BLACK：黑屏無法與熄屏／死機區分。
    Serial.println("[Display] Powering on AMOLED panel (GPIO 18 HIGH)...");
    pinMode(AMOLED_PWR_PIN, OUTPUT);
    digitalWrite(AMOLED_PWR_PIN, HIGH);
    delay(20);

    Serial.println("[Display] Initializing QSPI AMOLED panel at 80MHz...");
    gfx->begin(80000000);
    gfx->setRotation(0);
    gfx->displayOn();
    // 開機預設亮度 50% (0x80)，避免夜間啟動時刺眼；後續由 TaskDisplay 依車況同步
    static_cast<Tita_CO5300*>(gfx)->setBrightness(0x80);
    gfx->fillScreen(BLUE);
    Serial.println("[Display] AMOLED panel lit (BLUE boot canvas, pre-init).");

    // 1. 初始化 NVS 快閃記憶體
    //    直接呼叫 ESP-IDF 的 nvs_flash_init()，不經網路初始化路徑；
    //    此處僅為後續 Preferences 讀取做準備。
    initNVS();

    // 1.5 實車調試日誌（FlightLog）
    //     必須在 initNVS() 之後（SPIFFS 與 NVS 共用同一個 flash 驅動），
    //     且在後續任何 Serial 輸出之前 —— 這樣連「讀取發射器 MAC」的訊息
    //     都會進日誌。實車沒接 USB 時，這是唯一的證據來源。
    //
    //     ⚠ 注意：本行之後的所有 Serial 輸出才會被鏡射。
    //       flightLogBegin() 自己印的幾行是「已掛載」的證明，會出現在
    //       USB 上但不進 flash（此時檔案才剛開好）。
#if FLIGHTLOG_ENABLE
    flightLogBegin();
#endif

    // 1.6 開機原因與異常復位累計
    //     必須在 FlightLog 之後（才會寫進 flash）、在其它初始化之前（越早越可靠）。
    logBootCause();

    // 1.7 版本 + 建置編號
    //     刻意放在 FlightLog **之後** ⇒ 呢行會寫進 flash 日誌：實車冇接 USB 時，
    //     匯出嘅日誌就能回答「呢台裝置跑嘅係邊一版」——排查「改咗但冇生效」嘅第一個問題。
    Serial.printf("[BOOT] 韌體版本 %s\n", esp_ota_get_app_description()->version);
    // 面板喺 NVS／SPIFFS 掛載之前就已點亮 ⇒ 呢度補一行入 flash 日誌，
    //   令「讀取發射器 MAC」之前嘅取證順序喺實車匯出檔都睇到（排查黑屏用：
    //   有呢行＝面板初始化跑到；冇＝死喺 NVS/SPIFFS 之前）。
    Serial.println("[Display] panel lit before NVS/FS (boot-visible guarantee).");

    // 1.8 §124 用家設定（NVS `hudcfg`）
    //     必須喺 initNVS() 之後、**任何使用點之前**：亮度／熄屏閘喺 TaskDisplay、
    //     充電環幾何喺 NaviUI::init（LUT 一次砌好）、光毯節拍喺第一幀——三者都喺
    //     本行之後先跑到，所以喺呢度讀一次即全部生效。讀唔到＝逐項預設（等於
    //     §124 改動前嘅寫死值），行為同旧映像一致。
    hudConfigLoad();

    // 讀取原廠儲存的發射器 MAC (globalConfig -> wchAddress)
    // ⚠ 預設值統一引用 TeslaSerial.h 的 TITA_TX_DEFAULT_MAC（單一真相，唔准兩處寫死）
    Preferences prefs;
    String senderMac = TITA_TX_DEFAULT_MAC;
    if (prefs.begin("globalConfig", true)) {
        senderMac = prefs.getString("wchAddress", TITA_TX_DEFAULT_MAC);
        prefs.end();
    }
    Serial.println("\nPro Board Configured.\nType-C Connected.");
    Serial.printf("WCH BAUD: 115200 | SENDER MAC: %s\n\n", senderMac.c_str());

    // 4. 初始化 LVGL 8.3 (優先使用 8MB PSRAM，若失敗自動切換內部 SRAM 避免崩潰)
    Serial.println("[LVGL] Initializing LVGL 8.3 with PSRAM Draw Buffer...");
    lv_init();

#if HUD_SHADOW_DIRECT
    // §127 Exp-A：陰影面板**先行**＝佢就係 draw buffer。攞到 434 KB ⇒ 成段
    //   Tier 1–4 雙緩衝（868 KB）唔使配、flush 亦冇「渲染完再抄檔」呢個彎；
    //   攞唔到 ⇒ 照落原雙緩衝＋memcpy 合併推送路徑（印警告，唔准靜默降級）。
    s_panelShadow = (uint16_t *)heap_caps_aligned_alloc(64, (size_t)PANEL_PX * sizeof(uint16_t),
                                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    const bool s_sd_ok = (s_panelShadow != NULL);
    if (s_sd_ok) memset(s_panelShadow, 0, (size_t)PANEL_PX * sizeof(uint16_t));
    else Serial.println("[SHADOW_DIRECT] WARN: 434 KB PSRAM 攞唔到 => 退回雙緩衝＋memcpy 合併推送");
#endif

    uint32_t buf_lines = SCREEN_HEIGHT; // 466 行滿屏全畫格雙緩衝 (466x466x2 = 434KB x 2 = 868KB PSRAM，徹底消除水平分塊撕裂)
    size_t buf_bytes = SCREEN_WIDTH * buf_lines * sizeof(lv_color_t);

#if HUD_SHADOW_DIRECT
    if (!s_sd_ok) {   // §127：陰影已到手 ⇒ 跳過成段雙緩衝配置（慳 868 KB PSRAM）
#endif
#if HUD_DRAW_BUF_LINES
    // A/B 量測用：把繪圖緩衝**強制**放進內部 SRAM（行數由建置旗標給）。
    //   動機：[PERF] 實測顯示大部分時間唔係 QSPI 推屏，而係 LVGL 軟體渲染——
    //   而渲染就是「逐畫素寫進繪圖緩衝」。PSRAM 與 SPI flash 共用 SPI0，任何
    //   flash 存取（FlightLog 寫入）期間 cache 關閉，PSRAM 跟著凍結 ⇒ 渲染被拖慢。
    //   SRAM 不受 cache 影響，故呢條 A/B 能直接回答
    //   「渲染成本裡有幾多係 PSRAM／cache 造成」。
    //   失敗時不崩潰：回退到 PSRAM 滿屏配置。
    buf_lines = HUD_DRAW_BUF_LINES;
    buf_bytes = SCREEN_WIDTH * buf_lines * sizeof(lv_color_t);
    buf1 = (lv_color_t *)heap_caps_aligned_alloc(16, buf_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    buf2 = (lv_color_t *)heap_caps_aligned_alloc(16, buf_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (buf1 && buf2) {
        Serial.printf("[LVGL] A/B: draw buffer forced to internal SRAM (%u lines x %u B x2)\n",
                      (unsigned)buf_lines, (unsigned)buf_bytes);
    } else {
        Serial.println("[LVGL] A/B: internal SRAM draw buffer unavailable, falling back to PSRAM");
        if (buf1) { free(buf1); buf1 = nullptr; }
        if (buf2) { free(buf2); buf2 = nullptr; }
        buf_lines = SCREEN_HEIGHT;
        buf_bytes = SCREEN_WIDTH * buf_lines * sizeof(lv_color_t);
    }
#endif

    // Tier 1: 嘗試配置 466 行滿屏 PSRAM 雙緩衝 (64 位元組快取行對齊)
    if (!buf1) buf1 = (lv_color_t *)heap_caps_aligned_alloc(64, buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf2) buf2 = (lv_color_t *)heap_caps_aligned_alloc(64, buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (!buf1 || !buf2) {
        Serial.println("[LVGL] Warning: PSRAM alloc 466 lines failed, cleaning up and trying 233 lines...");
        if (buf1) { free(buf1); buf1 = nullptr; }
        if (buf2) { free(buf2); buf2 = nullptr; }

        // Tier 2: 降級嘗試配置 233 行 PSRAM 雙緩衝
        buf_lines = 233;
        buf_bytes = SCREEN_WIDTH * buf_lines * sizeof(lv_color_t);
        buf1 = (lv_color_t *)heap_caps_aligned_alloc(64, buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        buf2 = (lv_color_t *)heap_caps_aligned_alloc(64, buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }

    if (!buf1 || !buf2) {
        Serial.println("[LVGL] Warning: PSRAM alloc failed completely, fallback to internal SRAM!");
        if (buf1) { free(buf1); buf1 = nullptr; }
        if (buf2) { free(buf2); buf2 = nullptr; }

        // Tier 3: 嘗試配置 15 行內部 SRAM 雙緩衝 (16 位元組對齊, ~27.3 KB)
        buf_lines = 15;
        buf_bytes = SCREEN_WIDTH * buf_lines * sizeof(lv_color_t);
        buf1 = (lv_color_t *)heap_caps_aligned_alloc(16, buf_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        buf2 = (lv_color_t *)heap_caps_aligned_alloc(16, buf_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

        // Tier 4: 若雙緩衝亦不足，嘗試單緩衝
        if (!buf1 && buf2) { buf1 = buf2; buf2 = nullptr; }
        if (buf1 && !buf2) {
            Serial.println("[LVGL] Warning: SRAM double buffer failed, operating in single buffer mode!");
        }
    }

    if (!buf1) {
        Serial.println("[LVGL] CRITICAL ERROR: Failed to allocate ANY display buffer!");
        while (true) { delay(1000); }
    }

    Serial.printf("[LVGL] Draw buffer initialized: %u lines (%u bytes/buf x %d) in %s\n",
                  (unsigned)buf_lines, (unsigned)buf_bytes, buf2 ? 2 : 1,
                  esp_ptr_external_ram(buf1) ? "PSRAM" : "Internal SRAM");
#if HUD_SHADOW_DIRECT
    }   // if (!s_sd_ok) —— 雙緩衝配置段結束
#endif

#if HUD_SHADOW_DIRECT
    if (s_sd_ok) {
        // §127：陰影＝唯一 draw buffer（單緩衝）。buf_act 永遠係陰影基址；
        //   渲染經 direct_mode 寫絕對座標 ⇒ 「緩衝內容 == 面板應有內容」由 flush
        //   維持（同 §99 不變量同一條命，只係抄檔改成「直接畫喺度」）。
        lv_disp_draw_buf_init(&draw_buf, (lv_color_t *)s_panelShadow, NULL, PANEL_PX);
        Serial.printf("[LVGL] §127 SHADOW_DIRECT: shadow = single draw buffer (%u B PSRAM, aligned 64; buf1/buf2 未配置)\n",
                      (unsigned)(PANEL_PX * sizeof(uint16_t)));
    } else
#endif
    lv_disp_draw_buf_init(&draw_buf, buf1, buf2, SCREEN_WIDTH * buf_lines);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = SCREEN_WIDTH;
    disp_drv.ver_res = SCREEN_HEIGHT;
    disp_drv.flush_cb = my_disp_flush;
    disp_drv.draw_buf = &draw_buf;
#if HUD_FRAME_STAT
    // §優化#4：`monitor_cb` ＝「本幀真係提交咗」呢個事件嘅唯一權威訊號源。
    //   LVGL 只喺 `_lv_disp_refr_timer()` 有畫到嘢（inv_p≠0）先回呼（`lv_refr.c:348`），
    //   所以佢天生過濾咗「空轉輪」⇒ 百份位唔會俾 0 ms 樣本拉低（呢個先係 p50 有意義嘅前提）。
    //   ⚠ 唔准改用 `lv_timer_handler()` 嘅返回值、亦唔准用 `g_lvFrameCount` 差分嚟推分佈：
    //     前者分唔開有冇畫，後者係 flush 側計數（口徑＝推送筆數，唔係提交幀）。
    disp_drv.monitor_cb = disp_monitor_stat;
#endif
    // 「一幀一推」：冇 full_refresh 時，就算有 466x466 滿屏雙緩衝，LVGL 仍會把同一幀的
    //   多個不相交髒區**逐區渲染＋逐區推送**（`lv_refr.c:666` 迴圈 ⇒ 每區一次
    //   flush）。推完 A 區要先用 CPU 渲染 B 區先推得出 B ⇒ 中間「A 新 B 舊」
    //   同時喺面板上，實測中位 22–23 ms、最大 492 ms（撕裂嘅直接觀測量）。
    //   `full_refresh` 係 LVGL 唯一構造上唔可能拼接嘅模式：任何失效都升格為
    //   整屏髒區（`lv_refr.c:235`）⇒ 一幀一次 flush、一次推完整屏，兩塊全尺寸
    //   PSRAM 緩衝做前後緩衝交換。取捨同 A/B 實測數見上方 `HUD_FULL_REFRESH`。
    // ★ full_refresh 嘅**前提**：緩衝真係容得下一整屏。LVGL 8.3 嘅 `refr_area()`
    //   喺 full_refresh 之下把 0,0…465,465 成幅直接寫入 `buf_act`，**唔會**再按
    //   `draw_buf->buf_size` 分塊（見 `.pio/libdeps/.../lvgl/src/core/lv_refr.c:636-645`）
    //   ⇒ 緩衝細過一屏（上面 Tier 2/3/4 降級、或 `HUD_DRAW_BUF_LINES=15` 呢類 A/B
    //   環境）時，呢度唔係「變慢」而是**寫穿緩衝＝記憶體毀損**。
    //   所以以**實際幾何**為準：夠一屏＋有第二緩衝先准一幀一推；否則退回逐區推送
    //   （會拼接，但台架撕裂量測會即刻報紅 ⇒ 唔會靜默），並喺開機印一行警告。
    const bool s_full_buf_ok = (buf2 != NULL) && (buf_lines >= SCREEN_HEIGHT);

#if HUD_INV_VERIFY || HUD_MERGED_FLUSH
    // 影子面板（466x466x2 = 434 KB PSRAM）：
    //   · §99 合併推送靠佢維持「陰影 == 面板實際內容」呢個不變量（每一區都先抄入陰影，
    //     本幀全部區抄完先一筆推 bbox ⇒ 推出去嘅正好係陰影变化咗嘅外接矩形）；
    //   · 殘影驗證器靠佢做逐像素對帳。
    // ⇒ 邊個旗標要就分配，兩邊**共用同一塊**（唔准分兩次 malloc：兩塊 434 KB 係 8 MB
    //   PSRAM 入面唔細嘅數，而且兩份「面板應該係乜」必然分岔）。
#if HUD_SHADOW_DIRECT
    if (!s_panelShadow)   // §127：SHADOW_DIRECT 已喺 draw buffer 配置前搶咗呢塊 ⇒ 唔准再 malloc
#endif
    s_panelShadow = (uint16_t *)heap_caps_malloc((size_t)PANEL_PX * sizeof(uint16_t),
                                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
# if HUD_INV_VERIFY
    s_panelTruth = (uint16_t *)heap_caps_malloc((size_t)PANEL_PX * sizeof(uint16_t),
                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_panelTruth) {              // 驗證器要兩塊先玩到 ⇒ 寧願兩邊都停用，唔准半開
        free(s_panelShadow);
        s_panelShadow = nullptr;
    }
# endif
    if (!s_panelShadow) {
        Serial.println("[SHADOW] WARNING: 434 KB PSRAM 攞唔到 => 驗證器停用＋合併推送退回一幀一推全屏");
    } else {
        memset(s_panelShadow, 0, (size_t)PANEL_PX * sizeof(uint16_t));
# if HUD_INV_VERIFY
        memset(s_panelTruth, 0, (size_t)PANEL_PX * sizeof(uint16_t));
        Serial.println("[INVCHK] shadow panels allocated (2 x 434 KB PSRAM)");
# endif
    }
#endif

    // §99：合併推送嘅**硬前提**係陰影面板存在。冇陰影就退回 `full_refresh=1`
    //   （一筆全屏），都唔准退回「逐區多筆推送」——後者先係撕裂來源，
    //   亦係最容易俾人當成功嘅狀態（畫面一樣郁，只係偶爾拼一筆）。
#if HUD_MERGED_FLUSH
    const bool s_merged_ok = (s_panelShadow != NULL);
    if (!s_merged_ok) {
        Serial.println("[LVGL] WARN: HUD_MERGED_FLUSH 要求陰影面板 => 保留 full_refresh（唔係靜默降級）");
    } else {
        // 起手禮：把全黑陰影原樣推一次，令「陰影 == 面板」由第 0 幀就成立。
        //   唔做嘅話：開機 GRAM 內容唔確定，而第一幀可能只推細區 ⇒ 面板其他位置
        //   係垃圾，陰影卻以為佢哋係黑 ⇒ 之後每一幀都只修 bbox，垃圾永遠留喺度。
        gfx->draw16bitRGBBitmap(0, 0, s_panelShadow, SCREEN_WIDTH, SCREEN_HEIGHT);
        Serial.println("[LVGL] merged flush: 一幀一筆 bbox（陰影 434 KB PSRAM）");
    }
    disp_drv.full_refresh = s_merged_ok ? 0 : ((HUD_FULL_REFRESH && s_full_buf_ok) ? 1 : 0);
#else
    if (HUD_FULL_REFRESH && !s_full_buf_ok) {
        Serial.println("[LVGL] WARN: full_refresh 需要整屏雙緩衝 (466x466 x2); "
                       "實際緩衝細過一屏 => 退回逐區推送（會拼接，hw_tear_bench 會報紅）");
    }
    disp_drv.full_refresh = (HUD_FULL_REFRESH && s_full_buf_ok) ? 1 : 0;
#endif
#if HUD_MERGED_FLUSH
    // §107：partial 模式先至食 rounder（full_refresh 降級路徑每幀本来就整屏，
    //   rounder 唔會改佢嘅區 ⇒ 照註冊都無害，但唔准喺度夾私貨）。
    if (disp_drv.full_refresh == 0) {
        disp_drv.rounder_cb = disp_rounder_fullwidth;
        Serial.println("[LVGL] §107 rounder: 全部髒區鎖 X=0..465 全寬＋Y 偶數界");
    }
#endif
#if HUD_SHADOW_DIRECT
    // §127：direct_mode 只准喺「陰影到手＋partial」呢個組合成立；
    //   full_refresh 降級路徑（shadow 冇咗／flush_cb 行原本整屏 push 邏輯）一律唔准
    //   有 direct bit —— flush_cb 嘅 SD 分支同 inv_areas 反推假設 direct 語義，
    //   兩條路混埋一齊會推錯坐標。
    if (s_sd_ok && disp_drv.full_refresh == 0) {
        disp_drv.direct_mode = 1;
        Serial.println("[LVGL] §127 SHADOW_DIRECT armed: 渲染直寫陰影絕對座標；flush 免抄檔，is_last 由 inv_areas 反推 bbox 推一筆");
    }
#endif
    lv_disp_drv_register(&disp_drv);

    // 5. 初始化 1:1 UI
    Serial.println("[UI] Initializing 1:1 NaviUI components...");
    g_NaviUI.init();
    // §105：直寫模式要有「面板所見」嘅完整座標系先可接。
    // §107：mf（局部刷新＋全寬 rounder）模式都接——嗰陣「面板所見」由陰影面板
    //   承載（shadow==面板 invariant 喺 flush 維持），鏡像改指 s_panelShadow。
    //   兩邊都成立唔到（冇陰影冇全屏 buffer）⇒ 唔接，NaviUI 退回 canvas 弄污路徑。
#if HUD_MERGED_FLUSH
    s_ringMirrorShadow = (disp_drv.full_refresh == 0 && s_merged_ok);
    if (disp_drv.full_refresh || s_merged_ok) {
#else
    if (disp_drv.full_refresh) {
#endif
        naviui_attach_ring_direct(&s_ring_direct_api);
        Serial.printf("[UI] charge ring direct-push attached (mirror=%s)\n",
                      s_ringMirrorShadow ? "shadow" : "full-frame");
#if HUD_AERO_GYRO
        // §172：姿態環復用同一對 fb/push（唔另開第二條推送路）；前置條件同環直寫一模一樣
        //   ——冇「面板所見」完整座標系就唔接，環寧願不顯示。DRAM 帳＝憑證 16 B＋
        //   四張 16 格色表 128 B（弦表 2 KB 係同 BG／CF 共用嘅 HudSincos，唔算本模組新增帳）。
        static AeroGyro::Port s_ag_port = { hudRingFb, hudRingPushRect };
        AeroGyro::init();
        AeroGyro::attach(&s_ag_port);
        Serial.println("[AG] AeroGyro attached (port=ring direct, D-gear fade-in by telemetry)");
#endif
#if HUD_BLEGALAXY
        // §151：P 檔星系雷達復用同一對 fb/push（唔另開第二條推送路）；前置條件同環直寫
        //   一模一樣——冇「面板所見」完整座標系就唔接。
        static BleGalaxyRadar::Port s_bg_port = { hudRingFb, hudRingPushRect };
        BleGalaxyRadar::init();
        BleGalaxyRadar::attach(&s_bg_port);
        Serial.println("[BG] BleGalaxyRadar attached (port=ring direct, P-gear only, radio read-only)");
#endif
#if HUD_CHARGE_FIELD
        // §170：充電能量場復用同一對 fb/push（唔另開第二條推送路）；前置條件同環直寫
        //   一模一樣——冇「面板所見」完整座標系就唔接。DRAM 池 1,120 B＋兩張 LUT 64 B
        //   （弦表 2 KB 係同 BG 共用嘅 HudSincos，唔算本模組新增帳）。
        static ChargeEnergyField::Port s_cf_port = { hudRingFb, hudRingPushRect };
        ChargeEnergyField::init();
        ChargeEnergyField::attach(&s_cf_port);
        Serial.printf("[CF] ChargeEnergyField attached (port=ring direct, P+charging only, pool=%dB)\n",
                      ChargeEnergyField::poolBytes());
#endif
    }
#if HUD_DRAW_STATS
    naviui_attach_draw_stats();   // UI 建好之後掛事件，逐物件量渲染畫素
#endif
    Serial.println("[UI] NaviUI initialized.");

    // 6. 建立車況通訊佇列
    s_telemetryQueue = xQueueCreate(1, sizeof(TeslaCarStatus));

    // 7. 啟動發射器串口，並把目標 MAC 交給驅動（**不在這裡連線**）
    //
    //    ⚠ 連線完全由 taskReadSerial 負責（其本體即原廠 0x42014094，內含 CH9141
    //      AT 指令序列）；此處若做同步阻塞的 connectTransmitter()，最壞情況會令
    //      setup() 卡 12,700 ms，而 TaskDisplay 建立在其後 → 實車「HUD 先開機、
    //      發射器還沒上電」時會黑屏約 13.7 秒，與『壞掉』無法區分。
    //
    //      逆向 HUD_Ultra_Screen.elf 的實證：原廠 setup()（0x42014d60–0x4201554c）
    //      只做兩件事就返回 ——
    //        xTaskCreatePinnedToCore(0x42014094, "taskReadSerial", 3072, 0, prio 1, core0)
    //        xTaskCreatePinnedToCore(0x4201375c, "TaskDisplay",   8192, 0, prio 4, core0)
    //      然後 vTaskDelete(NULL)。setup() 全函式體**不含**任何 AT+CONN / AT+SCAN 引用。
    g_TeslaSerial.begin();
    g_TeslaSerial.setTargetMac(senderMac.c_str());

    // 8. 啟動藍牙骨幹（GATT server＋MTU 247＋廣播＋無線調試 BleDebug；骨幹住喺 HudBleServer）
    hudBleServerBegin();

    // 9. 建立雙核 FreeRTOS 任務
    //    ★ 內部堆余量喺呢度留一行取證：繪圖緩衝搬進內部 SRAM（-DHUD_DRAW_BUF_LINES）
    //      時，兩個任務可能 `created: FAIL`；只看 FAIL 無法定位「差幾多」，
    //      所以要印 free/largest。任務堆疊需求：taskReadSerial 6144 +
    //      TaskDisplay 8192（單位＝word，×4 B）。
    Serial.printf("[System] internal heap: free=%u largest=%u B\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    //    原廠對應位址（逐位元組驗證）：
    //      "taskReadSerial" 的字串載入在原廠 0x4201545d；"TaskDisplay" 在 0x42015476。
    //    ⚠ §115 調度定案（唔好為「對齊原廠」改返）：
    //      · taskReadSerial 放 **Core 1**、優先級 **5**（原廠 core0/pri1）——
    //        佇列唯一餵食點必須壓過渲染（pri4），共核先唔會俾渲染突發餓死；
    //        佢每輪只做有界嘅 drain/解析，阻塞 BLE 呼叫行 Blocked 唔食 CPU。
    //      · TaskDisplay 放 **Core 1**（原廠 core0）——Core 0 讓俾 nimble_host
    //        （pri21 钉死），BLE 掃描／連線／notify 唔再 preempt 62.5Hz 幀距。
    TaskHandle_t h_rx = nullptr, h_disp = nullptr;
    BaseType_t r1 = xTaskCreatePinnedToCore(
        taskReadSerial,
        "taskReadSerial",
        6144, // 充裕堆疊：高頻封包解析與 NimBLE 呼叫
        NULL,
        5,    // §115：1→5，壓過 TaskDisplay（4）⇒ 餵食點唔會俾渲染突發餓死
        &h_rx,
        1 // Core 1
    );
    Serial.printf("[System] taskReadSerial created: %s\n", (r1 == pdPASS) ? "OK" : "FAIL");

    BaseType_t r2 = xTaskCreatePinnedToCore(
        TaskDisplay,
        "TaskDisplay",
        8192,
        NULL,
        4,
        &h_disp,
        1 // §115：Core 0→1，Core 0 專留 NimBLE 棧
    );
    Serial.printf("[System] TaskDisplay created: %s\n", (r2 == pdPASS) ? "OK" : "FAIL");
    // §98 開機即印「任務地圖」：卡屏取證嘅對照基準，唔使等到 [FREEZE] 先知邊個搶邊個。
    //   nimble_host 由 NimBLE 建檔（source-cited，見 hudBleHostInfo 上面嗰段）。
    //   ⚠ §115 修正：呢度嘅 display/rx 一定要由**真任務 handle** 攞
    //     （uxTaskPriorityGet＋vTaskGetInfo.xCoreID）。舊版用 hudBleHostInfo 的
    //     `self`＝呼叫者＝setup() 嘅 loopTask（core1/pri1），印出嚟好似調度冇生效。
    //     [FREEZE] 嗰邊嘅 self 先至真係 TaskDisplay 本人（佢喺渲染任務內呼叫）。
    //   §115 定案口徑：display=core1/pri4、rx=core1/pri5、nimble_host=core0/pri21 ⇒
    //   BLE 棧同渲染唔再同核；core1 內部由 rx(5) > display(4) 保證餵食點優先。
    //   呢條亦係 lean 映像嘅判詞：`led_link=0 debug_ui=0` 之下 [FREEZE] 若消失，
    //   就證明了用家嘅假設（除錯面太多）；若仍然出現，嫌疑人就係渲染本身。
    {
        uint8_t nh_prio = 0, self_prio = 0;
        int8_t  nh_core = -2, self_core = -2;
        hudBleHostInfo(&nh_prio, &nh_core, &self_prio, &self_core);  // 只用 nh_* 兩欄
        int8_t disp_core = -2; unsigned disp_pri = 0;
        int8_t rx_core = -2;   unsigned rx_pri = 0;
        // ⚠ 呢個 Arduino framework 嘅 prebuilt libfreertos.a 冇 export
        //   vTaskGetInfo／uxTaskGetSystemState，亦冇開 CONFIG_FREERTOS_VTASKLIST_
        //   INCLUDE_COREID（TaskStatus_t 冇 xCoreID）⇒ core 無法由 handle 讀返。
        //   兩-task 都係 xTaskCreatePinnedToCore(...,1) 創建（钉核任務 scheduler
        //   唔會遷移）⇒ core 用創建常量；priority 由真 handle uxTaskPriorityGet
        //   即讀（保留 §115「一定要真任務 handle」嘅修正本意）。
        (void)disp_core; (void)rx_core;
        disp_core = 1; rx_core = 1;
        if (h_disp) disp_pri = (unsigned)uxTaskPriorityGet(h_disp);
        if (h_rx)   rx_pri   = (unsigned)uxTaskPriorityGet(h_rx);
#ifdef ENABLE_LED_LINK
        const int led_link = 1;
#else
        const int led_link = 0;
#endif
        Serial.printf("[BOOT] task map: display core%d pri%u | rx core%d pri%u | "
                      "nimble_host core%d pri%u | debug_ui=%d led_link=%d\n",
                      (int)disp_core, disp_pri, (int)rx_core, rx_pri,
                      (int)nh_core, (unsigned)nh_prio,
                      HUD_DEBUG_UI, led_link);
        flightLogPrintf("[BOOT] task map: display core%d pri%u | rx core%d pri%u | "
                        "nimble_host core%d pri%u | debug_ui=%d led_link=%d",
                        (int)disp_core, disp_pri, (int)rx_core, rx_pri,
                        (int)nh_core, (unsigned)nh_prio,
                        HUD_DEBUG_UI, led_link);
    }

    Serial.println("[System] System Ready! CH9141 car-link + BLE debug active.");
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(100));
}
