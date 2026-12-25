// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include <cstdio>

#include "hb_format.h"

namespace hb::time {

void formatTime(char *buf, size_t len, int hour, int minute, bool h24)
{
    if (h24) {
        snprintf(buf, len, "%02d:%02d", hour, minute);
        return;
    }
    const int h = hour % 12 == 0 ? 12 : hour % 12;
    snprintf(buf, len, "%d:%02d %s", h, minute, hour < 12 ? "am" : "pm");
}

void formatDate(char *buf, size_t len, int year, int month, int day, DateOrder order)
{
    switch (order) {
    case DateOrder::MDY: snprintf(buf, len, "%02d/%02d/%04d", month, day, year); return;
    case DateOrder::YMD: snprintf(buf, len, "%04d-%02d-%02d", year, month, day); return;
    case DateOrder::DMY: break;
    }
    snprintf(buf, len, "%02d.%02d.%04d", day, month, year);
}

int weekColumn(int wday, WeekStart start)
{
    const int first = start == WeekStart::Sunday ? 0 : start == WeekStart::Saturday ? 6 : 1;
    return ((wday - first) % 7 + 7) % 7;
}

}  // namespace hb::time
