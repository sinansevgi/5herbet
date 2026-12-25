#include "hb_sound.h"

#include <cstdio>
#include <cstring>

namespace hb::sound {

namespace {

void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}
uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

uint32_t frameBytes(const WavInfo &w) { return (uint32_t)w.channels * ((w.bits + 7u) / 8u); }

}  // namespace

void wavHeader(uint8_t out[kWavHeaderBytes], uint32_t rate, uint16_t channels, uint32_t dataBytes)
{
    memcpy(out, "RIFF", 4);
    put32(out + 4, 36 + dataBytes);
    memcpy(out + 8, "WAVEfmt ", 8);
    put32(out + 16, 16);
    put16(out + 20, 1);  // PCM
    put16(out + 22, channels);
    put32(out + 24, rate);
    put32(out + 28, rate * channels * 2);
    put16(out + 32, (uint16_t)(channels * 2));
    put16(out + 34, 16);
    memcpy(out + 36, "data", 4);
    put32(out + 40, dataBytes);
}

bool wavParse(const uint8_t *p, size_t n, WavInfo *out)
{
    *out = WavInfo{};
    if (n < 12 || memcmp(p, "RIFF", 4) != 0 || memcmp(p + 8, "WAVE", 4) != 0) return false;
    bool fmt = false;
    size_t i = 12;
    while (i + 8 <= n) {
        const uint32_t len = get32(p + i + 4);
        if (memcmp(p + i, "fmt ", 4) == 0) {
            if (len < 16 || i + 8 + 16 > n) return false;
            out->format = get16(p + i + 8);
            out->channels = get16(p + i + 10);
            out->rate = get32(p + i + 12);
            out->bits = get16(p + i + 22);
            fmt = true;
        } else if (memcmp(p + i, "data", 4) == 0) {
            if (!fmt) return false;
            out->dataOffset = (uint32_t)(i + 8);
            out->dataBytes = len;
            return out->channels > 0 && out->rate > 0 && out->bits > 0;
        }
        i += 8 + (size_t)len + (len & 1);  // chunks are padded to even lengths
    }
    return false;
}

bool wavPlayable(const WavInfo &w)
{
    return w.format == 1 && w.bits == 16 && (w.channels == 1 || w.channels == 2) && w.rate >= 8000 &&
           w.rate <= kOutRate;
}

uint32_t wavDataBytesFor(const WavInfo &w, uint64_t fileBytes)
{
    if (fileBytes <= w.dataOffset) return 0;
    uint64_t bytes = fileBytes - w.dataOffset;
    const uint32_t fb = frameBytes(w);
    if (fb > 0) bytes -= bytes % fb;
    return bytes > 0xFFFFFFFFull - 64 ? 0xFFFFFFFFu - 64 : (uint32_t)bytes;
}

bool wavNeedsRepair(const WavInfo &w, uint64_t fileBytes)
{
    // A trailing pad byte (odd data length) is not a disagreement.
    const uint64_t end = (uint64_t)w.dataOffset + w.dataBytes;
    return !(end == fileBytes || (end + 1 == fileBytes && (w.dataBytes & 1)));
}

uint32_t wavDurationMs(const WavInfo &w)
{
    const uint32_t fb = frameBytes(w);
    if (fb == 0 || w.rate == 0) return 0;
    return (uint32_t)((uint64_t)(w.dataBytes / fb) * 1000 / w.rate);
}

bool memoName(char *out, size_t n, int year, int month, int day, int hour, int minute, int copy)
{
    int len;
    if (copy > 1)
        len = snprintf(out, n, "%04d-%02d-%02d %02d-%02d (%d).wav", year, month, day, hour, minute, copy);
    else
        len = snprintf(out, n, "%04d-%02d-%02d %02d-%02d.wav", year, month, day, hour, minute);
    return len > 0 && (size_t)len < n;
}

}  // namespace hb::sound
