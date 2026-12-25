// Countdown, pomodoro, stopwatch, world prefs and their ticks
// (docs/apps/time.md "Tests").

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_timers.h"

using namespace hb::time;

static const int64_t T0 = 1792260000;  // 2026-10-17, a trusted "now"
static const LocalDate kToday{2026, 10, 17};

TEST(timers_countdown_rings_once)
{
    TimeState s;
    countdownStart(s, 600, T0);
    CHECK(s.dirty && s.countdown.running() && s.countdown.remaining(T0 + 100) == 500);
    TickResult r;
    timerTick(s, T0 + 599, true, kToday, &r);
    CHECK(r.ring.empty());
    timerTick(s, T0 + 600, true, kToday, &r);
    CHECK_EQ(r.ring.size(), 1u);
    CHECK(r.ring.size() == 1 && r.ring[0].kind == Fired::Kind::Timer && std::string(r.ring[0].id) == "countdown");
    CHECK(r.ring.size() == 1 && std::string(r.ring[0].title) == "Countdown 10 min");
    CHECK(!s.countdown.running() && s.countdown.remaining(T0 + 700) == 600);  // idle again
    r = TickResult{};
    timerTick(s, T0 + 700, true, kToday, &r);
    CHECK(r.ring.empty() && r.missed.empty());
}

TEST(timers_countdown_pause_untrusted_and_missed)
{
    TimeState s;
    countdownStart(s, 90, T0);
    countdownPause(s, T0 + 30);
    CHECK(s.countdown.paused() && s.countdown.remaining(T0 + 500) == 60);
    TickResult r;
    timerTick(s, T0 + 5000, true, kToday, &r);
    CHECK(r.ring.empty());  // paused never rings
    countdownPause(s, T0 + 5000);  // resume: 60 s left
    timerTick(s, T0 + 5060, false, kToday, &r);
    CHECK(r.ring.empty() && s.countdown.running());  // untrusted: nothing decided
    timerTick(s, T0 + 5060 + kLateLimitS + 1, true, kToday, &r);
    CHECK(r.ring.empty() && r.missed.size() == 1);  // ended while away: summarised
    countdownStart(s, 30, T0 + 9000);
    countdownReset(s);
    CHECK(!s.countdown.running() && !s.countdown.paused());
}

TEST(timers_pomodoro_cycle)
{
    TimeState s;
    s.pomodoro.every = 2;
    pomodoroStart(s, T0, kToday);
    CHECK(s.pomodoro.phase == Pomodoro::Phase::Work && s.pomodoro.session == 1);
    TickResult r;
    int64_t t = T0 + 25 * 60;
    timerTick(s, t, true, kToday, &r);  // work 1 done -> break
    CHECK(r.ring.size() == 1 && s.pomodoro.phase == Pomodoro::Phase::Break && s.pomodoro.today == 1);
    CHECK(r.ring.size() == 1 && std::string(r.ring[0].title) == "Work done - break 5 min");
    t += 5 * 60;
    timerTick(s, t, true, kToday, &r);  // break over -> work 2
    CHECK(s.pomodoro.phase == Pomodoro::Phase::Work && s.pomodoro.session == 2);
    t += 25 * 60;
    timerTick(s, t, true, kToday, &r);  // work 2 done -> long break (every 2nd)
    CHECK(s.pomodoro.phase == Pomodoro::Phase::LongBreak && s.pomodoro.today == 2);
    CHECK_EQ(r.ring.size(), 3u);
    // Phases chain from their due instants, not from the tick.
    CHECK_EQ(s.pomodoro.endUtc, t + 15 * 60);
    // Paused: frozen; a long gap later still nothing.
    pomodoroPause(s, t + 60);
    r = TickResult{};
    timerTick(s, t + 3 * 3600, true, kToday, &r);
    CHECK(r.ring.empty() && s.pomodoro.remaining(t + 3 * 3600) == 14 * 60);
    pomodoroPause(s, t + 3 * 3600);  // resume
    // Missed by more than the late limit: summarised and stopped.
    timerTick(s, t + 3 * 3600 + 14 * 60 + kLateLimitS + 5, true, kToday, &r);
    CHECK(r.missed.size() == 1 && s.pomodoro.phase == Pomodoro::Phase::Off);
    // A new day restarts the count.
    pomodoroStart(s, T0 + 86400, LocalDate{2026, 10, 18});
    CHECK(s.pomodoro.today == 0 && s.pomodoro.session == 1);
    CHECK_EQ(timerNextDue(s, T0), T0 + 86400 + 25 * 60);
}

TEST(timers_stopwatch)
{
    TimeState s;
    const int64_t ms = T0 * 1000;
    stopwatchToggle(s, ms);
    stopwatchLap(s, ms + 61200);
    stopwatchLap(s, ms + 121000);
    CHECK(s.stopwatch.laps.size() == 2 && s.stopwatch.laps[0] == 61200 && s.stopwatch.laps[1] == 59800);
    stopwatchToggle(s, ms + 125000);  // stop
    CHECK(!s.stopwatch.running() && s.stopwatch.elapsedMs(ms + 999999) == 125000);
    stopwatchLap(s, ms + 130000);     // not while stopped
    CHECK_EQ(s.stopwatch.laps.size(), 2u);
    stopwatchToggle(s, ms + 200000);  // resume
    CHECK_EQ(s.stopwatch.elapsedMs(ms + 205000), 130000);
    stopwatchReset(s);                // not while running
    CHECK(s.stopwatch.accMs == 125000);
    stopwatchToggle(s, ms + 205000);
    stopwatchReset(s);
    CHECK(s.stopwatch.accMs == 0 && s.stopwatch.laps.empty());
}

TEST(timers_world_pins)
{
    TimeState s;
    worldPin(s, "london-gb");
    worldPin(s, "tokyo-jp");
    CHECK(worldPinned(s, "tokyo-jp") && s.world.pinnedCount == 2);
    worldPin(s, "london-gb");  // unpin
    CHECK(!worldPinned(s, "london-gb") && std::string(s.world.pinned[0]) == "tokyo-jp");
    for (const char *c : {"a-x", "b-x", "c-x", "d-x"}) worldPin(s, c);
    CHECK_EQ(s.world.pinnedCount, kMaxPinned);  // full: the last was ignored
}

TEST(timers_state_json_round_trip)
{
    const char *text = R"J({ "schema": 1, "mine": [1, 2],
      "world": { "home": "istanbul-tr", "city": "berlin-de", "pinned": ["london-gb", 7, "tokyo-jp"], "x": true },
      "countdown": { "length": 300, "end": "2026-10-17T12:10:00Z", "paused": null },
      "pomodoro": { "phase": "break", "session": 3, "end": "2026-10-17T12:25:00Z", "work": 50, "every": 3,
                    "today": 2, "todayDate": "2026-10-17" },
      "stopwatch": { "startMs": 1792260000000, "ms": 1500, "laps": [61200, 59800] } })J";
    TimeState s;
    CHECK(s.load(text, std::strlen(text)) == Load::Ok);
    CHECK(std::string(s.world.home) == "istanbul-tr" && s.world.pinnedCount == 2);
    CHECK(s.countdown.lengthS == 300 && s.countdown.running() && !s.countdown.paused());
    CHECK(s.pomodoro.phase == Pomodoro::Phase::Break && s.pomodoro.workMin == 50 && s.pomodoro.every == 3);
    CHECK(s.stopwatch.running() && s.stopwatch.laps.size() == 2);
    hb::json::Text out = s.save();
    std::string o = out.get();
    CHECK(o.find("\"mine\"") != std::string::npos && o.find("\"x\"") != std::string::npos);  // unknown fields kept
    TimeState again;
    CHECK(again.load(out.get(), std::strlen(out.get())) == Load::Ok);
    CHECK(again.countdown.endUtc == s.countdown.endUtc && again.pomodoro.session == 3);
    CHECK(again.stopwatch.startMs == 1792260000000LL);
    const char *newer = R"J({ "schema": 2 })J";
    CHECK(again.load(newer, std::strlen(newer)) == Load::NewerSchema && again.readOnly);
    CHECK(again.load("{", 1) == Load::Malformed);
}
