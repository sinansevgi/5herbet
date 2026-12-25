#pragma once

// POSIX TZ rules, evaluated without touching the process's TZ (DECISIONS
// 2026-10-17, M5): any zone's offset at any instant, for entries that keep
// their own zone and for the world clock. Pure: no ESP-IDF.
//
// Grammar (POSIX.1-2017 §8.3, plus the common extensions newlib and glibc
// accept): std offset [dst [offset] [,start[/time],end[/time]]]
//   names: 3+ letters, or <...> quoted (<+0330>);
//   offsets west-positive, [+-]hh[:mm[:ss]];
//   dates Jn (1–365, never Feb 29), n (0–365), Mm.w.d;
//   transition times may be negative or past 24 h (M9.1.6/24, /-1).

#include <cstdint>

namespace hb::time {

struct TzRule {
    enum Kind : uint8_t { Julian1, Julian0, MonthWeekDay } kind = MonthWeekDay;
    int16_t day = 0;  // Jn / n
    int8_t month = 0, week = 0, wday = 0;  // Mm.w.d
    int32_t time = 7200;  // seconds after local midnight (default 02:00)
};

struct Tz {
    int32_t stdOff = 0;  // seconds EAST of UTC (the string's sign flipped)
    int32_t dstOff = 0;
    bool hasDst = false;
    TzRule start, end;  // start in standard time, end in DST
};

// False on anything it cannot read (the result is then UTC).
bool parseTz(const char *posix, Tz *out);

// Seconds east of UTC at `utc`.
int32_t tzOffset(const Tz &tz, int64_t utc);

}  // namespace hb::time
