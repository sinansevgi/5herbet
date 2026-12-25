#pragma once

// Wiring between the time engine and the shell (main is wiring only): alerts
// from hb_time's daemon hook go to hb_alert with the chime; answers go back.
// Plus the `sched` developer command.

namespace wiring {

// After hb::time::scheduleStart() and the shell; before hb::alerts::start().
void connectSchedule();
// Any task: an alarm or countdown is ringing now (the device must stay on).
bool ringing();
// Any task: plays a sample of an alarm tone on the alert daemon's next tick.
void previewTone(int tone);
// `sched` — status and the next reminders. `sched add <min> <title>`,
// `sched alarm <HH:MM> [<days>] <label>` (days like mo,we,fr), `sched list`,
// `sched del <id>`, `sched tick`, `sched selftest` (refuses on a non-empty
// schedule). Checks only.
void cmdSched(const char *args);

}  // namespace wiring
