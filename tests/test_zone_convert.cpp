#include <cstdlib>
#include <ctime>
#include <string>

#include "harness.h"
#include "hb_zone_convert.h"
#include "tz_scope.h"

using namespace hb::time;

static int64_t utcOf(int y, int mo, int d, int h, int mi) { return daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60; }

TEST(zone_civil_days)
{
    CHECK_EQ(daysFromCivil(1970, 1, 1), 0);
    CHECK_EQ(daysFromCivil(2026, 10, 17), 20743);
    CHECK_EQ(daysFromCivil(2000, 3, 1), 11017);
    for (int64_t z = -800000; z < 800000; z += 997) {
        int y, m, d;
        civilFromDays(z, &y, &m, &d);
        CHECK_EQ(daysFromCivil(y, m, d), z);
    }
    int y, m, d;
    civilFromDays(20743, &y, &m, &d);
    CHECK(y == 2026 && m == 10 && d == 17);
    civilFromDays(daysFromCivil(2028, 2, 29), &y, &m, &d);
    CHECK(y == 2028 && m == 2 && d == 29);
}

// LESSONS H40's zones. Rules (POSIX strings, as on the device):
TEST(zone_local_to_utc_plain)
{
    {
        TzScope tz("<+03>-3");  // Istanbul: no DST
        CHECK_EQ(localToUtc(2026, 10, 17, 14, 25, 0, hostOffset), utcOf(2026, 10, 17, 11, 25));
    }
    {
        TzScope tz("IST-5:30");  // Kolkata: half-hour offset
        CHECK_EQ(localToUtc(2026, 1, 1, 0, 0, 0, hostOffset), utcOf(2025, 12, 31, 18, 30));
    }
}

TEST(zone_local_to_utc_berlin)
{
    TzScope tz("CET-1CEST,M3.5.0,M10.5.0/3");
    // Spring 2026-03-29: 02:00 -> 03:00. 02:30 does not exist -> 03:00 CEST = 01:00 UTC.
    CHECK_EQ(localToUtc(2026, 3, 29, 2, 30, 0, hostOffset), utcOf(2026, 3, 29, 1, 0));
    CHECK_EQ(localToUtc(2026, 3, 29, 1, 59, 0, hostOffset), utcOf(2026, 3, 29, 0, 59));
    CHECK_EQ(localToUtc(2026, 3, 29, 3, 0, 0, hostOffset), utcOf(2026, 3, 29, 1, 0));
    // Autumn 2026-10-25: 03:00 -> 02:00. 02:30 happens twice -> the first (CEST) = 00:30 UTC.
    CHECK_EQ(localToUtc(2026, 10, 25, 2, 30, 0, hostOffset), utcOf(2026, 10, 25, 0, 30));
    CHECK_EQ(localToUtc(2026, 10, 25, 3, 0, 0, hostOffset), utcOf(2026, 10, 25, 2, 0));
}

TEST(zone_local_to_utc_new_york_sydney)
{
    {
        TzScope tz("EST5EDT,M3.2.0,M11.1.0");
        // 2026-03-08 02:30 skipped -> 03:00 EDT = 07:00 UTC.
        CHECK_EQ(localToUtc(2026, 3, 8, 2, 30, 0, hostOffset), utcOf(2026, 3, 8, 7, 0));
        // 2026-11-01 01:30 twice -> first (EDT) = 05:30 UTC.
        CHECK_EQ(localToUtc(2026, 11, 1, 1, 30, 0, hostOffset), utcOf(2026, 11, 1, 5, 30));
    }
    {
        TzScope tz("AEST-10AEDT,M10.1.0,M4.1.0/3");
        // Southern hemisphere. 2026-10-04 02:30 skipped -> 03:00 AEDT = 16:00 UTC (3rd).
        CHECK_EQ(localToUtc(2026, 10, 4, 2, 30, 0, hostOffset), utcOf(2026, 10, 3, 16, 0));
        // 2026-04-05 02:30 twice -> first (AEDT, +11) = 15:30 UTC (4th).
        CHECK_EQ(localToUtc(2026, 4, 5, 2, 30, 0, hostOffset), utcOf(2026, 4, 4, 15, 30));
    }
}

TEST(zone_local_to_utc_lord_howe)
{
    // Half-hour DST shift: +10:30 <-> +11. Breaks any hard-coded 3600.
    TzScope tz("<+1030>-10:30<+11>-11,M10.1.0,M4.1.0");
    // 2026-10-04 02:00 -> 02:30. 02:15 skipped -> 02:30 (+11) = 15:30 UTC (3rd).
    CHECK_EQ(localToUtc(2026, 10, 4, 2, 15, 0, hostOffset), utcOf(2026, 10, 3, 15, 30));
    // 2026-04-05 02:00 -> 01:30. 01:45 twice -> first (+11) = 14:45 UTC (4th).
    CHECK_EQ(localToUtc(2026, 4, 5, 1, 45, 0, hostOffset), utcOf(2026, 4, 4, 14, 45));
    CHECK_EQ(localToUtc(2026, 7, 1, 12, 0, 0, hostOffset), utcOf(2026, 7, 1, 1, 30));
}
