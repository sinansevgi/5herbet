#pragma once

// Power planning (DECISIONS 2026-11-11): when the RTC must switch a
// powered-off device on for the next reminder, and when a bag-locked device
// may power itself off. Pure: no ESP-IDF, `now` is an argument.

#include <cstdint>

namespace hb::time {

// The device is switched on this long before a reminder is due (the RTC alarm
// fires on a minute; a cold boot takes seconds).
constexpr int64_t kWakeLeadS = 45;
// The RTC alarm compares day-of-month, hour and minute: unique for under a
// month. A reminder further away gets a wake at this horizon (on a whole
// day), from which the device plans again.
constexpr int64_t kWakeMaxAheadS = 27LL * 86400;
// An alarm closer than this to `now` is not armed (it could fire during the
// power-off itself), and nothing powers off this close to a reminder.
constexpr int64_t kWakeMinAheadS = 30;
// The alarm also restarts a Tab5 that is on (DECISIONS 2026-12-24): while it
// runs, an alarm this close is taken back. Over two ticks of the daemon (30 s).
constexpr int64_t kWakeStandDownS = 75;
constexpr int64_t kStayOnBeforeDueS = 180;

// The RTC alarm (UTC seconds, on a minute) that has the device running when
// `due` arrives. 0: nothing to arm (no reminder, or it is too close).
// `goingOff`: the device powers off now, so an alarm nearer than
// kWakeStandDownS is armed too.
int64_t rtcWakeFor(int64_t now, int64_t due, bool goingOff = false);

// Setting "Power off when locked" (Key::LockOff): 0 never, 1 at once,
// 2 after 5 min, 3 after 30 min, 4 after 2 h. Seconds; -1 = never.
int32_t lockOffSeconds(int32_t setting);

struct OffInputs {
    int64_t now = 0;
    int64_t lockedForS = -1;  // -1: not bag-locked
    int32_t setting = 0;      // Key::LockOff
    int64_t nextDue = 0;      // the next reminder, 0 = none
    bool clockTrusted = false;
    bool busy = false;        // ringing, recording, playing
};
// True when a bag-locked device should power itself off now.
bool shouldPowerOff(const OffInputs &in);

}  // namespace hb::time
