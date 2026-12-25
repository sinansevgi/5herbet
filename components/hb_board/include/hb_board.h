#pragma once

// hb_board — the machine service that owns the Tab5's buses, IO expanders,
// display, touch and backlight (docs/PROJECT.md §4.1). Apps never call the
// BSP; they come through here.

#include <cstdint>

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "lvgl.h"

namespace hb::board {

// System I²C, IO expanders, charger. Must run before any other board call.
esp_err_t initBus();

// Panel check, MIPI-DSI display, LVGL (task + PPA rotation to 1280×720
// landscape) and the touch input device. Backlight stays off until
// setBrightness().
esp_err_t initDisplay();

i2c_master_bus_handle_t sysBus();
lv_display_t *display();        // nullptr until initDisplay() succeeds
lv_indev_t *touch();            // nullptr if the touch controller failed

// Developer checks: a scripted touch sequence, read by the touch device in
// place of the controller until it ends. Screen coordinates (1280×720
// landscape); each step is held for `ms`. Call on the LVGL task (console
// commands run there). A new script replaces a running one.
struct TouchStep {
    int16_t x, y;
    bool pressed;
    uint16_t ms;
};
void injectTouch(const TouchStep *steps, int count);

// Every finger on the screen at the touch device's last read (up to 10), in
// screen coordinates — LVGL's pointer follows only the first. A copy; LVGL
// task only (the Synth's piano plays chords with it).
struct TouchPoint {
    int16_t x, y;
};
int touchPoints(TouchPoint *out, int max);

// The panel's framebuffer as shown on screen — every layer included — in the
// panel's native orientation: 720×1280 portrait, RGB565 little-endian. The
// CPU cache is synced from memory first. For screen capture; read-only.
esp_err_t framebuffer(const uint16_t **pixels, int *width, int *height);

// 0–100. 0 turns the backlight off.
void setBrightness(int percent);

// Wi-Fi antenna: internal (false) or the external SMA (true) — IO expander
// 0x43 bit 0, RF_PTH (HARDWARE.md §2).
void setExternalAntenna(bool external);

// The EXT5V rail (expander 0x43 bit 2): 5 V to Port A, the M5-Bus and the
// side header — whatever is plugged in there. On at boot. Off and on again
// power-cycles them.
void setExt5V(bool on);
// 5 V on the USB-A port (off at boot; hb_usb's, docs/apps/usb-drives.md).
void setUsb5V(bool on);

// The LVGL mutex. Every lv_* call outside the LVGL task holds it.
bool lock(uint32_t timeoutMs = 0);
void unlock();

class LvglLock {
public:
    LvglLock() { lock(); }
    ~LvglLock() { unlock(); }
    LvglLock(const LvglLock &) = delete;
    LvglLock &operator=(const LvglLock &) = delete;
};

// microSD at kSdMountPoint (FAT, slot 0, 4-bit). No card is a normal state.
constexpr const char *kSdMountPoint = "/sd";

// With no card, or one it cannot read, the Tab5's own memory (partition
// `store`, 8 MB) is mounted at kSdMountPoint in its place, so everything
// above works the same (docs/STORAGE.md).
enum class CardState : uint8_t {
    None,        // no card answered
    Unreadable,  // a card, but no FAT file system on it (exFAT, or damaged)
    Ready,
};
enum class CardJob : uint8_t { None, Prepare, Copy };  // the next start's, once (Key::CardJob)

// `prepare`: a card that cannot be read is formatted (FAT32). A card that can
// be read is never formatted. Without it nothing is ever erased.
esp_err_t mountStorage(bool prepare);
CardState cardState();
bool onInternal();  // the files are in the Tab5's memory
bool sdMounted();   // files can be kept: a card, or the Tab5's memory

// The Tab5's memory beside a mounted card, to copy from it.
constexpr const char *kInternalMountPoint = "/int";
esp_err_t mountInternalAside();
void unmountInternalAside();

// The card's second partition, when it is FAT, is the user's Home, mounted at
// kSdHomeMountPoint (DECISIONS 2026-12-19 "two partitions"); partition 1 keeps
// the device's own files. Without it Home is a folder on partition 1.
constexpr const char *kSdHomeMountPoint = "/sd/Home";
bool homeOnOwnPartition();
// The volume Home lives on, for free space: kSdHomeMountPoint or kSdMountPoint.
const char *homeVolume();
// FatFs drive strings, for the one-time copy of the old Home ("0:", "1:");
// homeDrive() is "" when Home has no partition of its own.
const char *sdDrive();
const char *homeDrive();

// M1 bring-up probes: each reads its device and logs what it found.
// The RTC is only read (its backup-supply bits are set as the factory does);
// setting the clock is M4's.
esp_err_t logRtc();
// The RTC holds UTC (LESSONS G35). rtcRead returns ESP_ERR_INVALID_STATE when
// the chip's VLF bit says the oscillator stopped (time lost). rtcWrite sets
// the time in one burst and clears VLF. Trust is hb_time's, not the board's.
esp_err_t rtcRead(int64_t *utc);
esp_err_t rtcWrite(int64_t utc);
// The RTC's alarm output switches a powered-off Tab5 on (nIRQ -> E_TRIG -> the
// power MCU; HARDWARE.md "Power"). `utc` is on a minute and less than a month
// ahead (day-of-month, hour and minute are compared); 0 disarms. Either way
// the alarm flag is cleared, which releases the line.
esp_err_t rtcAlarmSet(int64_t utc);
// Reads and clears the alarm flag: *fired says an armed alarm went off (at
// boot: the RTC switched the device on).
esp_err_t rtcAlarmTake(bool *fired);
void logExpanders();  // both IO expanders' rails, by name
esp_err_t logPower();
// Reads the INA226 over I2C and stores the result. Any task but the UI's:
// main hooks it to the alert daemon's tick.
esp_err_t refreshPower();
// Battery bus voltage and shunt current as last refreshed — no I2C, safe on
// the UI task. ESP_ERR_INVALID_STATE until a refresh has succeeded.
esp_err_t readPower(float *volts, float *milliamps);
esp_err_t logImu();

// Audio bring-up: one 300 ms, 1 kHz tone; then 500 ms of mic RMS per channel.
esp_err_t playTestTone(int volumePercent);
// Brings the codecs up (48 kHz, LESSONS F30) and sets the mic gain — at
// boot, so no later caller's stack pays for it.
esp_err_t audioInit();
constexpr float kMicGainDb = 30.0f;

// The raw audio paths, for the hb_audio service only (it is the one writer,
// DECISIONS 2026-10-26 "M9"). 48 kHz, 16-bit; out is stereo interleaved,
// in is the ES7210's 4-slot TDM frame. Both block for the transfer.
esp_err_t audioWrite(const int16_t *lr, size_t frames);
esp_err_t audioRead(int16_t *tdm, size_t frames);
void setVolume(int percent);  // 0 mutes
// An alert tone into `buf` (kToneMaxFrames stereo frames): 0 chime, 1 bell,
// 2 beeps, 3 rising — the order of hb::time::Tone, and the chime for any
// other. Returns the frames used.
constexpr int kToneMaxFrames = 48000 * 12 / 10;
int renderTone(int tone, int16_t *buf);

// Powers the Tab5 off (PWROFF_PULSE on expander 0x44, as M5Unified does).
// Blocks ~0.5 s; returns only if the power stayed on (logged). The caller
// writes pending data first.
void powerOff();
// Called with true as powerOff() begins, with false if the power stayed on.
void onPowerOff(void (*fn)(bool going));
esp_err_t logMicLevel();
// The ES7210's input gain, in dB (0–37.5, its PGA steps).
esp_err_t setMicGain(float db);

// Lists every address that answers on the system bus, in one log line.
void logI2cScan();

// Times forced redraws of the whole screen, half of it and one 1240×64 list
// row, and logs the means. M1 exit: full ≤ 85 ms, row ≤ 8 ms.
void logRefreshBenchmark();

}  // namespace hb::board
