// Agenda queries, drafts, habits and notes (docs/apps/agenda.md "Tests").

#include <cstdio>
#include <cstring>
#include <string>

#include "harness.h"
#include "hb_agenda_query.h"
#include "hb_draft.h"
#include "hb_habits.h"
#include "hb_remind.h"
#include "hb_zones.h"

using namespace hb::time;

static LocalDate D(int y, int m, int d) { return LocalDate{(int16_t)y, (int8_t)m, (int8_t)d}; }

static int s_ids = 0;
static void testId(char *buf, size_t len) { snprintf(buf, len, "q%d", ++s_ids); }

static Tz tzOf(const char *iana)
{
    Tz tz;
    parseTz(zoneByIana(iana).posix, &tz);
    return tz;
}

template <typename B>
static void loadText(B &b, const char *text)
{
    CHECK(b.load(text, strlen(text), testId) == Load::Ok);
}

static std::string json(const cJSON *node)
{
    hb::json::Text t = hb::json::print(node);
    return t ? std::string(t.get()) : std::string();
}

// ---- queries ---------------------------------------------------------------------

static const char *kWeek = R"J({ "schema": 1, "entries": [
  { "id": "std", "title": "Standup", "start": "2026-10-19T09:30", "zone": "Europe/Berlin", "minutes": 15,
    "repeat": { "freq": "weekly", "days": ["mo", "we", "fr"] },
    "exceptions": [ { "date": "2026-10-21", "cancel": true },
                    { "date": "2026-10-23", "start": "2026-10-24T11:00", "title": "Standup (Sat)" } ] },
  { "id": "hol", "title": "Holiday", "date": "2026-10-24", "days": 3 },
  { "id": "late", "title": "Night shift", "start": "2026-10-20T22:00", "zone": "Europe/Berlin", "minutes": 240 },
  { "id": "ist", "title": "Call Istanbul", "start": "2026-10-22T09:00", "zone": "Europe/Istanbul", "minutes": 30,
    "remind": { "before": 10 } },
  { "id": "odd", "title": "Odd rule", "start": "2026-10-22T08:00", "zone": "Europe/Berlin", "minutes": 10,
    "repeat": { "freq": "weekly", "bysetpos": [1] } }
] })J";

static const char *kTodos = R"J({ "schema": 1, "todos": [
  { "id": "t1", "title": "Pay rent", "due": "2026-10-15", "priority": 1 },
  { "id": "t2", "title": "Buy milk", "due": "2026-10-20", "list": "Home" },
  { "id": "t3", "title": "Call Ali", "due": "2026-10-20", "priority": 1, "list": "Home" },
  { "id": "t4", "title": "Someday", "list": "Home" },
  { "id": "t5", "title": "Done today", "due": "2026-10-19", "done": "2026-10-20" },
  { "id": "t6", "title": "Done long ago", "due": "2026-10-01", "done": "2026-10-02" },
  { "id": "t7", "title": "Water plants", "due": "2026-10-22",
    "repeat": { "freq": "weekly" } }
] })J";

static int rowsOn(const Rows &rows, const LocalDate &d)
{
    int n = 0;
    for (const AgendaRow &r : rows) n += r.day == d;
    return n;
}

static const AgendaRow *find(const Rows &rows, const char *id, const LocalDate &d)
{
    for (const AgendaRow &r : rows)
        if (strcmp(r.id, id) == 0 && r.day == d) return &r;
    return nullptr;
}

TEST(agenda_week_query)
{
    Entries e("entries");
    Todos t("todos");
    loadText(e, kWeek);
    loadText(t, kTodos);
    const Tz berlin = tzOf("Europe/Berlin");
    const int16_t home = (int16_t)zoneIndex("Europe/Berlin");
    Rows rows;
    queryDays(&e, &t, D(2026, 10, 19), D(2026, 10, 25), berlin, home, &rows);

    // Monday: the standup at 09:30, and nothing else (t5 is due Mon, done).
    const AgendaRow *mon = find(rows, "std", D(2026, 10, 19));
    CHECK(mon && mon->startLocal == 9 * 60 + 30 && mon->endLocal == 9 * 60 + 45 && mon->repeating);
    CHECK(find(rows, "t5", D(2026, 10, 19)) && find(rows, "t5", D(2026, 10, 19))->done);
    // Wednesday cancelled; Friday's moved to Saturday 11:00 with its own title.
    CHECK(find(rows, "std", D(2026, 10, 21)) == nullptr);
    CHECK(find(rows, "std", D(2026, 10, 23)) == nullptr);
    const AgendaRow *sat = find(rows, "std", D(2026, 10, 24));
    CHECK(sat && sat->startLocal == 11 * 60 && sat->exception && std::string(sat->title) == "Standup (Sat)");
    CHECK(sat && sat->original == D(2026, 10, 23));
    // The night shift crosses midnight: Tue 22:00–24:00 and Wed 00:00–02:00.
    const AgendaRow *n1 = find(rows, "late", D(2026, 10, 20)), *n2 = find(rows, "late", D(2026, 10, 21));
    CHECK(n1 && !n1->continued && n1->startLocal == 22 * 60 && n1->endLocal == 24 * 60);
    CHECK(n2 && n2->continued && n2->startLocal == 0 && n2->endLocal == 2 * 60);
    // An Istanbul 09:00 (+3) shows at 08:00 in Berlin (+2 until the 25th).
    const AgendaRow *ist = find(rows, "ist", D(2026, 10, 22));
    CHECK(ist && ist->startLocal == 8 * 60 && ist->otherZone && ist->remind);
    // A Custom rule shows its first occurrence only.
    CHECK(find(rows, "odd", D(2026, 10, 22)) && find(rows, "odd", D(2026, 10, 22))->custom);
    CHECK(find(rows, "odd", D(2026, 10, 29)) == nullptr);
    // The holiday covers Sat, Sun (and Mon, outside the window).
    const AgendaRow *h1 = find(rows, "hol", D(2026, 10, 24)), *h2 = find(rows, "hol", D(2026, 10, 25));
    CHECK(h1 && h1->allDay && !h1->continued && h1->dayOfSpan == 1 && h1->spanDays == 3);
    CHECK(h2 && h2->continued && h2->dayOfSpan == 2);
    // Saturday: all-day first, then timed.
    int satIdx = 0, hol = -1, std = -1;
    for (const AgendaRow &r : rows) {
        if (r.day != D(2026, 10, 24)) continue;
        if (strcmp(r.id, "hol") == 0) hol = satIdx;
        if (strcmp(r.id, "std") == 0) std = satIdx;
        ++satIdx;
    }
    CHECK(hol == 0 && std == 1);
    // Tuesday's to-dos: undone first, high priority first.
    int tue = 0;
    const char *order[3] = {};
    for (const AgendaRow &r : rows)
        if (r.day == D(2026, 10, 20) && r.kind == AgendaRow::Kind::Todo && tue < 3) order[tue++] = r.id;
    CHECK(tue == 2 && std::string(order[0]) == "t3" && std::string(order[1]) == "t2");
}

TEST(agenda_query_across_dst)
{
    // Berlin leaves summer time on Sun 25 Oct 2026; a 09:30 standup stays 09:30.
    Entries e("entries");
    loadText(e, kWeek);
    const Tz berlin = tzOf("Europe/Berlin");
    Rows rows;
    queryDays(&e, nullptr, D(2026, 10, 26), D(2026, 11, 1), berlin, -1, &rows);
    const AgendaRow *mon = find(rows, "std", D(2026, 10, 26));
    CHECK(mon && mon->startLocal == 9 * 60 + 30);
    // Seen from New York (still on summer time until Nov 1), the same standup is 04:30.
    const Tz ny = tzOf("America/New_York");
    rows.clear();
    queryDays(&e, nullptr, D(2026, 10, 26), D(2026, 10, 26), ny, -1, &rows);
    mon = find(rows, "std", D(2026, 10, 26));
    CHECK(mon && mon->startLocal == 4 * 60 + 30);
    // Lord Howe: a half-hour DST shift must not break the day mapping.
    const Tz lh = tzOf("Australia/Lord_Howe");
    rows.clear();
    queryDays(&e, nullptr, D(2026, 10, 1), D(2026, 10, 31), lh, -1, &rows);
    // 09:30 Berlin (07:30Z) on Monday is 18:30 the same Monday at +11.
    CHECK_EQ(rowsOn(rows, D(2026, 10, 19)), 1);
    const AgendaRow *lhMon = find(rows, "std", D(2026, 10, 19));
    CHECK(lhMon && lhMon->startLocal == 18 * 60 + 30);
}

TEST(agenda_month_counts_and_next)
{
    Entries e("entries");
    Todos t("todos");
    loadText(e, kWeek);
    loadText(t, kTodos);
    const Tz berlin = tzOf("Europe/Berlin");
    hb::json::Vec<int> counts;
    countDays(&e, &t, D(2026, 10, 19), D(2026, 10, 25), berlin, &counts);
    CHECK_EQ(counts.size(), 7u);
    CHECK_EQ(counts[0], 1);  // Monday: standup (t5 is done: not counted)
    CHECK_EQ(counts[1], 3);  // Tuesday: night shift, two to-dos
    CHECK_EQ(counts[5], 2);  // Saturday: holiday, moved standup

    Rows next;
    const int64_t now = localToUtc(2026, 10, 20, 12, 0, 0, berlin);
    nextRows(&e, now, berlin, 14, 3, &next);
    CHECK_EQ(next.size(), 3u);
    if (next.size() == 3) {
        CHECK(std::string(next[0].id) == "late");  // Tue 22:00
        // Thu 09:00 Istanbul and Thu 08:00 Berlin are the same instant: file order.
        CHECK(std::string(next[1].id) == "ist");
        CHECK(std::string(next[2].id) == "odd");
    }
}

TEST(agenda_todo_rows)
{
    Todos t("todos");
    loadText(t, kTodos);
    const LocalDate today = D(2026, 10, 20);
    Rows rows;
    todoRows(&t, nullptr, today, 12 * 60, false, &rows);
    std::string ids;
    for (const AgendaRow &r : rows) ids += std::string(r.id) + " ";
    // Overdue first, then by due, then priority; no due last; today's done struck at the end; old done hidden.
    CHECK_EQ(ids, std::string("t1 t3 t2 t7 t4 t5 "));
    rows.clear();
    todoRows(&t, "Home", today, 12 * 60, false, &rows);
    CHECK_EQ(rows.size(), 3u);
    rows.clear();
    todoRows(&t, nullptr, today, 12 * 60, true, &rows);
    CHECK_EQ(rows.size(), 7u);
    rows.clear();
    dueRows(&t, today, 12 * 60, &rows);
    ids.clear();
    for (const AgendaRow &r : rows) ids += std::string(r.id) + " ";
    CHECK_EQ(ids, std::string("t1 t3 t2 "));
    hb::json::Vec<const char *> lists;
    todoLists(&t, &lists);
    CHECK(lists.size() == 2 && std::string(lists[0]) == "" && std::string(lists[1]) == "Home");
}

// ---- drafts --------------------------------------------------------------------------

TEST(draft_repeat_presets)
{
    const LocalDate fri = D(2026, 10, 23), lastFri = D(2026, 10, 30);
    for (int i = 0; i < kRepeatPresets - 1; ++i) {
        const auto p = (RepeatPreset)i;
        const Repeat r = repeatFromPreset(p, fri, LocalDate{});
        CHECK(repeatPresetOf(r, false, fri) == p);
    }
    // A hand-written weekly rule on the start's own weekday is Weekly.
    Repeat r;
    r.freq = Repeat::Freq::Weekly;
    r.days = 1u << 5;
    CHECK(repeatPresetOf(r, false, fri) == RepeatPreset::Weekly);
    r.days = (1u << 5) | (1u << 1);
    CHECK(repeatPresetOf(r, false, fri) == RepeatPreset::Custom);
    // The last Friday is "-1", the 4th Friday of a 31-day month is too (23 + 7 = 30 ≤ 31 → 4th).
    CHECK(repeatFromPreset(RepeatPreset::MonthlyNth, lastFri, {}).nth == -1);
    CHECK(repeatFromPreset(RepeatPreset::MonthlyNth, fri, {}).nth == 4);
    Repeat counted = repeatFromPreset(RepeatPreset::Daily, fri, {});
    counted.count = 5;
    CHECK(repeatPresetOf(counted, false, fri) == RepeatPreset::Custom);
    CHECK(repeatPresetOf(Repeat{}, true, fri) == RepeatPreset::Custom);
}

TEST(draft_remind_presets)
{
    for (bool timed : {true, false}) {
        const RemindPreset *list;
        const int n = remindPresetsFor(timed, &list);
        for (int i = 0; i < n; ++i) CHECK(remindPresetOf(remindFromPreset(list[i], timed), timed) == list[i]);
    }
    Remind r;
    r.kind = Remind::Kind::Before;
    r.before = 45;
    CHECK(remindPresetOf(r, true) == RemindPreset::Custom);
}

static const char *kOne = R"J({ "schema": 1, "entries": [
  { "id": "a", "title": "Dentist", "start": "2026-10-20T09:00", "zone": "Europe/Istanbul", "minutes": 45,
    "remind": { "before": 45 }, "colour": "teal", "location": "Kadikoy",
    "repeat": { "freq": "weekly", "bysetpos": [1] }, "snoozeUntil": "2026-10-20T05:50:00Z" }
] })J";

TEST(draft_entry_keeps_custom_and_unknown)
{
    Entries b("entries");
    loadText(b, kOne);
    Entry *a = b.find("a");
    CHECK(a != nullptr);
    if (a == nullptr) return;
    EntryDraft d;
    draftFromEntry(*a, 0, &d);
    CHECK(d.repeat == RepeatPreset::Custom && d.remind == RemindPreset::Custom);
    CHECK(std::string(d.location) == "Kadikoy" && d.zone == zoneIndex("Europe/Istanbul"));
    const std::string repeatBefore = json(cJSON_GetObjectItem(a->node, "repeat"));
    // Only the title changes: rule, reminder, colour, snooze untouched.
    snprintf(d.title, sizeof d.title, "Dentist (Dr. Ak)");
    applyEntry(a->node, d);
    b.changed(*a);
    CHECK_EQ(json(cJSON_GetObjectItem(a->node, "repeat")), repeatBefore);
    CHECK_EQ(std::string(hb::json::str(a->node, "colour", "")), std::string("teal"));
    CHECK(a->remind.kind == Remind::Kind::Before && a->remind.before == 45);
    CHECK(a->snoozeUntil != 0);
    // Moving it clears the snooze; making it all-day drops the timed fields and the Custom "before".
    d.timed = false;
    d.days = 2;
    applyEntry(a->node, d);
    b.changed(*a);
    CHECK(a->ok && !a->timed && a->days == 2 && a->snoozeUntil == 0);
    CHECK(cJSON_GetObjectItem(a->node, "zone") == nullptr && cJSON_GetObjectItem(a->node, "minutes") == nullptr);
    CHECK(a->remind.kind == Remind::Kind::None);
    CHECK_EQ(json(cJSON_GetObjectItem(a->node, "repeat")), repeatBefore);
    // Picking a preset finally replaces the Custom rule.
    d.repeat = RepeatPreset::Weekly;
    applyEntry(a->node, d);
    b.changed(*a);
    CHECK(!a->custom && a->repeat.freq == Repeat::Freq::Weekly);
}

TEST(draft_entry_new_and_rule_spelling)
{
    EntryDraft d;
    draftNewEntry(D(2026, 10, 20), 14 * 60 + 10, true, (int16_t)zoneIndex("Europe/Berlin"), &d);
    CHECK(d.start == 15 * 60 && d.remind == RemindPreset::Min15);
    snprintf(d.title, sizeof d.title, "Review");
    d.repeat = RepeatPreset::Weekdays;
    d.until = D(2026, 12, 31);
    hb::json::Doc node(entryFromDraft(d));
    Entry e;
    parseEntry(node.get(), &e);
    CHECK(e.ok && e.timed && e.start == 15 * 60 && e.minutes == 60 && e.zone == zoneIndex("Europe/Berlin"));
    CHECK(e.repeat.freq == Repeat::Freq::Weekly && e.repeat.days == 0x3E && e.repeat.until == D(2026, 12, 31));
    CHECK(e.remind.kind == Remind::Kind::Before && e.remind.before == 15);
    CHECK(cJSON_GetObjectItem(node.get(), "location") == nullptr);

    // "days": ["tu"] on a Tuesday is Weekly; saving unchanged keeps that spelling.
    const char *text = R"J({ "schema": 1, "entries": [ { "id": "w", "title": "Gym", "start": "2026-10-20T18:00",
        "zone": "Europe/Berlin", "minutes": 60, "repeat": { "freq": "weekly", "days": ["tu"] } } ] })J";
    Entries b("entries");
    loadText(b, text);
    Entry *w = b.find("w");
    EntryDraft wd;
    draftFromEntry(*w, -1, &wd);
    CHECK(wd.repeat == RepeatPreset::Weekly);
    applyEntry(w->node, wd);
    CHECK(json(cJSON_GetObjectItem(w->node, "repeat")).find("\"tu\"") != std::string::npos);
    // Moving it to Thursday rewrites the rule for the new weekday.
    wd.date = D(2026, 10, 22);
    applyEntry(w->node, wd);
    b.changed(*w);
    Rows rows;
    queryDays(&b, nullptr, D(2026, 10, 26), D(2026, 11, 1), tzOf("Europe/Berlin"), -1, &rows);
    CHECK(rows.size() == 1 && rows[0].day == D(2026, 10, 29));
}

TEST(draft_occurrence_exceptions)
{
    Entries b("entries");
    loadText(b, kWeek);
    Entry *s = b.find("std");
    const Tz berlin = tzOf("Europe/Berlin");
    // "This one": Monday 26 Oct moved to 10:00, retitled.
    hb::json::Vec<Occurrence> occ;
    expand(*s, D(2026, 10, 26), D(2026, 10, 26), berlin, &occ);
    CHECK_EQ(occ.size(), 1u);
    if (occ.size() != 1) return;
    EntryDraft d;
    draftFromOccurrence(*s, occ[0], -1, berlin, &d);
    CHECK(d.date == D(2026, 10, 26) && d.start == 9 * 60 + 30);
    d.start = 10 * 60;
    snprintf(d.title, sizeof d.title, "Standup (moved)");
    applyOccurrence(s->node, *s, D(2026, 10, 26), d);
    b.changed(*s);
    Rows rows;
    queryDays(&b, nullptr, D(2026, 10, 26), D(2026, 10, 28), berlin, -1, &rows);
    const AgendaRow *m = find(rows, "std", D(2026, 10, 26));
    CHECK(m && m->startLocal == 10 * 60 && std::string(m->title) == "Standup (moved)" && m->exception);
    const AgendaRow *w = find(rows, "std", D(2026, 10, 28));
    CHECK(w && w->startLocal == 9 * 60 + 30 && !w->exception);
    // Editing the moved one back to the rule removes its exception.
    occ.clear();
    expand(*s, D(2026, 10, 26), D(2026, 10, 26), berlin, &occ);
    draftFromOccurrence(*s, occ[0], -1, berlin, &d);
    CHECK(d.start == 10 * 60);
    d.start = 9 * 60 + 30;
    snprintf(d.title, sizeof d.title, "Standup");
    applyOccurrence(s->node, *s, D(2026, 10, 26), d);
    b.changed(*s);
    CHECK_EQ(s->exceptions.size(), 2u);  // the two from the file
    // "This one" deleted.
    cancelOccurrence(s->node, D(2026, 10, 28));
    b.changed(*s);
    rows.clear();
    queryDays(&b, nullptr, D(2026, 10, 26), D(2026, 10, 30), berlin, -1, &rows);
    CHECK(find(rows, "std", D(2026, 10, 28)) == nullptr && find(rows, "std", D(2026, 10, 30)) != nullptr);
}

TEST(draft_todo)
{
    Todos t("todos");
    loadText(t, R"J({ "schema": 1, "todos": [
      { "id": "r", "title": "Rent", "due": "2026-10-31", "repeat": { "freq": "monthly", "from": "due", "anchor": "2026-01-31" },
        "remind": { "daysBefore": 0, "at": "09:00" }, "x": 1 } ] })J");
    Todo *r = t.find("r");
    TodoDraft d;
    draftFromTodo(*r, &d);
    CHECK(d.repeat == RepeatPreset::MonthlyDay && !d.fromCompletion && d.remind == RemindPreset::SameDay);
    snprintf(d.title, sizeof d.title, "Pay rent");
    applyTodo(r->node, d);
    t.changed(*r);
    // Unchanged rule keeps its anchor (Jan 31 → no month-end drift).
    CHECK(r->anchor == D(2026, 1, 31) && r->repeat.freq == Repeat::Freq::Monthly && !r->repeat.fromCompletion);
    CHECK(hb::json::num(r->node, "x", 0) == 1);
    // No due date → no repeat, no reminder.
    d.due = LocalDate{};
    applyTodo(r->node, d);
    t.changed(*r);
    CHECK(!r->repeat.repeats() && r->remind.kind == Remind::Kind::None && !r->due.valid());
    // A new weekly to-do from completion writes no "from".
    TodoDraft n;
    snprintf(n.title, sizeof n.title, "Water");
    n.due = D(2026, 10, 22);
    n.repeat = RepeatPreset::Weekly;
    hb::json::Doc node(todoFromDraft(n));
    Todo nt;
    parseTodo(node.get(), &nt);
    CHECK(nt.ok && nt.repeat.freq == Repeat::Freq::Weekly && nt.repeat.fromCompletion);
    CHECK(json(node.get()).find("\"from\"") == std::string::npos);
}

TEST(draft_alarm)
{
    AlarmDraft d;
    d.time = 6 * 60 + 45;
    d.days = 0x3E;
    d.tone = Tone::Rising;
    hb::json::Doc node(alarmFromDraft(d));
    Alarm a;
    parseAlarm(node.get(), &a);
    CHECK(a.ok && a.time == 405 && a.days == 0x3E && std::string(a.title()) == "Alarm");
    CHECK(toneOf(node.get()) == Tone::Rising);
    CHECK(json(node.get()).find("[\"mo\", \"tu\", \"we\", \"th\", \"fr\"]") != std::string::npos);
    // An unknown tone in the file survives an edit that does not touch the tone.
    hb::json::setStr(node.get(), "tone", "harp");
    parseAlarm(node.get(), &a);
    AlarmDraft e;
    draftFromAlarm(a, &e);
    CHECK(e.tone == Tone::Chime);
    e.days = 0;
    e.date = nextOnceDate(e.time, D(2026, 10, 20), 7 * 60);
    applyAlarm(node.get(), e);
    parseAlarm(node.get(), &a);
    CHECK(a.ok && a.days == 0 && a.date == D(2026, 10, 21));
    CHECK_EQ(std::string(hb::json::str(node.get(), "tone", "")), std::string("harp"));
    CHECK(nextOnceDate(8 * 60, D(2026, 10, 20), 7 * 60) == D(2026, 10, 20));
}

// ---- habits and notes ------------------------------------------------------------------

TEST(habits_streaks)
{
    Habits h("habits");
    loadText(h, R"J({ "schema": 1, "habits": [
      { "id": "walk", "name": "Walk", "done": ["2026-10-17", "2026-10-18", "2026-10-19", "2026-10-15", "2026-10-19"] },
      { "id": "gym", "name": "Gym", "days": ["mo", "we", "fr"], "done": ["2026-10-14", "2026-10-16", "2026-10-19"] },
      { "id": "bad", "name": "Bad", "days": ["xx"] } ] })J");
    Habit *walk = h.find("walk"), *gym = h.find("gym");
    CHECK(walk && walk->ok && walk->days == 0x7F && walk->done.size() == 4);
    CHECK(!h.find("bad")->ok);
    const LocalDate tue = D(2026, 10, 20);
    // Today not done yet: yesterday's run (17–19) counts; the 16th breaks it.
    CHECK_EQ(habitStreak(*walk, tue), 3);
    habitSet(h, *walk, tue, true, tue);
    CHECK_EQ(habitStreak(*walk, tue), 4);
    habitSet(h, *walk, tue, false, tue);
    CHECK_EQ(habitStreak(*walk, tue), 3);
    // Gym on Mon/Wed/Fri: Tue is not due, so Mon, Fri, Wed run on: 3.
    CHECK(!habitDue(*gym, tue) && habitDue(*gym, D(2026, 10, 19)));
    CHECK_EQ(habitStreak(*gym, tue), 3);
    // Old dates are pruned when ticking.
    habitSet(h, *walk, D(2025, 1, 1), true, tue);
    CHECK(!habitDone(*walk, D(2025, 1, 1)));
    CHECK(habitDone(*walk, D(2026, 10, 15)));
    CHECK(h.dirty);
}

TEST(notes_and_habit_drafts)
{
    Notes n("notes");
    loadText(n, R"J({ "schema": 1, "notes": [ { "id": "n1", "text": "Charger", "pinned": false, "y": [1] },
                                             { "id": "n2", "text": "Code 4471" } ] })J");
    CHECK(!n.find("n1")->pinned && n.find("n2")->pinned);
    NoteDraft d;
    draftFromNote(*n.find("n1"), &d);
    d.pinned = true;
    applyNote(n.find("n1")->node, d);
    n.changed(*n.find("n1"));
    CHECK(n.find("n1")->pinned && json(n.find("n1")->node).find("\"y\"") != std::string::npos);
    hb::json::Doc made(noteFromDraft(d, 1792000000));
    Note nn;
    parseNote(made.get(), &nn);
    CHECK(nn.created == 1792000000 && std::string(nn.title()) == "Charger");

    HabitDraft hd;
    snprintf(hd.name, sizeof hd.name, "Read");
    hd.days = 0;  // none picked means every day
    hb::json::Doc hn(habitFromDraft(hd, D(2026, 10, 20)));
    Habit hh;
    parseHabit(hn.get(), &hh);
    CHECK(hh.ok && hh.days == 0x7F && hh.created == D(2026, 10, 20) && hh.done.empty());
}

// ---- timed list items (DECISIONS 2026-10-18) -------------------------------------------

static const char *kTimed = R"J({ "schema": 1, "todos": [
  { "id": "by", "title": "Pay rent", "due": "2026-10-20", "time": "17:00", "timeKind": "by" },
  { "id": "at", "title": "Call Ali", "due": "2026-10-20", "time": "09:30", "timeKind": "at",
    "remind": { "before": 15 } },
  { "id": "plain", "title": "Milk", "due": "2026-10-20" },
  { "id": "notime", "title": "No due, time ignored", "time": "10:00" },
  { "id": "nokind", "title": "Time without kind", "due": "2026-10-21", "time": "08:00" } ] })J";

TEST(todo_time_parse)
{
    Todos t("todos");
    loadText(t, kTimed);
    CHECK(t.find("by")->timeKind == TodoTime::By && t.find("by")->time == 17 * 60);
    CHECK(t.find("at")->timeKind == TodoTime::At && t.find("at")->time == 9 * 60 + 30);
    CHECK(t.find("plain")->timeKind == TodoTime::None);
    CHECK(t.find("notime")->timeKind == TodoTime::None);   // a time needs a due date
    CHECK(t.find("nokind")->timeKind == TodoTime::At);     // a time alone means "at"
}

TEST(todo_time_rows_and_overdue)
{
    Todos t("todos");
    loadText(t, kTimed);
    const LocalDate day = D(2026, 10, 20);
    Rows rows;
    // 16:00: nothing is late yet... except "at 09:30", whose time has passed.
    todoRows(&t, nullptr, day, 16 * 60, false, &rows);
    std::string ids;
    for (const AgendaRow &r : rows) ids += std::string(r.id) + (r.overdue ? "!" : "") + " ";
    CHECK_EQ(ids, std::string("at! by plain nokind notime "));
    // 17:30: the deadline has passed too.
    rows.clear();
    todoRows(&t, nullptr, day, 17 * 60 + 30, false, &rows);
    ids.clear();
    for (const AgendaRow &r : rows) ids += std::string(r.id) + (r.overdue ? "!" : "") + " ";
    CHECK_EQ(ids, std::string("at! by! plain nokind notime "));
    // On the day page: "at" sits among the timed entries, "by" with the to-dos.
    rows.clear();
    queryDays(nullptr, &t, day, day, tzOf("Europe/Istanbul"), -1, &rows);
    const AgendaRow *at = find(rows, "at", day), *by = find(rows, "by", day);
    CHECK(at && !at->allDay && at->startLocal == 9 * 60 + 30 && at->todoTime == TodoTime::At);
    CHECK(by && by->allDay && by->todoTime == TodoTime::By && by->startLocal == 17 * 60);
}

TEST(todo_time_reminder_counts_from_the_time)
{
    Todos t("todos");
    loadText(t, kTimed);
    const Tz ist = tzOf("Europe/Istanbul");
    hb::json::Vec<Fired> up;
    const int64_t from = localToUtc(2026, 10, 20, 0, 0, 0, ist);
    upcoming(nullptr, &t, nullptr, from, from + 86400, ist, &up, 8);
    bool found = false;
    for (const Fired &f : up) {
        if (std::string(f.id) != "at") continue;
        found = true;
        CHECK_EQ(f.due, localToUtc(2026, 10, 20, 9, 15, 0, ist));   // 15 min before 09:30
        CHECK_EQ(f.event, localToUtc(2026, 10, 20, 9, 30, 0, ist));
    }
    CHECK(found);
}

TEST(todo_time_draft)
{
    TodoDraft d;
    snprintf(d.title, sizeof d.title, "Dentist call");
    d.due = D(2026, 10, 22);
    d.timeKind = TodoTime::At;
    d.time = 10 * 60;
    d.remind = RemindPreset::Min10;
    hb::json::Doc node(todoFromDraft(d));
    Todo t;
    parseTodo(node.get(), &t);
    CHECK(t.ok && t.timeKind == TodoTime::At && t.time == 600);
    CHECK(t.remind.kind == Remind::Kind::Before && t.remind.before == 10);
    TodoDraft back;
    draftFromTodo(t, &back);
    CHECK(back.timeKind == TodoTime::At && back.time == 600 && back.remind == RemindPreset::Min10);
    // Back to date-only: time fields go, a "before" reminder becomes a day preset.
    back.timeKind = TodoTime::None;
    back.remind = RemindPreset::SameDay;
    applyTodo(node.get(), back);
    parseTodo(node.get(), &t);
    CHECK(t.timeKind == TodoTime::None && cJSON_GetObjectItem(node.get(), "time") == nullptr);
    CHECK(t.remind.kind == Remind::Kind::DayAt);
}

TEST(draft_same_ignores_bytes_after_text)
{
    EntryDraft a, b;
    snprintf(a.title, sizeof a.title, "Memo test");
    snprintf(b.title, sizeof b.title, "Memo test");
    b.title[13] = ' ';  // left behind by a text field, past the terminator
    CHECK(sameDraft(a, b));
    b.minutes = 30;
    CHECK(!sameDraft(a, b));
    b = a;
    b.note[0] = 'x';
    CHECK(!sameDraft(a, b));
    TodoDraft t, u;
    snprintf(t.title, sizeof t.title, "Call");
    u = t;
    u.title[20] = 'z';
    CHECK(sameDraft(t, u));
    u.priority = 1;
    CHECK(!sameDraft(t, u));
}

