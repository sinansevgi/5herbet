// hb_sound: WAV headers and repair, memo names, the 3:1 filters, levels.

#include <cmath>
#include <cstring>
#include <vector>

#include "harness.h"
#include "hb_sound.h"

using namespace hb::sound;

namespace {

double responseDb(double hz)
{
    const float *h = firTaps();
    double re = 0, im = 0;
    for (int n = 0; n < kFirTaps; ++n) {
        re += h[n] * std::cos(2 * M_PI * hz * n / kOutRate);
        im -= h[n] * std::sin(2 * M_PI * hz * n / kOutRate);
    }
    return 10 * std::log10(re * re + im * im);
}

// RMS of a sine's amplitude after a converter, skipping the filter's start.
double rms(const std::vector<int16_t> &v, size_t skip)
{
    double s = 0;
    for (size_t i = skip; i < v.size(); ++i) s += (double)v[i] * v[i];
    return std::sqrt(s / (double)(v.size() - skip));
}

}  // namespace

TEST(sound_wav_header_round_trip)
{
    uint8_t h[kWavHeaderBytes];
    wavHeader(h, 16000, 1, 32000);
    WavInfo w;
    CHECK(wavParse(h, sizeof h, &w));
    CHECK_EQ(w.format, 1);
    CHECK_EQ(w.channels, 1);
    CHECK_EQ(w.rate, 16000u);
    CHECK_EQ(w.bits, 16);
    CHECK_EQ(w.dataOffset, 44u);
    CHECK_EQ(w.dataBytes, 32000u);
    CHECK(wavPlayable(w));
    CHECK_EQ(wavDurationMs(w), 1000u);
    CHECK(!wavNeedsRepair(w, 44 + 32000));
    CHECK(!wavParse(h, 20, &w));  // cut inside fmt
    h[0] = 'X';
    CHECK(!wavParse(h, sizeof h, &w));
}

TEST(sound_wav_other_chunks)
{
    // fmt, a LIST chunk of odd length (padded), then data — as recorders write.
    std::vector<uint8_t> f(kWavHeaderBytes);
    wavHeader(f.data(), 44100, 2, 0);
    std::vector<uint8_t> list = {'L', 'I', 'S', 'T', 5, 0, 0, 0, 'a', 'b', 'c', 'd', 'e', 0};
    f.insert(f.begin() + 36, list.begin(), list.end());
    WavInfo w;
    CHECK(wavParse(f.data(), f.size(), &w));
    CHECK_EQ(w.dataOffset, 44u + 14u);
    CHECK_EQ(w.rate, 44100u);
    CHECK_EQ(w.channels, 2);
    w.bits = 24;
    CHECK(!wavPlayable(w));
}

TEST(sound_wav_repair)
{
    uint8_t h[kWavHeaderBytes];
    wavHeader(h, 16000, 1, 0);  // the header as written at the start
    WavInfo w;
    CHECK(wavParse(h, sizeof h, &w));
    CHECK(wavNeedsRepair(w, 44 + 1000));
    CHECK_EQ(wavDataBytesFor(w, 44 + 1000), 1000u);
    CHECK_EQ(wavDataBytesFor(w, 44 + 1001), 1000u);  // cut mid-sample: whole samples only
    CHECK_EQ(wavDataBytesFor(w, 30), 0u);            // cut inside the header
    CHECK_EQ(wavDataBytesFor(w, 44), 0u);
    wavHeader(h, 16000, 1, 1000);  // patched
    CHECK(wavParse(h, sizeof h, &w));
    CHECK(!wavNeedsRepair(w, 44 + 1000));
    w.channels = 2;  // stereo: whole frames of 4 bytes
    w.dataBytes = 0;
    CHECK_EQ(wavDataBytesFor(w, 44 + 1003), 1000u);
}

TEST(sound_memo_names)
{
    char n[40];
    CHECK(memoName(n, sizeof n, 2026, 10, 26, 9, 5, 1));
    CHECK_EQ(std::string(n), std::string("2026-10-26 09-05.wav"));
    CHECK(memoName(n, sizeof n, 2026, 10, 26, 9, 5, 2));
    CHECK_EQ(std::string(n), std::string("2026-10-26 09-05 (2).wav"));
    CHECK(!memoName(n, 10, 2026, 10, 26, 9, 5, 1));
}

TEST(sound_fir_response)
{
    CHECK(std::fabs(responseDb(0)) < 0.01);
    for (double hz = 100; hz <= 5500; hz += 100) CHECK(std::fabs(responseDb(hz)) < 0.1);
    CHECK(responseDb(6000) > -1.0);
    double worst = -200;
    for (double hz = 8000; hz <= 24000; hz += 25) worst = std::max(worst, responseDb(hz));
    CHECK(worst < -58.0);
    std::printf("    fir: 6 kHz %.2f dB, worst from 8 kHz %.1f dB\n", responseDb(6000), worst);
}

TEST(sound_decimate_and_upsample)
{
    // 1 kHz at 48 kHz, fed in odd chunk sizes: 16 kHz out, the same level.
    const int n = 48000;
    std::vector<float> in(n);
    for (int i = 0; i < n; ++i) in[i] = 10000.0f * std::sin(2 * M_PI * 1000.0 * i / 48000);
    Decimator3 d;
    std::vector<int16_t> out(n / 3 + 8);
    int made = 0;
    for (int at = 0, step = 7; at < n; at += step, step = step % 13 + 5)
        made += d.process(in.data() + at, std::min(step, n - at), out.data() + made);
    CHECK_EQ(made, n / 3);
    out.resize(made);
    CHECK(std::fabs(rms(out, 200) - 10000 / std::sqrt(2.0)) < 30);

    // 10 kHz at 48 kHz must not come through (it would alias to 6 kHz).
    for (int i = 0; i < n; ++i) in[i] = 10000.0f * std::sin(2 * M_PI * 10000.0 * i / 48000);
    Decimator3 d2;
    std::vector<int16_t> al(n / 3 + 8);
    al.resize(d2.process(in.data(), n, al.data()));
    CHECK(rms(al, 200) < 10000 / std::sqrt(2.0) * 0.0013);  // < -58 dB

    // Back up: 16 kHz -> 48 kHz keeps a 1 kHz tone's level and length.
    Upsampler3 u;
    std::vector<int16_t> up(out.size() * 3);
    u.process(out.data(), (int)out.size(), up.data());
    CHECK(std::fabs(rms(up, 600) - 10000 / std::sqrt(2.0)) < 40);

    // Full-scale square wave: clipped, never wrapped.
    std::vector<float> sq(4800);
    for (size_t i = 0; i < sq.size(); ++i) sq[i] = (i / 24) % 2 ? 32767.0f : -32768.0f;
    Decimator3 d3;
    std::vector<int16_t> so(sq.size() / 3 + 2);
    so.resize(d3.process(sq.data(), (int)sq.size(), so.data()));
    // The filter rings past full scale at each edge: that must clip at the
    // rails, not wrap to the other sign (a jump of ~65535 between samples).
    int maxJump = 0, top = 0;
    for (size_t i = 40; i < so.size(); ++i) {
        maxJump = std::max(maxJump, std::abs((int)so[i] - (int)so[i - 1]));
        top = std::max(top, (int)so[i]);
    }
    CHECK_EQ(top, 32767);
    CHECK(maxJump < 50000);
}

TEST(sound_linear_resampler)
{
    LinearResampler r(44100);
    std::vector<int16_t> in(44100), out(48000 + 4);
    for (size_t i = 0; i < in.size(); ++i) in[i] = (int16_t)(8000 * std::sin(2 * M_PI * 440.0 * i / 44100));
    int made = 0;
    for (size_t at = 0; at < in.size(); at += 1000)
        made += r.process(in.data() + at, (int)std::min<size_t>(1000, in.size() - at), out.data() + made);
    CHECK(std::abs(made - 48000) <= 2);
    // Zero crossings: 440 a second, so the pitch is right (not 8.8 % sharp).
    int crossings = 0;
    for (int i = 1; i < made; ++i) crossings += (out[i - 1] < 0) != (out[i] < 0);
    CHECK(std::abs(crossings - 880) <= 2);
}

TEST(sound_mix_and_level)
{
    const int16_t tdm[] = {1000, 30000, 3000, 5, -2000, 30000, -4000, 5};
    float m[2];
    mixMics(tdm, 2, m);
    CHECK_EQ(m[0], 2000.0f);
    CHECK_EQ(m[1], -3000.0f);
    std::vector<int16_t> s(480);
    CHECK_EQ(levelDb(s.data(), (int)s.size()), -120.0f);
    for (size_t i = 0; i < s.size(); ++i) s[i] = (i & 1) ? 16384 : -16384;
    CHECK(std::fabs(levelDb(s.data(), (int)s.size()) + 6.02f) < 0.05f);
    CHECK(std::fabs(peakDb(s.data(), (int)s.size()) + 6.02f) < 0.05f);
}

TEST(sound_ring)
{
    std::vector<int16_t> store(16);
    Ring r;
    r.init(store.data(), 16);
    int16_t in[40], out[40];
    for (int i = 0; i < 40; ++i) in[i] = (int16_t)i;
    CHECK_EQ(r.push(in, 10), 10u);
    CHECK_EQ(r.push(in + 10, 10), 6u);  // full: the overrun is the caller's to count
    CHECK_EQ(r.space(), 0u);
    CHECK_EQ(r.pop(out, 4), 4u);
    CHECK_EQ(out[3], 3);
    CHECK_EQ(r.push(in + 16, 4), 4u);  // wraps
    CHECK_EQ(r.available(), 16u);
    CHECK_EQ(r.pop(out, 40), 16u);
    for (int i = 0; i < 16; ++i) CHECK_EQ(out[i], (int16_t)(i + 4));
    CHECK_EQ(r.pop(out, 1), 0u);
}
