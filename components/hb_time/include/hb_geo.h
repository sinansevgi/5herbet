#pragma once

// Geography for the world clock (docs/apps/time.md). Pure: no ESP-IDF.

#include <climits>
#include <cstdint>

#include "hb_calendar.h"

namespace hb::time {

constexpr double kEarthRadiusKm = 6371.0;

// Great-circle distance in km.
double distanceKm(double lat1, double lon1, double lat2, double lon2);

// Sunrise and sunset on a civil date at a place (NOAA's simplified
// equations; the sun's upper limb with refraction, -0.833 degrees). The date
// is the place's own local date, `offsetS` its UTC offset that day.
struct SunTimes {
    enum class Kind : uint8_t { Normal, PolarDay, PolarNight };
    Kind kind = Kind::Normal;
    int64_t riseUtc = 0, setUtc = 0;
};
SunTimes sunTimes(const LocalDate &date, double lat, double lon, int32_t offsetS);

// The point where the sun is overhead at `utc` (degrees).
void subsolarPoint(int64_t utc, double *lat, double *lon);

// True where it is night at `utc` (the sun below -0.833 degrees).
bool isNight(double lat, double lon, int64_t utc);

// Persisted GPS fix (docs/units/module-gnss.md §5.3 P3, §7.5): NVS blob
// "gps_fix", written at most once an hour and only when there was no saved fix,
// it moved > 1 km, or fixUtc is > 24 h newer than saved.utc.
constexpr int32_t kGpsAltUnknownCm = INT32_MIN;
constexpr int64_t kGpsSaveMinIntervalS = 3600;
constexpr double kGpsSaveMoveKm = 1.0;
constexpr int64_t kGpsSaveStaleS = 86400;

struct SavedGpsFix {
    int32_t latE7 = 0;
    int32_t lonE7 = 0;
    int32_t altCm = kGpsAltUnknownCm;
    int64_t utc = 0;
};

bool shouldSaveGpsFix(bool haveSaved, const SavedGpsFix &saved, int64_t lastWriteUtc, int32_t latE7, int32_t lonE7,
                      int64_t fixUtc, int64_t nowUtc);

// GPS time-zone rules (docs/units/module-gnss.md §5.3 P4, §6 D2):
// fresh (< 10 min) and HDOP <= 5.0 switches home zone automatically once per
// entered GPS zone; the GPS page also offers the manual action whenever the
// nearest city's zone differs from homeZoneIana.
constexpr int64_t kGpsZoneFreshS = 600;
constexpr uint16_t kGpsZoneMaxHdopX10 = 50;

bool isFreshQualityGpsZoneFix(int64_t fixReadUtc, int64_t nowUtc, uint16_t hdopX10);
bool gpsZonesDiffer(const char *fixZoneIana, const char *homeZoneIana);
bool shouldAutoSwitchGpsZone(const char *fixZoneIana, const char *homeZoneIana, const char *lastAutoZoneIana,
                             int64_t fixReadUtc, int64_t nowUtc, uint16_t hdopX10);

// D3 ("here" for sunrise / sunset in Time): uses `fix` when `haveFix`,
// `fix.utc > 0`, `nowUtc >= fix.utc`, and `nowUtc - fix.utc < 86400`;
// otherwise falls back to `(cityLat, cityLon)` when `haveCity` is true.
constexpr int64_t kGpsHereMaxAgeS = 86400;

bool resolveHomeSunPlace(bool haveFix, const SavedGpsFix &fix, int64_t nowUtc, bool haveCity, double cityLat,
                         double cityLon, double *outLat, double *outLon);

}  // namespace hb::time
