#pragma once

// The Music folder's rules (docs/apps/listen.md "Music"). Pure, host-tested.
// The folder is the user's: Listen reads it in the order these rules give
// and never writes to it.

#include <cstddef>
#include <cstdint>

namespace hb::listen::music {

// A file Listen plays: .mp3 or .wav, any case; not hidden (a leading '.').
bool playable(const char *name);  // .mp3 / .wav

// The order tracks and folders are listed and played in: case-insensitive,
// with runs of digits compared as numbers ("2 Intro" before "10 Outro",
// "Disc 2" before "Disc 10"); ties broken byte by byte. <0, 0, >0.
int naturalCompare(const char *a, const char *b);

// The name without its extension: "01 Song.mp3" -> "01 Song".
void title(const char *name, char *out, size_t n);

// "4:05", "1:02:03"; "~4:05" when `estimate` (the length is still being
// worked out); "--:--" for an unknown length (0 with estimate).
void formatTime(uint32_t ms, bool estimate, char *out, size_t n);

// `dir` one level up, in `out`; false at `root` (or above it).
bool parent(const char *dir, const char *root, char *out, size_t n);

}  // namespace hb::listen::music
