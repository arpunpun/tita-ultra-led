// LVGL 自訂記憶體配置器 — 介面（由 lv_conf.h 嘅 LV_MEM_CUSTOM_INCLUDE 引入 ⇒ 必須 C 相容，lv_mem.c 係 C 檔）。
// 未定義 LVGL_MEM_IN_PSRAM 時唔宣告任何嘢（嗰時 lv_conf.h 亦唔會把 INCLUDE 指向本檔）。

#pragma once

#ifdef LVGL_MEM_IN_PSRAM

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 配置 LVGL 記憶體：優先 PSRAM，失敗回退內部 SRAM；兩者皆失敗時回傳 NULL。 */
void * lv_mem_psram_alloc(size_t size);

/** 釋放記憶體；ptr 為 NULL 時安全地不做任何事。 */
void lv_mem_psram_free(void * ptr);

/** 調整區塊大小：ptr==NULL 等同 alloc、size==0 等同 free 並回傳 NULL；失敗回傳 NULL（原區塊保持有效）。 */
void * lv_mem_psram_realloc(void * ptr, size_t size);

/** 印出 PSRAM 與內部 SRAM 使用量，供實機量測；tag 為訊息標籤可 NULL。 */
void lv_mem_psram_report(const char * tag);

#ifdef __cplusplus
}
#endif

#endif  // LVGL_MEM_IN_PSRAM
