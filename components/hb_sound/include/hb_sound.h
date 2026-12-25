#pragma once

// hb_sound — shared pure audio maths (docs/apps/record.md). No ESP-IDF, no
// FreeRTOS, no file I/O; host-tested. Everything here works on 16-bit PCM
// and on the device's one output rate, 48 kHz (LESSONS F30).

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace hb::sound {

constexpr uint32_t kOutRate = 48000;   // the codec's only rate
constexpr uint32_t kMemoRate = 16000;  // voice memos

// ---- WAV -----------------------------------------------------------------------------------

constexpr size_t kWavHeaderBytes = 44;  // what wavHeader writes

struct WavInfo {
    uint16_t format = 0;     // 1 = PCM
    uint16_t channels = 0;
    uint32_t rate = 0;
    uint16_t bits = 0;
    uint32_t dataOffset = 0;  // where the samples start
    uint32_t dataBytes = 0;   // as the header says
};

// A canonical 44-byte PCM 16-bit header for `dataBytes` of samples.
void wavHeader(uint8_t out[kWavHeaderBytes], uint32_t rate, uint16_t channels, uint32_t dataBytes);

// Parses the start of a file (`n` bytes; 512 is plenty for what real
// recorders write). False if it is not RIFF/WAVE or no fmt and data chunk
// header is found within `n`.
bool wavParse(const uint8_t *p, size_t n, WavInfo *out);

// Played here: PCM 16-bit, 1 or 2 channels, 8–48 kHz.
bool wavPlayable(const WavInfo &w);

// The data size a file of `fileBytes` really holds (a recording cut by a
// power loss has the sizes of its last patch): the bytes after dataOffset,
// whole frames only.
uint32_t wavDataBytesFor(const WavInfo &w, uint64_t fileBytes);

// The header disagrees with the file (needs the sizes rewritten).
bool wavNeedsRepair(const WavInfo &w, uint64_t fileBytes);

uint32_t wavDurationMs(const WavInfo &w);

// ---- names -----------------------------------------------------------------------------------

// "2026-10-26 10-42.wav" (FAT refuses ':'); `copy` > 1 adds " (copy)".
// Returns false if `n` is too small.
bool memoName(char *out, size_t n, int year, int month, int day, int hour, int minute, int copy);

// ---- signal --------------------------------------------------------------------------------

// The two microphone slots of the ES7210's 4-slot TDM frame, averaged
// (HARDWARE.md "Audio": slots 0 and 2 are MIC1 / MIC2, slot 1 the speaker
// reference, slot 3 unconnected).
constexpr int kTdmSlots = 4;
constexpr int kMicSlotA = 0, kMicSlotB = 2;
void mixMics(const int16_t *tdm, int frames, float *out);

// RMS level in dBFS of 16-bit samples; -120 for silence.
float levelDb(const int16_t *p, int n);
// Peak in dBFS; -120 for silence.
float peakDb(const int16_t *p, int n);

// 48 kHz -> 16 kHz. A windowed-sinc low-pass (flat to 6 kHz, >= 60 dB down
// from 8 kHz) evaluated at every third input. Keeps its history between
// calls, so a stream can be fed in any chunk size.
class Decimator3 {
public:
    Decimator3();
    // Consumes `n` inputs; writes up to n/3 + 1 outputs; returns how many.
    int process(const float *in, int n, int16_t *out);

private:
    static constexpr int kHist = 128;  // >= taps, power of two
    float hist_[kHist] = {};
    int pos_ = 0;    // next write index in hist_
    int phase_ = 0;  // inputs until the next output
};

// 16 kHz -> 48 kHz: three outputs per input through the same low-pass
// (polyphase), mono in, mono out.
class Upsampler3 {
public:
    Upsampler3();
    // Consumes `n` inputs; writes 3n outputs.
    void process(const int16_t *in, int n, int16_t *out);

private:
    static constexpr int kHist = 64;  // >= taps / 3, power of two
    float hist_[kHist] = {};
    int pos_ = 0;
};

// Any rate -> 48 kHz by linear interpolation (WAVs that are not 16 kHz; a
// rare case, so plain). Mono in, mono out.
class LinearResampler {
public:
    explicit LinearResampler(uint32_t inRate);
    // Consumes `n` inputs; writes up to n * 48000 / inRate + 1 outputs; returns how many.
    int process(const int16_t *in, int n, int16_t *out);

private:
    uint32_t step_;     // input per output, 16.16 fixed point
    uint32_t frac_ = 0; // position between prev_ and the next input, 16.16
    int16_t prev_ = 0;
    bool primed_ = false;
};

// ---- the ring between two tasks (LESSONS F31) --------------------------------------------

// One producer task, one consumer task, 16-bit samples, no locks. The
// storage is the caller's (PSRAM). Each side polls; neither ever blocks.
class Ring {
public:
    void init(int16_t *buf, uint32_t capacity);  // capacity: a power of two
    void clear();                                // only while neither side runs
    uint32_t available() const;                  // samples to pop
    uint32_t space() const;                      // samples that fit
    uint32_t push(const int16_t *p, uint32_t n); // returns how many went in
    uint32_t pop(int16_t *p, uint32_t n);        // returns how many came out

private:
    int16_t *buf_ = nullptr;
    uint32_t mask_ = 0;
    std::atomic<uint32_t> head_{0}, tail_{0};  // free-running; head written by push, tail by pop
};

// The filter both 3:1 converters use (odd length, unit DC gain at 48 kHz).
constexpr int kFirTaps = 97;
const float *firTaps();

}  // namespace hb::sound
