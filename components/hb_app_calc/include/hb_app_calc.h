#pragma once

// hb_app_calc — the calculator with a paper tape (docs/apps/calc.md).

#include "hb_shell.h"

namespace hb::app::calc {

const hb::shell::App *app();

// Loads calc/tape.json and registers its flush. At boot, off the UI task,
// after the card is up and before hb::alerts::start().
void start();

}  // namespace hb::app::calc
