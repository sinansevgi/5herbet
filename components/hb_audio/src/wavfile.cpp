// WAV headers on the card: reading one, repairing a cut one.

#include <cstdio>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_log.h"
#include "hb_audio.h"

namespace hb::audio {

static const char *TAG = "audio";

esp_err_t wavInfo(const char *path, hb::sound::WavInfo *info, uint64_t *fileBytes)
{
    FILE *f = fopen(path, "rb");
    if (f == nullptr) return ESP_ERR_NOT_FOUND;
    uint8_t head[512];
    const size_t n = fread(head, 1, sizeof head, f);
    struct stat st;
    const bool statOk = fstat(fileno(f), &st) == 0;
    fclose(f);
    if (!statOk || !hb::sound::wavParse(head, n, info)) return ESP_ERR_INVALID_RESPONSE;
    *fileBytes = (uint64_t)st.st_size;
    return ESP_OK;
}

esp_err_t wavRepair(const char *path, bool *repaired)
{
    *repaired = false;
    hb::sound::WavInfo w;
    uint64_t bytes = 0;
    esp_err_t err = wavInfo(path, &w, &bytes);
    if (err != ESP_OK) return err;
    if (!hb::sound::wavNeedsRepair(w, bytes)) return ESP_OK;
    const uint32_t data = hb::sound::wavDataBytesFor(w, bytes);
    FILE *f = fopen(path, "r+b");
    if (f == nullptr) return ESP_FAIL;
    auto put32 = [&](long at, uint32_t v) {
        const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
        return fseek(f, at, SEEK_SET) == 0 && fwrite(b, 1, 4, f) == 4;
    };
    const bool ok = put32(4, w.dataOffset - 8 + data) && put32((long)w.dataOffset - 4, data) && fflush(f) == 0 &&
                    fsync(fileno(f)) == 0;
    fclose(f);
    if (!ok) return ESP_FAIL;
    ESP_LOGW(TAG, "%s: sizes repaired (%u bytes of samples; the header said %u)", path, (unsigned)data,
             (unsigned)w.dataBytes);
    *repaired = true;
    return ESP_OK;
}

}  // namespace hb::audio
