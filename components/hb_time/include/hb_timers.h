#pragma once

// The Time app's state: world clock choices, countdown, pomodoro, stopwatch
// (docs/apps/time.md "Files", time/state.json). Pure: no ESP-IDF beyond cJSON.
//
// A countdown or pomodoro is a reminder record: its end instant is its due
// instant, decided by the same rules as any reminder (hb_remind.h) —
// lastFired, nothing on an untrusted clock, at most kLateLimitS late or
// summarised. The stopwatch keeps wall-clock instants so a reboot keeps it.
// Fields this firmware does not know are kept (the parsed tree is kept and
// written back into).

#include <cstddef>
#include <cstdint>

#include "hb_calendar.h"
#include "hb_json.h"
#include "hb_remind.h"

namespace hb::time {

constexpr int kMaxPinned = 4;
constexpr int kMaxLaps = 99;
constexpr int kSlugLen = 40;

struct Countdown {
    int32_t lengthS = 600;
    int64_t endUtc = 0;      // running: when it rings; 0 = not running
    int32_t pausedS = -1;    // paused: seconds left; -1 = not paused
    int64_t lastFired = 0;
    bool running() const { return endUtc != 0; }
    bool paused() const { return pausedS >= 0; }
    // Seconds left at `now` (the length when idle).
    int32_t remaining(int64_t now) const;
};

struct Pomodoro {
    enum class Phase : uint8_t { Off, Work, Break, LongBreak };
    Phase phase = Phase::Off;
    int32_t session = 1;      // the work session in progress or just done, 1-based
    int64_t endUtc = 0;       // the running phase's end; 0 = paused or off
    int32_t pausedS = -1;
    int32_t workMin = 25, breakMin = 5, longMin = 15, every = 4;
    int32_t today = 0;        // work sessions completed on `todayDate`
    LocalDate todayDate;
    int64_t lastFired = 0;
    int32_t remaining(int64_t now) const;
    int32_t phaseLengthS(Phase p) const;
};

struct Stopwatch {
    int64_t startMs = 0;  // running: UTC milliseconds when (re)started; 0 = stopped
    int64_t accMs = 0;    // time banked before startMs
    hb::json::Vec<int32_t> laps;  // lap durations, ms, oldest first
    bool running() const { return startMs != 0; }
    int64_t elapsedMs(int64_t nowMs) const { return accMs + (running() ? nowMs - startMs : 0); }
};

struct WorldPrefs {
    char home[kSlugLen] = {};  // "" = the city of the home zone
    char city[kSlugLen] = {};  // "" = none chosen yet
    char pinned[kMaxPinned][kSlugLen] = {};
    int pinnedCount = 0;
};

class TimeState {
public:
    TimeState() { clear(); }
    Load load(const char *text, size_t len);
    void clear();
    hb::json::Text save();  // writes the structs into the kept tree, then prints
    bool dirty = false;
    bool readOnly = false;

    WorldPrefs world;
    Countdown countdown;
    Pomodoro pomodoro;
    Stopwatch stopwatch;

private:
    hb::json::Doc root_;
};

// ---- the commands (each marks the state dirty) --------------------------------------

void countdownStart(TimeState &s, int32_t lengthS, int64_t now);  // also restarts
void countdownPause(TimeState &s, int64_t now);                   // toggles pause / resume
void countdownReset(TimeState &s);

void pomodoroStart(TimeState &s, int64_t now, const LocalDate &today);  // a work session
void pomodoroPause(TimeState &s, int64_t now);                          // toggles
void pomodoroStop(TimeState &s);

void stopwatchToggle(TimeState &s, int64_t nowMs);  // start / stop
void stopwatchLap(TimeState &s, int64_t nowMs);     // while running
void stopwatchReset(TimeState &s);                  // while stopped

void worldPin(TimeState &s, const char *slug);  // toggles; false when full is just ignored
bool worldPinned(const TimeState &s, const char *slug);

// ---- the decision ---------------------------------------------------------------------

// What the tick found: rings (Fired::Kind::Timer, id "countdown" or
// "pomodoro") and misses, appended to `out`. A pomodoro phase that ends
// starts the next one at once (work -> break, every `every`th -> long break
// -> work); one missed by more than kLateLimitS stops the cycle. A
// countdown that ends is finished (idle again).
void timerTick(TimeState &s, int64_t now, bool trusted, const LocalDate &today, TickResult *out);
// The next due instant after `now`, or 0.
int64_t timerNextDue(const TimeState &s, int64_t now);

const char *pomodoroPhaseName(Pomodoro::Phase p);  // "Work", "Break", "Long break"

}  // namespace hb::time
