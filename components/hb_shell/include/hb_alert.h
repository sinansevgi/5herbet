#pragma once

// hb_alert — a reminder or alarm over whatever is on screen (spec
// docs/apps/time-engine.md "Alert"; M5's minimum, M6 dresses it).
//
// Its own panel on the top layer, above any dialog and the PIN lock: it never
// replaces a half-filled dialog, and an alarm shows even on a locked device
// (its title only; nothing else is reachable). It wakes the screen and keeps
// it awake while open. Alerts queue; each is answered on its own:
// [Enter] / [Esc] Dismiss, [Ctrl+S] Snooze (when offered), or a tap.

#include <cstdint>

namespace hb::alert {

struct Alert {
    char heading[40];  // "Reminder", "Alarm", "While you were away"
    char text[480];    // title(s), when — already formatted, UTF-8
    bool canSnooze = false;
    int32_t snoozeMinutes = 5;
    uint32_t token = 0;  // handed back to the answer
};

// How the user answered (any task's code may run here: it is called on the
// LVGL task, lock held — keep it short and never block on the LVGL lock).
using Answer = void (*)(uint32_t token, bool snooze);
void setAnswer(Answer fn);

// Any task, LVGL lock NOT held: queues the alert (up to 8; the oldest
// unanswered one is dropped, logged) and shows it.
void post(const Alert &a);

// LVGL task / lock held.
bool isOpen();
bool handleKey(uint32_t code, uint8_t mods);  // the shell asks first

}  // namespace hb::alert
