// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include <cmath>
#include <cstring>

#include "hb_geo.h"

namespace hb::time {

static constexpr double kPi = 3.14159265358979323846;
static constexpr double kDeg = kPi / 180.0;
static constexpr double kJ2000 = 2451545.0;    // 2000-01-01 12:00 UTC
static constexpr double kUnixJd = 2440587.5;   // 1970-01-01 00:00 UTC
static const double kSinHorizon = std::sin(-0.833 * kDeg);

double distanceKm(double lat1, double lon1, double lat2, double lon2)
{
    const double p1 = lat1 * kDeg, p2 = lat2 * kDeg;
    const double dp = p2 - p1, dl = (lon2 - lon1) * kDeg;
    const double a = std::sin(dp / 2) * std::sin(dp / 2) + std::cos(p1) * std::cos(p2) * std::sin(dl / 2) * std::sin(dl / 2);
    return 2 * kEarthRadiusKm * std::asin(std::sqrt(a > 1 ? 1 : a));
}

// The sun's ecliptic longitude (λ, degrees), mean anomaly (M) and the
// equation-of-time correction of transit (days), `d` days after J2000.
static void sun(double d, double *lambda, double *m, double *transitCorr)
{
    const double M = std::fmod(357.5291 + 0.98560028 * d, 360.0);
    const double Mr = M * kDeg;
    const double C = 1.9148 * std::sin(Mr) + 0.0200 * std::sin(2 * Mr) + 0.0003 * std::sin(3 * Mr);
    const double L = std::fmod(M + C + 180.0 + 102.9372, 360.0);
    *lambda = L;
    *m = M;
    *transitCorr = 0.0053 * std::sin(Mr) - 0.0069 * std::sin(2 * L * kDeg);
}

static double declination(double lambda) { return std::asin(std::sin(lambda * kDeg) * std::sin(23.4397 * kDeg)); }

SunTimes sunTimes(const LocalDate &date, double lat, double lon, int32_t offsetS)
{
    (void)offsetS;  // the date is the place's own; noon there is found from its longitude
    SunTimes out;
    // Mean solar noon at this longitude on that date, in days after J2000.
    const double n = (double)(date.days() - 10957);  // 10957 = days from 1970-01-01 to 2000-01-01
    const double jstar = n - lon / 360.0;
    double lambda, m, corr;
    sun(jstar, &lambda, &m, &corr);
    const double transit = kJ2000 + jstar + corr;
    const double dec = declination(lambda);
    const double cosW = (kSinHorizon - std::sin(lat * kDeg) * std::sin(dec)) / (std::cos(lat * kDeg) * std::cos(dec));
    if (cosW < -1) {
        out.kind = SunTimes::Kind::PolarDay;
        return out;
    }
    if (cosW > 1) {
        out.kind = SunTimes::Kind::PolarNight;
        return out;
    }
    const double w = std::acos(cosW) / kDeg / 360.0;  // half the day, in days
    out.riseUtc = (int64_t)std::llround((transit - w - kUnixJd) * 86400.0);
    out.setUtc = (int64_t)std::llround((transit + w - kUnixJd) * 86400.0);
    return out;
}

void subsolarPoint(int64_t utc, double *lat, double *lon)
{
    const double d = (double)utc / 86400.0 + kUnixJd - kJ2000;
    double lambda, m, corr;
    sun(d, &lambda, &m, &corr);
    *lat = declination(lambda) / kDeg;
    // At d - corr = a whole number of days the sun is over Greenwich; it
    // moves 360 degrees west a day.
    double f = std::fmod(d - corr, 1.0);
    if (f < 0) f += 1.0;
    double l = -360.0 * f;
    if (l < -180.0) l += 360.0;
    *lon = l;
}

bool isNight(double lat, double lon, int64_t utc)
{
    double slat, slon;
    subsolarPoint(utc, &slat, &slon);
    const double sinElev = std::sin(lat * kDeg) * std::sin(slat * kDeg) +
                           std::cos(lat * kDeg) * std::cos(slat * kDeg) * std::cos((lon - slon) * kDeg);
    return sinElev < kSinHorizon;
}

bool shouldSaveGpsFix(bool haveSaved, const SavedGpsFix &saved, int64_t lastWriteUtc, int32_t latE7, int32_t lonE7,
                      int64_t fixUtc, int64_t nowUtc)
{
    if (lastWriteUtc > 0 && nowUtc >= lastWriteUtc && nowUtc - lastWriteUtc < kGpsSaveMinIntervalS) return false;
    if (!haveSaved) return true;
    const double movedKm = distanceKm(saved.latE7 * 1e-7, saved.lonE7 * 1e-7, latE7 * 1e-7, lonE7 * 1e-7);
    if (movedKm > kGpsSaveMoveKm) return true;
    if (fixUtc > 0 && saved.utc <= 0) return true;
    if (fixUtc > 0 && saved.utc > 0 && fixUtc - saved.utc > kGpsSaveStaleS) return true;
    return false;
}

bool isFreshQualityGpsZoneFix(int64_t fixReadUtc, int64_t nowUtc, uint16_t hdopX10)
{
    if (fixReadUtc <= 0 || nowUtc < fixReadUtc) return false;
    if (nowUtc - fixReadUtc >= kGpsZoneFreshS) return false;
    return hdopX10 > 0 && hdopX10 <= kGpsZoneMaxHdopX10;
}

bool gpsZonesDiffer(const char *fixZoneIana, const char *homeZoneIana)
{
    if (fixZoneIana == nullptr || fixZoneIana[0] == '\0' || homeZoneIana == nullptr || homeZoneIana[0] == '\0') {
        return false;
    }
    return std::strcmp(fixZoneIana, homeZoneIana) != 0;
}

bool shouldAutoSwitchGpsZone(const char *fixZoneIana, const char *homeZoneIana, const char *lastAutoZoneIana,
                             int64_t fixReadUtc, int64_t nowUtc, uint16_t hdopX10)
{
    if (!isFreshQualityGpsZoneFix(fixReadUtc, nowUtc, hdopX10)) return false;
    if (!gpsZonesDiffer(fixZoneIana, homeZoneIana)) return false;
    if (lastAutoZoneIana != nullptr && lastAutoZoneIana[0] != '\0' && std::strcmp(fixZoneIana, lastAutoZoneIana) == 0) {
        return false;
    }
    return true;
}

bool resolveHomeSunPlace(bool haveFix, const SavedGpsFix &fix, int64_t nowUtc, bool haveCity, double cityLat,
                         double cityLon, double *outLat, double *outLon)
{
    if (outLat == nullptr || outLon == nullptr) return false;
    if (haveFix && fix.utc > 0 && nowUtc >= fix.utc && nowUtc - fix.utc < kGpsHereMaxAgeS) {
        *outLat = fix.latE7 * 1e-7;
        *outLon = fix.lonE7 * 1e-7;
        return true;
    }
    if (haveCity) {
        *outLat = cityLat;
        *outLon = cityLon;
        return true;
    }
    return false;
}

}  // namespace hb::time
