#pragma once

// What the Agenda views and the dashboard show (docs/apps/agenda.md "Views",
// dashboard.md). Pure: takes the books, the home zone and `now`; returns
// rows as copies (titles copied, no pointers into a store), so a view can
// draw them after the store's lock is released.

#include <cstdint>

#include "hb_habits.h"
#include "hb_schedule.h"

namespace hb::time {

struct AgendaRow {
    enum class Kind : uint8_t { Entry, Todo };
    Kind kind = Kind::Entry;
    char id[24] = {};
    char title[96] = {};
    LocalDate day;          // the home-zone day this row is shown on
    LocalDate original;     // entries: the occurrence's rule date (the exception key)
    bool allDay = false;    // all-day entry (or a to-do)
    bool continued = false; // all-day: not its first day; timed: started the day before
    int32_t dayOfSpan = 1, spanDays = 1;  // all-day: "day 2 of 3"
    int64_t startUtc = 0, endUtc = 0;
    WallMinutes startLocal = -1, endLocal = -1;  // timed: home-zone wall clock on `day`
    bool repeating = false, custom = false, exception = false;
    bool remind = false;
    int8_t priority = 2;    // to-dos
    bool done = false;      // to-dos
    TodoTime todoTime = TodoTime::None;  // to-dos: by / at `startLocal`
    bool overdue = false;   // to-dos: past their date, or past their time today (todoRows, dueRows)
    bool otherZone = false; // timed: its zone differs from home
};

using Rows = hb::json::Vec<AgendaRow>;

// The local date of `utc` in `home`.
LocalDate homeDate(int64_t utc, const Tz &home);
// Minutes after local midnight of `utc` in `home`.
WallMinutes homeWall(int64_t utc, const Tz &home);

// Every entry occurrence and every to-do due on a home-zone day in
// [from, to], sorted by day, then all-day entries (by title), timed entries
// (by start), to-dos (undone first, then priority). Multi-day all-day entries
// appear on each day they cover; timed ones that cross midnight appear on
// each day too (marked `continued`). `homeZone` is the kZones index of home
// (for `otherZone`), -1 if unknown.
void queryDays(const Entries *entries, const Todos *todos, const LocalDate &from, const LocalDate &to,
               const Tz &home, int16_t homeZone, Rows *out);

// Rows per day for the month grid's dot density, [from, to] (counts only).
void countDays(const Entries *entries, const Todos *todos, const LocalDate &from, const LocalDate &to,
               const Tz &home, hb::json::Vec<int> *perDay);

// The next `max` things after `now` (dashboard *Next*): timed occurrences
// starting after now, and all-day entries starting after today, within
// `horizonDays`; soonest first.
void nextRows(const Entries *entries, int64_t now, const Tz &home, int horizonDays, size_t max, Rows *out);

// To-dos for the Lists view: in `list` ("" = Inbox, null = every list),
// sorted overdue first, then by due date and time, then priority; no due date
// last. Overdue: a date before today, or today past its time (`nowWall`, the
// home zone's wall clock). Done one-offs show on the day they were done
// (struck) and, with `showDone`, always.
void todoRows(const Todos *todos, const char *list, const LocalDate &today, WallMinutes nowWall, bool showDone,
              Rows *out);

// Overdue and due-today undone to-dos (dashboard *Due*), sorted as above.
void dueRows(const Todos *todos, const LocalDate &today, WallMinutes nowWall, Rows *out);

// The distinct list names, in first-seen order ("" for Inbox when used).
// The pointers are into the book: copy them before its lock is released.
void todoLists(const Todos *todos, hb::json::Vec<const char *> *out);

// Orders to-do rows as the Lists view does (marks `overdue` first).
void sortTodoRows(Rows *rows, const LocalDate &today, WallMinutes nowWall);

}  // namespace hb::time
