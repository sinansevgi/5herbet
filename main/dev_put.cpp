// The developer file and screen transfers over the console's USB port:
// `put` (dev machine → card), `get` (card → dev machine) and `capture` (the
// screen → dev machine), for tools/tab5d.py.

#include "dev_put.h"

#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hb_board.h"
#include "hb_console.h"
#include "hb_store.h"

namespace wiring {

static const char *TAG = "put";

struct Job {
    size_t size;
    uint32_t crc;
    char path[160];
    char part[168];
};
static Job s_job;
static bool s_busy = false;

constexpr size_t kBuf = 32 * 1024;
constexpr int64_t kIdleUs = 5000000;  // no byte for 5 s: the host gave up

// Its own task while it runs: the poll timer could only read 64 bytes per
// 100 ms tick, and the LVGL task must not block for the whole file.
static void receive(void *)
{
    Job &j = s_job;
    auto *buf = static_cast<uint8_t *>(heap_caps_malloc(kBuf, MALLOC_CAP_SPIRAM));
    FILE *f = buf != nullptr ? fopen(j.part, "wb") : nullptr;
    size_t got = 0, fill = 0;
    uint32_t crc = 0;
    bool ok = f != nullptr;
    const int64_t t0 = esp_timer_get_time();
    int64_t last = t0;
    while (ok && got < j.size) {
        const size_t want = j.size - got < kBuf - fill ? j.size - got : kBuf - fill;
        const size_t n = hb::console::readRaw(buf + fill, want < 64 ? want : 64);
        if (n == 0) {
            if (esp_timer_get_time() - last > kIdleUs) {
                ESP_LOGE(TAG, "stalled at %u of %u bytes", (unsigned)got, (unsigned)j.size);
                ok = false;
                break;
            }
            vTaskDelay(1);
            continue;
        }
        last = esp_timer_get_time();
        crc = esp_rom_crc32_le(crc, buf + fill, n);
        fill += n;
        got += n;
        if (fill == kBuf || got == j.size) {
            ok = fwrite(buf, 1, fill, f) == fill;
            fill = 0;
        }
    }
    hb::console::pauseInput(false);
    if (f != nullptr) {
        ok = ok && fflush(f) == 0 && fsync(fileno(f)) == 0;
        fclose(f);
    }
    heap_caps_free(buf);
    if (ok && crc != j.crc) {
        ESP_LOGE(TAG, "checksum mismatch (%08lx, expected %08lx)", (unsigned long)crc, (unsigned long)j.crc);
        ok = false;
    }
    if (ok) ok = hb::store::renamePath(j.part, j.path) == ESP_OK;
    if (!ok) {
        remove(j.part);
        ESP_LOGE(TAG, "put: failed %s", j.path);
    } else {
        const int64_t us = esp_timer_get_time() - t0;
        ESP_LOGI(TAG, "put: ok %s (%u bytes, %u KB/s)", j.path, (unsigned)j.size,
                 (unsigned)(us > 0 ? (int64_t)j.size * 1000 / us : 0));
    }
    s_busy = false;
    vTaskDelete(nullptr);
}

void cmdPut(const char *args)
{
    unsigned long size = 0, crc = 0;
    int at = 0;
    if (s_busy || sscanf(args, "%lu %lx %n", &size, &crc, &at) < 2 || args[at] != '/') {
        ESP_LOGE(TAG, "put: failed (usage: put <bytes> <crc32 hex> </sd/path>, one at a time)");
        return;
    }
    Job &j = s_job;
    if (snprintf(j.path, sizeof j.path, "%s", args + at) >= (int)sizeof j.path) {
        ESP_LOGE(TAG, "put: failed (path too long)");
        return;
    }
    memcpy(j.part, j.path, sizeof j.path);
    strcat(j.part, ".part");
    if (hb::store::exists(j.path)) {
        ESP_LOGE(TAG, "put: failed %s exists (new files only)", j.path);
        return;
    }
    j.size = size;
    j.crc = (uint32_t)crc;
    s_busy = true;
    hb::console::pauseInput(true);
    // 4 KB stack: fopen/fwrite on FATFS; deleted when done.
    if (xTaskCreate(receive, "put", 4096, nullptr, 3, nullptr) != pdPASS) {
        hb::console::pauseInput(false);
        s_busy = false;
        ESP_LOGE(TAG, "put: failed (no task)");
        return;
    }
    ESP_LOGI(TAG, "put: receiving %lu bytes for %s", size, j.path);
}

// The binary replies (`capture`, `get`) are sent by a task of their own at
// idle priority: writeRaw() busy-waits on the USB FIFO for as long as the
// host takes (~10 s for a 1.8 MB frame), which on the LVGL task starved IDLE1
// and put the task watchdog's register dump inside the frame (LESSONS 66).
// One reply at a time; the task exists only while it sends.
static const char *RTAG = "reply";

struct Reply {
    char path[160];          // `get`: the file to read (on this task)
    uint8_t *data;           // `capture`: a PSRAM copy, freed when sent
    size_t len;
    uint32_t crc;
    const char *kind;        // "HBCAP1 1280 720" or "HBGET1"
    char kindBuf[32];
};
static Reply s_reply;
static volatile bool s_replying = false;

static void sendReply(void *)
{
    Reply &r = s_reply;
    hb::store::Buffer file;
    const uint8_t *bytes = r.data;
    bool ok = true;
    if (r.path[0] != '\0') {
        const esp_err_t err = hb::store::readAll(r.path, &file, &r.len, 32 * 1024 * 1024);
        if (err != ESP_OK) {
            ESP_LOGE(RTAG, "get: failed %s: %s", r.path, esp_err_to_name(err));
            ok = false;
        } else {
            bytes = reinterpret_cast<const uint8_t *>(file.get());
            r.crc = esp_rom_crc32_le(0, bytes, r.len);
        }
    }
    if (ok) {
        char header[64];
        const int n = snprintf(header, sizeof header, "%s %u %08lx\n", r.kind, (unsigned)r.len,
                               (unsigned long)r.crc);
        const int64_t t0 = esp_timer_get_time();
        hb::console::beginBinary();
        ok = hb::console::writeRaw(header, (size_t)n) && hb::console::writeRaw(bytes, r.len) &&
             hb::console::writeRaw("\nHBEND\n", 7);
        hb::console::endBinary();
        const int64_t us = esp_timer_get_time() - t0;
        if (ok) ESP_LOGI(RTAG, "%s: sent %u bytes in %lld ms", r.path[0] ? "get" : "capture", (unsigned)r.len,
                         (long long)(us / 1000));
        else ESP_LOGE(RTAG, "%s: the host stopped reading", r.path[0] ? "get" : "capture");
    }
    heap_caps_free(r.data);
    r.data = nullptr;
    s_replying = false;
    vTaskDelete(nullptr);
}

static bool startReply()
{
    // 3 KB stack (readAll's FATFS path, one snprintf); internal SRAM only
    // while a reply is on its way.
    if (xTaskCreate(sendReply, "reply", 3072, nullptr, tskIDLE_PRIORITY, nullptr) != pdPASS) {
        heap_caps_free(s_reply.data);
        s_reply.data = nullptr;
        s_replying = false;
        return false;
    }
    return true;
}

void cmdGet(const char *args)
{
    if (s_replying) {
        ESP_LOGE(RTAG, "get: failed (a reply is still being sent)");
        return;
    }
    Reply &r = s_reply;
    r = {};
    if (snprintf(r.path, sizeof r.path, "%s", args) >= (int)sizeof r.path || r.path[0] == '\0') {
        ESP_LOGE(RTAG, "get: failed (usage: get </sd/path>)");
        return;
    }
    r.kind = "HBGET1";
    s_replying = true;
    if (!startReply()) ESP_LOGE(RTAG, "get: failed (no task)");
}

void cmdCapture(const char *)
{
    if (s_replying) {
        ESP_LOGE(RTAG, "capture: failed (a reply is still being sent)");
        return;
    }
    const uint16_t *px = nullptr;
    int w = 0, h = 0;
    if (hb::board::framebuffer(&px, &w, &h) != ESP_OK) {
        ESP_LOGE(RTAG, "capture: no framebuffer");
        return;
    }
    Reply &r = s_reply;
    r = {};
    r.len = (size_t)w * h * 2;
    // Copied here, under the LVGL lock, so the picture is one frame; the
    // copy is in PSRAM (1.8 MB) and is freed once sent.
    r.data = static_cast<uint8_t *>(heap_caps_malloc(r.len, MALLOC_CAP_SPIRAM));
    if (r.data == nullptr) {
        ESP_LOGE(RTAG, "capture: failed (no PSRAM for the copy)");
        return;
    }
    memcpy(r.data, px, r.len);
    r.crc = esp_rom_crc32_le(0, r.data, r.len);
    snprintf(r.kindBuf, sizeof r.kindBuf, "HBCAP1 %d %d", w, h);
    r.kind = r.kindBuf;
    s_replying = true;
    if (!startReply()) ESP_LOGE(RTAG, "capture: failed (no task)");
}

}  // namespace wiring
