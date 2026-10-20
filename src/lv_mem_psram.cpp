// ==============================================================================
// LVGL 自訂記憶體配置器 — PSRAM 優先、內部 SRAM 回退
// 啟用條件：建置旗標 LVGL_MEM_IN_PSRAM（見 src/lv_conf.h＋platformio.ini）。未啟用時本檔編譯
//   為空物件 ⇒「預設關閉時建置產物與基線完全一致」（刻意設計）。
// 為什麼存在：LVGL 預設用內建靜態堆積（LV_MEM_CUSTOM 0），佢喺內部 SRAM 嘅 .bss（~192 KB，DRAM 嘅大頭）。
//   ESP32-S3R8 有 8 MB PSRAM ⇒ 搬過去可釋放內部 SRAM；代價係 PSRAM 存取延遲較高，故預設關閉、需實機量測先決定。
// 回退策略：任何配置先試 PSRAM，失敗（耗盡／冇 PSRAM）先用內部 SRAM ⇒ 即使 PSRAM 唔可用 LVGL 照運作（近似預設行為），**唔會崩潰**。
// ==============================================================================

#include "lv_mem_psram.h"

#ifdef LVGL_MEM_IN_PSRAM

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <string.h>
#include "FlightLog.h"

// FlightLog：Serial 輸出同時鏡射到 flash。必須在所有 #include 之後（見 FlightLog.h）
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

/// 先試 PSRAM，再退回內部 SRAM。
static void * psram_first_malloc(size_t size)
{
    void * p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p != NULL) {
        return p;
    }
    return heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// 對外介面（供 LVGL 嘅 LV_MEM_CUSTOM_ALLOC / FREE / REALLOC 使用）

extern "C" void * lv_mem_psram_alloc(size_t size)
{
    return psram_first_malloc(size);
}

extern "C" void lv_mem_psram_free(void * ptr)
{
    if (ptr != NULL) {
        heap_caps_free(ptr);
    }
}

extern "C" void * lv_mem_psram_realloc(void * ptr, size_t size)
{
    if (ptr == NULL) {
        return psram_first_malloc(size);
    }
    if (size == 0) {
        heap_caps_free(ptr);
        return NULL;
    }

    // 路徑一：就地調整——MALLOC_CAP_8BIT 同時符合內部 SRAM＋PSRAM ⇒ 喺原 heap 內處理（heap 必要時自行搬移）。
    void * p = heap_caps_realloc(ptr, size, MALLOC_CAP_8BIT);
    if (p != NULL) {
        return p;
    }

    // 路徑二：就地失敗（PSRAM 已滿）→ 重新配置＋搬移，維持「PSRAM 優先」唔退化成只喺原處成長。
    size_t old_size = heap_caps_get_allocated_size(ptr);
    p = psram_first_malloc(size);
    if (p == NULL) {
        return NULL;   // 兩個記憶體都配置不到，交還 NULL 讓 LVGL 處理
    }
    memcpy(p, ptr, (old_size < size) ? old_size : size);
    heap_caps_free(ptr);
    return p;
}

extern "C" void lv_mem_psram_report(const char * tag)
{
    size_t psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    size_t psram_free  = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    size_t int_total   = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
    size_t int_free    = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t largest     = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);

    Serial.printf("[LVGL-MEM] %s\n", (tag != NULL) ? tag : "");
    Serial.printf("[LVGL-MEM]   PSRAM   : 已用 %7u B / 共 %8u B (可用 %8u B, 最大連續 %7u B)\n",
                  (unsigned)(psram_total - psram_free), (unsigned)psram_total,
                  (unsigned)psram_free, (unsigned)largest);
    Serial.printf("[LVGL-MEM]   內部SRAM: 已用 %7u B / 共 %8u B (可用 %8u B)\n",
                  (unsigned)(int_total - int_free), (unsigned)int_total,
                  (unsigned)int_free);
}

#endif  // LVGL_MEM_IN_PSRAM
