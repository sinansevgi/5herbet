// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_zone_convert.h"

#include "hb_tz.h"

namespace hb::time {

// Howard Hinnant's days_from_civil / civil_from_days.
int64_t daysFromCivil(int y, int m, int d)
{
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

void civilFromDays(int64_t z, int *year, int *month, int *day)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int d = (int)(doy - (153 * mp + 2) / 5 + 1);
    const int m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *year = (int)(yoe + era * 400 + (m <= 2));
    *month = m;
    *day = d;
}

template <typename F>
static int64_t invert(int year, int month, int day, int hour, int minute, int second, F offset)
{
    const int64_t wall = daysFromCivil(year, month, day) * 86400 + hour * 3600 + minute * 60 + second;
    const int64_t a = wall - offset(wall - 86400);  // with the offset before any transition today
    const int64_t b = wall - offset(wall + 86400);  // with the offset after it
    const bool aOk = a + offset(a) == wall;
    const bool bOk = b + offset(b) == wall;
    if (aOk && bOk) return a < b ? a : b;  // repeated hour: the first occurrence
    if (aOk) return a;
    if (bOk) return b;
    // Skipped: the wall clock never happens. Return the transition instant —
    // the first second carrying the later offset, between the two candidates.
    int64_t lo = a < b ? a : b, hi = a < b ? b : a;
    const int32_t before = offset(lo);
    while (hi - lo > 1) {
        const int64_t mid = lo + (hi - lo) / 2;
        (offset(mid) == before ? lo : hi) = mid;
    }
    return hi;
}

int64_t localToUtc(int year, int month, int day, int hour, int minute, int second, OffsetFn offset)
{
    return invert(year, month, day, hour, minute, second, offset);
}

int64_t localToUtc(int year, int month, int day, int hour, int minute, int second, const Tz &tz)
{
    return invert(year, month, day, hour, minute, second, [&tz](int64_t utc) { return tzOffset(tz, utc); });
}

}  // namespace hb::time
