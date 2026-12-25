#pragma once

// hb_audio — the audio service (docs/apps/record.md; DECISIONS 2026-10-26
// "M9"). It is the only writer to the speaker: one stream (a memo now, an
// episode in Listen) with alert tones mixed into it (LESSONS F32), and the
// memo recorder. Its tasks exist only while they work (F31, PROJECT.md
// §4.3): an output and a source task while playing, a capture and a writer
// task while recording. Calls are safe from any task; none blocks the UI
// except playTone, which no UI code calls.

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "hb_sound.h"

namespace hb::audio {

// Once at boot, after hb::board::audioInit(). Starts no task.
esp_err_t start();

// ---- tones (alerts, alarms) -----------------------------------------------------------------

// Plays an alert tone (0 chime, 1 bell, 2 beeps, 3 rising) at `volume` %
// and returns when it has played. Over a playing stream it is mixed in and
// the stream ducked; otherwise written directly. Any task but the UI's.
esp_err_t playTone(int tone, int volumePercent);

// ---- the stream -----------------------------------------------------------------------------

enum class Play : uint8_t { Stopped, Playing, Paused };

struct PlayStatus {
    Play state = Play::Stopped;
    uint32_t posMs = 0, lenMs = 0;
    bool ended = false;   // the last stop was the end of the file
    bool failed = false;  // the last start or read failed
    bool loading = false; // an MP3's index is still being built: lenMs is an estimate (0 at first)
    char path[160] = {};
};

// Plays a WAV (hb::sound::wavPlayable) from `fromMs`, at `volume` %.
// Replaces what was playing. ESP_ERR_NOT_SUPPORTED for a WAV this cannot
// play, ESP_ERR_INVALID_STATE while recording.
esp_err_t playWav(const char *path, uint32_t fromMs, int volumePercent);
// Plays an MP3 (MPEG-1/2/2.5 Layer III) from `fromMs` (docs/apps/listen.md).
// The file is read only by the source task. It starts at once and builds the
// frame index on the side (kept while the same file plays, so seeking is
// exact and, once built, instant); a start point the index has not reached
// waits for the scan to get there. Replaces what was playing.
esp_err_t playMp3(const char *path, uint32_t fromMs, int volumePercent);
// playMp3 for a .mp3 path, else playWav.
esp_err_t play(const char *path, uint32_t fromMs, int volumePercent);
void pause(bool paused);
void stop();
void seekBy(int32_t deltaMs);  // clamped to the file
void setVolume(int percent);
PlayStatus playStatus();

// ---- recording ------------------------------------------------------------------------------

struct RecStatus {
    bool active = false;   // recording, or still writing out after stop
    bool saving = false;   // stopped, the writer is finishing
    bool failed = false;   // the last recording stopped on an error (saved up to it)
    uint32_t ms = 0;       // recorded so far
    float levelDb = -120;  // the recent peak, for a meter
    uint32_t overruns = 0; // samples lost because the card fell behind
    char path[160] = {};
};

// Starts a 16 kHz mono memo at `path` (a new file). Stops playback first.
// ESP_ERR_NO_MEM without room for the ring, ESP_ERR_INVALID_STATE when
// already recording, ESP_FAIL when the file cannot be created.
esp_err_t recordStart(const char *path);
// Ends the recording; the writer finishes in the background (status.saving).
void recordStop();
RecStatus recordStatus();

// ---- files ----------------------------------------------------------------------------------

// The WAV's header and length (bytes), reading only the first 512 bytes.
esp_err_t wavInfo(const char *path, hb::sound::WavInfo *info, uint64_t *fileBytes);
// Rewrites the RIFF and data sizes of a WAV cut by a power loss so they
// match the file. ESP_OK when it was already right or is now.
esp_err_t wavRepair(const char *path, bool *repaired);

}  // namespace hb::audio
