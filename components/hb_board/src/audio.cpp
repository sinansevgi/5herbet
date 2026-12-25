// M1 bring-up of the codecs: one short tone through the speaker, then the
// microphone level. Everything runs at 48 kHz — the codec cannot be reclocked
// on this BSP (LESSONS F30).

#include "hb_board.h"

#include <cmath>
#include <cstdint>
#include <cstring>

#include "bsp/m5stack_tab5.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

namespace hb::board {

static const char *TAG = "audio";

constexpr int kRate = 48000;
static bool s_codecUp = false;

static bsp_codec_config_t *codec()
{
    if (!s_codecUp) {
        bsp_codec_init();  // ES8388 out 48k/16/2ch, ES7210 in 48k/16/4ch (TDM)
        s_codecUp = true;
    }
    return bsp_get_codec_handle();
}

esp_err_t playTestTone(int volumePercent)
{
    bsp_codec_config_t *c = codec();
    if (c == nullptr || c->i2s_write == nullptr) return ESP_FAIL;
    c->set_volume(volumePercent);

    // 300 ms of 1 kHz at -12 dBFS, stereo, with 5 ms fades (no clicks).
    constexpr int kFrames = kRate * 3 / 10;
    constexpr int kFade = kRate / 200;
    auto *buf = static_cast<int16_t *>(heap_caps_malloc(kFrames * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM));
    if (buf == nullptr) return ESP_ERR_NO_MEM;
    for (int i = 0; i < kFrames; ++i) {
        float env = 1.0f;
        if (i < kFade) env = (float)i / kFade;
        else if (i > kFrames - kFade) env = (float)(kFrames - i) / kFade;
        const auto s = (int16_t)(8192.0f * env * sinf(2.0f * (float)M_PI * 1000.0f * i / kRate));
        buf[2 * i] = s;
        buf[2 * i + 1] = s;
    }
    size_t written = 0;
    esp_err_t err = c->i2s_write(buf, kFrames * 2 * sizeof(int16_t), &written, 1000);
    heap_caps_free(buf);
    ESP_LOGI(TAG, "tone 1 kHz, 300 ms, -12 dBFS at volume %d%%: %s", volumePercent, esp_err_to_name(err));
    return err;
}

esp_err_t audioInit()
{
    bsp_codec_config_t *c = codec();
    if (c == nullptr) return ESP_FAIL;
    // 30 dB: the room floor near -57 dBFS, a 1 kHz tone from the speaker at
    // -33 (measured 2026-10-26; HARDWARE.md "Audio"). Chosen without a voice.
    if (c->set_in_gain != nullptr) c->set_in_gain(kMicGainDb);
    return ESP_OK;
}

// One note into `buf` (stereo), with 5 ms fades so it never clicks.
static void note(int16_t *buf, int frames, float hz, float amp)
{
    constexpr int kFade = kRate / 200;
    for (int i = 0; i < frames; ++i) {
        float env = 1.0f;
        if (i < kFade) env = (float)i / kFade;
        else if (i > frames - kFade) env = (float)(frames - i) / kFade;
        const auto v = (int16_t)(amp * env * sinf(2.0f * (float)M_PI * hz * i / kRate));
        buf[2 * i] = v;
        buf[2 * i + 1] = v;
    }
}

// The chime: A5 for 150 ms, a gap, E6 for 250 ms; -12 dBFS.
static int renderChime(int16_t *buf)
{
    constexpr int kA = kRate * 15 / 100, kGap = kRate * 5 / 100, kE = kRate / 4;
    note(buf, kA, 880.0f, 8192.0f);
    note(buf + 2 * (kA + kGap), kE, 1318.5f, 8192.0f);
    return kA + kGap + kE;
}

// A decaying note with an octave partial (a bell), added into `buf`.
static void bell(int16_t *buf, int frames, float hz, float amp)
{
    for (int i = 0; i < frames; ++i) {
        const float t = (float)i / kRate;
        const float env = expf(-3.5f * t) * (i < kRate / 200 ? (float)i / (kRate / 200) : 1.0f);
        const float v = amp * env * (sinf(2.0f * (float)M_PI * hz * t) + 0.35f * sinf(4.0f * (float)M_PI * hz * t));
        buf[2 * i] = (int16_t)v;
        buf[2 * i + 1] = (int16_t)v;
    }
}

int renderTone(int tone, int16_t *buf)
{
    memset(buf, 0, (size_t)kToneMaxFrames * 2 * sizeof(int16_t));
    switch (tone) {
        case 1:  // bell: 880 Hz, decaying, 1.1 s
            bell(buf, kRate * 11 / 10, 880.0f, 7000.0f);
            return kRate * 11 / 10;
        case 2:  // beeps: four 1 kHz beeps of 100 ms, 100 ms apart
            for (int k = 0; k < 4; ++k) note(buf + 2 * (k * kRate / 5), kRate / 10, 1000.0f, 8192.0f);
            return kRate * 8 / 10;
        case 3: {  // rising: three steps, each louder
            const float hz[3] = {660.0f, 880.0f, 1108.7f}, amp[3] = {3000.0f, 5500.0f, 9000.0f};
            for (int k = 0; k < 3; ++k) note(buf + 2 * (k * kRate * 3 / 10), kRate / 4, hz[k], amp[k]);
            return kRate * 9 / 10;
        }
        default: return renderChime(buf);
    }
}

esp_err_t audioWrite(const int16_t *lr, size_t frames)
{
    bsp_codec_config_t *c = codec();
    if (c == nullptr || c->i2s_write == nullptr) return ESP_FAIL;
    size_t written = 0;
    return c->i2s_write(const_cast<int16_t *>(lr), frames * 2 * sizeof(int16_t), &written, 3000);
}

esp_err_t audioRead(int16_t *tdm, size_t frames)
{
    bsp_codec_config_t *c = codec();
    if (c == nullptr || c->i2s_read == nullptr) return ESP_FAIL;
    size_t got = 0;
    return c->i2s_read(tdm, frames * 4 * sizeof(int16_t), &got, 1000);
}

void setVolume(int percent)
{
    bsp_codec_config_t *c = codec();
    if (c != nullptr) c->set_volume(percent);
}

esp_err_t setMicGain(float db)
{
    bsp_codec_config_t *c = codec();
    if (c == nullptr || c->set_in_gain == nullptr) return ESP_FAIL;
    const esp_err_t err = c->set_in_gain(db);
    ESP_LOGI(TAG, "mic gain %.1f dB: %s", (double)db, esp_err_to_name(err));
    return err;
}

esp_err_t logMicLevel()
{
    bsp_codec_config_t *c = codec();
    if (c == nullptr || c->i2s_read == nullptr) return ESP_FAIL;

    // 500 ms of the 4-slot TDM stream, read in 20 ms chunks.
    constexpr int kChannels = 4;
    constexpr int kChunkFrames = kRate / 50;
    constexpr int kChunks = 25;
    auto *buf = static_cast<int16_t *>(
        heap_caps_malloc(kChunkFrames * kChannels * sizeof(int16_t), MALLOC_CAP_SPIRAM));
    if (buf == nullptr) return ESP_ERR_NO_MEM;

    double sumSq[kChannels] = {};
    int peak[kChannels] = {};
    esp_err_t err = ESP_OK;
    for (int k = 0; k < kChunks && err == ESP_OK; ++k) {
        size_t got = 0;
        err = c->i2s_read(buf, kChunkFrames * kChannels * sizeof(int16_t), &got, 1000);
        for (int i = 0; i < kChunkFrames; ++i) {
            for (int ch = 0; ch < kChannels; ++ch) {
                const int v = buf[i * kChannels + ch];
                sumSq[ch] += (double)v * v;
                if (std::abs(v) > peak[ch]) peak[ch] = std::abs(v);
            }
        }
    }
    heap_caps_free(buf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mic read failed: %s", esp_err_to_name(err));
        return err;
    }

    char line[160];
    int n = 0;
    for (int ch = 0; ch < kChannels; ++ch) {
        const double rms = std::sqrt(sumSq[ch] / (kChunks * kChunkFrames));
        const double dbfs = rms > 0 ? 20.0 * std::log10(rms / 32768.0) : -120.0;
        n += snprintf(line + n, sizeof(line) - n, "  ch%d %.1f dBFS (peak %d)", ch + 1, dbfs, peak[ch]);
    }
    ESP_LOGI(TAG, "mic level over 500 ms:%s", line);
    return ESP_OK;
}

}  // namespace hb::board
