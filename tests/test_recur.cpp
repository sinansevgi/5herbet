#include <string>
#include <vector>

#include "harness.h"
#include "hb_recur.h"

using namespace hb::time;
using F = Repeat::Freq;

static LocalDate D(int y, int m, int d) { return LocalDate{(int16_t)y, (int8_t)m, (int8_t)d}; }

static std::string list(const Repeat &r, LocalDate anchor, LocalDate from, int n)
{
    Occurrences it(r, anchor, from);
    std::string out;
    LocalDate d;
    char buf[16];
    for (int i = 0; i < n && it.next(&d); ++i) {
        formatDateIso(buf, sizeof buf, d);
        if (!out.empty()) out += ' ';
        out += buf;
    }
    return out;
}

static Repeat R(F f, int interval = 1)
{
    Repeat r;
    r.freq = f;
    r.interval = interval;
    return r;
}

TEST(recur_none_and_daily)
{
    CHECK_EQ(list(R(F::None), D(2026, 10, 20), D(2026, 1, 1), 5), "2026-10-20");
    CHECK_EQ(list(R(F::None), D(2026, 10, 20), D(2026, 10, 21), 5), "");
    CHECK_EQ(list(R(F::Daily, 3), D(2026, 10, 30), D(2026, 10, 1), 3), "2026-10-30 2026-11-02 2026-11-05");
    // Jumped straight to `from`, landing on the rule's own grid.
    CHECK_EQ(list(R(F::Daily, 3), D(2026, 10, 30), D(2027, 1, 2), 2), "2027-01-04 2027-01-07");  // Oct 30 + 63 = Jan 1 is on the grid
}

TEST(recur_weekly)
{
    Repeat r = R(F::Weekly);
    CHECK_EQ(list(r, D(2026, 10, 21), D(2026, 10, 1), 3), "2026-10-21 2026-10-28 2026-11-04");  // anchor's weekday
    r.days = (1 << 1) | (1 << 3) | (1 << 5);  // mo we fr
    // Anchored on a Wednesday: Monday of that week is before the anchor, skipped.
    CHECK_EQ(list(r, D(2026, 10, 21), D(2026, 10, 1), 5), "2026-10-21 2026-10-23 2026-10-26 2026-10-28 2026-10-30");
    r.interval = 2;
    CHECK_EQ(list(r, D(2026, 10, 21), D(2026, 10, 24), 4), "2026-11-02 2026-11-04 2026-11-06 2026-11-16");
    r.days = (1 << 0);  // Sunday ends the Monday-first week
    CHECK_EQ(list(r, D(2026, 10, 21), D(2026, 10, 1), 2), "2026-10-25 2026-11-08");
}

TEST(recur_monthly_clamps_without_drift)
{
    CHECK_EQ(list(R(F::Monthly), D(2026, 1, 31), D(2026, 1, 1), 5), "2026-01-31 2026-02-28 2026-03-31 2026-04-30 2026-05-31");
    CHECK_EQ(list(R(F::Monthly), D(2026, 1, 31), D(2028, 2, 1), 2), "2028-02-29 2028-03-31");
    CHECK_EQ(list(R(F::Monthly, 5), D(2026, 1, 31), D(2026, 3, 1), 2), "2026-06-30 2026-11-30");
    Repeat r = R(F::Monthly);
    r.nth = -1;
    r.weekday = 5;  // last Friday
    CHECK_EQ(list(r, D(2026, 10, 30), D(2026, 10, 1), 3), "2026-10-30 2026-11-27 2026-12-25");
    r.nth = 5;
    r.weekday = 1;  // fifth Monday: months without one are skipped
    CHECK_EQ(list(r, D(2026, 8, 31), D(2026, 1, 1), 3), "2026-08-31 2026-11-30 2027-03-29");
}

TEST(recur_yearly)
{
    CHECK_EQ(list(R(F::Yearly), D(2028, 2, 29), D(2028, 1, 1), 5), "2028-02-29 2029-02-28 2030-02-28 2031-02-28 2032-02-29");
    CHECK_EQ(list(R(F::Yearly, 2), D(2026, 10, 17), D(2031, 1, 1), 1), "2032-10-17");
}

TEST(recur_until_and_count)
{
    Repeat r = R(F::Daily);
    r.until = D(2026, 10, 22);
    CHECK_EQ(list(r, D(2026, 10, 20), D(2026, 10, 1), 9), "2026-10-20 2026-10-21 2026-10-22");
    r = R(F::Weekly);
    r.count = 3;
    CHECK_EQ(list(r, D(2026, 10, 20), D(2026, 10, 1), 9), "2026-10-20 2026-10-27 2026-11-03");
    // Count is counted from the anchor even when the window starts later.
    CHECK_EQ(list(r, D(2026, 10, 20), D(2026, 10, 28), 9), "2026-11-03");
    CHECK_EQ(list(r, D(2026, 10, 20), D(2026, 11, 4), 9), "");
    r.count = 1;
    CHECK_EQ(list(r, D(2026, 10, 20), D(2026, 1, 1), 9), "2026-10-20");
    // Invalid anchor yields nothing.
    CHECK_EQ(list(R(F::Daily), LocalDate{}, D(2026, 1, 1), 9), "");
}

TEST(recur_next_occurrence)
{
    CHECK(nextOccurrence(R(F::Monthly), D(2026, 1, 31), D(2026, 2, 28)) == D(2026, 3, 31));
    CHECK(nextOccurrence(R(F::None), D(2026, 1, 31), D(2026, 2, 28)).valid() == false);
}

TEST(recur_todo_regenerates_from_completion)
{
    Repeat r = R(F::Daily, 2);
    r.fromCompletion = true;
    // Due the 20th, done late on the 25th: next is two days after completion.
    CHECK(nextDueAfterCompletion(r, D(2026, 10, 20), D(2026, 10, 20), D(2026, 10, 25)) == D(2026, 10, 27));
    r = R(F::Weekly);
    r.fromCompletion = true;
    // Weekly on the due's weekday (Tuesday), done on Thursday: Tuesday of next week.
    CHECK(nextDueAfterCompletion(r, D(2026, 10, 20), D(2026, 10, 20), D(2026, 10, 22)) == D(2026, 10, 27));
    r = R(F::Monthly);
    r.fromCompletion = true;
    CHECK(nextDueAfterCompletion(r, D(2026, 1, 31), D(2026, 1, 31), D(2026, 2, 2)) == D(2026, 3, 2));
    r.until = D(2026, 2, 28);
    CHECK(nextDueAfterCompletion(r, D(2026, 1, 31), D(2026, 1, 31), D(2026, 2, 2)).valid() == false);
    // From the due date: anchored, so no month-end drift even across months.
    r = R(F::Monthly);
    CHECK(nextDueAfterCompletion(r, D(2026, 1, 31), D(2026, 2, 28), D(2026, 3, 10)) == D(2026, 3, 31));
    r.nth = 1;
    r.weekday = 1;  // first Monday
    r.fromCompletion = true;
    CHECK(nextDueAfterCompletion(r, D(2026, 10, 5), D(2026, 10, 5), D(2026, 10, 9)) == D(2026, 11, 2));
}

// The jump to `from` must agree with walking from the anchor (a huge count
// forces the walk) for every kind of rule and many windows.
TEST(recur_jump_equals_walk)
{
    unsigned seed = 12345;
    auto rnd = [&seed](int n) {
        seed = seed * 1103515245u + 12345u;
        return (int)((seed >> 16) % (unsigned)n);
    };
    int mismatches = 0;
    for (int i = 0; i < 3000; ++i) {
        Repeat r;
        r.freq = (F)(1 + rnd(4));
        r.interval = 1 + rnd(4);
        if (r.freq == F::Weekly) r.days = (uint8_t)rnd(128);
        if (r.freq == F::Monthly && rnd(2)) {
            r.nth = (int8_t)(rnd(6) - 1);
            if (r.nth == 0) r.nth = 1;
            r.weekday = (int8_t)rnd(7);
        }
        const LocalDate anchor = addDays(D(2024, 1, 1), rnd(1500));
        const LocalDate from = addDays(anchor, rnd(2000) - 100);
        Repeat walk = r;
        walk.count = 1000000;
        if (list(r, anchor, from, 6) != list(walk, anchor, from, 6)) ++mismatches;
    }
    CHECK_EQ(mismatches, 0);
}
