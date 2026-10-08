// ==============================================================================
// LVGL 自訂記憶體配置器 — PSRAM 優先、內部 SRAM 回退
// ==============================================================================
//
// 啟用條件：建置旗標 LVGL_MEM_IN_PSRAM（見 src/lv_conf.h 與 platformio.ini）
//
// 未啟用時本檔編譯為空物件，對映像零貢獻 —— 這是刻意的設計，
// 以確保「預設關閉時建置產物與基線完全一致」。
//
// 為什麼需要這個檔案
// ------------------
// LVGL 預設使用內建靜態堆積（LV_MEM_CUSTOM 0），該堆積位於內部 SRAM 的 .bss。
// 實測 `.bss.work_mem_int` = 196,608 B，佔 DRAM 用量 227,178 B 的約 86%。
// 也就是說：拔掉整個 WiFi 只省 22 KB，而 LVGL 一家吃掉 192 KB。
//
// ESP32-S3R8 有 8 MB PSRAM，把這 192 KB 移過去可大幅釋放內部 SRAM。
// 代價是 PSRAM 存取延遲較高，因此本功能預設關閉，需實機量測後決定。
//
// 回退策略
// --------
// 任何配置都先嘗試 PSRAM，失敗（例如 PSRAM 耗盡或板子沒有 PSRAM）才用內部 SRAM。
// 因此即使 PSRAM 不可用，LVGL 仍能運作，只是回到與預設模式相近的行為，
// **不會崩潰**。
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

// ==============================================================================
// 內部工具
// ==============================================================================

/// 先試 PSRAM，再退回內部 SRAM。
static void * psram_first_malloc(size_t size)
{
    void * p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p != NULL) {
        return p;
    }
    return heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// ==============================================================================
// 對外介面（供 LVGL 的 LV_MEM_CUSTOM_ALLOC / FREE / REALLOC 使用）
// ==============================================================================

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

    // 路徑一：就地調整（或由 heap 自行搬移）。MALLOC_CAP_8BIT 同時符合
    // 內部 SRAM 與 PSRAM 的屬性，因此會在原記憶體所在的那個 heap 內處理。
    void * p = heap_caps_realloc(ptr, size, MALLOC_CAP_8BIT);
    if (p != NULL) {
        return p;
    }

    // 路徑二：就地失敗（例如 PSRAM 已滿）→ 重新配置並搬移，以維持
    // 「PSRAM 優先」的策略，而不是讓它退化成只能在原處成長。
    size_t old_size = heap_caps_get_allocated_size(ptr);
    p = psram_first_malloc(size);
    if (p == NULL) {
        return NULL;   // 兩個記憶體都配置不到，交還 NULL 讓 LVGL 處理
    }
    memcpy(p, ptr, (old_size < size) ? old_size : size);
    heap_caps_free(ptr);
    return p;
}

// ==============================================================================
// 量測輔助
// ==============================================================================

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
