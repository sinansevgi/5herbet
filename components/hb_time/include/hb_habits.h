#pragma once

// Habits and dashboard notes (docs/apps/agenda.md "Files", dashboard.md).
// Pure: no ESP-IDF beyond cJSON. Same rules as the schedule files: each
// record keeps its node, unknown fields are written back unchanged.
//
//   agenda/habits.json  { "habits": [ { "id", "name", "days": ["mo", …],
//                                        "done": ["YYYY-MM-DD", …], "created" } ] }
//   agenda/notes.json   { "notes":  [ { "id", "text", "pinned", "created" } ] }

#include <cstdint>

#include "hb_schedule.h"

namespace hb::time {

// Done dates older than this (from today) are dropped when a habit is ticked:
// the streak never looks further back.
constexpr int kHabitKeepDays = 400;

struct Habit {
    cJSON *node = nullptr;
    bool ok = false;
    uint8_t days = 0x7F;  // bit per tm_wday; a missing "days" means every day
    hb::json::Vec<LocalDate> done;  // sorted, unique
    LocalDate created;

    const char *id() const;
    const char *title() const;  // the "name"
};

struct Note {
    cJSON *node = nullptr;
    bool ok = false;
    bool pinned = true;
    int64_t created = 0;  // UTC; 0 = unknown

    const char *id() const;
    const char *title() const;  // the "text"
};

using Habits = Book<Habit>;
using Notes = Book<Note>;

void parseHabit(cJSON *node, Habit *out);
void parseNote(cJSON *node, Note *out);

bool habitDue(const Habit &h, const LocalDate &d);
bool habitDone(const Habit &h, const LocalDate &d);
// Ticks or unticks `d`; prunes dates older than kHabitKeepDays before `today`.
void habitSet(Habits &book, Habit &h, const LocalDate &d, bool done, const LocalDate &today);
// Consecutive due days that are done, ending today — or yesterday's run while
// today is due and not yet done. Days not due neither count nor break it.
int habitStreak(const Habit &h, const LocalDate &today);

}  // namespace hb::time
