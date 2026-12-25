// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_clock_trust.h"

namespace hb::time {

const char *sourceName(Source s)
{
    switch (s) {
    case Source::User: return "set by hand";
    case Source::Rtc: return "RTC";
    case Source::Gps: return "GPS";
    case Source::Ntp: return "NTP";
    case Source::None: break;
    }
    return "not set";
}

Verdict decide(Source incoming, int64_t utc, int64_t buildFloor, int64_t persistedFloor)
{
    if (utc < buildFloor) return Verdict::BeforeBuild;
    if (incoming == Source::Rtc && utc < persistedFloor) return Verdict::BeforePersisted;
    return Verdict::Apply;
}

bool shouldPersist(int64_t now, int64_t lastPersisted, bool justSet)
{
    if (justSet) return true;
    return now - lastPersisted >= kPersistIntervalS || now < lastPersisted;
}

bool isWildAgainstFreshNtp(int64_t gpsUtc, int64_t systemUtc, Source current, int64_t lastExternalSetUtc)
{
    if (current != Source::Ntp || lastExternalSetUtc <= 0) return false;
    if (systemUtc < lastExternalSetUtc || systemUtc - lastExternalSetUtc >= kGpsRefreshS) return false;
    const int64_t diff = gpsUtc >= systemUtc ? (gpsUtc - systemUtc) : (systemUtc - gpsUtc);
    return diff > kNtpSanityMaxDiffS;
}

bool shouldApplyGps(int64_t gpsUtc, int64_t systemUtc, Source current, int64_t lastExternalSetUtc)
{
    if (current == Source::None || current == Source::User || current == Source::Rtc) return true;
    if (isWildAgainstFreshNtp(gpsUtc, systemUtc, current, lastExternalSetUtc)) return false;
    const int64_t diff = gpsUtc >= systemUtc ? (gpsUtc - systemUtc) : (systemUtc - gpsUtc);
    if (diff >= kGpsMinDiffS) return true;
    if (lastExternalSetUtc <= 0 || systemUtc < lastExternalSetUtc) return true;
    return systemUtc - lastExternalSetUtc >= kGpsRefreshS;
}

}  // namespace hb::time
