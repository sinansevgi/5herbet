#pragma once

// The setting keys. Pure (no ESP-IDF), shared by hb_settings.h and the
// host-tested table.

#include <cstdint>

namespace hb::settings {

enum class Key : uint8_t {
    Brightness,     // 5–100 %
    SleepSeconds,   // 0 = never; 60, 120, 300, 600
    Theme,          // hb::palette::Theme
    Volume,         // 0–100 %
    KeyClick,       // 0/1
    SystemSounds,   // 0/1
    RepeatDelayMs,  // 250–1000
    RepeatRateMs,   // 30–200
    PinEnabled,     // 0/1
    Clock24h,       // 0/1 (International)
    DateOrder,      // hb::time::DateOrder: 0 D.M.Y, 1 M/D/Y, 2 Y-M-D
    WeekStart,      // hb::time::WeekStart: 0 Monday, 1 Sunday, 2 Saturday
    WifiOn,         // 0/1
    AntennaExt,     // 0 internal, 1 external (IO expander 0x43 RF_PTH)
    ClockFace,      // toolbar clock: 0 analog, 1 digital
    // Panel correction (hb_palette Correction; defaults = kMeasured).
    PanelOn,        // 0/1 (0 = raw, to compare)
    PanelGainR,     // %
    PanelGainG,
    PanelGainB,
    PanelGamma,     // x100
    PanelSat,       // %
    PanelLift,      // 0–32
    WakeDash,       // after sleep: 0 = the dashboard after 10 min, 1 = always, 2 = never
    LockOff,        // power off when bag-locked: 0 never, 1 at once, 2 = 5 min, 3 = 30 min, 4 = 2 h
    BagLocked,      // 0/1: state, not a preference — the bag lock survives a power cycle
    DecimalComma,   // 0 = 12.5, 1 = 12,5 (International; Sheet)
    StoreUsed,      // 0/1: state - files were kept in the Tab5's memory (no card) and not copied to one yet
    CardJob,        // hb::board::CardJob: what the next start does with the card, once
    Count
};

}  // namespace hb::settings
