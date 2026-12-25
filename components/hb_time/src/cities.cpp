// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include <cctype>
#include <cstring>

#include "hb_cities.h"
#include "hb_geo.h"

namespace hb::time {

const City *cityBySlug(const char *slug)
{
    if (slug == nullptr) return nullptr;
    for (int i = 0; i < kCityCount; ++i)
        if (std::strcmp(kCities[i].slug, slug) == 0) return &kCities[i];
    return nullptr;
}

const Zone &cityZone(const City &c)
{
    return c.zone < kCityZoneCount ? kCityZones[c.zone] : zoneByIana(nullptr);
}

const City *cityForZone(const char *iana)
{
    const City *best = nullptr;
    for (int i = 0; iana != nullptr && i < kCityCount; ++i) {
        if (std::strcmp(cityZone(kCities[i]).iana, iana) != 0) continue;
        if (best == nullptr || kCities[i].pop > best->pop) best = &kCities[i];
    }
    return best;
}

const City &nearestCity(double lat, double lon)
{
    int best = 0;
    double bestD = 1e18;
    for (int i = 0; i < kCityCount; ++i) {
        const double d = distanceKm(lat, lon, kCities[i].lat(), kCities[i].lon());
        if (d < bestD) {
            bestD = d;
            best = i;
        }
    }
    return kCities[best];
}

// 0: no match, 1: the name contains the query, 2: it starts with it.
static int match(const char *name, const char *q, size_t qn)
{
    if (qn == 0) return 2;
    for (size_t at = 0; name[at] != '\0'; ++at) {
        size_t k = 0;
        while (k < qn && name[at + k] != '\0' &&
               std::tolower((unsigned char)name[at + k]) == std::tolower((unsigned char)q[k]))
            ++k;
        if (k == qn) return at == 0 ? 2 : 1;
    }
    return 0;
}

size_t searchCities(const char *query, const City **out, size_t max)
{
    const char *q = query != nullptr ? query : "";
    const size_t qn = std::strlen(q);
    size_t n = 0;
    // Prefix matches first, then the rest; within each, the largest first —
    // picked one at a time (520 cities, a page of results).
    for (int want = 2; want >= 1 && n < max; --want) {
        while (n < max) {
            const City *best = nullptr;
            for (int i = 0; i < kCityCount; ++i) {
                const City *c = &kCities[i];
                if (match(c->name, q, qn) != want) continue;
                if (best != nullptr && c->pop <= best->pop) continue;
                bool taken = false;
                for (size_t k = 0; k < n && !taken; ++k) taken = out[k] == c;
                if (!taken) best = c;
            }
            if (best == nullptr) break;
            out[n++] = best;
        }
    }
    return n;
}

}  // namespace hb::time
