// LVGL's heap in PSRAM (DECISIONS 2026-10-18; LESSONS D23, E26-E27).
//
// Apps are resident (PROJECT.md §4.2): every screen an app has opened keeps
// its objects. With the C library's malloc those objects (all far below the
// 16 KB SPIRAM_MALLOC_ALWAYSINTERNAL threshold) landed in internal SRAM —
// measured ~40 KB for Agenda, Lists and Habits alone. Internal SRAM is the
// budget; PSRAM is not. So LVGL allocates from PSRAM, and falls back to
// internal RAM only if PSRAM is exhausted (logged once). The display's flush
// buffers are not LVGL allocations (esp_lvgl_port takes them itself).
//
// CONFIG_LV_USE_CUSTOM_MALLOC=y makes LVGL call these instead of its own.

#include <stdbool.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lvgl.h"

static const char *TAG = "lvgl_mem";
static const uint32_t kCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
static bool s_fellBack = false;

static void fellBack(size_t size)
{
    if (s_fellBack) return;
    s_fellBack = true;
    ESP_LOGE(TAG, "PSRAM exhausted (%u bytes asked): LVGL now uses internal RAM", (unsigned)size);
}

void lv_mem_init(void) {}

void lv_mem_deinit(void) {}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    (void)mem;
    (void)bytes;
    return NULL;  // not supported: the heap is the system's
}

void lv_mem_remove_pool(lv_mem_pool_t pool) { (void)pool; }

void *lv_malloc_core(size_t size)
{
    void *p = heap_caps_malloc(size, kCaps);
    if (p == NULL && size > 0) {
        fellBack(size);
        p = heap_caps_malloc(size, MALLOC_CAP_8BIT);
    }
    return p;
}

void *lv_realloc_core(void *p, size_t new_size)
{
    void *q = heap_caps_realloc(p, new_size, kCaps);
    if (q == NULL && new_size > 0) {
        fellBack(new_size);
        q = heap_caps_realloc(p, new_size, MALLOC_CAP_8BIT);
    }
    return q;
}

void lv_free_core(void *p) { heap_caps_free(p); }

void lv_mem_monitor_core(lv_mem_monitor_t *mon)
{
    multi_heap_info_t info;
    heap_caps_get_info(&info, kCaps);
    lv_memzero(mon, sizeof(*mon));
    mon->total_size = info.total_free_bytes + info.total_allocated_bytes;
    mon->free_size = info.total_free_bytes;
    mon->free_biggest_size = info.largest_free_block;
    mon->free_cnt = info.free_blocks;
    mon->used_cnt = info.allocated_blocks;
    mon->max_used = mon->total_size - info.minimum_free_bytes;
    mon->used_pct = mon->total_size ? (uint8_t)(100 * info.total_allocated_bytes / mon->total_size) : 0;
}

lv_result_t lv_mem_test_core(void) { return heap_caps_check_integrity(kCaps, true) ? LV_RESULT_OK : LV_RESULT_INVALID; }
