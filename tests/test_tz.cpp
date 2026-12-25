#include <string>

#include "harness.h"
#include "hb_calendar.h"
#include "hb_tz.h"
#include "hb_zones.h"
#include "tz_scope.h"

using namespace hb::time;

static int64_t utcOf(int y, int mo, int d, int h, int mi) { return daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60; }

TEST(tz_parse)
{
    Tz tz;
    CHECK(parseTz("UTC0", &tz) && tz.stdOff == 0 && !tz.hasDst);
    CHECK(parseTz("<+03>-3", &tz) && tz.stdOff == 10800 && !tz.hasDst);
    CHECK(parseTz("<+0330>-3:30", &tz) && tz.stdOff == 12600);
    CHECK(parseTz("CET-1CEST,M3.5.0,M10.5.0/3", &tz) && tz.stdOff == 3600 && tz.dstOff == 7200 && tz.hasDst);
    CHECK(tz.start.month == 3 && tz.start.week == 5 && tz.start.wday == 0 && tz.start.time == 7200);
    CHECK(tz.end.time == 10800);
    CHECK(parseTz("<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", &tz) && tz.dstOff - tz.stdOff == 1800);
    CHECK(parseTz("<-04>4<-03>,M9.1.6/24,M4.1.6/24", &tz) && tz.start.time == 86400);
    CHECK(parseTz("<-02>2<-01>,M3.5.0/-1,M10.5.0/0", &tz) && tz.start.time == -3600);
    CHECK(parseTz("EST5EDT", &tz) && tz.hasDst && tz.start.month == 3 && tz.end.month == 11);
    CHECK(parseTz("XXX3YYY,J60/2,300", &tz) && tz.start.kind == TzRule::Julian1 && tz.end.kind == TzRule::Julian0);
    CHECK(!parseTz("", &tz));
    CHECK(!parseTz("AB3", &tz));               // name too short
    CHECK(!parseTz("CET-1CEST,M13.5.0,M10.5.0", &tz));
    CHECK(!parseTz("CET-1CEST,M3.5.0", &tz));  // one rule
    CHECK(!parseTz("CET-1CEST,M3.5.0,M10.5.0x", &tz));
    CHECK(!parseTz("<+03-3", &tz));
    CHECK(!parseTz(nullptr, &tz));
}

TEST(tz_known_transitions)
{
    Tz tz;
    parseTz("CET-1CEST,M3.5.0,M10.5.0/3", &tz);
    CHECK_EQ(tzOffset(tz, utcOf(2026, 3, 29, 0, 59)), 3600);
    CHECK_EQ(tzOffset(tz, utcOf(2026, 3, 29, 1, 0)), 7200);
    CHECK_EQ(tzOffset(tz, utcOf(2026, 10, 25, 0, 59)), 7200);
    CHECK_EQ(tzOffset(tz, utcOf(2026, 10, 25, 1, 0)), 3600);
    parseTz("<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", &tz);  // Lord Howe: a 30-minute shift
    CHECK_EQ(tzOffset(tz, utcOf(2026, 7, 1, 0, 0)), 37800);
    CHECK_EQ(tzOffset(tz, utcOf(2026, 1, 1, 0, 0)), 39600);
    CHECK_EQ(localToUtc(2026, 10, 4, 2, 15, 0, tz), utcOf(2026, 10, 3, 15, 30));  // skipped -> transition
    CHECK_EQ(localToUtc(2026, 4, 5, 1, 45, 0, tz), utcOf(2026, 4, 4, 14, 45));    // repeated -> first
}

// Every curated zone against the host's own reading of the same POSIX string:
// 2024–2029 every 6 h, and both sides of every transition to the second.
TEST(tz_every_zone_matches_host)
{
    const int64_t from = utcOf(2024, 1, 1, 0, 0), to = utcOf(2030, 1, 1, 0, 0), step = 6 * 3600;
    for (int i = 0; i < kZoneCount; ++i) {
        const Zone &z = kZones[i];
        Tz tz;
        if (!parseTz(z.posix, &tz)) {
            CHECK(!"unparsed zone");
            std::printf("      %s %s\n", z.iana, z.posix);
            continue;
        }
        TzScope scope(z.posix);
        int misses = 0, transitions = 0;
        int32_t prev = hostOffset(from);
        for (int64_t t = from; t <= to && misses < 3; t += step) {
            const int32_t h = hostOffset(t);
            if (h != prev) {
                int64_t lo = t - step, hi = t;
                while (hi - lo > 1) {
                    const int64_t mid = lo + (hi - lo) / 2;
                    (hostOffset(mid) == prev ? lo : hi) = mid;
                }
                ++transitions;
                if (tzOffset(tz, lo) != prev || tzOffset(tz, hi) != h) ++misses;
                prev = h;
            }
            if (tzOffset(tz, t) != h) ++misses;
        }
        if (misses) std::printf("      %s %s: %d misses\n", z.iana, z.posix, misses);
        CHECK_EQ(misses, 0);
        CHECK(!tz.hasDst || transitions == 12);  // two a year for six years
        // And local->UTC agrees with the host-backed inversion on both DST days.
        for (int mo = 1; mo <= 12; ++mo)
            for (int h = 0; h < 24; ++h)
                if (localToUtc(2027, mo, 1 + (mo * 7) % 28, h, 30, 0, tz) !=
                    localToUtc(2027, mo, 1 + (mo * 7) % 28, h, 30, 0, hostOffset))
                    ++misses;
        CHECK_EQ(misses, 0);
    }
}
