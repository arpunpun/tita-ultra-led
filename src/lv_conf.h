#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 16
#define LV_COLOR_16_SWAP 0

// §63②（2026-09-25）：tile 速度數字黑底遮擋修正——全庫唯一 lv_img（s_speed_img）
//   改用 LV_IMG_CF_TRUE_COLOR_CHROMA_KEYED，key 色由預設純綠**改為純黑**，
//   strip 的 0x0000 背景像素渲染時變透明 ⇒ 不再蓋住轉向弧/底色漸層，
//   數字墨跡（LUT 最低阶 nib=1 亦為非零色）全數保留。
//   ⚠ 代價：img 混合由 memcpy 直通改為逐像素 key 檢查＋alpha mask 混合（8.3 sw 路徑）。
#define LV_COLOR_CHROMA_KEY lv_color_make(0x00, 0x00, 0x00)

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
    // 192 KB → 160 KB（2026-09-22）：C2（ANCS Client）啟用後 NimBLE client 吃掉
    // ~5 KB DRAM，隔離守衛剩餘堆積跌破 32 KB 門檻。本 UI 靜態物件僅 60+ 個，
    // 160 KB 仍是數倍餘裕，且不调 FPS（有別於 C1 走 PSRAM 的 −22.7% 代價）。
    #define LV_MEM_SIZE (160U * 1024U)
#endif

/* §55 自定義大字體 (Montserrat Bold，取代原 Arial Bold 168/108)——§59b 起 NaviUI 已不再引用，暫留作回退
 * 產生方式：tools/gen_font_montbd.sh（lv_font_conv + assets/fonts/Montserrat-Bold.ttf）*/
#define LV_FONT_MONTBD_168 1
#define LV_FONT_MONTBD_108 1

/* §59b（2026-09-25 使用者指令：大數字去粗體＋車速再放大）
 * Regular Montserrat：176 速度數字；168 電量/充電/R距；108 HOLD
 * 產生方式：tools/gen_font_mont.sh（lv_font_conv + assets/fonts/Montserrat-Regular.ttf）*/
/* §59c（2026-09-25 使用者指令「速度顯示再加30%」）：速度數字 176→229；176 暫留作回退 */
#define LV_FONT_MONT_300 1  // §61b：343→300；§70 起 NaviUI 改用 uni_297，本檔暫留作回退
#define LV_FONT_MONT_343 1  // §61 尺寸，使用者認為太大；暫留 src/ 作回退，NaviUI 已唔再引用
#define LV_FONT_MONT_229 1
#define LV_FONT_MONT_176 1
#define LV_FONT_MONT_168 1
#define LV_FONT_MONT_108 1

/* §70（2026-09-26 使用者指令「UniversalSans 車速改為使用這個字體，要等寬」）
 * Universal Sans Display：297 車速主字／P 檔電量；226 縮級（AP 膠囊或 MPH 同帶）；
 * 166 三位數車速／充電電量／R 檔測距；105 HOLD。
 * ① size 唔係同 nominal 對齊，而係「墨跡等高」對應 Montserrat 300/229/168/108
 *    （同 nominal 下 Universal Sans 高約 2%，line box 220 > P 檔 214px 數字帶會溢出）。
 * ② 數字 0-9 喺產生階段烘焙等寬（tabular，adv 173/132/97/61 px），字形切換唔再橫移。
 * ③ 呢套字型**冇「%」字符** ⇒ 電量百分比繼續用 lv_font_montserrat_48。
 * ④ ⚠ 授權風險：Universal-Sans-Display-276-Trial.ttf 係 Trial，EULA 3.1(d) 只准
 *    非商業試用，禁止嵌入／再發佈／商業使用 ⇒ 公開發佈版本前必須購買桌面正版授權。
 * 產生方式：python3 tools/gen_font_universal.py --verify（預設 --sizes 297,226,166,105；
 *          純 PIL 點陣，本機無 node/lv_font_conv）。位圖必須係 LVGL 8 語意嘅**連續 bit 流**
 *          （行內唔補 pad，見 §70 ①-bis），改完腳本一定要帶 --verify 重跑。*/
#define LV_FONT_UNI_297 1
#define LV_FONT_UNI_226 1
#define LV_FONT_UNI_166 1
#define LV_FONT_UNI_105 1

/* §61：mont_343 的 lv_font_conv 產物帶 `#if LV_FONT_FMT_TXT_LARGE == 0 → #error`
 * （343px 位圖陣 / advance 編碼超出 normal fmt_txt 上限）。開啟後 LVGL 執行期
 * 以 large 解碼路徑讀所有 fmt_txt 字體（向後兼容，成本僅為略大的欄位寬度）。*/
#define LV_FONT_FMT_TXT_LARGE 1

/* 啟用常用的超大字體與標題字體
 * §71(b)：14 與 20 全專案零引用，但 LVGL 將 LV_FONT_MONTSERRAT_<n> 的 .c 整份編譯進
 *   .rodata ⇒ 呢兩支係**真係佔 flash** 嘅幽靈字體（各 ≈15 KB）。關閉後把主題預設字由
 *   14 改指 12；我哋所有 label 都顯式 set 過字體，所以實際畫面唔會有可見差異。
 * §71(d)：36 跟高德導航退場 —— 全專案唯一消費者係導航距離字（montserrat_36），
 *   NaviArrow/NaviUI 導航段刪除後引用數歸零 ⇒ 關閉（再省 ≈30 KB .rodata）。
 *   現行引用：12/16/18/22/24/28/48。 */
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
/* §82d 註：曾嘗試開 72 級俾充電時鐘——LVGL 8.3.11 內置 Montserrat 上限 48，
 *   無 72 嘅 .c 檔 ⇒ 編譯唔到；時鐘改用內置 uni_105＋兩粒方點冒號。呢度唔好再加。 */
#define LV_FONT_DEFAULT &lv_font_montserrat_12

/* 動畫與自定義繪圖支援 */
#define LV_USE_ANIMATION 1
#define LV_USE_SHADOW 1
#define LV_USE_ARC 1
#define LV_USE_LINE 1

/* ==============================================================================
 * LVGL 系統時鐘與刷新頻率 (修復實機畫面凍結、fps=0.0 之根本原因)
 * ============================================================================== */
#define LV_TICK_CUSTOM 1
#if LV_TICK_CUSTOM
    #define LV_TICK_CUSTOM_INCLUDE "esp_timer.h"
    #define LV_TICK_CUSTOM_SYS_TIME_EXPR ((uint32_t)(esp_timer_get_time() / 1000ULL))
#endif

/* 預設螢幕刷新週期 (16 ms ≈ 60 FPS) */
#define LV_DISP_DEF_REFR_PERIOD 16

/* ==============================================================================
 * LVGL 浮點數輸出支援 (修復 lv_label_set_text_fmt "%.1f" 顯示為 "f" 的缺陷)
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
