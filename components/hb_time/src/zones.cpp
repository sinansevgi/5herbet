// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include <cstring>

#include "hb_zones.h"

namespace hb::time {

int zoneIndex(const char *iana)
{
    if (iana == nullptr || *iana == '\0') return -1;
    for (int i = 0; i < kZoneCount; ++i)
        if (std::strcmp(kZones[i].iana, iana) == 0) return i;
    for (int i = 0; i < kCityZoneCount; ++i)
        if (std::strcmp(kCityZones[i].iana, iana) == 0) return kZoneCount + i;
    return -1;
}

const Zone *zoneAt(int index)
{
    if (index >= 0 && index < kZoneCount) return &kZones[index];
    if (index >= kZoneCount && index < kZoneCount + kCityZoneCount) return &kCityZones[index - kZoneCount];
    return nullptr;
}

const Zone &zoneByIana(const char *iana)
{
    const Zone *z = zoneAt(zoneIndex(iana));
    if (z == nullptr) z = zoneAt(zoneIndex(kDefaultZone));
    return z != nullptr ? *z : kZones[0];
}

}  // namespace hb::time
