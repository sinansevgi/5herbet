#pragma once

// The curated zone list (DECISIONS 2026-10-17). Pure: no ESP-IDF.
//
// A zone is saved by its IANA name, never by index, so the list can grow or
// reorder without breaking a saved choice.

namespace hb::time {

struct Zone {
    const char *region;  // "Europe", "Asia", ... — the first level of the picker
    const char *city;    // display label
    const char *iana;    // saved in NVS
    const char *posix;   // what tzset() is given
};

extern const Zone kZones[];  // generated: src/zones_table.cpp — the picker's list
extern const int kZoneCount;
extern const Zone kCityZones[];  // generated: src/cities_table.cpp — the Time app's cities' zones
extern const int kCityZoneCount;

constexpr const char *kDefaultZone = "Europe/Istanbul";

// Zone indices span both tables: kZones first, then kCityZones (DECISIONS
// 2026-10-17: a city's zone is a real zone — home can be set to it, entries
// keep it). A zone in both tables gets its kZones index.
//
// The zone with this IANA name, or the default zone when the name is null,
// empty or unknown. Never null.
const Zone &zoneByIana(const char *iana);
// Its index, or -1.
int zoneIndex(const char *iana);
// The zone at an index, or null.
const Zone *zoneAt(int index);

}  // namespace hb::time
