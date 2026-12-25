#pragma once

// Wiring for power (main is wiring only; DECISIONS 2026-11-11): the RTC alarm
// is kept armed for the next reminder, so a powered-off device switches
// itself on for it; a bag-locked device powers itself off after the time set
// in Screen settings. The decisions are hb_time's pure hb_power_plan.h.

namespace wiring {

// Early, after the board's bus and settings: if the RTC switched the device
// on, it starts bag-locked (the shell reads the setting).
void powerBoot();
// After the schedule is loaded; before hb::alerts::start().
void connectPower();
// `power` — what is armed and why; `power off` powers off as the lock would.
void cmdPower(const char *args);

}  // namespace wiring
