#pragma once

// Sets TZ for one scope; the host's tzdata then answers as the device's
// newlib would for the same POSIX string.

#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <string>

struct TzScope {
    std::string saved;
    bool had;
    explicit TzScope(const char *tz)
    {
        const char *s = std::getenv("TZ");
        had = s != nullptr;
        if (had) saved = s;
        setenv("TZ", tz, 1);
        tzset();
    }
    ~TzScope()
    {
        if (had) setenv("TZ", saved.c_str(), 1); else unsetenv("TZ");
        tzset();
    }
};

// The host's offset under the current TZ, seconds east.
inline int32_t hostOffset(int64_t utc)
{
    const time_t t = (time_t)utc;
    struct tm tm;
    localtime_r(&t, &tm);
    return (int32_t)tm.tm_gmtoff;
}
