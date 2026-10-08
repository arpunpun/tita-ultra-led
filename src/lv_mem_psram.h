// ==============================================================================
// LVGL 自訂記憶體配置器 — 介面
// ==============================================================================
//
// 本標頭由 LVGL 透過 lv_conf.h 的 LV_MEM_CUSTOM_INCLUDE 引入，
// 因此**必須是 C 相容的**（lv_mem.c 是 C 檔案）。
//
// 未定義 LVGL_MEM_IN_PSRAM 時，本標頭不宣告任何東西 —— 因為在該情況下
// lv_conf.h 也不會把 LV_MEM_CUSTOM_INCLUDE 指向這裡。
// ==============================================================================

#pragma once

#ifdef LVGL_MEM_IN_PSRAM

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 配置 LVGL 記憶體：優先 PSRAM，失敗時回退內部 SRAM。
 * @return 配置到的記憶體；兩者皆失敗時回傳 NULL
 */
void * lv_mem_psram_alloc(size_t size);

/**
 * 釋放記憶體。ptr 為 NULL 時安全地不做任何事。
 */
void lv_mem_psram_free(void * ptr);

/**
 * 調整已配置區塊的大小。ptr 為 NULL 時等同 alloc；
 * size 為 0 時等同 free 並回傳 NULL。
 * @return 調整後的記憶體；失敗時回傳 NULL（原區塊保持有效）
 */
void * lv_mem_psram_realloc(void * ptr, size_t size);

/**
 * 印出 PSRAM 與內部 SRAM 的使用量，供實機量測使用。
 * @param tag 訊息標籤，可為 NULL
 */
void lv_mem_psram_report(const char * tag);

#ifdef __cplusplus
}
#endif

#endif  // LVGL_MEM_IN_PSRAM
