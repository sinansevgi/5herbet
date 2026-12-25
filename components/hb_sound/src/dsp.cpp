#include "hb_sound.h"

#include <cmath>

namespace hb::sound {

namespace {

// I0, the zeroth-order modified Bessel function (Kaiser window), by series.
double besselI0(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 32; ++k) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

// A Kaiser-windowed sinc low-pass at 48 kHz: cut-off 7 kHz (half-way
// through the 6–8 kHz transition), beta 6 (~63 dB stop band). Normalised to
// unit DC gain. Built once.
struct Fir {
    float taps[kFirTaps];
    Fir()
    {
        const double fc = 7000.0 / kOutRate, beta = 6.0, mid = (kFirTaps - 1) / 2.0;
        double sum = 0;
        double t[kFirTaps];
        for (int i = 0; i < kFirTaps; ++i) {
            const double x = i - mid;
            const double sinc = x == 0 ? 2 * fc : std::sin(2 * M_PI * fc * x) / (M_PI * x);
            const double r = x / mid;
            t[i] = sinc * besselI0(beta * std::sqrt(1 - r * r)) / besselI0(beta);
            sum += t[i];
        }
        for (int i = 0; i < kFirTaps; ++i) taps[i] = (float)(t[i] / sum);
    }
};

const Fir &fir()
{
    static const Fir f;
    return f;
}

int16_t clamp16(float v)
{
    if (v > 32767.0f) return 32767;
    if (v < -32768.0f) return -32768;
    return (int16_t)std::lrintf(v);
}

}  // namespace

const float *firTaps() { return fir().taps; }

void mixMics(const int16_t *tdm, int frames, float *out)
{
    for (int i = 0; i < frames; ++i) {
        const int16_t *f = tdm + i * kTdmSlots;
        out[i] = 0.5f * ((float)f[kMicSlotA] + (float)f[kMicSlotB]);
    }
}

float levelDb(const int16_t *p, int n)
{
    if (n <= 0) return -120;
    double sum = 0;
    for (int i = 0; i < n; ++i) sum += (double)p[i] * p[i];
    const double rms = std::sqrt(sum / n);
    return rms < 1e-3 ? -120.0f : (float)(20 * std::log10(rms / 32768.0));
}

float peakDb(const int16_t *p, int n)
{
    int peak = 0;
    for (int i = 0; i < n; ++i) {
        const int a = p[i] < 0 ? -(int)p[i] : p[i];
        if (a > peak) peak = a;
    }
    return peak == 0 ? -120.0f : (float)(20 * std::log10(peak / 32768.0));
}

Decimator3::Decimator3() { fir(); }

int Decimator3::process(const float *in, int n, int16_t *out)
{
    const float *taps = fir().taps;
    int made = 0;
    for (int i = 0; i < n; ++i) {
        hist_[pos_] = in[i];
        pos_ = (pos_ + 1) & (kHist - 1);
        if (phase_ > 0) {
            --phase_;
            continue;
        }
        phase_ = 2;
        float acc = 0;
        int k = pos_ - 1;  // the newest sample
        for (int t = 0; t < kFirTaps; ++t, --k) acc += taps[t] * hist_[k & (kHist - 1)];
        out[made++] = clamp16(acc);
    }
    return made;
}

Upsampler3::Upsampler3() { fir(); }

void Upsampler3::process(const int16_t *in, int n, int16_t *out)
{
    // Zero-stuffing by 3 then the low-pass, done polyphase: output phase p
    // uses taps p, p+3, p+6, … against the input history; gain 3 restores
    // the level the zeros took away.
    const float *taps = fir().taps;
    for (int i = 0; i < n; ++i) {
        hist_[pos_] = (float)in[i];
        pos_ = (pos_ + 1) & (kHist - 1);
        for (int p = 0; p < 3; ++p) {
            float acc = 0;
            int k = pos_ - 1;
            for (int t = p; t < kFirTaps; t += 3, --k) acc += taps[t] * hist_[k & (kHist - 1)];
            out[3 * i + p] = clamp16(3.0f * acc);
        }
    }
}

LinearResampler::LinearResampler(uint32_t inRate)
    : step_((uint32_t)(((uint64_t)inRate << 16) / kOutRate))
{
}

int LinearResampler::process(const int16_t *in, int n, int16_t *out)
{
    int made = 0;
    for (int i = 0; i < n; ++i) {
        if (!primed_) {
            prev_ = in[i];
            primed_ = true;
            continue;
        }
        // Outputs that fall between prev_ and in[i].
        while (frac_ < 0x10000) {
            const int32_t a = prev_, b = in[i];
            out[made++] = (int16_t)(a + (((b - a) * (int32_t)frac_) >> 16));
            frac_ += step_;
        }
        frac_ -= 0x10000;
        prev_ = in[i];
    }
    return made;
}

void Ring::init(int16_t *buf, uint32_t capacity)
{
    buf_ = buf;
    mask_ = capacity - 1;
    clear();
}

void Ring::clear()
{
    head_.store(0);
    tail_.store(0);
}

uint32_t Ring::available() const { return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_relaxed); }

uint32_t Ring::space() const
{
    return mask_ + 1 - (head_.load(std::memory_order_relaxed) - tail_.load(std::memory_order_acquire));
}

uint32_t Ring::push(const int16_t *p, uint32_t n)
{
    const uint32_t h = head_.load(std::memory_order_relaxed);
    const uint32_t free = mask_ + 1 - (h - tail_.load(std::memory_order_acquire));
    if (n > free) n = free;
    for (uint32_t i = 0; i < n; ++i) buf_[(h + i) & mask_] = p[i];
    head_.store(h + n, std::memory_order_release);
    return n;
}

uint32_t Ring::pop(int16_t *p, uint32_t n)
{
    const uint32_t t = tail_.load(std::memory_order_relaxed);
    const uint32_t have = head_.load(std::memory_order_acquire) - t;
    if (n > have) n = have;
    for (uint32_t i = 0; i < n; ++i) p[i] = buf_[(t + i) & mask_];
    tail_.store(t + n, std::memory_order_release);
    return n;
}

}  // namespace hb::sound
