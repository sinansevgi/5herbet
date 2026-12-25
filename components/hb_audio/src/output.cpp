// The speaker: one stream through a PSRAM ring (a source task fills it from
// the file, an output task drains it to I2S — LESSONS F31), and alert tones
// mixed into that stream rather than written by a second writer (F32). With
// nothing playing, a tone is written directly. Both tasks exist only while
// they work; the output task lingers 10 s after the last sample.

#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "decoder/impl/esp_mp3_dec.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hb_audio.h"
#include "hb_board.h"
#include "hb_mp3.h"
#include "hb_sound.h"

// esp_audio_codec allocates through these weak hooks (plain malloc, so its
// blocks under 16 KB landed in internal SRAM: 28 KB for the MP3 decoder,
// measured 2026-12-19). Its state goes to PSRAM instead; internal only if
// PSRAM is out. Prototypes as the library's own definitions take them.
extern "C" {
void *media_lib_module_malloc(const char *, size_t size)
{
    return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
}
void *media_lib_module_calloc(const char *, size_t n, size_t size)
{
    return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
}
void *media_lib_module_realloc(const char *, void *p, size_t size)
{
    return heap_caps_realloc_prefer(p, size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
}
void media_lib_free(void *p)
{
    heap_caps_free(p);
}
}

namespace hb::audio {

namespace {

const char *TAG = "audio";

constexpr int kChunk = 480;                  // frames per write: 10 ms
constexpr uint32_t kRingSamples = 1u << 17;  // 131072 samples: 1.4 s of stereo
constexpr int kSrcFrames = 512;              // file frames per read
constexpr int kSrcOutMax = kSrcFrames * 6 + 8;  // 8 kHz -> 48 kHz is the largest step
constexpr int kLingerMs = 10000;

SemaphoreHandle_t s_lock = nullptr;   // state, the ring's pop side, task handles
SemaphoreHandle_t s_write = nullptr;  // the one writer to I2S
SemaphoreHandle_t s_toneLock = nullptr;

hb::sound::Ring s_ring;
int16_t *s_ringBuf = nullptr;

TaskHandle_t s_outTask = nullptr, s_srcTask = nullptr;
std::atomic<bool> s_srcStop{false}, s_srcDone{true};

std::atomic<Play> s_state{Play::Stopped};
std::atomic<uint64_t> s_outFrames{0};  // written since s_fromMs
uint32_t s_fromMs = 0, s_lenMs = 0;
bool s_ended = false, s_failed = false;
char s_path[160] = {};
int s_volume = 60;
hb::sound::WavInfo s_wav;  // the stream's rate and channels (an MP3's too)

// What the source task reads: a WAV's samples, or MP3 frames it decodes.
enum class Kind : uint8_t { Wav, Mp3 };
Kind s_kind = Kind::Wav;
uint32_t s_reqFromMs = 0;            // MP3: where to start, resolved by the task
std::atomic<bool> s_loading{false};  // MP3: the frame index is being built

// The MP3 frame index of the last file played (docs/apps/listen.md): built
// by the source task, kept while the same file plays so a seek is instant.
constexpr uint32_t kIndexCap = 32768;  // entries, 128 KB of PSRAM; halves its step when full
uint32_t *s_idxBuf = nullptr;
hb::sound::mp3::Scanner *s_idx = nullptr;
char s_idxPath[160] = {};
long s_idxSize = -1;
bool s_idxDone = false;              // the whole file is scanned
constexpr size_t kMp3In = 16384;     // compressed bytes waiting for the decoder
constexpr size_t kScanChunk = 32768; // read per index step: ~20 ms of card time
constexpr size_t kMp3Pcm = 1152 * 2;  // one frame, stereo
uint8_t *s_mp3In = nullptr;
uint8_t *s_scanBuf = nullptr;
int16_t *s_mp3Pcm = nullptr;

// A tone being mixed into the stream (owned by playTone, which waits).
struct ToneJob {
    const int16_t *buf;
    int frames;
    int pos;
    int volume;
    SemaphoreHandle_t done;
};
std::atomic<ToneJob *> s_tone{nullptr};
int16_t *s_toneBuf = nullptr;
SemaphoreHandle_t s_toneDone = nullptr;

// ---- the output task ----------------------------------------------------------------------------

int16_t s_mix[kChunk * 2];

void outputTask(void *)
{
    int idleMs = 0;
    bool toneVolume = false;  // the hardware volume is the tone's
    for (;;) {
        ToneJob *tone = s_tone.load();
        int frames = 0;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const bool playing = s_state.load() == Play::Playing;
        const uint32_t have = s_ring.available() / 2;
        if (playing && have == 0 && s_srcDone.load()) {  // the end of the file
            s_state = Play::Stopped;
            s_ended = !s_failed;
        }
        if (playing && (have >= (uint32_t)kChunk || (s_srcDone.load() && have > 0)))
            frames = (int)s_ring.pop(s_mix, (uint32_t)(have < (uint32_t)kChunk ? have : kChunk) * 2) / 2;
        if (frames == 0 && tone == nullptr && idleMs >= kLingerMs && s_state.load() != Play::Playing) {
            s_outTask = nullptr;
            xSemaphoreGive(s_lock);
            break;
        }
        xSemaphoreGive(s_lock);

        if (frames == 0 && tone == nullptr) {  // nothing to play now: poll (F31)
            vTaskDelay(pdMS_TO_TICKS(5));
            idleMs += 5;
            continue;
        }
        idleMs = 0;
        if (tone != nullptr) {
            // Ducked stream (a quarter) plus the tone, a full chunk.
            if (!toneVolume) {
                hb::board::setVolume(tone->volume);
                toneVolume = true;
            }
            for (int i = 0; i < kChunk * 2; ++i) {
                const int32_t s = i < frames * 2 ? s_mix[i] / 4 : 0;
                const int k = tone->pos * 2 + i;
                const int32_t t = k < tone->frames * 2 ? tone->buf[k] : 0;
                const int32_t v = s + t;
                s_mix[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            }
            const int streamFrames = frames;
            frames = kChunk;
            tone->pos += kChunk;
            xSemaphoreTake(s_write, portMAX_DELAY);
            hb::board::audioWrite(s_mix, (size_t)frames);
            xSemaphoreGive(s_write);
            s_outFrames += (uint64_t)streamFrames;
            if (tone->pos >= tone->frames) {
                s_tone = nullptr;
                hb::board::setVolume(s_volume);
                toneVolume = false;
                xSemaphoreGive(tone->done);
            }
            continue;
        }
        xSemaphoreTake(s_write, portMAX_DELAY);
        hb::board::audioWrite(s_mix, (size_t)frames);
        xSemaphoreGive(s_write);
        s_outFrames += (uint64_t)frames;
    }
    vTaskDelete(nullptr);
}

// With s_lock held.
bool ensureOutputTask()
{
    if (s_outTask != nullptr) return true;
    // 4 KB: the codec write and the volume's I2C transfer.
    return xTaskCreatePinnedToCore(outputTask, "aud_out", 4096, nullptr, 7, &s_outTask, 0) == pdPASS;
}

// ---- the source task ----------------------------------------------------------------------------

int16_t *s_srcIn = nullptr;            // kSrcFrames * 2
int16_t *s_srcCh[2] = {nullptr, nullptr};  // one channel, then converted
int16_t *s_srcOut = nullptr;           // kSrcOutMax * 2, interleaved
hb::sound::Upsampler3 s_up[2];
hb::sound::LinearResampler s_lin[2] = {hb::sound::LinearResampler(48000), hb::sound::LinearResampler(48000)};
FILE *s_file = nullptr;

// One channel at the file's rate -> 48 kHz; returns the frames made.
int convert(int ch, const int16_t *in, int n, int16_t *out)
{
    if (s_wav.rate == hb::sound::kOutRate) {
        memcpy(out, in, (size_t)n * sizeof(int16_t));
        return n;
    }
    if (s_wav.rate == hb::sound::kMemoRate) {
        s_up[ch].process(in, n, out);
        return n * 3;
    }
    return s_lin[ch].process(in, n, out);
}

// Pushes `frames` interleaved frames at the stream's rate, as 48 kHz stereo,
// in slices the conversion buffers hold.
void pushFrames(const int16_t *in, int frames)
{
    const int chans = s_wav.channels;
    for (int at = 0; at < frames; at += kSrcFrames) {
        const int got = frames - at < kSrcFrames ? frames - at : kSrcFrames;
        int made = 0;
        for (int ch = 0; ch < chans; ++ch) {
            for (int i = 0; i < got; ++i) s_srcCh[0][i] = in[(at + i) * chans + ch];
            made = convert(ch, s_srcCh[0], got, s_srcCh[1]);
            for (int i = 0; i < made; ++i) s_srcOut[i * 2 + ch] = s_srcCh[1][i];
        }
        if (chans == 1)
            for (int i = 0; i < made; ++i) s_srcOut[i * 2 + 1] = s_srcOut[i * 2];
        s_ring.push(s_srcOut, (uint32_t)made * 2);
    }
}

// False on a read error.
bool wavSource()
{
    const int chans = s_wav.channels;
    bool failed = false;
    while (!s_srcStop.load()) {
        if (s_ring.space() < (uint32_t)kSrcOutMax * 2) {  // full: poll (F31)
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        const size_t got = fread(s_srcIn, (size_t)chans * 2, kSrcFrames, s_file);
        if (got == 0) {
            failed = ferror(s_file) != 0;
            break;
        }
        pushFrames(s_srcIn, (int)got);
    }
    return !failed;
}

// The index scan reads the file on a handle of its own, a chunk at a time:
// before playing only as far as the start point, then while the ring is full.
// read() into PSRAM gets ~4.7 MB/s from the card (fread: ~1.5), so a 30 MB
// podcast takes ~6 s to scan whole: sound must not wait for it (2026-12-19).
struct IndexScan {
    // A POSIX fd, not a FILE: a second FILE made newlib allocate a block of
    // FILE structs it never frees, splitting internal SRAM's largest block
    // (152 -> 144 KB, 2026-12-19).
    int fd = -1;

    // One chunk; false when the scan is complete (or failed, or not running).
    bool step()
    {
        if (fd < 0) return false;
        const ssize_t n = read(fd, s_scanBuf, kScanChunk);
        if (n > 0) {
            s_idx->feed(s_scanBuf, (size_t)n);
        } else {
            if (n == 0) {
                s_idxDone = true;
                ESP_LOGI(TAG, "%s: %u frames, %u Hz, %u ch, %u ms (index every %u frames)", s_path,
                         (unsigned)s_idx->frames(), (unsigned)s_idx->rate(), (unsigned)s_idx->channels(),
                         (unsigned)s_idx->durationMs(), (unsigned)s_idx->every());
            } else {
                ESP_LOGE(TAG, "%s: read failed while indexing", s_path);
            }
            close(fd);
            fd = -1;
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_lenMs = lengthMs();
        s_loading = !s_idxDone;
        xSemaphoreGive(s_lock);
        return fd >= 0;
    }

    // The length so far: exact once done, else extrapolated by bytes.
    uint32_t lengthMs() const
    {
        const uint32_t ms = s_idx->durationMs();
        const uint64_t seen = s_idx->bytesSeen();
        if (s_idxDone || seen == 0 || s_idxSize <= 0) return ms;
        return (uint32_t)((uint64_t)ms * (uint64_t)s_idxSize / seen);
    }

    ~IndexScan()
    {
        if (fd >= 0) close(fd);
    }
};

// Decodes from the frame holding s_reqFromMs to the end. False on an error
// that stopped it.
bool mp3Source()
{
    struct stat st;
    if (stat(s_path, &st) != 0) return false;
    IndexScan scan;
    if (strcmp(s_idxPath, s_path) != 0 || s_idxSize != (long)st.st_size) {  // a new file: a new index
        s_idx = new (s_idx) hb::sound::mp3::Scanner(s_idxBuf, kIndexCap, 16);
        s_idxDone = false;
        snprintf(s_idxPath, sizeof s_idxPath, "%s", s_path);
        s_idxSize = (long)st.st_size;
    }
    if (!s_idxDone) {  // carry on from where the last scan of this file stopped
        scan.fd = open(s_path, O_RDONLY);
        if (scan.fd < 0 || lseek(scan.fd, (off_t)s_idx->bytesSeen(), SEEK_SET) < 0) return false;
    }
    // Scanned past the start point (by a second, so the frame is whole) or to the end.
    while (!s_srcStop.load() && (s_idx->frames() == 0 || s_idx->durationMs() < s_reqFromMs + 1000) && scan.step()) {
    }
    if (s_srcStop.load()) return true;
    if (s_idx->frames() == 0) {
        ESP_LOGE(TAG, "%s: no MP3 frames", s_path);
        return false;
    }
    uint32_t off = 0, skip = 0, startMs = 0;
    s_idx->seek(s_reqFromMs, &off, &skip, &startMs);
    if (fseek(s_file, (long)off, SEEK_SET) != 0) return false;
    for (uint32_t i = 0; i < skip; ++i) {  // step over frames by their headers
        uint8_t h4[4];
        hb::sound::mp3::Header h;
        if (fread(h4, 1, 4, s_file) != 4 || !hb::sound::mp3::parseHeader(h4, &h)) break;
        if (fseek(s_file, (long)h.bytes - 4, SEEK_CUR) != 0) break;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_wav.rate = s_idx->rate();
    s_wav.channels = s_idx->channels();
    s_lenMs = scan.lengthMs();
    s_loading = !s_idxDone;
    s_fromMs = startMs;
    s_outFrames = 0;
    for (int ch = 0; ch < 2; ++ch) {
        s_up[ch] = hb::sound::Upsampler3();
        s_lin[ch] = hb::sound::LinearResampler(s_wav.rate);
    }
    xSemaphoreGive(s_lock);

    void *dec = nullptr;
    // Its state is in PSRAM: 72 B internal (measured 2026-12-19).
    if (esp_mp3_dec_open(nullptr, 0, &dec) != ESP_AUDIO_ERR_OK || dec == nullptr) {
        ESP_LOGE(TAG, "mp3 decoder: no memory");
        return false;
    }
    const uint32_t outMax = (uint32_t)s_idx->samplesPerFrame() * hb::sound::kOutRate / s_wav.rate + 16;
    size_t have = 0;
    bool eof = false, failed = false;
    int bad = 0;
    uint32_t decoded = 0;
    while (!s_srcStop.load()) {
        if (s_ring.space() < outMax * 2) {  // full: index a chunk, or poll (F31)
            if (!scan.step()) vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (!eof && have < kMp3In / 2) {
            const size_t n = fread(s_mp3In + have, 1, kMp3In - have, s_file);
            if (n == 0) {
                eof = true;
                failed = ferror(s_file) != 0;
            }
            have += n;
        }
        if (have == 0) break;
        esp_audio_dec_in_raw_t raw = {s_mp3In, (uint32_t)have, 0, ESP_AUDIO_DEC_RECOVERY_NONE};
        esp_audio_dec_out_frame_t out = {(uint8_t *)s_mp3Pcm, (uint32_t)(kMp3Pcm * 2), 0, 0};
        esp_audio_dec_info_t info = {};
        // 1.4 ms a frame (26 ms of sound) with its state in PSRAM: ~5 % of a core (2026-12-19).
        const esp_audio_err_t err = esp_mp3_dec_decode(dec, &raw, &out, &info);
        size_t used = raw.consumed <= have ? raw.consumed : have;
        if (err == ESP_AUDIO_ERR_OK && out.decoded_size > 0 && info.channel > 0) {
            bad = 0;
            ++decoded;
            pushFrames(s_mp3Pcm, (int)(out.decoded_size / (2u * info.channel)));
        } else if (err != ESP_AUDIO_ERR_OK) {
            if (used == 0) {
                if (eof || have >= kMp3In) used = 1;  // cannot get more: step past the byte
                else continue;                         // read more first
            }
            if (++bad > 64) {
                ESP_LOGE(TAG, "%s: %d bad frames in a row (err %d)", s_path, bad, (int)err);
                failed = true;
                break;
            }
        }
        memmove(s_mp3In, s_mp3In + used, have - used);
        have -= used;
        if (eof && used == 0) break;
    }
    esp_mp3_dec_close(dec);
    // The stream ended before the scan did (a short song): finish it, so the length is exact.
    while (!s_srcStop.load() && scan.step()) {
    }
    ESP_LOGI(TAG, "%s: decoded %u frames%s", s_path, (unsigned)decoded, s_srcStop.load() ? " (stopped)" : "");
    return !failed;
}

void sourceTask(void *)
{
    const bool failed = s_kind == Kind::Mp3 ? !mp3Source() : !wavSource();
    if (s_file != nullptr) fclose(s_file);
    s_file = nullptr;
    if (failed) {
        ESP_LOGE(TAG, "%s: read failed", s_path);
        s_failed = true;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_srcTask = nullptr;
    s_srcDone = true;
    xSemaphoreGive(s_lock);
    vTaskDelete(nullptr);
}

// Ends the source task and empties the ring. Not with s_lock held.
void stopSource()
{
    s_srcStop = true;
    for (int i = 0; i < 200; ++i) {  // it checks between reads: a few ms
        xSemaphoreTake(s_lock, portMAX_DELAY);
        const bool gone = s_srcTask == nullptr;
        xSemaphoreGive(s_lock);
        if (gone) break;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

bool buffers()
{
    if (s_ringBuf != nullptr) return true;
    s_ringBuf = (int16_t *)heap_caps_malloc(kRingSamples * 2, MALLOC_CAP_SPIRAM);
    s_srcIn = (int16_t *)heap_caps_malloc(kSrcFrames * 2 * 2, MALLOC_CAP_SPIRAM);
    s_srcCh[0] = (int16_t *)heap_caps_malloc(kSrcOutMax * 2, MALLOC_CAP_SPIRAM);
    s_srcCh[1] = (int16_t *)heap_caps_malloc(kSrcOutMax * 2, MALLOC_CAP_SPIRAM);
    s_srcOut = (int16_t *)heap_caps_malloc(kSrcOutMax * 2 * 2, MALLOC_CAP_SPIRAM);
    if (s_ringBuf == nullptr || s_srcIn == nullptr || s_srcCh[0] == nullptr || s_srcCh[1] == nullptr ||
        s_srcOut == nullptr) {
        heap_caps_free(s_ringBuf);
        s_ringBuf = nullptr;
        return false;
    }
    s_ring.init(s_ringBuf, kRingSamples);
    return true;
}

bool mp3Buffers()
{
    if (s_idx != nullptr) return true;
    s_idxBuf = (uint32_t *)heap_caps_malloc(kIndexCap * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    s_mp3In = (uint8_t *)heap_caps_malloc(kMp3In, MALLOC_CAP_SPIRAM);
    s_scanBuf = (uint8_t *)heap_caps_malloc(kScanChunk, MALLOC_CAP_SPIRAM);
    s_mp3Pcm = (int16_t *)heap_caps_malloc(kMp3Pcm * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    void *idx = heap_caps_malloc(sizeof(hb::sound::mp3::Scanner), MALLOC_CAP_SPIRAM);
    if (s_idxBuf == nullptr || s_mp3In == nullptr || s_scanBuf == nullptr || s_mp3Pcm == nullptr || idx == nullptr) {
        heap_caps_free(s_idxBuf);
        heap_caps_free(s_mp3In);
        heap_caps_free(s_scanBuf);
        s_scanBuf = nullptr;
        heap_caps_free(s_mp3Pcm);
        heap_caps_free(idx);
        s_idxBuf = nullptr;
        s_mp3In = nullptr;
        s_mp3Pcm = nullptr;
        return false;
    }
    s_idx = new (idx) hb::sound::mp3::Scanner(s_idxBuf, kIndexCap, 16);
    return true;
}

}  // namespace

bool recording();  // capture.cpp

esp_err_t start()
{
    s_lock = xSemaphoreCreateMutex();
    s_write = xSemaphoreCreateMutex();
    s_toneLock = xSemaphoreCreateMutex();
    s_toneDone = xSemaphoreCreateBinary();
    s_toneBuf = (int16_t *)heap_caps_malloc((size_t)hb::board::kToneMaxFrames * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    return s_lock && s_write && s_toneLock && s_toneDone && s_toneBuf ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t playTone(int tone, int volumePercent)
{
    if (s_toneBuf == nullptr) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_toneLock, portMAX_DELAY);
    const int frames = hb::board::renderTone(tone, s_toneBuf);
    esp_err_t err = ESP_OK;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const bool mix = s_outTask != nullptr && s_state.load() == Play::Playing;
    if (mix) {
        static ToneJob job;
        job = {s_toneBuf, frames, 0, volumePercent, s_toneDone};
        s_tone = &job;
    }
    xSemaphoreGive(s_lock);
    if (mix) {
        ESP_LOGI(TAG, "tone %d mixed over %s", tone, s_path);
        if (xSemaphoreTake(s_toneDone, pdMS_TO_TICKS(3000)) != pdTRUE) {
            s_tone = nullptr;  // the output task died under it: give up quietly
            err = ESP_ERR_TIMEOUT;
        }
    } else {
        xSemaphoreTake(s_write, portMAX_DELAY);
        hb::board::setVolume(volumePercent);
        err = hb::board::audioWrite(s_toneBuf, (size_t)frames);
        hb::board::setVolume(s_volume);
        xSemaphoreGive(s_write);
    }
    xSemaphoreGive(s_toneLock);
    if (err != ESP_OK) ESP_LOGE(TAG, "tone %d: %s", tone, esp_err_to_name(err));
    return err;
}

esp_err_t playWav(const char *path, uint32_t fromMs, int volumePercent)
{
    if (s_lock == nullptr) return ESP_ERR_INVALID_STATE;  // before start()
    if (recording()) return ESP_ERR_INVALID_STATE;
    hb::sound::WavInfo w;
    uint64_t bytes = 0;
    esp_err_t err = wavInfo(path, &w, &bytes);
    if (err != ESP_OK) return err;
    if (!hb::sound::wavPlayable(w)) return ESP_ERR_NOT_SUPPORTED;
    if (!buffers()) return ESP_ERR_NO_MEM;

    const bool wasPaused = s_state.load() == Play::Paused && strcmp(path, s_path) == 0;
    stopSource();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state = Play::Stopped;
    s_ring.clear();
    xSemaphoreGive(s_lock);

    // Sizes from the file when the header is stale (a cut memo plays whole).
    w.dataBytes = hb::sound::wavDataBytesFor(w, bytes);
    const uint32_t frameBytes = (uint32_t)w.channels * 2;
    const uint32_t lenMs = hb::sound::wavDurationMs(w);
    if (fromMs >= lenMs) fromMs = 0;
    const uint64_t frame = (uint64_t)fromMs * w.rate / 1000;
    FILE *f = fopen(path, "rb");
    if (f == nullptr || fseek(f, (long)(w.dataOffset + frame * frameBytes), SEEK_SET) != 0) {
        if (f != nullptr) fclose(f);
        s_failed = true;
        return ESP_FAIL;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_kind = Kind::Wav;
    s_wav = w;
    s_file = f;
    snprintf(s_path, sizeof s_path, "%s", path);
    s_fromMs = (uint32_t)(frame * 1000 / w.rate);
    s_lenMs = lenMs;
    s_outFrames = 0;
    s_ended = s_failed = false;
    s_volume = volumePercent;
    for (int ch = 0; ch < 2; ++ch) {
        s_up[ch] = hb::sound::Upsampler3();
        s_lin[ch] = hb::sound::LinearResampler(w.rate);
    }
    s_srcStop = false;
    s_srcDone = false;
    bool ok = xTaskCreatePinnedToCore(sourceTask, "aud_src", 4096, nullptr, 5, &s_srcTask, 0) == pdPASS;
    if (ok) ok = ensureOutputTask();
    if (ok) s_state = wasPaused ? Play::Paused : Play::Playing;
    xSemaphoreGive(s_lock);
    if (!ok) {
        stopSource();
        ESP_LOGE(TAG, "play: no task");
        return ESP_ERR_NO_MEM;
    }
    hb::board::setVolume(volumePercent);
    ESP_LOGI(TAG, "playing %s from %u ms (%u Hz, %u ch, %u ms)", path, (unsigned)s_fromMs, (unsigned)w.rate,
             (unsigned)w.channels, (unsigned)lenMs);
    return ESP_OK;
}

esp_err_t playMp3(const char *path, uint32_t fromMs, int volumePercent)
{
    if (s_lock == nullptr) return ESP_ERR_INVALID_STATE;  // before start()
    if (recording()) return ESP_ERR_INVALID_STATE;
    if (!buffers() || !mp3Buffers()) return ESP_ERR_NO_MEM;
    const bool wasPaused = s_state.load() == Play::Paused && strcmp(path, s_path) == 0;
    stopSource();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state = Play::Stopped;
    s_ring.clear();
    xSemaphoreGive(s_lock);
    // Opened here, read only by the source task (the index scan is long).
    FILE *f = fopen(path, "rb");
    if (f == nullptr) {
        s_failed = true;
        return ESP_FAIL;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_kind = Kind::Mp3;
    s_file = f;
    snprintf(s_path, sizeof s_path, "%s", path);
    const bool same = strcmp(s_idxPath, path) == 0;
    const bool known = s_idxDone && same;
    if (known) s_lenMs = s_idx->durationMs();
    else if (!same) s_lenMs = 0;  // the same file keeps its estimate while the scan goes on
    s_reqFromMs = known && fromMs >= s_lenMs ? 0 : fromMs;
    s_loading = !known;
    s_fromMs = s_reqFromMs;
    s_outFrames = 0;
    s_ended = s_failed = false;
    s_volume = volumePercent;
    s_srcStop = false;
    s_srcDone = false;
    // 6 KB: the MP3 decoder runs on this task; it used 2.3 KB (2026-12-19).
    bool ok = xTaskCreatePinnedToCore(sourceTask, "aud_src", 6144, nullptr, 5, &s_srcTask, 0) == pdPASS;
    if (ok) ok = ensureOutputTask();
    if (ok) s_state = wasPaused ? Play::Paused : Play::Playing;
    xSemaphoreGive(s_lock);
    if (!ok) {
        stopSource();
        ESP_LOGE(TAG, "play: no task");
        return ESP_ERR_NO_MEM;
    }
    hb::board::setVolume(volumePercent);
    ESP_LOGI(TAG, "playing %s from %u ms", path, (unsigned)fromMs);
    return ESP_OK;
}

bool isMp3Path(const char *path)
{
    const size_t n = strlen(path);
    return n > 4 && strcasecmp(path + n - 4, ".mp3") == 0;
}

esp_err_t play(const char *path, uint32_t fromMs, int volumePercent)
{
    return isMp3Path(path) ? playMp3(path, fromMs, volumePercent) : playWav(path, fromMs, volumePercent);
}

void pause(bool paused)
{
    if (s_lock == nullptr) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const Play st = s_state.load();
    if (paused && st == Play::Playing) s_state = Play::Paused;
    else if (!paused && st == Play::Paused) {
        if (ensureOutputTask()) s_state = Play::Playing;
    }
    xSemaphoreGive(s_lock);
}

void stop()
{
    if (s_lock == nullptr) return;
    stopSource();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state = Play::Stopped;
    s_ended = false;
    s_ring.clear();
    xSemaphoreGive(s_lock);
}

void seekBy(int32_t deltaMs)
{
    const PlayStatus st = playStatus();
    if (st.state == Play::Stopped) return;
    int64_t to = (int64_t)st.posMs + deltaMs;
    if (to < 0) to = 0;
    if (to >= st.lenMs) to = st.lenMs > 500 ? st.lenMs - 500 : 0;
    char path[sizeof s_path];
    snprintf(path, sizeof path, "%s", st.path);
    play(path, (uint32_t)to, s_volume);
}

void setVolume(int percent)
{
    s_volume = percent;
    if (s_tone.load() == nullptr) hb::board::setVolume(percent);
}

PlayStatus playStatus()
{
    // Before start() (the shell's status line asks at boot): nothing plays.
    if (s_lock == nullptr) return PlayStatus{};
    PlayStatus st;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    st.state = s_state.load();
    st.lenMs = s_lenMs;
    const uint64_t pos = s_fromMs + s_outFrames.load() * 1000 / hb::sound::kOutRate;
    st.posMs = st.state == Play::Stopped && s_ended ? s_lenMs : (uint32_t)(pos < s_lenMs ? pos : s_lenMs);
    st.ended = s_ended;
    st.failed = s_failed;
    st.loading = s_loading.load();
    memcpy(st.path, s_path, sizeof st.path);
    xSemaphoreGive(s_lock);
    return st;
}

}  // namespace hb::audio

