// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "settings_table.h"

namespace hb::settings {

// Order matches Key.
static const Spec kSpecs[] = {
    {"bright", 60, 5, 100},
    {"sleep_s", 120, 0, 3600},
    {"theme", 0, 0, 7},  // Backlit (PROJECT.md §13 #6)
    {"vol", 60, 0, 100},
    {"click", 0, 0, 1},
    {"sysnd", 1, 0, 1},
    {"rpt_delay", 500, 250, 1000},
    {"rpt_rate", 100, 30, 200},
    {"pin_on", 0, 0, 1},  // off by default (DECISIONS 2026-10-16)
    {"clk24", 1, 0, 1},    // International defaults (DECISIONS 2026-10-17)
    {"date_ord", 0, 0, 2},
    {"wk_start", 0, 0, 2},
    {"wifi_on", 1, 0, 1},
    {"ant_ext", 0, 0, 1},
    {"clk_face", 0, 0, 1},  // analog (DECISIONS 2026-10-17)
    // The measured panel profile (DECISIONS 2026-10-18); new keys, so the old
    // two-slider values (pnl_warm, pnl_depth) are left behind once.
    {"pnl_on", 1, 0, 1},
    {"pnl_r", 100, 0, 100},
    {"pnl_g", 75, 0, 100},
    {"pnl_b", 63, 0, 100},
    {"pnl_gam", 100, 100, 200},
    {"pnl_sat", 110, 50, 150},
    {"pnl_lift", 4, 0, 32},
    {"wake_dash", 0, 0, 2},  // docs/apps/dashboard.md "Waking to the dashboard"
    {"lock_off", 2, 0, 4},   // hb_power_plan.h lockOffSeconds (DECISIONS 2026-11-11)
    {"bag_lock", 0, 0, 1},
    {"dec_comma", 0, 0, 1},
    {"store_used", 0, 0, 1},
    {"card_job", 0, 0, 2},
};
static_assert(sizeof(kSpecs) / sizeof(kSpecs[0]) == static_cast<int>(Key::Count), "one spec per key");

const Spec &spec(Key k) { return kSpecs[static_cast<int>(k)]; }

int32_t clamp(Key k, int32_t value)
{
    const Spec &s = spec(k);
    if (value < s.min) return s.min;
    if (value > s.max) return s.max;
    return value;
}

int32_t brightnessStep(int32_t now, int dir)
{
    now = clamp(Key::Brightness, now);
    const int32_t next = dir > 0 ? (now / 10 + 1) * 10 : ((now + 9) / 10 - 1) * 10;
    return clamp(Key::Brightness, next);
}

}  // namespace hb::settings
