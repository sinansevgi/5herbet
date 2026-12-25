#pragma once

// hb_app_habits — daily habits and their streaks (docs/apps/habits.md;
// DECISIONS 2026-10-17). agenda/habits.json; also ticked on the dashboard.

#include "hb_shell.h"

namespace hb::app::habits {

const hb::shell::App *app();
void show();

}  // namespace hb::app::habits
