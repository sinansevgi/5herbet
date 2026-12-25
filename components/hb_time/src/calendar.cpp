// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_calendar.h"

#include <cstdio>
#include <cstring>

namespace hb::time {

bool isLeap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

int daysInMonth(int y, int m)
{
    static const int8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    return m == 2 && isLeap(y) ? 29 : kDays[m - 1];
}

bool LocalDate::valid() const
{
    return year >= 1 && year <= 9999 && month >= 1 && month <= 12 && day >= 1 && day <= daysInMonth(year, month);
}

LocalDate LocalDate::fromDays(int64_t days)
{
    int y, m, d;
    civilFromDays(days, &y, &m, &d);
    return LocalDate{(int16_t)y, (int8_t)m, (int8_t)d};
}

int weekday(int64_t days) { return (int)(((days + 4) % 7 + 7) % 7); }  // 1970-01-01 was a Thursday

LocalDate addDays(const LocalDate &d, int64_t n) { return LocalDate::fromDays(d.days() + n); }

LocalDate addMonthsClamped(const LocalDate &a, int64_t months)
{
    const int64_t idx = (int64_t)a.year * 12 + (a.month - 1) + months;
    const int y = (int)(idx >= 0 ? idx / 12 : (idx - 11) / 12);
    const int m = (int)(idx - (int64_t)y * 12) + 1;
    const int dim = daysInMonth(y, m);
    return LocalDate{(int16_t)y, (int8_t)m, (int8_t)(a.day > dim ? dim : a.day)};
}

LocalDate nthWeekday(int y, int m, int n, int wday)
{
    const int dim = daysInMonth(y, m);
    if (dim == 0 || wday < 0 || wday > 6 || n == 0 || n < -1 || n > 5) return {};
    int day;
    if (n == -1) {
        const int wLast = weekday(daysFromCivil(y, m, dim));
        day = dim - ((wLast - wday) % 7 + 7) % 7;
    } else {
        const int wFirst = weekday(daysFromCivil(y, m, 1));
        day = 1 + ((wday - wFirst) % 7 + 7) % 7 + (n - 1) * 7;
        if (day > dim) return {};
    }
    return LocalDate{(int16_t)y, (int8_t)m, (int8_t)day};
}

static const char *const kWeekdays[7] = {"su", "mo", "tu", "we", "th", "fr", "sa"};

int parseWeekday(const char *s)
{
    if (s == nullptr) return -1;
    for (int i = 0; i < 7; ++i)
        if (strcmp(s, kWeekdays[i]) == 0) return i;
    return -1;
}

const char *weekdayName(int wday) { return wday >= 0 && wday < 7 ? kWeekdays[wday] : "?"; }

// Exactly `n` digits at s; false otherwise.
static bool digits(const char *s, int n, int *out)
{
    int v = 0;
    for (int i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return true;
}

static bool parseDatePrefix(const char *s, LocalDate *out)
{
    int y, m, d;
    if (!digits(s, 4, &y) || s[4] != '-' || !digits(s + 5, 2, &m) || s[7] != '-' || !digits(s + 8, 2, &d))
        return false;
    const LocalDate r{(int16_t)y, (int8_t)m, (int8_t)d};
    if (!r.valid()) return false;
    *out = r;
    return true;
}

static bool parseWallPrefix(const char *s, WallMinutes *out)
{
    int h, m;
    if (!digits(s, 2, &h) || s[2] != ':' || !digits(s + 3, 2, &m) || h > 23 || m > 59) return false;
    *out = (WallMinutes)(h * 60 + m);
    return true;
}

bool parseDate(const char *s, LocalDate *out)
{
    return s != nullptr && strlen(s) == 10 && parseDatePrefix(s, out);
}

bool parseWall(const char *s, WallMinutes *out) { return s != nullptr && strlen(s) == 5 && parseWallPrefix(s, out); }

bool parseDateTime(const char *s, LocalDate *d, WallMinutes *m)
{
    LocalDate dd;
    WallMinutes mm;
    if (s == nullptr || strlen(s) != 16 || s[10] != 'T' || !parseDatePrefix(s, &dd) || !parseWallPrefix(s + 11, &mm))
        return false;
    *d = dd;
    *m = mm;
    return true;
}

bool parseInstant(const char *s, int64_t *utc)
{
    LocalDate d;
    WallMinutes m;
    int sec;
    if (s == nullptr || strlen(s) != 20 || s[10] != 'T' || s[16] != ':' || s[19] != 'Z' || !parseDatePrefix(s, &d) ||
        !parseWallPrefix(s + 11, &m) || !digits(s + 17, 2, &sec) || sec > 59)
        return false;
    *utc = d.days() * 86400 + m * 60 + sec;
    return true;
}

void formatDateIso(char *buf, size_t len, const LocalDate &d)
{
    snprintf(buf, len, "%04d-%02d-%02d", (int)d.year, (int)d.month, (int)d.day);
}

void formatWall(char *buf, size_t len, WallMinutes m) { snprintf(buf, len, "%02d:%02d", m / 60, m % 60); }

void formatDateTime(char *buf, size_t len, const LocalDate &d, WallMinutes m)
{
    snprintf(buf, len, "%04d-%02d-%02dT%02d:%02d", (int)d.year, (int)d.month, (int)d.day, m / 60, m % 60);
}

void formatInstant(char *buf, size_t len, int64_t utc)
{
    const int64_t days = utc >= 0 ? utc / 86400 : (utc - 86399) / 86400;
    const int64_t s = utc - days * 86400;
    const LocalDate d = LocalDate::fromDays(days);
    snprintf(buf, len, "%04d-%02d-%02dT%02d:%02d:%02dZ", (int)d.year, (int)d.month, (int)d.day, (int)(s / 3600),
             (int)(s / 60 % 60), (int)(s % 60));
}

int isoWeek(const LocalDate &d)
{
    // The Thursday of d's week decides the year; count weeks from that year's Jan 1.
    const int64_t thursday = d.days() - ((weekday(d) + 6) % 7) + 3;
    const LocalDate t = LocalDate::fromDays(thursday);
    return (int)((thursday - daysFromCivil(t.year, 1, 1)) / 7) + 1;
}

}  // namespace hb::time
