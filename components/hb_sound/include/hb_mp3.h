#pragma once

// MP3 frame headers and the frame index (docs/apps/listen.md "Download",
// LESSONS I49). Pure, host-tested. The index is built by a streaming scanner
// fed the file's bytes in any chunk sizes (from a file, or as a download
// arrives); seek and resume then land on an exact frame.
//
// It lives beside the WAV maths in hb_sound because hb_audio (a service)
// seeks with it and services do not include domains (PROJECT.md §4).

#include <cstddef>
#include <cstdint>

namespace hb::sound::mp3 {

struct Header {
    uint32_t bytes = 0;    // the whole frame, header included
    uint16_t samples = 0;  // per channel: 1152 (MPEG-1) or 576 (MPEG-2 / 2.5)
    uint32_t rate = 0;     // Hz
    uint8_t channels = 0;  // 1 or 2
    uint16_t kbps = 0;
};

// An MPEG-1/2/2.5 Layer III frame header in p[0..3]; free-format and
// reserved values are refused.
bool parseHeader(const uint8_t *p, Header *h);

// The size of an ID3v2 tag at p (10 header bytes needed), footer included;
// 0 when p does not start one.
uint32_t id3v2Size(const uint8_t *p, size_t n);

// Streaming scanner. Keeps the byte offset of every `every`-th frame in the
// caller's array; when the array fills, every other entry is dropped and
// `every` doubles, so any length fits. Junk between frames (tags, a cut
// download) is skipped by resyncing on the next header that matches the
// first frame's rate and layout.
class Scanner {
public:
    Scanner(uint32_t *offsets, uint32_t capacity, uint32_t every = 16);

    void feed(const uint8_t *p, size_t n);

    uint64_t frames() const { return frames_; }
    uint32_t rate() const { return rate_; }
    uint8_t channels() const { return channels_; }
    uint16_t samplesPerFrame() const { return spf_; }
    uint32_t every() const { return every_; }
    uint32_t entries() const { return count_; }
    uint32_t durationMs() const;
    uint64_t bytesSeen() const { return pos_; }

    // Where to start for `ms`: the indexed frame at or before it (`offset`)
    // and how many frames to step over from there by their headers
    // (`skipFrames`) to reach the frame holding `ms`, which starts at
    // `startMs`. False before the first frame was seen.
    bool seek(uint32_t ms, uint32_t *offset, uint32_t *skipFrames, uint32_t *startMs) const;

private:
    void frame(uint64_t at, const Header &h);

    uint32_t *off_;
    uint32_t cap_;
    uint32_t every_;
    uint32_t count_ = 0;
    uint64_t frames_ = 0;
    uint32_t rate_ = 0;
    uint8_t channels_ = 0;
    uint16_t spf_ = 0;

    uint64_t pos_ = 0;   // bytes fed so far
    uint64_t skip_ = 0;  // bytes still to pass (a frame's body, a tag)
    uint8_t hdr_[10];
    uint8_t have_ = 0;   // bytes in hdr_
    bool started_ = false;  // the ID3v2 check at the start is done
};

}  // namespace hb::sound::mp3
