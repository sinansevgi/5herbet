// MP3 frame headers and the streaming frame index (hb_mp3.h). Pure.

#include "hb_mp3.h"

#include <cstring>

namespace hb::sound::mp3 {

namespace {

const uint16_t kKbps1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
const uint16_t kKbps2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
const uint32_t kRate1[3] = {44100, 48000, 32000};

}  // namespace

bool parseHeader(const uint8_t *p, Header *h)
{
    if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return false;
    const int version = (p[1] >> 3) & 3;  // 0: 2.5, 1: reserved, 2: MPEG-2, 3: MPEG-1
    const int layer = (p[1] >> 1) & 3;    // 1: Layer III
    const int bri = p[2] >> 4, sri = (p[2] >> 2) & 3;
    if (version == 1 || layer != 1 || bri == 0 || bri == 15 || sri == 3) return false;
    const bool mpeg1 = version == 3;
    const uint32_t rate = kRate1[sri] >> (mpeg1 ? 0 : version == 2 ? 1 : 2);
    const uint32_t kbps = mpeg1 ? kKbps1[bri] : kKbps2[bri];
    const uint32_t pad = (p[2] >> 1) & 1;
    h->kbps = (uint16_t)kbps;
    h->rate = rate;
    h->samples = mpeg1 ? 1152 : 576;
    h->bytes = (mpeg1 ? 144000u : 72000u) * kbps / rate + pad;
    h->channels = (p[3] >> 6) == 3 ? 1 : 2;
    return h->bytes > 4;
}

uint32_t id3v2Size(const uint8_t *p, size_t n)
{
    if (n < 10 || p[0] != 'I' || p[1] != 'D' || p[2] != '3') return 0;
    if (p[3] == 0xFF || p[4] == 0xFF || ((p[6] | p[7] | p[8] | p[9]) & 0x80)) return 0;
    const uint32_t size = ((uint32_t)p[6] << 21) | ((uint32_t)p[7] << 14) | ((uint32_t)p[8] << 7) | p[9];
    const bool footer = (p[5] & 0x10) != 0;
    return 10 + size + (footer ? 10 : 0);
}

Scanner::Scanner(uint32_t *offsets, uint32_t capacity, uint32_t every)
    : off_(offsets), cap_(capacity < 2 ? 2 : capacity), every_(every == 0 ? 1 : every)
{
}

void Scanner::frame(uint64_t at, const Header &h)
{
    if (frames_ == 0) {
        rate_ = h.rate;
        channels_ = h.channels;
        spf_ = h.samples;
    }
    if (frames_ % every_ == 0) {
        if (count_ == cap_) {  // full: keep every other entry, at twice the step
            for (uint32_t i = 0; i < (count_ + 1) / 2; ++i) off_[i] = off_[i * 2];
            count_ = (count_ + 1) / 2;
            every_ *= 2;
        }
        if (frames_ % every_ == 0) off_[count_++] = (uint32_t)at;
    }
    ++frames_;
}

void Scanner::feed(const uint8_t *p, size_t n)
{
    auto drop = [this](uint8_t k) {
        memmove(hdr_, hdr_ + k, have_ - k);
        have_ = (uint8_t)(have_ - k);
    };
    while (n > 0) {
        if (skip_ > 0 && have_ == 0) {  // a frame's body or a tag: pass it whole
            const size_t k = skip_ < n ? (size_t)skip_ : n;
            p += k;
            n -= k;
            pos_ += k;
            skip_ -= k;
            continue;
        }
        hdr_[have_++] = *p++;
        --n;
        ++pos_;
        if (!started_) {
            if (have_ < 10) continue;
            started_ = true;
            const uint32_t tag = id3v2Size(hdr_, 10);
            if (tag > 0) {
                have_ = 0;
                skip_ = tag - 10;
                continue;
            }
        }
        // Headers from the queued bytes; what a frame's body owns is dropped.
        for (;;) {
            if (skip_ > 0 && have_ > 0) {
                const uint8_t k = skip_ < have_ ? (uint8_t)skip_ : have_;
                drop(k);
                skip_ -= k;
            }
            if (skip_ > 0 || have_ < 4) break;
            Header h;
            if (parseHeader(hdr_, &h) && (frames_ == 0 || (h.rate == rate_ && h.samples == spf_))) {
                frame(pos_ - have_, h);
                drop(4);
                skip_ = h.bytes - 4;
            } else {
                drop(1);  // resync
            }
        }
    }
}

uint32_t Scanner::durationMs() const
{
    return rate_ == 0 ? 0 : (uint32_t)(frames_ * spf_ * 1000 / rate_);
}

bool Scanner::seek(uint32_t ms, uint32_t *offset, uint32_t *skipFrames, uint32_t *startMs) const
{
    if (frames_ == 0 || count_ == 0) return false;
    uint64_t f = (uint64_t)ms * rate_ / 1000 / spf_;
    if (f >= frames_) f = frames_ - 1;
    uint64_t e = f / every_;
    if (e >= count_) e = count_ - 1;
    *offset = off_[e];
    *skipFrames = (uint32_t)(f - e * every_);
    *startMs = (uint32_t)(f * spf_ * 1000 / rate_);
    return true;
}

}  // namespace hb::sound::mp3
