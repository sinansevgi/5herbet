// Cities, the world map and geography (docs/apps/time.md "Tests").

#include <cmath>
#include <cstring>
#include <set>
#include <string>

#include "harness.h"
#include "hb_cities.h"
#include "hb_geo.h"
#include "hb_tz.h"
#include "hb_zone_convert.h"

using namespace hb::time;

static int64_t utcOf(int y, int mo, int d, int h, int mi) { return daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60; }

TEST(cities_table_sane)
{
    CHECK(kCityCount >= 500);
    std::set<std::string> slugs;
    for (int i = 0; i < kCityCount; ++i) {
        const City &c = kCities[i];
        slugs.insert(c.slug);
        CHECK(c.lat100 >= -9000 && c.lat100 <= 9000 && c.lon100 >= -18000 && c.lon100 <= 18000);
        CHECK(c.zone < kCityZoneCount);
        CHECK(std::strlen(c.dial) >= 1 && std::strlen(c.dial) <= 4);
        for (const char *p = c.name; *p; ++p) CHECK((unsigned char)*p < 128);  // the UI face is ASCII
        if (i > 0) CHECK(strcasecmp(kCities[i - 1].name, c.name) <= 0);           // sorted by name
    }
    CHECK_EQ(slugs.size(), (size_t)kCityCount);
    for (int i = 0; i < kCityZoneCount; ++i) {
        Tz tz;
        CHECK(parseTz(kCityZones[i].posix, &tz));
        CHECK(std::strlen(kCityZones[i].iana) <= 63);
    }
}

TEST(cities_zone_lookup_spans_both_tables)
{
    const City *det = cityBySlug("detroit-us");
    const City *ist = cityBySlug("istanbul-tr");
    CHECK(ist != nullptr && std::string(cityZone(*ist).iana) == "Europe/Istanbul");
    // A curated zone keeps its kZones index; a city-only zone indexes past it.
    CHECK(zoneIndex("Europe/Istanbul") < kZoneCount);
    if (det != nullptr) {
        const int i = zoneIndex(cityZone(*det).iana);
        CHECK(i >= 0 && zoneAt(i) != nullptr && std::string(zoneAt(i)->iana) == cityZone(*det).iana);
        CHECK(std::string(zoneByIana(cityZone(*det).iana).iana) == cityZone(*det).iana);
    }
    CHECK(zoneAt(-1) == nullptr && zoneAt(kZoneCount + kCityZoneCount) == nullptr);
    CHECK(cityForZone("Europe/Istanbul") == ist);
    const City *ny = cityForZone("America/New_York");
    CHECK(ny != nullptr && std::string(ny->slug) == "new-york-us");
    for (const char *s : {"london-gb", "berlin-de", "tokyo-jp", "sydney-au", "copenhagen-dk", "kyiv-ua", "sao-paulo-br"})
        CHECK(cityBySlug(s) != nullptr);
}

TEST(cities_search_and_nearest)
{
    const City *out[8];
    size_t n = searchCities("par", out, 8);
    CHECK(n >= 1 && std::string(out[0]->name) == "Paris");
    n = searchCities("YORK", out, 8);
    bool ny = false;
    for (size_t i = 0; i < n; ++i) ny |= std::string(out[i]->slug) == "new-york-us";
    CHECK(ny);
    n = searchCities("", out, 3);
    CHECK(n == 3 && out[0]->pop >= out[1]->pop && out[1]->pop >= out[2]->pop);
    CHECK_EQ(searchCities("zzzz", out, 8), (size_t)0);
    CHECK(std::string(nearestCity(41.0, 29.0).slug) == "istanbul-tr");
    CHECK(std::string(nearestCity(51.5, -0.1).slug) == "london-gb");
    // Across the antimeridian: Fiji's Suva (178 E) is nearer -179.9 than anything in the Americas.
    CHECK(std::string(nearestCity(-18.1, -179.9).iso) == "FJ");
}

TEST(geo_distance)
{
    const City *ist = cityBySlug("istanbul-tr"), *ber = cityBySlug("berlin-de");
    const City *lon = cityBySlug("london-gb"), *ny = cityBySlug("new-york-us");
    CHECK(std::fabs(distanceKm(ist->lat(), ist->lon(), ber->lat(), ber->lon()) - 1740) < 20);
    CHECK(std::fabs(distanceKm(lon->lat(), lon->lon(), ny->lat(), ny->lon()) - 5570) < 25);
    CHECK(distanceKm(10, 20, 10, 20) < 1e-6);
    CHECK(std::fabs(distanceKm(0, 0, 0, 180) - kEarthRadiusKm * 3.14159265) < 1);
}

TEST(geo_sun_times)
{
    // Istanbul, midsummer: sunrise 05:32, sunset 20:39 local (+3) — NOAA.
    SunTimes s = sunTimes(LocalDate{2026, 6, 21}, 41.01, 28.98, 3 * 3600);
    CHECK(s.kind == SunTimes::Kind::Normal);
    CHECK(std::llabs(s.riseUtc - utcOf(2026, 6, 21, 2, 32)) < 4 * 60);
    CHECK(std::llabs(s.setUtc - utcOf(2026, 6, 21, 17, 39)) < 4 * 60);
    // Sydney, midsummer: sunrise 05:41 (+11) is the evening before in UTC.
    s = sunTimes(LocalDate{2026, 12, 21}, -33.87, 151.21, 11 * 3600);
    CHECK(std::llabs(s.riseUtc - utcOf(2026, 12, 20, 18, 41)) < 4 * 60);
    CHECK(std::llabs(s.setUtc - utcOf(2026, 12, 21, 9, 5)) < 4 * 60);
    // Tromso: midnight sun and polar night.
    CHECK(sunTimes(LocalDate{2026, 6, 21}, 69.65, 18.96, 7200).kind == SunTimes::Kind::PolarDay);
    CHECK(sunTimes(LocalDate{2026, 12, 21}, 69.65, 18.96, 3600).kind == SunTimes::Kind::PolarNight);
}

TEST(geo_subsolar_and_night)
{
    double lat, lon;
    subsolarPoint(utcOf(2026, 6, 21, 12, 0), &lat, &lon);
    CHECK(std::fabs(lat - 23.44) < 0.1);
    CHECK(std::fabs(lon) < 1.5);  // the equation of time is under 2 minutes then
    subsolarPoint(utcOf(2026, 12, 21, 0, 0), &lat, &lon);
    CHECK(std::fabs(lat + 23.44) < 0.1 && std::fabs(std::fabs(lon) - 180) < 2);
    CHECK(isNight(51.5, 0, utcOf(2026, 6, 21, 0, 0)));
    CHECK(!isNight(51.5, 0, utcOf(2026, 6, 21, 12, 0)));
    CHECK(!isNight(69.65, 18.96, utcOf(2026, 6, 21, 0, 0)));  // midnight sun
}

TEST(worldmap_land_where_it_should_be)
{
    CHECK(landAt(mapX(13.4), mapY(52.5)));    // Berlin
    CHECK(landAt(mapX(-60.0), mapY(-10.0)));  // the Amazon
    CHECK(landAt(mapX(135.0), mapY(-25.0)));  // central Australia
    CHECK(!landAt(mapX(-40.0), mapY(30.0)));  // mid-Atlantic
    CHECK(!landAt(mapX(-150.0), mapY(0.0)));  // mid-Pacific
    CHECK(!landAt(-1, 0) && !landAt(kMapW, 0));
}

TEST(geo_gps_save_fix_rule)
{
    const int64_t t0 = 1794391200;  // 2026-11-11 10:00:00Z
    const int32_t istLat = 410082000, istLon = 289784000;
    SavedGpsFix saved{};

    // First fix ever: saved immediately.
    CHECK(shouldSaveGpsFix(false, saved, 0, istLat, istLon, t0, t0));

    saved = {.latE7 = istLat, .lonE7 = istLon, .altCm = 4000, .utc = t0};

    // Rate limit: even a 20 km move within the hour waits.
    const int32_t moved20kmLat = istLat + 2000000;  // +0.2 deg (~22.2 km)
    CHECK(!shouldSaveGpsFix(true, saved, t0, moved20kmLat, istLon, t0 + 600, t0 + 600));
    CHECK(!shouldSaveGpsFix(true, saved, t0, moved20kmLat, istLon, t0 + 3599, t0 + 3599));

    // At 1 h: stationary or moved < 1 km (~0.004 deg = ~445 m) does not rewrite NVS.
    CHECK(!shouldSaveGpsFix(true, saved, t0, istLat, istLon, t0 + 3600, t0 + 3600));
    CHECK(!shouldSaveGpsFix(true, saved, t0, istLat + 40000, istLon, t0 + 3600, t0 + 3600));

    // At 1 h: moved > 1 km (~0.012 deg = ~1.33 km) saves.
    CHECK(shouldSaveGpsFix(true, saved, t0, istLat + 120000, istLon, t0 + 3600, t0 + 3600));

    // Stationary: at 24 h exact still false ("more than a day newer"); at 24 h + 1 s saves.
    CHECK(!shouldSaveGpsFix(true, saved, t0, istLat, istLon, t0 + 86400, t0 + 86400));
    CHECK(shouldSaveGpsFix(true, saved, t0, istLat, istLon, t0 + 86401, t0 + 86401));

    // Reboot with existing NVS blob (lastWriteUtc == 0): stationary does not rewrite, > 1 km saves at once.
    CHECK(!shouldSaveGpsFix(true, saved, 0, istLat, istLon, t0 + 120, t0 + 120));
    CHECK(shouldSaveGpsFix(true, saved, 0, moved20kmLat, istLon, t0 + 120, t0 + 120));
}

TEST(geo_gps_zone_switch_rule)
{
    const int64_t t0 = 1794391200;

    // Fresh (< 600 s), HDOP <= 5.0 (50), different zone, not yet entered -> switch.
    CHECK(shouldAutoSwitchGpsZone("Europe/Berlin", "Europe/Istanbul", "", t0, t0, 12));
    CHECK(shouldAutoSwitchGpsZone("Europe/Berlin", "Europe/Istanbul", "Europe/Istanbul", t0, t0 + 599, 50));

    // Same as home zone -> no switch.
    CHECK(!shouldAutoSwitchGpsZone("Europe/Istanbul", "Europe/Istanbul", "", t0, t0, 12));

    // Stale (>= 600 s), unknown fixReadUtc (0), unknown HDOP (0), or HDOP > 5.0 (51) -> no switch.
    CHECK(!shouldAutoSwitchGpsZone("Europe/Berlin", "Europe/Istanbul", "", t0, t0 + 600, 12));
    CHECK(!shouldAutoSwitchGpsZone("Europe/Berlin", "Europe/Istanbul", "", 0, t0, 12));
    CHECK(!shouldAutoSwitchGpsZone("Europe/Berlin", "Europe/Istanbul", "", t0, t0, 0));
    CHECK(!shouldAutoSwitchGpsZone("Europe/Berlin", "Europe/Istanbul", "", t0, t0, 51));

    // Already entered Europe/Berlin and user manually overrode back to Europe/Warsaw near border:
    // auto-switch stays quiet until another zone is entered, while manual page offer sees they differ.
    CHECK(!shouldAutoSwitchGpsZone("Europe/Berlin", "Europe/Warsaw", "Europe/Berlin", t0, t0 + 300, 10));
    CHECK(gpsZonesDiffer("Europe/Berlin", "Europe/Warsaw"));
    CHECK(!gpsZonesDiffer("Europe/Berlin", "Europe/Berlin"));
}

TEST(geo_gps_here_sun_place_rule)
{
    const int64_t t0 = 1794391200;
    const SavedGpsFix fix = {.latE7 = 481173000, .lonE7 = 115166667, .altCm = 54540, .utc = t0};
    double lat = 0, lon = 0;

    // Fresh (< 86400 s): uses GPS fix instead of home city.
    CHECK(resolveHomeSunPlace(true, fix, t0 + 3600, true, 41.01, 28.98, &lat, &lon));
    CHECK(std::fabs(lat - 48.1173) < 1e-5 && std::fabs(lon - 11.5166667) < 1e-5);
    CHECK(resolveHomeSunPlace(true, fix, t0 + 86399, true, 41.01, 28.98, &lat, &lon));
    CHECK(std::fabs(lat - 48.1173) < 1e-5);

    // At 24 h exact (>= 86400 s), missing fix, or untrusted clock (< fix.utc): falls back to home city.
    CHECK(resolveHomeSunPlace(true, fix, t0 + 86400, true, 41.01, 28.98, &lat, &lon));
    CHECK(std::fabs(lat - 41.01) < 1e-6 && std::fabs(lon - 28.98) < 1e-6);
    CHECK(resolveHomeSunPlace(false, fix, t0, true, 41.01, 28.98, &lat, &lon));
    CHECK(std::fabs(lat - 41.01) < 1e-6);
    CHECK(resolveHomeSunPlace(true, fix, 100, true, 41.01, 28.98, &lat, &lon));
    CHECK(std::fabs(lat - 41.01) < 1e-6);

    // No fresh fix and no home city -> false.
    CHECK(!resolveHomeSunPlace(false, fix, t0, false, 0, 0, &lat, &lon));
}
