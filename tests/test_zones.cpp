#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "harness.h"
#include "hb_zones.h"

using namespace hb::time;

TEST(zones_lookup_and_default)
{
    CHECK(kZoneCount > 50);
    CHECK_EQ(std::string(zoneByIana(nullptr).iana), "Europe/Istanbul");
    CHECK_EQ(std::string(zoneByIana("").iana), "Europe/Istanbul");
    CHECK_EQ(std::string(zoneByIana("Mars/Olympus").iana), "Europe/Istanbul");
    CHECK_EQ(std::string(zoneByIana("Asia/Tokyo").city), "Tokyo");
    CHECK_EQ(zoneIndex("Mars/Olympus"), -1);
    CHECK(zoneIndex(kDefaultZone) >= 0);
}

TEST(zones_unique_and_well_formed)
{
    for (int i = 0; i < kZoneCount; ++i) {
        CHECK(std::strlen(kZones[i].iana) <= 63);  // fits the NVS string we save it in
        CHECK(std::strlen(kZones[i].posix) > 0);
        for (int j = 0; j < i; ++j) CHECK(std::strcmp(kZones[i].iana, kZones[j].iana) != 0);
    }
}

constexpr time_t kFrom = 1798761600 + 1800;  // 2027-01-01 00:30 UTC

// Zones whose tzdata holds a one-off change that no POSIX string can carry.
// The device is WRONG for such a zone until `agreesFromUtc`; each entry is a
// stated limit (docs/DECISIONS.md), has an end, and is deleted once it passes.
// Never add an entry to get a green run: a rule change that is permanent means
// regenerating the table (tools/gen-zones.py), not an entry here.
struct KnownDeviation {
    const char *iana;
    time_t agreesFromUtc;
    const char *why;
};
const KnownDeviation kKnown[] = {
    // tzdata 2026f: Cuba does not fall back in November 2026 and stays on CDT
    // until 2027-11-07. The POSIX rule has it on CST until 2027-03-14 05:00 UTC.
    {"America/Havana", 1805000400, "tzdata 2026f, no fall-back in Nov 2026; 1 h off until 2027-03-14"},
};

// Offsets every 3 hours (at :30) over 2027–2028 under the TZ string `tz`.
// The future only: a POSIX footer describes a zone's rules after its last
// transition (Vancouver's permanent UTC-7 starts in late 2026 — before that
// the footer and tzdata differ, and only the time from now on matters).
static std::vector<long> offsets(const char *tz)
{
    setenv("TZ", tz, 1);
    tzset();
    std::vector<long> out;
    const time_t from = kFrom;
    const time_t to = 1861920000;           // 2029-01-01 00:00 UTC
    for (time_t t = from; t < to; t += 3 * 3600) {
        struct tm tm;
        localtime_r(&t, &tm);
        out.push_back(tm.tm_gmtoff);
    }
    return out;
}

// The generated POSIX string must agree with the IANA zone it stands for —
// what newlib will compute on the device vs. the full tz database. Catches a
// zone whose rules a POSIX string cannot express (Casablanca).
TEST(zones_posix_matches_tzdata)
{
    struct stat st;
    if (stat("/usr/share/zoneinfo/Europe/Istanbul", &st) != 0) {
        std::printf("    (skipped: no /usr/share/zoneinfo on this host)\n");
        return;
    }
    const char *saved = std::getenv("TZ");
    std::string keep = saved ? saved : "";
    for (int i = 0; i < kZoneCount; ++i) {
        const std::vector<long> a = offsets(kZones[i].posix);
        const std::vector<long> b = offsets((std::string(":") + kZones[i].iana).c_str());
        // A known deviation is compared only from the instant it ends.
        size_t bad = 0;
        for (const KnownDeviation &k : kKnown) {
            if (std::strcmp(k.iana, kZones[i].iana) != 0) continue;
            bad = (size_t)((k.agreesFromUtc - kFrom + 3 * 3600 - 1) / (3 * 3600));
            std::printf("    (%s compared from %lld only: %s)\n", k.iana, (long long)k.agreesFromUtc, k.why);
        }
        while (bad < a.size() && a[bad] == b[bad]) ++bad;
        if (bad != a.size()) {
            ::hbtest::fail(__FILE__, __LINE__,
                           std::string(kZones[i].iana) + ": POSIX \"" + kZones[i].posix +
                               "\" disagrees with tzdata at hour " + std::to_string(bad));
        }
    }
    if (saved) setenv("TZ", keep.c_str(), 1); else unsetenv("TZ");
    tzset();
}
