#pragma once

// hb_clipboard — the one text every app cuts, copies and pastes (DECISIONS
// 2026-12-23 "Calc"): copy an answer in Calc, paste it in Word. Kept in PSRAM
// until the next copy or a restart. LVGL task only.

#include <string_view>

namespace hb::clipboard {

void set(std::string_view text);
// Valid until the next set().
std::string_view get();

}  // namespace hb::clipboard
