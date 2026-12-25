#pragma once

// The reminder decision (LESSONS H41–H43; spec docs/apps/time-engine.md
// "Reminders"). Pure: the daemon calls remindTick() with `now`.
//
// Per record, the latest reminder instant d with lastFired < d <= now:
//   rings when at most kLateLimitS late, or before its event starts;
//   otherwise it is missed (summarised). Either way lastFired = d.
// A record with no lastFired gets `now`, without ringing. Nothing happens
// while the clock is untrusted.

#include <cstdint>

#include "hb_schedule.h"

namespace hb::time {

constexpr int64_t kLateLimitS = 10 * 60;
constexpr int64_t kLookbackS = 400LL * 86400;  // search window bound

struct Fired {
    enum class Kind : uint8_t { Entry, Todo, Alarm, Timer };  // Timer: countdown / pomodoro (hb_timers.h)
    Kind kind = Kind::Entry;
    char id[24] = {};
    char title[72] = {};  // copied (LESSONS H43), cut on a UTF-8 boundary
    int64_t due = 0;      // the reminder instant
    int64_t event = 0;    // the event's start (alarms: = due)
    bool snoozed = false; // this ring is a snooze coming back
    int32_t snoozeMinutes = 5;
};

struct TickResult {
    hb::json::Vec<Fired> ring;    // one alert each, oldest first
    hb::json::Vec<Fired> missed;  // one summary
};

// Any book may be null. Changed records are marked dirty in their book.
void remindTick(Entries *entries, Todos *todos, Alarms *alarms, int64_t now, bool trusted, const Tz &home,
                TickResult *out);

// Reminder instants in (from, to], pending snoozes included, soonest first,
// at most `max` — for the daemon's next wake, the console and, in M6, the
// "next" line.
void upcoming(Entries *entries, Todos *todos, Alarms *alarms, int64_t from, int64_t to, const Tz &home,
              hb::json::Vec<Fired> *out, size_t max);

// From the alert: snooze until `until`, or dismiss (clears a snooze). False
// when the record is gone (deleted meanwhile — the alert held a copy).
bool snoozeFired(const Fired &f, int64_t until, Entries *entries, Todos *todos, Alarms *alarms);
// Dismissing a once-alarm removes it; anything else just loses its snooze.
bool dismissFired(const Fired &f, Entries *entries, Todos *todos, Alarms *alarms);

// Copies at most len-1 bytes, never splitting a UTF-8 sequence.
void copyUtf8(char *dst, size_t len, const char *src);

}  // namespace hb::time
