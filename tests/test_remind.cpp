#include <cstdio>
#include <cstring>
#include <string>

#include "harness.h"
#include "hb_remind.h"

using namespace hb::time;

static int64_t utcOf(int y, int mo, int d, int h, int mi) { return daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60; }
static int s_ids = 0;
static void testId(char *buf, size_t len) { snprintf(buf, len, "r%d", ++s_ids); }
static Tz tzOf(const char *posix)
{
    Tz tz;
    parseTz(posix, &tz);
    return tz;
}
static const Tz kIst = tzOf("<+03>-3");
static const Tz kBer = tzOf("CET-1CEST,M3.5.0,M10.5.0/3");

template <typename B>
static void load(B &b, const char *text)
{
    b.load(text, strlen(text), testId);
}

// Runs one tick; returns "ring:<ids> missed:<ids>".
static std::string tick(Entries *e, Todos *t, Alarms *a, int64_t now, const Tz &home = kIst, bool trusted = true)
{
    TickResult r;
    remindTick(e, t, a, now, trusted, home, &r);
    std::string s = "ring:";
    for (auto &f : r.ring) s += std::string(f.id) + (f.snoozed ? "(z)" : "") + ",";
    s += " missed:";
    for (auto &f : r.missed) s += std::string(f.id) + ",";
    return s;
}

static const char *kOne = R"({"schema":1,"entries":[
  {"id":"m","title":"Meeting","start":"2026-10-20T10:00","zone":"Europe/Istanbul","minutes":60,"remind":{"before":15},
   "lastFired":"2026-10-19T00:00:00Z"}]})";

TEST(remind_rings_once_on_time)
{
    Entries e("entries");
    load(e, kOne);
    const int64_t due = utcOf(2026, 10, 20, 6, 45);  // 09:45 Istanbul
    CHECK_EQ(tick(&e, nullptr, nullptr, due - 30), "ring: missed:");
    CHECK(!e.dirty);
    CHECK_EQ(tick(&e, nullptr, nullptr, due + 10), "ring:m, missed:");
    CHECK(e.dirty);
    CHECK_EQ(e.find("m")->lastFired, due);
    CHECK_EQ(tick(&e, nullptr, nullptr, due + 40), "ring: missed:");
    // A reboot: the saved file carries lastFired, so nothing rings again.
    auto text = e.save();
    Entries again("entries");
    load(again, text.get());
    CHECK_EQ(tick(&again, nullptr, nullptr, due + 70), "ring: missed:");
}

TEST(remind_untrusted_clock_decides_nothing)
{
    Entries e("entries");
    load(e, kOne);
    CHECK_EQ(tick(&e, nullptr, nullptr, utcOf(2026, 10, 20, 6, 46), kIst, false), "ring: missed:");
    CHECK(!e.dirty && e.find("m")->lastFired == utcOf(2026, 10, 19, 0, 0));
}

TEST(remind_new_record_starts_quiet)
{
    Entries e("entries");
    load(e, R"({"schema":1,"entries":[{"id":"n","title":"x","start":"2026-10-20T10:00","zone":"Europe/Istanbul","remind":{"before":0}}]})");
    const int64_t now = utcOf(2026, 10, 20, 7, 0);  // exactly due, but never seen before
    CHECK_EQ(tick(&e, nullptr, nullptr, now), "ring: missed:");
    CHECK(e.dirty && e.find("n")->lastFired == now);
    CHECK_EQ(tick(&e, nullptr, nullptr, now + 30), "ring: missed:");
}

TEST(remind_late_rules_precise)
{
    Entries e("entries");
    load(e, R"({"schema":1,"entries":[
      {"id":"a","title":"A","start":"2026-10-20T10:00","zone":"Europe/Istanbul","remind":{"before":0},"lastFired":"2026-10-01T00:00:00Z"},
      {"id":"b","title":"B","start":"2026-10-20T10:30","zone":"Europe/Istanbul","remind":{"before":30},"lastFired":"2026-10-01T00:00:00Z"},
      {"id":"c","title":"C","start":"2026-10-20T09:00","zone":"Europe/Istanbul","remind":{"before":0},"lastFired":"2026-10-01T00:00:00Z"}]})");
    // now 10:09 Istanbul: a is 9 min late (rings); b was due 10:00, its event at
    // 10:30 has not started (rings); c is 69 min late and started (missed).
    CHECK_EQ(tick(&e, nullptr, nullptr, utcOf(2026, 10, 20, 7, 9)), "ring:a,b, missed:c,");
    // 10:41: b's reminder is 41 min late and its event has started; already fired though.
    CHECK_EQ(tick(&e, nullptr, nullptr, utcOf(2026, 10, 20, 7, 41)), "ring: missed:");
}

TEST(remind_gap_counts_each_record_once)
{
    Alarms a("alarms");
    load(a, R"({"schema":1,"alarms":[{"id":"w","label":"Wake","time":"07:00","days":["mo","tu","we","th","fr","sa","su"],
                "lastFired":"2026-10-10T04:00:00Z"}]})");
    // A week off: seven 07:00s passed; one summary line, lastFired at the latest.
    CHECK_EQ(tick(nullptr, nullptr, &a, utcOf(2026, 10, 17, 9, 0)), "ring: missed:w,");
    CHECK_EQ(a.find("w")->lastFired, utcOf(2026, 10, 17, 4, 0));
    CHECK_EQ(tick(nullptr, nullptr, &a, utcOf(2026, 10, 18, 4, 0)), "ring:w, missed:");
}

TEST(remind_clock_backwards_never_double_fires)
{
    Entries e("entries");
    load(e, kOne);
    const int64_t due = utcOf(2026, 10, 20, 6, 45);
    CHECK_EQ(tick(&e, nullptr, nullptr, due), "ring:m, missed:");
    CHECK_EQ(tick(&e, nullptr, nullptr, due - 3600), "ring: missed:");  // NTP corrects an hour back
    CHECK_EQ(tick(&e, nullptr, nullptr, due + 5), "ring: missed:");
}

TEST(remind_alarm_dst_days)
{
    Alarms a("alarms");
    load(a, R"({"schema":1,"alarms":[{"id":"x","label":"Odd hour","time":"02:30","days":["su"],
                "lastFired":"2026-03-23T00:00:00Z"}]})");
    // Spring Sunday 2026-03-29: 02:30 does not exist in Berlin -> 03:00 CEST = 01:00 UTC.
    CHECK_EQ(tick(nullptr, nullptr, &a, utcOf(2026, 3, 29, 0, 59), kBer), "ring: missed:");
    CHECK_EQ(tick(nullptr, nullptr, &a, utcOf(2026, 3, 29, 1, 0), kBer), "ring:x, missed:");
    // Autumn Sunday 2026-10-25: 02:30 happens twice; it rings at the first only.
    setLastFired(a.find("x")->node, utcOf(2026, 10, 20, 0, 0));
    a.changed(*a.find("x"));
    CHECK_EQ(tick(nullptr, nullptr, &a, utcOf(2026, 10, 25, 0, 30), kBer), "ring:x, missed:");
    CHECK_EQ(tick(nullptr, nullptr, &a, utcOf(2026, 10, 25, 1, 30), kBer), "ring: missed:");
}

TEST(remind_once_alarm_turns_off_and_snooze_returns)
{
    Alarms a("alarms");
    load(a, R"({"schema":1,"alarms":[{"id":"t","label":"Taxi","time":"05:40","date":"2026-10-22","snooze":5,
                "lastFired":"2026-10-21T00:00:00Z"}]})");
    const int64_t due = utcOf(2026, 10, 22, 2, 40);
    TickResult r;
    remindTick(nullptr, nullptr, &a, due, true, kIst, &r);
    CHECK(r.ring.size() == 1 && r.ring[0].snoozeMinutes == 5);
    CHECK(!a.find("t")->enabled);
    CHECK(snoozeFired(r.ring[0], due + 300, nullptr, nullptr, &a));
    CHECK_EQ(tick(nullptr, nullptr, &a, due + 299), "ring: missed:");
    CHECK_EQ(tick(nullptr, nullptr, &a, due + 300), "ring:t(z), missed:");
    CHECK_EQ(a.find("t")->snoozeUntil, 0);
    CHECK_EQ(tick(nullptr, nullptr, &a, due + 900), "ring: missed:");
    // The record deleted while its alert was up: the copy is harmless.
    CHECK(a.remove("t"));
    CHECK(!dismissFired(r.ring[0], nullptr, nullptr, &a));
    CHECK_EQ(std::string(r.ring[0].title), "Taxi");
}

TEST(remind_dismiss_removes_once_alarms_only)
{
    Alarms a("alarms");
    load(a, R"({"schema":1,"alarms":[{"id":"o","label":"Taxi","time":"05:40","date":"2026-10-22",
                "lastFired":"2026-10-21T00:00:00Z"},
               {"id":"w","label":"Wake","time":"05:40","days":["th"],"lastFired":"2026-10-21T00:00:00Z"}]})");
    TickResult r;
    remindTick(nullptr, nullptr, &a, utcOf(2026, 10, 22, 2, 40), true, kIst, &r);
    CHECK_EQ(r.ring.size(), 2u);
    for (const Fired &f : r.ring) CHECK(dismissFired(f, nullptr, nullptr, &a));
    CHECK(a.find("o") == nullptr);  // once: gone
    CHECK(a.find("w") != nullptr && a.find("w")->enabled);  // repeating: stays
    CHECK(a.dirty);
}

TEST(remind_all_day_and_todo)
{
    Entries e("entries");
    load(e, R"({"schema":1,"entries":[{"id":"h","title":"Holiday","date":"2026-10-29","days":3,
                "remind":{"daysBefore":1,"at":"18:00"},"lastFired":"2026-10-01T00:00:00Z"}]})");
    // The day before at 18:00 in the home zone (floating): Berlin today.
    CHECK_EQ(tick(&e, nullptr, nullptr, utcOf(2026, 10, 28, 15, 59), kBer), "ring: missed:");
    CHECK_EQ(tick(&e, nullptr, nullptr, utcOf(2026, 10, 28, 17, 0), kBer), "ring:h, missed:");

    Todos t("todos");
    load(t, R"({"schema":1,"todos":[{"id":"p","title":"Pay","due":"2026-11-01","remind":{"at":"09:00"},
                "lastFired":"2026-10-01T00:00:00Z"}]})");
    // Four hours late, but the due day has not ended: it still rings.
    CHECK_EQ(tick(nullptr, &t, nullptr, utcOf(2026, 11, 1, 10, 0)), "ring:p, missed:");
    markDone(t, *t.find("p"), LocalDate{2026, 11, 1});
    CHECK_EQ(tick(nullptr, &t, nullptr, utcOf(2026, 11, 2, 10, 0)), "ring: missed:");
}

TEST(remind_upcoming_lists_soonest_first)
{
    Entries e("entries");
    load(e, kOne);
    Alarms a("alarms");
    load(a, R"({"schema":1,"alarms":[{"id":"w","label":"Wake","time":"07:00","days":["tu","we"]}]})");
    hb::json::Vec<Fired> out;
    upcoming(&e, nullptr, &a, utcOf(2026, 10, 19, 12, 0), utcOf(2026, 10, 22, 0, 0), kIst, &out, 10);
    CHECK_EQ(out.size(), 3u);
    if (out.size() == 3) {
        CHECK(std::string(out[0].id) == "w" && out[0].due == utcOf(2026, 10, 20, 4, 0));
        CHECK(std::string(out[1].id) == "m" && out[1].due == utcOf(2026, 10, 20, 6, 45));
        CHECK(std::string(out[2].id) == "w" && out[2].due == utcOf(2026, 10, 21, 4, 0));
    }
}

TEST(remind_copy_utf8)
{
    char buf[6];
    copyUtf8(buf, sizeof buf, "abcdefg");
    CHECK_EQ(std::string(buf), "abcde");
    copyUtf8(buf, sizeof buf, "abcğ");  // ğ is two bytes and fits exactly
    CHECK_EQ(std::string(buf), "abcğ");
    copyUtf8(buf, sizeof buf, "abcdğ");  // would split ğ
    CHECK_EQ(std::string(buf), "abcd");
}

TEST(remind_upcoming_includes_snoozes)
{
    Alarms a("alarms");
    load(a, R"({"schema":1,"alarms":[{"id":"t","label":"Taxi","time":"05:40","date":"2026-10-22","enabled":false,
                "snoozeUntil":"2026-10-22T02:45:00Z"}]})");
    hb::json::Vec<Fired> out;
    upcoming(nullptr, nullptr, &a, utcOf(2026, 10, 22, 2, 40), utcOf(2026, 10, 22, 2, 50), kIst, &out, 5);
    CHECK(out.size() == 1 && out[0].due == utcOf(2026, 10, 22, 2, 45));
}

TEST(remind_upcoming_skips_what_already_fired)
{
    // The clock was moved back past an instant that already fired: it is not upcoming.
    Entries e("entries");
    load(e, kOne);
    const int64_t due = utcOf(2026, 10, 20, 6, 45);
    tick(&e, nullptr, nullptr, due + 7200);  // jumped ahead: missed, lastFired = due
    hb::json::Vec<Fired> out;
    upcoming(&e, nullptr, nullptr, due - 600, due + 600, kIst, &out, 5);
    CHECK(out.empty());
}
