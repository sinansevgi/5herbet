#include <cstdio>
#include <cstring>
#include <string>

#include "harness.h"
#include "hb_schedule.h"

using namespace hb::time;

static LocalDate D(int y, int m, int d) { return LocalDate{(int16_t)y, (int8_t)m, (int8_t)d}; }
static int64_t utcOf(int y, int mo, int d, int h, int mi) { return daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60; }

static int s_ids = 0;
static void testId(char *buf, size_t len) { snprintf(buf, len, "id%d", ++s_ids); }

static Tz tzOf(const char *posix)
{
    Tz tz;
    parseTz(posix, &tz);
    return tz;
}
static const char *kIstanbul = "<+03>-3";
static const char *kBerlin = "CET-1CEST,M3.5.0,M10.5.0/3";

static const char *kEntries = R"J({
  "schema": 1,
  "mine": "kept",
  "entries": [
    { "id": "a", "title": "Dentist", "start": "2026-10-20T09:00", "zone": "Europe/Istanbul",
      "minutes": 45, "remind": { "before": 15 }, "colour": "teal" },
    { "id": "b", "title": "Holiday", "date": "2026-10-29", "days": 3,
      "remind": { "daysBefore": 1, "at": "18:00" } },
    { "id": "c", "title": "Standup", "start": "2026-10-19T09:30", "zone": "Europe/Berlin",
      "minutes": 15, "remind": { "before": 5 },
      "repeat": { "freq": "weekly", "days": ["mo", "we", "fr"], "until": "2026-12-31" },
      "exceptions": [ { "date": "2026-10-21", "cancel": true },
                      { "date": "2026-10-23", "start": "2026-10-23T11:00", "title": "Standup (late)" },
                      { "date": "2026-10-19", "start": "2026-10-17T08:00" } ] },
    { "id": "d", "title": "Odd", "start": "2026-10-20T09:00", "repeat": { "freq": "weekly", "bysetpos": [1] } },
    { "title": "No id", "date": "2026-11-01" },
    { "id": "a", "title": "Dup id", "date": "2026-11-02" },
    { "id": "e", "title": "Both shapes", "date": "2026-11-02", "start": "2026-11-02T10:00" },
    "not an object"
  ] })J";

static Load loadText(Entries &b, const char *text) { return b.load(text, strlen(text), testId); }

TEST(schedule_load_entries)
{
    Entries b("entries");
    CHECK(loadText(b, kEntries) == Load::Ok);
    CHECK_EQ(b.size(), 7u);
    CHECK(b.dirty);  // ids were assigned
    const Entry *a = b.find("a");
    CHECK(a && a->ok && a->timed && a->date == D(2026, 10, 20) && a->start == 540 && a->minutes == 45);
    CHECK(a && a->remind.kind == Remind::Kind::Before && a->remind.before == 15);
    CHECK(a && a->zone >= 0);
    const Entry *h = b.find("b");
    CHECK(h && h->ok && !h->timed && h->days == 3 && h->remind.kind == Remind::Kind::DayAt);
    CHECK(h && h->remind.daysBefore == 1 && h->remind.at == 18 * 60);
    const Entry *c = b.find("c");
    CHECK(c && c->ok && c->repeat.freq == Repeat::Freq::Weekly && c->repeat.days == 0x2A && c->exceptions.size() == 3);
    const Entry *d = b.find("d");
    CHECK(d && d->ok && d->custom && !d->repeat.repeats() && d->zone == -1);
    CHECK(std::string(b[4].title()) == "No id" && std::string(b[4].id()).rfind("id", 0) == 0);
    CHECK(std::string(b[5].title()) == "Dup id" && std::string(b[5].id()) != "a");
    CHECK(b.find("e") && !b.find("e")->ok);
}

TEST(schedule_save_keeps_what_it_does_not_know)
{
    Entries b("entries");
    loadText(b, kEntries);
    Entry *a = b.find("a");
    setLastFired(a->node, utcOf(2026, 10, 20, 5, 45));
    b.changed(*a);
    auto text = b.save();
    Entries again("entries");
    CHECK(again.load(text.get(), strlen(text.get()), testId) == Load::Ok);
    CHECK(!again.dirty);
    CHECK_EQ(again.size(), 7u);
    CHECK_EQ(again.find("a")->lastFired, utcOf(2026, 10, 20, 5, 45));
    const std::string s = text.get();
    CHECK(s.find("\"mine\":\t\"kept\"") != std::string::npos);
    CHECK(s.find("\"colour\":\t\"teal\"") != std::string::npos);
    CHECK(s.find("bysetpos") != std::string::npos);  // Custom rule untouched
    CHECK(s.find("not an object") != std::string::npos);
    CHECK(s.find("2026-10-20T05:45:00Z") != std::string::npos);
}

TEST(schedule_load_refusals)
{
    Entries b("entries");
    CHECK(loadText(b, "{ nope") == Load::Malformed);
    CHECK(b.empty() && !b.readOnly);
    CHECK(loadText(b, "[1,2]") == Load::Malformed);
    CHECK(loadText(b, R"({"entries": []})") == Load::Malformed);  // no schema
    CHECK(loadText(b, R"({"schema": 1, "entries": {}})") == Load::Malformed);
    CHECK(loadText(b, R"({"schema": 2, "entries": []})") == Load::NewerSchema);
    CHECK(b.readOnly);
    CHECK(loadText(b, R"({"schema": 1})") == Load::Ok);
    CHECK(b.empty() && !b.readOnly);
    // Empty book saves a valid file.
    b.clear();
    auto t = b.save();
    CHECK(std::string(t.get()).find("\"entries\":\t[]") != std::string::npos);
}

TEST(schedule_add_remove)
{
    Entries b("entries");
    b.clear();
    Entry *e = b.add(hb::json::parse(R"({"title":"x","date":"2026-10-20"})", 37).release(), testId);
    CHECK(e && e->ok && b.dirty && b.size() == 1);
    const std::string id = e->id();
    b.dirty = false;
    CHECK(b.remove(id.c_str()) && b.dirty && b.empty());
    CHECK(!b.remove(id.c_str()));
    CHECK(b.add(cJSON_CreateString("x"), testId) == nullptr);
}

TEST(schedule_repeat_parsing)
{
    auto rule = [](const char *json, Repeat *r) {
        auto doc = hb::json::parse(json, strlen(json));
        return parseRepeat(doc.get(), r);
    };
    Repeat r;
    CHECK(rule(R"({"freq":"monthly","nth":-1,"weekday":"fr","count":5})", &r) && r.nth == -1 && r.weekday == 5 && r.count == 5);
    CHECK(!rule(R"({"freq":"monthly","nth":2})", &r));                       // nth without weekday
    CHECK(!rule(R"({"freq":"daily","until":"2026-12-31","count":3})", &r));  // both ends
    CHECK(!rule(R"({"freq":"hourly"})", &r));
    CHECK(!rule(R"({"freq":"weekly","days":["mo","xx"]})", &r));
    CHECK(!rule(R"({"freq":"daily","interval":0})", &r));
    CHECK(!rule(R"({"freq":"daily","interval":1.5})", &r));
    CHECK(!rule(R"({"freq":"daily","days":["mo"]})", &r));  // days only for weekly
    CHECK(rule(R"({"freq":"yearly","interval":2})", &r) && r.interval == 2);
    CHECK(rule("null", &r) && !r.repeats());
}

TEST(schedule_expand_exceptions)
{
    Entries b("entries");
    loadText(b, kEntries);
    const Tz home = tzOf(kIstanbul);
    hb::json::Vec<Occurrence> out;
    expand(*b.find("c"), D(2026, 10, 19), D(2026, 10, 25), home, &out);
    // Mon 19 moved to Sat 17 (out of the window), Wed 21 cancelled, Fri 23 moved to 11:00.
    CHECK_EQ(out.size(), 1u);
    if (out.size() == 1) {
        CHECK(out[0].date == D(2026, 10, 23) && out[0].original == D(2026, 10, 23));
        CHECK_EQ(out[0].startUtc, utcOf(2026, 10, 23, 9, 0));  // 11:00 CEST
        CHECK_EQ(std::string(out[0].title), "Standup (late)");
    }
    out.clear();
    // The window holding the 17th sees the occurrence moved there from the 19th.
    expand(*b.find("c"), D(2026, 10, 12), D(2026, 10, 18), home, &out);
    CHECK_EQ(out.size(), 1u);
    if (out.size() == 1) CHECK(out[0].original == D(2026, 10, 19) && out[0].startUtc == utcOf(2026, 10, 17, 6, 0));
}

TEST(schedule_expand_follows_the_entry_zone_across_dst)
{
    Entries b("entries");
    loadText(b, kEntries);
    const Tz home = tzOf(kIstanbul);
    hb::json::Vec<Occurrence> out;
    expand(*b.find("c"), D(2026, 10, 26), D(2026, 10, 26), home, &out);
    // Berlin 09:30 is 07:30 UTC in summer, 08:30 UTC after Oct 25.
    CHECK(out.size() == 1 && out[0].startUtc == utcOf(2026, 10, 26, 8, 30));
    out.clear();
    expand(*b.find("a"), D(2026, 10, 1), D(2026, 10, 31), home, &out);
    CHECK(out.size() == 1 && out[0].startUtc == utcOf(2026, 10, 20, 6, 0) && out[0].endUtc == out[0].startUtc + 45 * 60);
    out.clear();
    // All-day floats: midnight of the home zone, three days long.
    expand(*b.find("b"), D(2026, 10, 29), D(2026, 10, 29), tzOf(kBerlin), &out);
    CHECK(out.size() == 1 && out[0].startUtc == utcOf(2026, 10, 28, 23, 0) && out[0].endUtc == utcOf(2026, 10, 31, 23, 0));
}

TEST(schedule_alarms_and_todos_parse)
{
    const char *text = R"({"schema":1,"alarms":[
        {"id":"w1","label":"Wake","time":"07:00","days":["mo","fr"],"snooze":9},
        {"id":"w2","label":"Taxi","time":"05:40","date":"2026-10-22","enabled":false},
        {"id":"w3","label":"Bad","time":"7:00"}]})";
    Alarms a("alarms");
    CHECK(a.load(text, strlen(text), testId) == Load::Ok);
    CHECK(a.find("w1")->ok && a.find("w1")->days == 0x22 && a.find("w1")->snooze == 9);
    CHECK(a.find("w2")->ok && !a.find("w2")->enabled && a.find("w2")->date == D(2026, 10, 22));
    CHECK(!a.find("w3")->ok);
    CHECK_EQ(std::string(a.find("w1")->title()), "Wake");

    const char *todos = R"({"schema":1,"todos":[
        {"id":"t1","title":"Rent","due":"2026-01-31","priority":1,"repeat":{"freq":"monthly","from":"due"}},
        {"id":"t2","title":"Water plants","due":"2026-10-20","repeat":{"freq":"daily","interval":3}},
        {"id":"t3","title":"Once","due":"2026-10-20"},
        {"id":"t4","title":"Done","done":"2026-10-01","priority":7}]})";
    Todos t("todos");
    CHECK(t.load(todos, strlen(todos), testId) == Load::Ok);
    CHECK(t.find("t1")->ok && !t.find("t1")->repeat.fromCompletion && t.find("t1")->priority == 1);
    CHECK(t.find("t2")->repeat.fromCompletion);  // the to-do default
    CHECK(t.find("t4")->done && t.find("t4")->priority == 2);

    // From the due date, anchored: Jan 31 -> Feb 28 -> Mar 31 (no drift).
    markDone(t, *t.find("t1"), D(2026, 2, 3));
    CHECK(t.find("t1")->due == D(2026, 2, 28) && !t.find("t1")->done);
    markDone(t, *t.find("t1"), D(2026, 3, 1));
    CHECK(t.find("t1")->due == D(2026, 3, 31) && t.find("t1")->lastDone == D(2026, 3, 1));
    // From completion: three days after it was done.
    markDone(t, *t.find("t2"), D(2026, 10, 22));
    CHECK(t.find("t2")->due == D(2026, 10, 25));
    markDone(t, *t.find("t3"), D(2026, 10, 19));
    CHECK(t.find("t3")->done && t.find("t3")->doneDate == D(2026, 10, 19));
    CHECK(t.dirty);
}
