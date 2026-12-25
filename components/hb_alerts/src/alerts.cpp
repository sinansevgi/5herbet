// Platform: the task and its hook tables. No decisions here.

#include "hb_alerts.h"

#include <sys/time.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace hb::alerts {

static const char *TAG = "alerts";
// Stack: used + 1 KB from a measured report (LESSONS E29) — 2.7 KB used after
// a ring, the chime, a summary and flushes. The reminder decision keeps its
// vectors in PSRAM and nothing big on the stack.
static constexpr uint32_t kStack = 4096;

static TickHook s_ticks[kMaxHooks] = {};
static FlushHook s_flushes[kMaxHooks] = {};
static TaskHandle_t s_task = nullptr;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_wakeAt = 0;  // UTC seconds; 0 = none (s_mux)

template <typename T>
static bool addTo(T (&table)[kMaxHooks], T fn)
{
    for (T &slot : table) {
        if (slot == nullptr) {
            slot = fn;
            return true;
        }
    }
    ESP_LOGE(TAG, "hook table full");
    return false;
}

bool addTickHook(TickHook fn) { return addTo(s_ticks, fn); }
bool addFlushHook(FlushHook fn) { return addTo(s_flushes, fn); }

void flushNow()
{
    for (FlushHook fn : s_flushes)
        if (fn) fn();
}

void wakeAt(int64_t utc)
{
    taskENTER_CRITICAL(&s_mux);
    if (s_wakeAt == 0 || utc < s_wakeAt) s_wakeAt = utc;
    taskEXIT_CRITICAL(&s_mux);
}

// Milliseconds until the next tick: the heartbeat, or sooner for a hint.
static uint32_t waitMs()
{
    taskENTER_CRITICAL(&s_mux);
    const int64_t at = s_wakeAt;
    taskEXIT_CRITICAL(&s_mux);
    if (at == 0) return kTickMs;
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    // 20 ms past the second it is due, so the tick sees `now >= at`.
    const int64_t ms = (at - tv.tv_sec) * 1000 - tv.tv_usec / 1000 + 20;
    return ms <= 0 ? 0 : ms >= kTickMs ? kTickMs : (uint32_t)ms;
}

static void run(void *)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(waitMs()));
        struct timeval tv;
        gettimeofday(&tv, nullptr);
        taskENTER_CRITICAL(&s_mux);
        if (s_wakeAt != 0 && s_wakeAt <= tv.tv_sec) s_wakeAt = 0;  // reached; hooks set the next
        taskEXIT_CRITICAL(&s_mux);
        for (TickHook fn : s_ticks)
            if (fn) fn(tv.tv_sec);
        flushNow();
    }
}

esp_err_t start()
{
    if (s_task != nullptr) return ESP_OK;
    // Priority just above idle work, below input and LVGL: a tick is never urgent
    // to the millisecond, the UI always is.
    if (xTaskCreatePinnedToCore(run, "alerts", kStack, nullptr, 3, &s_task, tskNO_AFFINITY) != pdPASS) {
        ESP_LOGE(TAG, "task not created");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "started: tick %u s", (unsigned)(kTickMs / 1000));
    return ESP_OK;
}

void wake()
{
    if (s_task != nullptr) xTaskNotifyGive(s_task);
}

}  // namespace hb::alerts
