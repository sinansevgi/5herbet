#include <string>

#include "harness.h"
#include "hb_clock_trust.h"
#include "hb_format.h"

using namespace hb::time;

static constexpr int64_t kBuild = 1792195200;      // 2026-10-17 00:00 UTC
static constexpr int64_t kPersisted = 1792800000;  // a week later

TEST(clock_trust_floors)
{
    // Nothing before the build: a 1970 RTC, a bogus GPS fix, a typo by hand.
    CHECK(decide(Source::Rtc, 0, kBuild, 0) == Verdict::BeforeBuild);
    CHECK(decide(Source::Gps, kBuild - 1, kBuild, 0) == Verdict::BeforeBuild);
    CHECK(decide(Source::User, kBuild - 86400, kBuild, 0) == Verdict::BeforeBuild);
    CHECK(decide(Source::Ntp, kBuild, kBuild, 0) == Verdict::Apply);
    // The RTC may not go behind an epoch we already saw; external sources and
    // the user may (they correct a clock that ran fast).
    CHECK(decide(Source::Rtc, kPersisted - 1, kBuild, kPersisted) == Verdict::BeforePersisted);
    CHECK(decide(Source::Rtc, kPersisted, kBuild, kPersisted) == Verdict::Apply);
    CHECK(decide(Source::Ntp, kPersisted - 3600, kBuild, kPersisted) == Verdict::Apply);
    CHECK(decide(Source::Gps, kPersisted - 3600, kBuild, kPersisted) == Verdict::Apply);
    CHECK(decide(Source::User, kPersisted - 3600, kBuild, kPersisted) == Verdict::Apply);
}

TEST(clock_trust_names_and_persist)
{
    CHECK(!trusted(Source::None));
    CHECK(trusted(Source::User));
    CHECK_EQ(std::string(sourceName(Source::None)), "not set");
    CHECK_EQ(std::string(sourceName(Source::Gps)), "GPS");
    CHECK(shouldPersist(kBuild + 10, kBuild, true));
    CHECK(!shouldPersist(kBuild + 3599, kBuild, false));
    CHECK(shouldPersist(kBuild + 3600, kBuild, false));
    CHECK(shouldPersist(kBuild - 10, kBuild, false));  // clock went back: save the new truth
}

TEST(format_time_and_date)
{
    char b[24];
    formatTime(b, sizeof b, 14, 5, true);
    CHECK_EQ(std::string(b), "14:05");
    formatTime(b, sizeof b, 0, 0, true);
    CHECK_EQ(std::string(b), "00:00");
    formatTime(b, sizeof b, 0, 7, false);
    CHECK_EQ(std::string(b), "12:07 am");
    formatTime(b, sizeof b, 12, 0, false);
    CHECK_EQ(std::string(b), "12:00 pm");
    formatTime(b, sizeof b, 23, 59, false);
    CHECK_EQ(std::string(b), "11:59 pm");
    formatDate(b, sizeof b, 2026, 10, 7, DateOrder::DMY);
    CHECK_EQ(std::string(b), "07.10.2026");
    formatDate(b, sizeof b, 2026, 10, 7, DateOrder::MDY);
    CHECK_EQ(std::string(b), "10/07/2026");
    formatDate(b, sizeof b, 2026, 10, 7, DateOrder::YMD);
    CHECK_EQ(std::string(b), "2026-10-07");
}

TEST(format_week_column)
{
    // tm_wday: 0 = Sunday ... 6 = Saturday
    CHECK_EQ(weekColumn(1, WeekStart::Monday), 0);
    CHECK_EQ(weekColumn(0, WeekStart::Monday), 6);
    CHECK_EQ(weekColumn(0, WeekStart::Sunday), 0);
    CHECK_EQ(weekColumn(6, WeekStart::Sunday), 6);
    CHECK_EQ(weekColumn(6, WeekStart::Saturday), 0);
    CHECK_EQ(weekColumn(5, WeekStart::Saturday), 6);
}

TEST(clock_gps_applies_as_upgrade)
{
    const int64_t now = kBuild + 10000;
    // None, User and Rtc all upgrade to GPS even with zero difference.
    CHECK(shouldApplyGps(now, now, Source::None, 0));
    CHECK(shouldApplyGps(now, now, Source::User, now));
    CHECK(shouldApplyGps(now, now, Source::Rtc, now));
}

TEST(clock_gps_rate_limited)
{
    const int64_t t0 = kBuild + 10000;
    for (Source cur : {Source::Gps, Source::Ntp}) {
        // Within 2 s and under an hour since last external set -> do not rewrite RTC/NVS.
        CHECK(!shouldApplyGps(t0, t0, cur, t0));
        CHECK(!shouldApplyGps(t0 + 1, t0, cur, t0));
        CHECK(!shouldApplyGps(t0 - 1, t0, cur, t0));
        CHECK(!shouldApplyGps(t0 + 3599, t0 + 3599, cur, t0));

        // 2 s or more off -> apply at once.
        CHECK(shouldApplyGps(t0 + 2, t0, cur, t0));
        CHECK(shouldApplyGps(t0 - 2, t0, cur, t0));

        // An hour or more after the last external set -> apply to refresh RTC/NVS.
        CHECK(shouldApplyGps(t0 + 3600, t0 + 3600, cur, t0));
    }
}

TEST(clock_gps_refuses_wild_time_against_fresh_ntp)
{
    const int64_t ntpSet = kBuild + 10000;
    const int64_t now = ntpSet + 600;  // NTP synced 10 min ago

    // More than 24 h away from fresh NTP -> refused (rule T6).
    CHECK(isWildAgainstFreshNtp(now + 86401, now, Source::Ntp, ntpSet));
    CHECK(isWildAgainstFreshNtp(now - 86401, now, Source::Ntp, ntpSet));
    CHECK(!shouldApplyGps(now + 86401, now, Source::Ntp, ntpSet));
    CHECK(!shouldApplyGps(now - 86401, now, Source::Ntp, ntpSet));

    // Exactly 24 h away is allowed; and once NTP is >= 1 h old, GPS may correct a big jump.
    CHECK(!isWildAgainstFreshNtp(now + 86400, now, Source::Ntp, ntpSet));
    CHECK(shouldApplyGps(now + 86400, now, Source::Ntp, ntpSet));
    const int64_t staleNow = ntpSet + 3600;
    CHECK(!isWildAgainstFreshNtp(staleNow + 200000, staleNow, Source::Ntp, ntpSet));
    CHECK(shouldApplyGps(staleNow + 200000, staleNow, Source::Ntp, ntpSet));

    // Against GPS or RTC (not fresh NTP), a >24 h jump is accepted.
    CHECK(shouldApplyGps(now + 200000, now, Source::Gps, ntpSet));
    CHECK(shouldApplyGps(now + 200000, now, Source::Rtc, ntpSet));
}
