#pragma once

// hb_palette — the themes as semantic colour roles (PROJECT.md §5.2).
// Pure: no LVGL. tests/ recomputes every contrast rule below on the host, so
// a palette edit that breaks legibility fails `tests/run.sh`.
//
// Values are starting points to be tuned on the panel, not on a laptop; the
// spec's first Backlit pair (#3CC39A / #0E3B2E) was only 5.6:1 and was
// darkened to pass 7:1 (docs/DECISIONS.md 2026-10-16).

#include <cstdint>

namespace hb::palette {

enum class Theme : uint8_t { Backlit, Daylight, Night, Paper, Reyhan, Pastel, Slate, Contrast, Count };  // stored: add at the end

enum class Role : uint8_t {
    Bg,            // the LCD field
    BgRecessed,    // wells: text fields, the app bar's off slots
    BgRaised,      // dialogs, menus, toolbar buttons
    Ink,           // body text and lines
    InkMuted,      // secondary text (dates, details)
    InkFaint,      // disabled, placeholders, decorative
    Rule,          // frames and separators
    SelectionBg,   // the selected row / focused item (inverse, as the Psion)
    SelectionInk,
    Accent,        // exactly one thing per screen: the current-app slot
    AccentInk,
    Danger,        // destructive actions, alarms
    Code1,         // code mode: keywords and types (Word, DECISIONS 2026-10-18)
    Code2,         // code mode: strings and numbers
    Count
};

struct Palette {
    const char *name;
    uint32_t rgb[static_cast<int>(Role::Count)];  // 0xRRGGBB
    uint32_t operator[](Role r) const { return rgb[static_cast<int>(r)]; }
};

const Palette &get(Theme t);
const char *name(Theme t);

// Panel correction (DECISIONS 2026-10-17, 2026-10-18): the ST7121's cold
// white-LED backlight shows colours bluer, lighter and flatter than the sRGB
// they were designed in (and that screen captures show). Applied to every
// role on the way to the panel; the contrast rules are checked on the design
// values. In order: saturation around the colour's luma, gamma, per-channel
// gain, then black lift (0 -> lift, 255 stays 255).
struct Correction {
    bool on = true;
    int16_t r = 100, g = 75, b = 63;  // gain, % (0–100)
    int16_t gamma = 100;              // x100 (100–200)
    int16_t sat = 110;                // % (50–150)
    int16_t lift = 4;                 // 0–32
};
// Measured against a reference display (photographed, patch by patch;
// DECISIONS 2026-10-18): the default.
constexpr Correction kMeasured{};
uint32_t correct(uint32_t rgb, const Correction &c);

// WCAG 2.x contrast ratio of two 0xRRGGBB colours, 1.0–21.0.
double contrast(uint32_t a, uint32_t b);

// A pair the UI actually draws, and the ratio it must clear.
struct Rule {
    Role fg;
    Role bg;
    double min;
};
// The rules every theme must meet (body text 7:1 — PROJECT.md §5.2).
const Rule *rules(int *count);

}  // namespace hb::palette
