#pragma once

// Civil calendar arithmetic and the text forms the files use (spec:
// docs/apps/time-engine.md). Pure: no ESP-IDF. Proleptic Gregorian.

#include <compare>
#include <cstddef>
#include <cstdint>

#include "hb_zone_convert.h"

namespace hb::time {

// A date with no time and no zone: all-day entries, to-do due dates (LESSONS
// H39). {0,0,0} is "none".
struct LocalDate {
    int16_t year = 0;
    int8_t month = 0;  // 1–12
    int8_t day = 0;    // 1–31

    bool valid() const;
    int64_t days() const { return daysFromCivil(year, month, day); }  // since 1970-01-01
    static LocalDate fromDays(int64_t days);
    friend bool operator==(const LocalDate &, const LocalDate &) = default;
    friend auto operator<=>(const LocalDate &a, const LocalDate &b) { return a.days() <=> b.days(); }
};

// Minutes after local midnight, 0–1439. -1 = none.
using WallMinutes = int16_t;

bool isLeap(int year);
int daysInMonth(int year, int month);
int weekday(int64_t days);  // 0 = Sunday … 6 = Saturday (tm_wday)
inline int weekday(const LocalDate &d) { return weekday(d.days()); }
LocalDate addDays(const LocalDate &d, int64_t n);
// `months` after `anchor`, with the day clamped to the month's end. Always
// computed from the anchor, so Jan 31 + 1 = Feb 28, + 2 = Mar 31 (no drift).
LocalDate addMonthsClamped(const LocalDate &anchor, int64_t months);
// The nth `wday` of a month: n 1–5, or -1 for the last. Invalid date if the
// month has no such day (a 5th Monday).
LocalDate nthWeekday(int year, int month, int n, int wday);
// ISO 8601 week number, 1–53 (the week with the year's first Thursday is 1).
int isoWeek(const LocalDate &d);

// Weekday names in files: "su" "mo" "tu" "we" "th" "fr" "sa". -1 if unknown.
int parseWeekday(const char *s);
const char *weekdayName(int wday);

// Text forms. Parsers are strict (exact length, ranges checked) and return
// false on anything else.
bool parseDate(const char *s, LocalDate *out);                   // "2026-10-20"
bool parseWall(const char *s, WallMinutes *out);                 // "09:30"
bool parseDateTime(const char *s, LocalDate *d, WallMinutes *m); // "2026-10-20T09:30"
bool parseInstant(const char *s, int64_t *utc);                  // "2026-10-20T06:30:00Z"
void formatDateIso(char *buf, size_t len, const LocalDate &d);
void formatWall(char *buf, size_t len, WallMinutes m);
void formatDateTime(char *buf, size_t len, const LocalDate &d, WallMinutes m);
void formatInstant(char *buf, size_t len, int64_t utc);

}  // namespace hb::time
