#pragma once

// Local wall clock -> UTC, the one place it happens (LESSONS H39, H40). Pure.
//
// Never mktime(): its handling of skipped and repeated hours is unspecified.
// Instead, invert the offset function: take the wall clock as if it were UTC,
// subtract the offset found a day either side, keep the candidate(s) that
// render back to the requested wall clock.
//   repeated hour (autumn) -> the FIRST occurrence;
//   skipped hour (spring)  -> the transition instant (02:30 in a 02->03 jump
//                             gives 03:00 local, not never, not 03:30).

#include <cstdint>

namespace hb::time {

// UTC offset in seconds east of Greenwich at instant `utc` (+10800 for
// Istanbul). The platform passes one built on localtime_r; tests on the host
// do the same with the host's tzdata.
using OffsetFn = int32_t (*)(int64_t utc);

// Days since 1970-01-01 (proleptic Gregorian), and back.
int64_t daysFromCivil(int year, int month, int day);
void civilFromDays(int64_t days, int *year, int *month, int *day);

// month 1–12, day 1–31, hour 0–23, minute 0–59, second 0–59.
int64_t localToUtc(int year, int month, int day, int hour, int minute, int second, OffsetFn offset);
// The same, in a zone given by its POSIX rules (hb_tz.h).
struct Tz;
int64_t localToUtc(int year, int month, int day, int hour, int minute, int second, const Tz &tz);

}  // namespace hb::time
