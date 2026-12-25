#pragma once

// hb_keymap — USB HID usage codes to keys. Pure: no ESP-IDF, no LVGL; compiled
// again by tests/ on the host.
//
// One table serves the official Tab5 Keyboard (in HID mode it reports a
// modifier byte and a HID usage, docs/HARDWARE.md §3) and a USB keyboard.
// Layout: US. A Key carries either a Unicode code point or one of the special
// codes below, whose values are LVGL's LV_KEY_* (checked by a static_assert
// where LVGL is visible), so the platform passes `code` straight to LVGL.

#include <cstdint>

namespace hb::keymap {

// HID modifier byte (USB HID 1.11, boot keyboard), both sides folded together.
enum Mod : uint8_t {
    kCtrl = 1u << 0,
    kShift = 1u << 1,
    kAlt = 1u << 2,
    kGui = 1u << 3,
};

// Special keys; values equal LVGL 9's LV_KEY_*.
enum Special : uint32_t {
    kKeyUp = 17,
    kKeyDown = 18,
    kKeyRight = 19,
    kKeyLeft = 20,
    kKeyEsc = 27,
    kKeyDel = 127,
    kKeyBackspace = 8,
    kKeyEnter = 10,
    kKeyNext = 9,   // Tab
    kKeyPrev = 11,  // Shift+Tab
    kKeyHome = 2,
    kKeyEnd = 3,
};

// PageUp/PageDown have no LV_KEY_*; they use private-use code points.
constexpr uint32_t kKeyPageUp = 0xF0001;
constexpr uint32_t kKeyPageDown = 0xF0002;

struct Key {
    uint32_t code = 0;  // Unicode code point, or a Special / kKeyPage* value
    uint8_t mods = 0;   // Mod bits, folded left/right: kCtrl | kShift | kAlt | kGui
};

// Folds the 8-bit HID modifier byte (left bits 0–3, right bits 4–7) into Mod.
uint8_t foldModifiers(uint8_t hidModifier);

// Translates one HID usage with its (raw HID) modifier byte. Returns false for
// usages with no meaning here (0, modifiers on their own, unknown codes).
// Shift is applied to letters and US symbols and then removed from `mods`
// unless the result is a special key (Shift+Tab -> kKeyPrev keeps nothing).
bool translate(uint8_t usage, uint8_t hidModifier, Key *out);

// True when the key is a command chord (Ctrl or Alt held), i.e. never text.
inline bool isCommand(const Key &k) { return (k.mods & (kCtrl | kAlt)) != 0; }

}  // namespace hb::keymap
