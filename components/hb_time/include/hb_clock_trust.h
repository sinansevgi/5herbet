#pragma once

// Clock trust (LESSONS H42, DECISIONS 2026-10-17). Pure: no ESP-IDF.
//
// Order: NTP = GPS > RTC (persisted) > user-set > none. Nothing schedules on
// Source::None. Times are UTC seconds.

#include <cstdint>

namespace hb::time {

enum class Source : uint8_t { None, User, Rtc, Gps, Ntp };

const char *sourceName(Source s);  // "not set", "set by hand", "RTC", "GPS", "NTP"
inline bool trusted(Source s) { return s != Source::None; }

enum class Verdict : uint8_t {
    Apply,
    BeforeBuild,      // earlier than the firmware's build time: impossible
    BeforePersisted,  // RTC earlier than an epoch we already saw: the RTC is wrong
};

// Whether a time offered by `incoming` is applied. `buildFloor` is the
// firmware's build time; `persistedFloor` the last epoch saved to NVS (0 if
// none). External sources (NTP, GPS) and the user only answer to the build
// floor: they are allowed to move the clock backwards. The RTC also answers
// to the persisted floor. (The caller offers the RTC only when its VLF bit is
// clear.)
Verdict decide(Source incoming, int64_t utc, int64_t buildFloor, int64_t persistedFloor);

// Whether the epoch should be saved to NVS now: at once after any accepted
// set, otherwise at most once an hour (flash wear).
constexpr int64_t kPersistIntervalS = 3600;
bool shouldPersist(int64_t now, int64_t lastPersisted, bool justSet);

// GPS clock rules (docs/units/module-gnss.md §5.2 T5, T6):
// - T5: upgrades None / User / Rtc at once; when already on Gps or Ntp,
//   applies only if |gpsUtc - systemUtc| >= 2 s or lastExternalSetUtc was
//   an hour or more ago.
// - T6: refuses a GPS time > 24 h away from a clock set by NTP within the
//   last hour.
constexpr int64_t kGpsMinDiffS = 2;
constexpr int64_t kGpsRefreshS = 3600;
constexpr int64_t kNtpSanityMaxDiffS = 86400;
bool isWildAgainstFreshNtp(int64_t gpsUtc, int64_t systemUtc, Source current, int64_t lastExternalSetUtc);
bool shouldApplyGps(int64_t gpsUtc, int64_t systemUtc, Source current, int64_t lastExternalSetUtc);

}  // namespace hb::time
