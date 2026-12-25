#include "sysreport.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/esp_clk.h"
#include "esp_psram.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace hb::sysreport {

static const char *TAG = "sysreport";

static const char *modelName(esp_chip_model_t model)
{
    switch (model) {
        case CHIP_ESP32P4: return "ESP32-P4";
        default: return "unexpected";
    }
}

void logChip()
{
    esp_chip_info_t info;
    esp_chip_info(&info);

    uint32_t flashBytes = 0;
    if (esp_flash_get_size(nullptr, &flashBytes) != ESP_OK) {
        ESP_LOGE(TAG, "flash size unreadable");
    }

    // Fixed-width integers are cast at every printf (LESSONS A6).
    ESP_LOGI(TAG, "chip %s rev v%u.%u, %u cores, CPU %u MHz",
             modelName(info.model), (unsigned)(info.revision / 100),
             (unsigned)(info.revision % 100), (unsigned)info.cores,
             (unsigned)(esp_clk_cpu_freq() / 1000000));
    ESP_LOGI(TAG, "flash %u MB, PSRAM %u MB",
             (unsigned)(flashBytes / (1024 * 1024)),
             (unsigned)(esp_psram_get_size() / (1024 * 1024)));
}

void logMemory()
{
    ESP_LOGI(TAG, "internal: free %u KB, largest block %u KB, low-water %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024));
    ESP_LOGI(TAG, "PSRAM:    free %u KB, largest block %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024));

    // A snapshot of every task; tasks created between the count and the read
    // are covered by the slack. The array goes to PSRAM: this report must not
    // spend the budget it is measuring.
    const UBaseType_t slack = 8;
    UBaseType_t capacity = uxTaskGetNumberOfTasks() + slack;
    auto *tasks = static_cast<TaskStatus_t *>(
        heap_caps_malloc(capacity * sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM));
    if (tasks == nullptr) {
        ESP_LOGE(TAG, "no memory for the task report");
        return;
    }
    UBaseType_t count = uxTaskGetSystemState(tasks, capacity, nullptr);
    std::sort(tasks, tasks + count, [](const TaskStatus_t &a, const TaskStatus_t &b) {
        return a.usStackHighWaterMark < b.usStackHighWaterMark;
    });

    // On ESP-IDF StackType_t is a byte, so the high-water mark is in bytes.
    ESP_LOGI(TAG, "%u tasks, stack headroom (least first):", (unsigned)count);
    for (UBaseType_t i = 0; i < count; ++i) {
        const TaskStatus_t &t = tasks[i];
        int core = t.xCoreID == tskNO_AFFINITY ? -1 : (int)t.xCoreID;
        ESP_LOGI(TAG, "  %-16s %6u B  prio %2u  core %2d", t.pcTaskName,
                 (unsigned)t.usStackHighWaterMark, (unsigned)t.uxCurrentPriority, core);
    }
    heap_caps_free(tasks);
}

}  // namespace hb::sysreport
