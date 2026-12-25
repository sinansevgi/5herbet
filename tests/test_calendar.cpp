#include <cstring>

#include "harness.h"
#include "hb_calendar.h"

using namespace hb::time;

static LocalDate D(int y, int m, int d) { return LocalDate{(int16_t)y, (int8_t)m, (int8_t)d}; }

TEST(calendar_basics)
{
    CHECK(isLeap(2028) && isLeap(2000) && !isLeap(2100) && !isLeap(2026));
    CHECK_EQ(daysInMonth(2028, 2), 29);
    CHECK_EQ(daysInMonth(2026, 2), 28);
    CHECK_EQ(daysInMonth(2026, 4), 30);
    CHECK_EQ(daysInMonth(2026, 13), 0);
    CHECK_EQ(weekday(D(2026, 10, 17)), 6);  // Saturday
    CHECK_EQ(weekday(D(1970, 1, 1)), 4);
    CHECK_EQ(weekday(D(1969, 12, 28)), 0);  // negative days
    CHECK(D(2026, 2, 29).valid() == false);
    CHECK(D(2028, 2, 29).valid());
    CHECK(LocalDate{}.valid() == false);
    CHECK(addDays(D(2026, 12, 31), 1) == D(2027, 1, 1));
    CHECK(D(2026, 1, 2) > D(2025, 12, 31));
}

TEST(calendar_months_clamp_without_drift)
{
    const LocalDate a = D(2026, 1, 31);
    CHECK(addMonthsClamped(a, 1) == D(2026, 2, 28));
    CHECK(addMonthsClamped(a, 2) == D(2026, 3, 31));  // from the anchor: no drift to the 28th
    CHECK(addMonthsClamped(a, 3) == D(2026, 4, 30));
    CHECK(addMonthsClamped(a, 25) == D(2028, 2, 29));
    CHECK(addMonthsClamped(a, -1) == D(2025, 12, 31));
    CHECK(addMonthsClamped(a, -13) == D(2024, 12, 31));
    CHECK(addMonthsClamped(D(2028, 2, 29), 12) == D(2029, 2, 28));
}

TEST(calendar_nth_weekday)
{
    CHECK(nthWeekday(2026, 10, 1, 1) == D(2026, 10, 5));    // first Monday
    CHECK(nthWeekday(2026, 10, 2, 2) == D(2026, 10, 13));   // second Tuesday
    CHECK(nthWeekday(2026, 10, -1, 0) == D(2026, 10, 25));  // last Sunday
    CHECK(nthWeekday(2026, 10, 5, 6) == D(2026, 10, 31));   // fifth Saturday exists
    CHECK(nthWeekday(2026, 10, 5, 1).valid() == false);     // no fifth Monday
    CHECK(nthWeekday(2026, 2, -1, 6) == D(2026, 2, 28));
    CHECK(nthWeekday(2026, 2, 0, 1).valid() == false);
}

TEST(calendar_text_forms)
{
    LocalDate d;
    WallMinutes m;
    int64_t t;
    CHECK(parseDate("2026-10-20", &d) && d == D(2026, 10, 20));
    CHECK(!parseDate("2026-02-30", &d));
    CHECK(!parseDate("2026-10-2", &d));
    CHECK(!parseDate("2026-10-200", &d));
    CHECK(!parseDate(nullptr, &d));
    CHECK(parseWall("09:30", &m) && m == 570);
    CHECK(!parseWall("24:00", &m));
    CHECK(!parseWall("9:30", &m));
    CHECK(parseDateTime("2026-10-20T23:59", &d, &m) && d == D(2026, 10, 20) && m == 1439);
    CHECK(!parseDateTime("2026-10-20 23:59", &d, &m));
    CHECK(parseInstant("2026-10-20T06:30:05Z", &t) && t == D(2026, 10, 20).days() * 86400 + 6 * 3600 + 30 * 60 + 5);
    CHECK(!parseInstant("2026-10-20T06:30:05", &t));
    char buf[32];
    formatInstant(buf, sizeof buf, t);
    CHECK_EQ(std::string(buf), "2026-10-20T06:30:05Z");
    formatInstant(buf, sizeof buf, -1);
    CHECK_EQ(std::string(buf), "1969-12-31T23:59:59Z");
    formatDateTime(buf, sizeof buf, D(2026, 1, 5), 545);
    CHECK_EQ(std::string(buf), "2026-01-05T09:05");
    formatDateIso(buf, sizeof buf, D(812, 3, 4));
    CHECK_EQ(std::string(buf), "0812-03-04");
    CHECK_EQ(parseWeekday("we"), 3);
    CHECK_EQ(parseWeekday("We"), -1);
    CHECK_EQ(std::string(weekdayName(0)), "su");
}

TEST(calendar_iso_week)
{
    CHECK_EQ(isoWeek(LocalDate{2026, 10, 19}), 43);
    CHECK_EQ(isoWeek(LocalDate{2026, 1, 1}), 1);    // a Thursday
    CHECK_EQ(isoWeek(LocalDate{2027, 1, 1}), 53);   // Friday: still 2026's week 53
    CHECK_EQ(isoWeek(LocalDate{2024, 12, 30}), 1);  // Monday of 2025's week 1
    CHECK_EQ(isoWeek(LocalDate{2021, 1, 3}), 53);
}
