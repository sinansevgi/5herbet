// hb_sound MP3: headers, ID3 tags and the streaming frame index.

#include <cstring>
#include <vector>

#include "harness.h"
#include "hb_mp3.h"

using namespace hb::sound::mp3;

namespace {

// MPEG-1 Layer III, 128 kbps, 44.1 kHz, stereo: 417 bytes (418 padded).
void frame1(std::vector<uint8_t> &v, bool pad, uint8_t fill = 0)
{
    const size_t at = v.size();
    const uint32_t n = pad ? 418 : 417;
    v.resize(at + n, fill);
    v[at] = 0xFF;
    v[at + 1] = 0xFB;
    v[at + 2] = (uint8_t)(0x90 | (pad ? 2 : 0));
    v[at + 3] = 0x00;
}

std::vector<uint8_t> stream(int frames, std::vector<uint32_t> *starts, bool id3 = true, bool junk = false)
{
    std::vector<uint8_t> v;
    if (id3) {  // ID3v2.4, 100 bytes of tag
        const uint8_t h[10] = {'I', 'D', '3', 4, 0, 0, 0, 0, 0, 100};
        v.insert(v.end(), h, h + 10);
        v.resize(v.size() + 100, 0xFF);  // tag bytes that look like syncs
    }
    for (int i = 0; i < frames; ++i) {
        if (junk && i == frames / 2) v.insert(v.end(), {0x00, 0x12, 0xFF, 0x00, 0x34});
        starts->push_back((uint32_t)v.size());
        frame1(v, i % 3 == 0, (uint8_t)(i & 1 ? 0xFF : 0));  // bodies full of 0xFF too
    }
    const char tag[] = "TAG";  // ID3v1 at the end
    v.insert(v.end(), tag, tag + 3);
    v.resize(v.size() + 125, 'x');
    return v;
}

}  // namespace

TEST(mp3_headers)
{
    Header h;
    const uint8_t a[4] = {0xFF, 0xFB, 0x90, 0x00};
    CHECK(parseHeader(a, &h));
    CHECK_EQ((int)h.bytes, 417);
    CHECK_EQ((int)h.rate, 44100);
    CHECK_EQ((int)h.samples, 1152);
    CHECK_EQ((int)h.channels, 2);
    CHECK_EQ((int)h.kbps, 128);
    const uint8_t mono[4] = {0xFF, 0xFB, 0x92, 0xC0};  // padded, mono
    CHECK(parseHeader(mono, &h));
    CHECK_EQ((int)h.bytes, 418);
    CHECK_EQ((int)h.channels, 1);
    const uint8_t m2[4] = {0xFF, 0xF3, 0x80, 0x00};  // MPEG-2 64 kbps 22.05 kHz
    CHECK(parseHeader(m2, &h));
    CHECK_EQ((int)h.rate, 22050);
    CHECK_EQ((int)h.samples, 576);
    CHECK_EQ((int)h.bytes, 72000 * 64 / 22050);
    const uint8_t l2[4] = {0xFF, 0xFD, 0x90, 0x00};  // Layer II
    CHECK(!parseHeader(l2, &h));
    const uint8_t free_[4] = {0xFF, 0xFB, 0x00, 0x00};  // free format
    CHECK(!parseHeader(free_, &h));
    const uint8_t badRate[4] = {0xFF, 0xFB, 0x9C, 0x00};
    CHECK(!parseHeader(badRate, &h));
    const uint8_t id3[10] = {'I', 'D', '3', 3, 0, 0, 0, 0, 2, 1};
    CHECK_EQ((int)id3v2Size(id3, 10), 10 + 257);
    const uint8_t foot[10] = {'I', 'D', '3', 4, 0, 0x10, 0, 0, 0, 5};
    CHECK_EQ((int)id3v2Size(foot, 10), 25);
    CHECK_EQ((int)id3v2Size(a, 4), 0);
}

TEST(mp3_scan_in_any_chunks)
{
    std::vector<uint32_t> starts;
    const std::vector<uint8_t> v = stream(200, &starts, true, true);
    for (size_t chunk : {(size_t)1, (size_t)3, (size_t)7, (size_t)4096, v.size()}) {
        uint32_t off[64];
        Scanner s(off, 64, 16);
        for (size_t i = 0; i < v.size(); i += chunk) s.feed(v.data() + i, std::min(chunk, v.size() - i));
        CHECK_EQ((int)s.frames(), 200);
        CHECK_EQ((int)s.rate(), 44100);
        CHECK_EQ((int)s.samplesPerFrame(), 1152);
        CHECK_EQ((int)s.durationMs(), (int)(200ull * 1152 * 1000 / 44100));
        CHECK_EQ((int)s.entries(), 13);  // frames 0, 16, ..., 192
        for (uint32_t e = 0; e < s.entries(); ++e) CHECK_EQ(off[e], starts[e * 16]);
    }
}

TEST(mp3_seek_lands_on_the_frame)
{
    std::vector<uint32_t> starts;
    const std::vector<uint8_t> v = stream(200, &starts);
    uint32_t off[64];
    Scanner s(off, 64, 16);
    uint32_t o, skip, at;
    CHECK(!s.seek(0, &o, &skip, &at));
    s.feed(v.data(), v.size());
    CHECK(s.seek(0, &o, &skip, &at));
    CHECK_EQ(o, starts[0]);
    CHECK_EQ((int)skip, 0);
    CHECK_EQ((int)at, 0);
    // 2 s: frame 76 (76 * 26.12 ms = 1985 ms), from entry 4 (frame 64), 12 to step.
    CHECK(s.seek(2000, &o, &skip, &at));
    CHECK_EQ(o, starts[64]);
    CHECK_EQ((int)skip, 12);
    CHECK_EQ((int)at, (int)(76ull * 1152 * 1000 / 44100));
    // Past the end: the last frame.
    CHECK(s.seek(999999, &o, &skip, &at));
    CHECK_EQ(o, starts[192]);
    CHECK_EQ((int)skip, 7);
}

TEST(mp3_index_halves_when_full)
{
    std::vector<uint32_t> starts;
    const std::vector<uint8_t> v = stream(1000, &starts, false);
    uint32_t off[10];
    Scanner s(off, 10, 4);
    s.feed(v.data(), v.size());
    CHECK_EQ((int)s.frames(), 1000);
    CHECK(s.entries() <= 10);
    CHECK_EQ((int)s.every(), 128);  // 4 -> 8 -> ... until 1000 frames fit in 10
    for (uint32_t e = 0; e < s.entries(); ++e) CHECK_EQ(off[e], starts[e * s.every()]);
    uint32_t o, skip, at;
    CHECK(s.seek(15000, &o, &skip, &at));  // frame 574 = entry 4 (512) + 62
    CHECK_EQ(o, starts[512]);
    CHECK_EQ((int)skip, 62);
}
