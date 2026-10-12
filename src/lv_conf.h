#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 16
#define LV_COLOR_16_SWAP 0

// 速度數字用 LV_IMG_CF_TRUE_COLOR_CHROMA_KEYED（見 NaviUI.cpp 嘅 s_speed_img_dsc）：
//   key 色設為純黑 ⇒ strip 的 0x0000 背景像素渲染時變透明，
//   唔會蓋住轉向弧/底色漸層，數字墨跡全數保留。
//   ⚠ 代價：img 混合由 memcpy 直通改為逐像素 key 檢查＋alpha mask 混合（8.3 sw 路徑）。
#define LV_COLOR_CHROMA_KEY lv_color_make(0x00, 0x00, 0x00)

/* §107 空間維度：LVGL 原生漸變（bg_grad_*）的抖動。
 * RGB565 得 32/64/32 級，長距離漸變（功率帶 s_pedal_layer、AEB「35」全屏紅底）
 * 必然出現可見色帶（一格一格、每 ~15 行跳一級 R）。
 * ⚠ §107b 實證修正：呢兩條 define 只係**編譯期**把 dither 碼鏈入映像；LVGL 8.3 喺
 *   畫嘅時候讀**逐物件 style 屬性** bg_dither_mode（預設 LV_DITHER_NONE，
 *   lv_obj_draw.c:74 → lv_draw_sw_rect.c:177）⇒ 冇調 lv_obj_set_style_bg_dither_mode()
 *   嘅物件照樣冇抖動（「35」橫紋嘅真正成因）。現行套用：s_aeb_layer／s_pedal_layer／
 *   s_ap_warning_box／溫度膠囊（§119 補）全部顯式設 LV_DITHER_ORDERED——
 *   ⚠ §108 禁令：唔准再用 ERR_DIFF（佢會動態分配 error buffer，堆水緊時**靜默
 *   fallback 到 NONE**，帶狀返嚟都冇 warning），ORDERED 用固定 Bayer 矩陣、零分配。
 * 機制：dither 開啟後 LVGL 由「每行一個純色」改成**逐行重填整行 map**（466 寬、
 *   按 (x,y) 索引）⇒ 行內都有細噪點，唔再整行同一 565 值。
 * 成本（台架 [MEM] 實測 LV_MEM 用 16%，max_used≈16.6KB／160KB）：
 *   ERR_DIFF 每條漸變多一塊 error_acc（w×lv_scolor24_t≈2.8KB）＋高精度 hmap（≈1.9KB），
 *   CPU 約有序 3–4 倍／行；AEB 係罕有緊急幀、功率帶 60ms 節流，可接受。 */
#define LV_DITHER_GRADIENT 1
#define LV_DITHER_ERROR_DIFFUSION 1

/* ==============================================================================
 * LVGL 內部堆積配置（可切換，預設關閉）
 * ==============================================================================
 *
 * 未定義 LVGL_MEM_IN_PSRAM（預設）
 * --------------------------------
 *   使用 LVGL 內建的靜態堆積，位於內部 SRAM 的 .bss，大小 LV_MEM_SIZE。
 *   代價：192 KB 內部 SRAM 被靜態佔用。實測 `.bss.work_mem_int` = 196,608 B，
 *   佔 DRAM 用量（227,178 B）的約 86%。
 *
 * 定義 LVGL_MEM_IN_PSRAM（開啟）
 * ------------------------------
 *   改用自訂配置器（src/lv_mem_psram.cpp），優先從 8 MB PSRAM 取得記憶體，
 *   失敗時回退內部 SRAM。內部 SRAM 佔用可再降低約 160 KB。
 *   代價：LVGL 每次配置都走 PSRAM，而 PSRAM 存取延遲高於內部 SRAM，
 *   可能影響 60 FPS 目標。
 *
 * 為何預設關閉
 * ------------
 *   這是效能與記憶體的取捨，必須由實機量測決定，不應在無硬體的情況下代為決定。
 *   啟用方式：platformio.ini 的 build_flags 取消註解 -DLVGL_MEM_IN_PSRAM=1
 *
 * 量測方式
 * --------
 *   開啟後呼叫 lv_mem_psram_report("...") 可印出 PSRAM／內部 SRAM 的使用量；
 *   並以 Serial 觀察 TaskDisplay 的實際更新率（目標 60 FPS）。
 * ============================================================================== */
#if defined(LVGL_MEM_IN_PSRAM)
    #define LV_MEM_CUSTOM 1
    #define LV_MEM_CUSTOM_INCLUDE "lv_mem_psram.h"
    #define LV_MEM_CUSTOM_ALLOC   lv_mem_psram_alloc
    #define LV_MEM_CUSTOM_FREE    lv_mem_psram_free
    #define LV_MEM_CUSTOM_REALLOC lv_mem_psram_realloc
#else
    #define LV_MEM_CUSTOM 0
    // 160 KB：C2（ANCS Client）啟用後 NimBLE client 吃掉 ~5 KB DRAM，
    // 隔離守衛要留返剩餘堆積 ≥32 KB 門檻。本 UI 靜態物件僅 60+ 個，
    // 160 KB 仍是數倍餘裕，且唔調 FPS（有別於 C1 走 PSRAM 的 −22.7% 代價）。
    #define LV_MEM_SIZE (160U * 1024U)
#endif

/* 自定義大字體 (Montserrat Bold)
 * 產生方式：tools/gen_font_montbd.sh（lv_font_conv + assets/fonts/Montserrat-Bold.ttf）
 * ⚠ 現行 src/ 冇 lv_font_montbd_*.c、亦冇任何引用 ⇒ 呢兩條 define 目前唔影響映像。*/
#define LV_FONT_MONTBD_168 1
#define LV_FONT_MONTBD_108 1

/* Regular Montserrat（大數字用）
 * 產生方式：tools/gen_font_mont.sh（lv_font_conv + assets/fonts/Montserrat-Regular.ttf）
 * ⚠ 現行 src/ 冇 lv_font_mont_*.c，NaviUI 大數字一律用下方 Universal Sans
 *    ⇒ 呢幾條 define 目前唔影響映像；字級名保留俾需要時重新產檔。*/
#define LV_FONT_MONT_300 1
#define LV_FONT_MONT_343 1
#define LV_FONT_MONT_229 1
#define LV_FONT_MONT_176 1
#define LV_FONT_MONT_168 1
#define LV_FONT_MONT_108 1

/* Universal Sans Display（NaviUI 大數字）：
 * 297 車速主級／P 檔電量；270 車速現行主級；226 縮級；166 三位數車速／充電電量／R 檔測距；
 * 105 HOLD 與充電數值；80 充電版面時鐘（後兩支由各自 .c 的 #ifndef 預設啟用）。
 * ① size 唔係同 nominal 對齊，而係「墨跡等高」對應 Montserrat 300/229/168/108
 *    （同 nominal 下 Universal Sans 高約 2%，line box 220 > P 檔 214px 數字帶會溢出）。
 * ② 數字 0-9 喺產生階段烘焙等寬（tabular，adv 173/132/97/61 px），字形切換唔再橫移。
 * ③ 呢套字型**冇「%」字符** ⇒ 電量百分比繼續用 lv_font_montserrat_48。
 * ④ ⚠ 授權風險：Universal-Sans-Display-276-Trial.ttf 係 Trial，EULA 3.1(d) 只准
 *    非商業試用，禁止嵌入／再發佈／商業使用 ⇒ 公開發佈版本前必須購買桌面正版授權。
 * 產生方式：python3 tools/gen_font_universal.py --verify（預設 --sizes 297,226,166,105；
 *          純 PIL 點陣，本機無 node/lv_font_conv）。位圖必須係 LVGL 8 語意嘅**連續 bit 流**
 *          （行內唔補 pad），改完腳本一定要帶 --verify 重跑。*/
#define LV_FONT_UNI_297 1
#define LV_FONT_UNI_226 1
#define LV_FONT_UNI_166 1
#define LV_FONT_UNI_105 1

/* 大型 fmt_txt 解碼路徑：超大字級（位圖陣／advance 編碼超出 normal fmt_txt 上限）
 * 需要佢。開啟後 LVGL 執行期以 large 解碼路徑讀所有 fmt_txt 字體
 * （向後兼容，成本僅為略大的欄位寬度）。*/
#define LV_FONT_FMT_TXT_LARGE 1

/* 啟用常用的超大字體與標題字體
 * ⚠ LVGL 將 LV_FONT_MONTSERRAT_<n> 的 .c 整份編譯進 .rodata ⇒ 冇引用嘅級數
 *   係**真係佔 flash** 嘅幽靈字體（14／20 各 ≈15 KB）。關閉 14 後主題預設字
 *   改指 12（見下方 LV_FONT_DEFAULT）；我哋所有 label 都顯式 set 過字體，
 *   所以實際畫面唔會有可見差異。
 * ⚠ 36 全專案零引用 ⇒ 關閉（再省 ≈30 KB .rodata）。
 * 現行引用：12/16/18/22/24/28/48。 */
#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 0
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_18 1
#define LV_FONT_MONTSERRAT_20 0
#define LV_FONT_MONTSERRAT_22 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_MONTSERRAT_36 0
#define LV_FONT_MONTSERRAT_48 1
/* ⚠ 內置 Montserrat 上限係 48（本倉 LVGL 冇 72 級嘅 .c）⇒ 呢度唔好再加更大嘅級數；
 *   充電時鐘用 uni_80＋兩粒方點冒號。 */
#define LV_FONT_DEFAULT &lv_font_montserrat_12

/* 動畫與自定義繪圖支援 */
#define LV_USE_ANIMATION 1
#define LV_USE_SHADOW 1
#define LV_USE_ARC 1
#define LV_USE_LINE 1
// 充電漸變環改用 canvas 直寫像素（12 段弧逐 tick 全 bbox raster 會卡屏）
#define LV_USE_CANVAS 1
/* §124 config mode 圓屏 WiFi 二維碼：lv_qrcode（內建 qrcodegen，Version 中纠错）。
 *   畫布 buffer 用 LV_IMG_CF_INDEXED_1BIT ＝ size²/8 ⇒ 200² 只要 5 KB，而且
 *   LV_MEM_CUSTOM 指向 PSRAM（lv_mem_psram.h）⇒ 唔食內部 SRAM。
 *   ⚠ 佢嘅 constructor 讀**檔內 global** `size_param`（create 時赋值）⇒ 尺寸一定
 *     喺 lv_qrcode_create() 參數度改，唔好指望之後 set_size。 */
#define LV_USE_QRCODE 1

/* ==============================================================================
 * LVGL 系統時鐘與刷新頻率（時鐘必须走 esp_timer，唔可以依赖 lv_tick_inc）
 * ============================================================================== */
#define LV_TICK_CUSTOM 1
#if LV_TICK_CUSTOM
    #define LV_TICK_CUSTOM_INCLUDE "esp_timer.h"
    #define LV_TICK_CUSTOM_SYS_TIME_EXPR ((uint32_t)(esp_timer_get_time() / 1000ULL))
#endif

/* 預設螢幕刷新週期 (16 ms ≈ 60 FPS) */
#define LV_DISP_DEF_REFR_PERIOD 16

/* ==============================================================================
 * LVGL 字串格式化：改用 stdio 的 snprintf（LV_SPRINTF_CUSTOM）
 * —— LVGL 內建 lv_snprintf 唔支援浮點，%f 會印成 "f"；行內 %.1f 需要 stdio 路徑。
 * ============================================================================== */
#define LV_SPRINTF_CUSTOM 1
#if LV_SPRINTF_CUSTOM
    #define LV_SPRINTF_INCLUDE <stdio.h>
    #define lv_snprintf  snprintf
    #define lv_vsnprintf vsnprintf
#else
    #define LV_SPRINTF_USE_FLOAT 1
#endif

#endif
