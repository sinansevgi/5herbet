#pragma once

// Task lines and the journal (docs/apps/word.md "Task extraction",
// "Capture"). Pure. hb_word does not know hb_time (domain peers never
// include each other): dates here are plain civil days, and the app layer
// turns a parsed task into a to-do.

#include <cstdint>
#include <string_view>

#include "hb_text.h"

namespace hb::word {

struct Day {
    int y = 1970, m = 1, d = 1;
    bool operator==(const Day &) const = default;
};

int weekday(Day d);           // 0 = Sunday
Day addDays(Day d, int n);
int daysInMonth(int y, int m);

// What "call Ali tomorrow at 3pm" means: the title without the date words,
// and the due day / time the words named.
struct TaskParse {
    Str title;
    bool hasDate = false;
    Day date;
    int minutes = -1;  // minutes after midnight; -1 = no time
};

// Understood (case-insensitive; "on", "by", "at", "next" go with them):
//   today, tomorrow (tmrw), mon … sun and full names (the next such day,
//   never today), 2026-10-21, 21 oct / oct 21 / 21 october [2027],
//   21/10 and 21.10 (day first) [/2027], at 15:00, 15:00, 3pm, 3:30pm, at 15, noon.
// A time with no day means today (tomorrow if that time has passed — the
// caller passes `nowMinutes`, or -1 to always take today).
TaskParse parseTask(std::string_view text, Day today, int nowMinutes = -1);

// A "- [ ] …" / "- [x] …" line. `textStart`: where the task's words begin.
bool taskLine(std::string_view line, bool *checked, size_t *textStart);
// The `<!-- todo:ID -->` anchor. `begin`: its first byte, with the blanks
// before it. False when the line has none.
bool findAnchor(std::string_view line, std::string_view *id, size_t *begin);
// The task's words: after the box, without the anchor, trimmed.
std::string_view taskText(std::string_view line);
// The line made a checkbox item if it is not one ("call Ali" -> "- [ ] call
// Ali"; "- call Ali" -> "- [ ] call Ali"), with ` <!-- todo:ID -->` at its end
// (replacing an old anchor).
Str withAnchor(std::string_view line, std::string_view id);
Str withChecked(std::string_view line, bool checked);

// Journal: "2026-10-18.md" (in /sd/Home/Journal),
// "# Saturday 18 October 2026", "## 14:05".
Str journalPath(Day d);
Str journalTitle(Day d);
Str captureHeading(int hour, int minute);
// "2026-10-18.md" -> true and the day; anything else -> false.
bool journalDay(std::string_view fileName, Day *out);

// One journal entry as Agenda's Day view lists it: the "## HH:MM" heading's
// time ("" for text before the first heading, under the title) and the first
// line of text below it, markup prefix stripped, cut to fit on a UTF-8
// boundary ("" when the entry is still empty).
struct JournalEntry {
    char time[6];
    char text[96];
};
void journalEntries(std::string_view doc, Vec<JournalEntry> &out);

}  // namespace hb::word
