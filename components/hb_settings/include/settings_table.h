#pragma once

// The settings table. Pure (no ESP-IDF): tests/ checks defaults lie in their
// ranges and that clamping works.

#include <cstdint>

#include "settings_keys.h"

namespace hb::settings {

struct Spec {
    const char *nvsKey;  // ≤ 15 characters (NVS limit)
    int32_t def;
    int32_t min;
    int32_t max;
};

const Spec &spec(Key k);
int32_t clamp(Key k, int32_t value);

// Alt+= / Alt+- (docs/SHORTCUTS.md §1): the next brightness on the 10 %
// grid in `dir` (+1 brighter, -1 dimmer), within the Brightness range. A value
// off the grid (55 % from the slider) goes to the grid step that way.
int32_t brightnessStep(int32_t now, int dir);

}  // namespace hb::settings
