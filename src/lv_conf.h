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
 *   舊代價（160 KB 時代嘅實數）：`.bss.work_mem_int` = 196,608 B（LV_MEM_SIZE 曾
 *     設 192 KB），佔 DRAM 用量 227,178 B 嘅約 86% ⇒ 系統堆只剩 ~36 KB，
 *     §124 嘅 WiFi 熱點／OTA 成日係「差啲攞唔到内存」咁跑。
 *   §優化#5 之後：LV_MEM_SIZE = **48 KB**（.bss 49,152 B），依 16.6 KB 實測峰值
 *     有 ~2.9× 餘裕，內部分配面一次換返 ~112 KB。推导同退回方法見下面 #else 段。
 *
 * 定義 LVGL_MEM_IN_PSRAM（開啟）
 * ------------------------------
 *   改用自訂配置器（src/lv_mem_psram.cpp），優先從 8 MB PSRAM 取得記憶體，
 *   失敗時回退內部 SRAM。开启時 LV_MEM_SIZE 唔進 .bss（內部 SRAM 佔用降到 0）。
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
    // ============================================================================
    // §優化#5（提議 #5）：160 KB → **48 KB**，換返 ~112 KB 內部 DRAM
    // ----------------------------------------------------------------------------
    // 點解 48 KB 夠：LVGL 內建堆係 `static LV_ATTRIBUTE_LARGE_RAM_ARRAY MEM_UNIT
    //   work_mem_int[LV_MEM_SIZE/sizeof(MEM_UNIT)]`（`lv_mem.c:95`）⇒ 呢度每減 1 KB
    //   就係 `.dram0.bss` 實實在在減 1 KB，唔係「暫時借嚟」嘅數字。
    //   枱架實測峰值（本檔 §107 段登記嘅 `[MEM]` 行）：`max_used≈16.6 KB / 160 KB`
    //   ＝整段 UI（60+ 靜態物件＋label 文案＋canvas/qrcode 索引緩衝）嘅歷史最高水位。
    //   48 KB ⇒ 對該峰值約 **2.9× 餘裕**。
    //   ⚠ 呢個餘裕唔係淨數：§優化#8 嘅 `lv_anim_t`（每支一次 `lv_mem_alloc`）同
    //     `transform_zoom` 嗰塊「物件面積」temp layer（48×44×2 B ≈ 4.2 KB／拍，
    //     `lv_obj_style.c:882`→`lv_refr.c:1020`）都係喺同一個堆入面配置 ⇒ 計入峰值先至
    //     係公平口徑；而 §107b 禁咗 ERR_DIFF（佢先係動態 error buffer 嘅大戶）。
    //   ⚠ 舊註嘅「NimBLE client 食 ~5 KB DRAM」講嘅係**系統堆**，唔係 LVGL 靜態堆：
    //     LVGL 呢度縮細係直接還俾系統堆，所以 #5 同時把 §124（WiFi 熱點／OTA）同
    //     BLE 嘅內部 RAM 天花板抬高，唔係搶返嚟。
    // 邊界條件：`lv_mem_monitor()` 每 2 秒印 `used/max_used/frag/big` 同 `!!` 告警
    //   （src/main.cpp 嘅 `[MEM]`／`[MEM!]` 行）；閾值一響即代表 48 KB 唔夠，
    //   退回 160 KB 只係改返呢一行。分配失敗本身唔再係靜默：見下面 LV_ASSERT_HANDLER。
    #define LV_MEM_SIZE (48U * 1024U)
#endif

// ============================================================================
// §優化#5 配套：LVGL 分配失敗必須**響**，唔准靜默
// ----------------------------------------------------------------------------
// 事實（讀 `.pio/.../lvgl/src/lv_conf_internal.h:700-746` 同 `misc/lv_assert.h:38-73`）：
//   · `LV_USE_ASSERT_MALLOC` 出廠預設 **1** ⇒ `LV_ASSERT_MALLOC(p)` 展開成
//     `LV_ASSERT_MSG(p != NULL, "Out of memory")`；
//   · 但本檔冇開 `LV_USE_LOG`（預設 0）⇒ 嗰句 `LV_LOG_ERROR` 係**空語句**；
//   · 而 `LV_ASSERT_HANDLER` 預設 = **`while(1);`**。
//   ⇒ 舊配置下「LVGL 攞唔到記憶體」嘅全部外在表現係：TaskDisplay 永久凍喺度、
//     屏幕停在上一幀、串口半句都冇（`[MEM]` 行都唔會再印，因為佢喺同一個任務）。
//     160 KB 嗰時呢條路基本走唔到，48 KB 之後佢變成一條**真誠嘅風險** ⇒ 一定要改。
// 而家：`esp_system_abort(details)`（`esp_system.h:132`，`noreturn`）＝先把 details
//   打到 UART（EARLY log，唔經 LVGL 亦唔經 PSRAM 堆）再行 IDF 嘅 abort ⇒ panic／
//   重啟，重啟計數同 `Guru meditation` 喺台架 `LOG_CRASH_RE` 直接標紅。
//   口徑：寧可「響＋返還一塊已知狀態嘅板」，唔要「無聲凍死喺車道上」。
//   ⚠ details 只准用字串常數（同 `__FILE__` 呢類編譯期嘢）：呢度係 C 檔，唔准喺
//     OOM 嗰刻再叫 `snprintf`／`Serial.printf`（LVGL TU 冇拉 Arduino 嘅 Serial，
//     而且嗰一刻正正係「配唔到堆」，任何要配堆／要拉符號嘅寫法都係二次故障）。
//   ⚠ 宏展開係 `do { ...; LV_ASSERT_HANDLER } while(0)`（`lv_assert.h:38-51`）——
//     **結尾嘅分號要自己帶**（出廠預設 `while(1);` 都係自帶分號）；冇咗佢就係
//     `error: expected ';' before '}' token`，報錯位置喺 LVGL 檔唔喺本檔。
#define LV_USE_ASSERT_MALLOC 1
#define LV_ASSERT_HANDLER_INCLUDE <esp_system.h>
#define LV_ASSERT_HANDLER esp_system_abort("LV_MEM exhausted (see [MEM]/[MEM!] log, src/lv_conf.h 優化#5)");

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

/* 刷新節拍源定案（2026-10-14 渲染優化 Batch 1／提議 #3）：16 → **5 ms**。
 * ⚠ 呢條唔係「想 200 FPS」，係為咗**消除兩個 16 ms 週期嘅 aliasing**：
 *   舊值 16 同 `main.cpp` 嘅 `HUD_TICK_DRIVE_MS 16u`（`vTaskDelayUntil` 週期）
 *   完全同頻 ⇒ LVGL 嘅 refr 定時器 deadline 每次剛好壓喺 TaskDisplay 喚醒邊界，
 *   誰先跑取決於 `esp_timer_get_time()` 嘅相位。實測後果係「間歇遲一幀」
 *   （`[FRAMESTAT] period=` 會出现 ~32 ms 檔位），唔係渲染慢，係**節拍撞齒**。
 *   改做 5 ms 之後：任何失效都會喺**下一次** `lv_timer_handler()` 被畫出
 *   （LVGL 8.3  refr 定時器係 self-pause／invalidate 時 resume，`lv_refr.c:301/239`
 *   ⇒ 5 ms 只係「唔使再等到下個 16 ms 格」，並唔會令一次 handler 內畫多啲幀：
 *   `lv_timer_handler()` 每支定時器每次最多跑一遍）。
 *   ⇒ 真正嘅幀率上限仍然由 TaskDisplay 嘅 tick（16/33/50/400 ms 分檔）決定，
 *     亦即「唯一節拍源 = FreeRTOS 任務延時」，呢個先係可重現量測嘅前提。
 * 成本：冇（唔會多畫一幀；`refr_timer->period` 只影響 `fps_limit` 上限欄位）。
 * 回退：改返 16 即原行為，一行搞定。 */
#define LV_DISP_DEF_REFR_PERIOD 5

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
