#pragma once

// The Time app's cities and world map (docs/apps/time.md). Pure: no ESP-IDF.
// Generated from Natural Earth (public domain) by tools/gen-cities.py into
// src/cities_table.cpp and src/worldmap_table.cpp.

#include <cstddef>
#include <cstdint>

#include "hb_zones.h"

namespace hb::time {

struct City {
    const char *name;     // ASCII ("Sao Paulo")
    const char *country;  // ASCII ("Brazil")
    const char *slug;     // stable key saved in files: "sao-paulo-br"
    const char *iso;      // ISO 3166-1 alpha-2
    int16_t lat100, lon100;  // hundredths of a degree, north / east positive
    uint16_t zone;           // index into kCityZones
    const char *dial;        // country calling code, digits only ("55")
    uint32_t pop;

    double lat() const { return lat100 / 100.0; }
    double lon() const { return lon100 / 100.0; }
};

extern const City kCities[];  // sorted by name
extern const int kCityCount;

constexpr int kMapW = 720, kMapH = 360;  // equirectangular, 2 px per degree
extern const uint8_t kWorldMap[kMapW * kMapH / 8];  // 1 bit, MSB first, set = land

inline bool landAt(int x, int y)
{
    if (x < 0 || y < 0 || x >= kMapW || y >= kMapH) return false;
    return (kWorldMap[y * (kMapW / 8) + x / 8] >> (7 - x % 8)) & 1;
}

// Map pixel <-> degrees (pixel centres).
inline double mapLon(int x) { return (x + 0.5) * 360.0 / kMapW - 180.0; }
inline double mapLat(int y) { return 90.0 - (y + 0.5) * 180.0 / kMapH; }
inline int mapX(double lon) { return (int)((lon + 180.0) * kMapW / 360.0); }
inline int mapY(double lat) { return (int)((90.0 - lat) * kMapH / 180.0); }

const City *cityBySlug(const char *slug);
// The city's zone as a Zone (hb_zones.h); never null.
const Zone &cityZone(const City &c);
// The largest city in the zone with this IANA name, or null.
const City *cityForZone(const char *iana);
// The city nearest to a point (great-circle).
const City &nearestCity(double lat, double lon);
// Up to `max` cities matching `query` (case-insensitive): name prefixes
// first, then names containing it, each by population, largest first.
// An empty query lists the largest cities.
size_t searchCities(const char *query, const City **out, size_t max);

}  // namespace hb::time
