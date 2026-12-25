#pragma once

// hb_app_agenda — the diary: Week spread, Day, Month and Lists over the
// schedule store (docs/apps/agenda.md; lists are a view here again, their
// items may carry a time — DECISIONS 2026-10-18). Habits are their own app.
// It never decides when anything rings and never touches a file.

#include "hb_calendar.h"
#include "hb_geo.h"
#include "hb_shell.h"

namespace hb::app::agenda {

const hb::shell::App *app();

// For links from elsewhere (the dashboard): switch to Agenda in that view.
void showDay(const hb::time::LocalDate &day);
void showLists();

// The day's journal on the Day page (DECISIONS 2026-10-18 "Word looks like
// Pocket Word"), through links main wires to Word — Agenda reads no file.
struct JournalLine {
    char time[6];   // "14:05"; "" for text above the first time heading
    char text[96];  // the entry's first line; "" while empty
};
struct JournalLinks {
    // Up to `max` entries of that day's journal; 0 when it has none.
    int (*read)(const hb::time::LocalDate &day, JournalLine *out, int max);
    // Opens the day's journal in Word; `newEntry` adds a time heading (today).
    void (*open)(const hb::time::LocalDate &day, bool newEntry);
};
void setJournalLinks(const JournalLinks &links);

// Memos attached to an entry or to-do (DECISIONS 2026-12-20), through links
// main wires to Record — Agenda plays and records nothing itself.
struct MemoLinks {
    void (*play)(const char *path);     // opens the memo in Record
    bool (*recordFor)(const char *id);  // starts a memo attached to the item
};
void setMemoLinks(const MemoLinks &links);

// The last good GPS fix, for the Day view's sunrise and sunset (the home
// city's when there is none under 24 h old); nothing sets it in this version.
void setHereSource(bool (*getFix)(hb::time::SavedGpsFix *out));

}  // namespace hb::app::agenda
