// Memo capture (docs/apps/record.md): a capture task reads the 4-slot TDM
// stream in 20 ms chunks, averages the two mics, decimates 48 -> 16 kHz and
// pushes into a PSRAM ring; a writer task drains the ring to the card in
// 1 s blocks and patches the WAV header (with an fsync) every 4 s, so a power
// cut loses at most the last 5 s. Both tasks exist only while recording (F31).

#include <atomic>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hb_audio.h"
#include "hb_board.h"
#include "hb_sound.h"
#include "hb_store.h"

namespace hb::audio {

namespace {

const char *TAG = "record";

constexpr int kInFrames = 960;                   // 20 ms at 48 kHz
constexpr uint32_t kRingSamples = 1u << 17;      // 131072: 8.2 s at 16 kHz
constexpr uint32_t kBlockSamples = 16384;        // 32 KB (1 s) per card write
constexpr int64_t kPatchUs = 4000000;            // header + fsync every 4 s: with 1 s blocks, a cut loses <= 5 s
constexpr uint64_t kMaxSamples = 2ull * 3600 * hb::sound::kMemoRate;  // 2 h
constexpr uint64_t kStopFreeBytes = 16ull << 20;

hb::sound::Ring s_ring;
int16_t *s_ringBuf = nullptr, *s_tdm = nullptr, *s_out = nullptr, *s_block = nullptr;
float *s_mono = nullptr;
hb::sound::Decimator3 s_dec;

FILE *s_file = nullptr;
std::atomic<bool> s_active{false}, s_saving{false}, s_failed{false};
std::atomic<bool> s_quit{false}, s_captureDone{true};
std::atomic<uint64_t> s_samples{0};  // made (pushed or lost)
std::atomic<uint32_t> s_overruns{0};
std::atomic<int32_t> s_levelCentiDb{-12000};
char s_path[160] = {};

bool buffers()
{
    if (s_ringBuf != nullptr) return true;
    s_ringBuf = (int16_t *)heap_caps_malloc(kRingSamples * 2, MALLOC_CAP_SPIRAM);
    s_tdm = (int16_t *)heap_caps_malloc(kInFrames * hb::sound::kTdmSlots * 2, MALLOC_CAP_SPIRAM);
    s_mono = (float *)heap_caps_malloc(kInFrames * sizeof(float), MALLOC_CAP_SPIRAM);
    s_out = (int16_t *)heap_caps_malloc((kInFrames / 3 + 2) * 2, MALLOC_CAP_SPIRAM);
    s_block = (int16_t *)heap_caps_malloc(kBlockSamples * 2, MALLOC_CAP_SPIRAM);
    if (!s_ringBuf || !s_tdm || !s_mono || !s_out || !s_block) {
        heap_caps_free(s_ringBuf);
        s_ringBuf = nullptr;
        return false;
    }
    s_ring.init(s_ringBuf, kRingSamples);
    return true;
}

void captureTask(void *)
{
    while (!s_quit.load()) {
        if (hb::board::audioRead(s_tdm, kInFrames) != ESP_OK) {
            ESP_LOGE(TAG, "I2S read failed");
            s_failed = true;
            break;
        }
        hb::sound::mixMics(s_tdm, kInFrames, s_mono);
        const int n = s_dec.process(s_mono, kInFrames, s_out);
        const uint32_t pushed = s_ring.push(s_out, (uint32_t)n);
        if (pushed < (uint32_t)n) s_overruns += (uint32_t)n - pushed;
        // The meter: the chunk's peak, falling back 1.5 dB a chunk (30 dB/s).
        const int32_t peak = (int32_t)(hb::sound::peakDb(s_out, n) * 100);
        const int32_t fell = s_levelCentiDb.load() - 150;
        s_levelCentiDb = peak > fell ? peak : fell;
        if ((s_samples += (uint64_t)n) >= kMaxSamples) {
            ESP_LOGW(TAG, "2 h reached: stopping");
            break;
        }
    }
    s_captureDone = true;
    vTaskDelete(nullptr);
}

bool patchHeader(uint32_t dataBytes)
{
    uint8_t h[hb::sound::kWavHeaderBytes];
    hb::sound::wavHeader(h, hb::sound::kMemoRate, 1, dataBytes);
    const long end = ftell(s_file);
    return fseek(s_file, 0, SEEK_SET) == 0 && fwrite(h, 1, sizeof h, s_file) == sizeof h &&
           fseek(s_file, end, SEEK_SET) == 0 && fflush(s_file) == 0 && fsync(fileno(s_file)) == 0;
}

void writerTask(void *)
{
    uint32_t dataBytes = 0;
    int64_t lastPatch = esp_timer_get_time();
    int64_t lastFreeCheck = lastPatch;
    bool ok = true;
    for (;;) {
        const uint32_t have = s_ring.available();
        const bool last = s_captureDone.load();
        if (have >= kBlockSamples || (last && have > 0)) {
            const uint32_t n = s_ring.pop(s_block, kBlockSamples);
            if (fwrite(s_block, 2, n, s_file) != n) {
                ESP_LOGE(TAG, "%s: write failed after %u bytes", s_path, (unsigned)dataBytes);
                ok = false;
                break;
            }
            dataBytes += n * 2;
        } else if (last) {
            break;
        } else {
            vTaskDelay(pdMS_TO_TICKS(50));  // poll (F31)
        }
        const int64_t now = esp_timer_get_time();
        if (now - lastPatch >= kPatchUs) {
            lastPatch = now;
            if (!patchHeader(dataBytes)) {
                ESP_LOGE(TAG, "%s: header patch failed", s_path);
                ok = false;
                break;
            }
        }
        if (now - lastFreeCheck >= 10 * 1000000) {
            lastFreeCheck = now;
            uint64_t free = 0;
            if (hb::store::freeBytes(&free) == ESP_OK && free < kStopFreeBytes && !s_quit.load()) {
                ESP_LOGW(TAG, "card nearly full (%u MB free): stopping", (unsigned)(free >> 20));
                s_quit = true;
            }
        }
    }
    if (!ok) {
        s_failed = true;
        s_quit = true;
        while (!s_captureDone.load()) vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (!patchHeader(dataBytes)) s_failed = true;
    fclose(s_file);
    s_file = nullptr;
    ESP_LOGI(TAG, "%s: %u s, %u bytes, %u samples lost%s", s_path, (unsigned)(dataBytes / 2 / hb::sound::kMemoRate),
             (unsigned)dataBytes, (unsigned)s_overruns.load(), s_failed.load() ? " (stopped on an error)" : "");
    s_saving = false;
    s_active = false;
    vTaskDelete(nullptr);
}

}  // namespace

bool recording() { return s_active.load(); }

esp_err_t recordStart(const char *path)
{
    if (s_active.load()) return ESP_ERR_INVALID_STATE;
    if (hb::store::exists(path)) return ESP_ERR_INVALID_ARG;
    if (!buffers()) return ESP_ERR_NO_MEM;
    stop();  // playback

    s_file = fopen(path, "wb");
    if (s_file == nullptr) return ESP_FAIL;
    uint8_t h[hb::sound::kWavHeaderBytes];
    hb::sound::wavHeader(h, hb::sound::kMemoRate, 1, 0);
    if (fwrite(h, 1, sizeof h, s_file) != sizeof h) {
        fclose(s_file);
        s_file = nullptr;
        return ESP_FAIL;
    }
    snprintf(s_path, sizeof s_path, "%s", path);
    s_ring.clear();
    s_dec = hb::sound::Decimator3();
    s_samples = 0;
    s_overruns = 0;
    s_levelCentiDb = -12000;
    s_failed = false;
    s_saving = false;
    s_quit = false;
    s_captureDone = false;
    s_active = true;
    // Capture above the UI (the DMA holds ~30 ms); the writer below it.
    bool ok = xTaskCreatePinnedToCore(captureTask, "rec_in", 3072, nullptr, 7, nullptr, 0) == pdPASS;
    if (ok) ok = xTaskCreatePinnedToCore(writerTask, "rec_out", 4096, nullptr, 3, nullptr, 0) == pdPASS;
    if (!ok) {
        // The capture task may be running: stop it, then let the file go.
        s_quit = true;
        while (!s_captureDone.load()) vTaskDelay(pdMS_TO_TICKS(10));
        fclose(s_file);
        s_file = nullptr;
        s_active = false;
        ESP_LOGE(TAG, "no task");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "recording %s", path);
    return ESP_OK;
}

void recordStop()
{
    if (!s_active.load() || s_quit.load()) return;
    s_saving = true;
    s_quit = true;
}

RecStatus recordStatus()
{
    RecStatus st;
    st.active = s_active.load();
    st.saving = s_saving.load() || (st.active && s_quit.load());
    st.failed = s_failed.load();
    st.ms = (uint32_t)(s_samples.load() * 1000 / hb::sound::kMemoRate);
    st.levelDb = (float)s_levelCentiDb.load() / 100;
    st.overruns = s_overruns.load();
    memcpy(st.path, s_path, sizeof st.path);
    return st;
}

}  // namespace hb::audio
