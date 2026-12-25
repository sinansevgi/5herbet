// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_tz.h"

#include <cctype>

#include "hb_calendar.h"

namespace hb::time {

static bool parseName(const char *&p)
{
    if (*p == '<') {
        const char *q = p + 1;
        while (*q && *q != '>') ++q;
        if (*q != '>' || q - p - 1 < 3) return false;
        p = q + 1;
        return true;
    }
    const char *q = p;
    while (isalpha((unsigned char)*q)) ++q;
    if (q - p < 3) return false;
    p = q;
    return true;
}

static bool parseNum(const char *&p, int lo, int hi, int *out)
{
    if (!isdigit((unsigned char)*p)) return false;
    int v = 0;
    while (isdigit((unsigned char)*p)) {
        v = v * 10 + (*p++ - '0');
        if (v > hi) return false;
    }
    if (v < lo) return false;
    *out = v;
    return true;
}

// [+-]hh[:mm[:ss]] -> seconds (sign as written).
static bool parseHms(const char *&p, int maxHours, int32_t *out)
{
    int sign = 1;
    if (*p == '+' || *p == '-') sign = *p++ == '-' ? -1 : 1;
    int h, m = 0, s = 0;
    if (!parseNum(p, 0, maxHours, &h)) return false;
    if (*p == ':') {
        ++p;
        if (!parseNum(p, 0, 59, &m)) return false;
        if (*p == ':') {
            ++p;
            if (!parseNum(p, 0, 59, &s)) return false;
        }
    }
    *out = sign * (h * 3600 + m * 60 + s);
    return true;
}

static bool parseRule(const char *&p, TzRule *r)
{
    int a, b, c;
    if (*p == 'J') {
        ++p;
        if (!parseNum(p, 1, 365, &a)) return false;
        r->kind = TzRule::Julian1;
        r->day = (int16_t)a;
    } else if (*p == 'M') {
        ++p;
        if (!parseNum(p, 1, 12, &a) || *p++ != '.' || !parseNum(p, 1, 5, &b) || *p++ != '.' || !parseNum(p, 0, 6, &c))
            return false;
        r->kind = TzRule::MonthWeekDay;
        r->month = (int8_t)a;
        r->week = (int8_t)b;
        r->wday = (int8_t)c;
    } else {
        if (!parseNum(p, 0, 365, &a)) return false;
        r->kind = TzRule::Julian0;
        r->day = (int16_t)a;
    }
    r->time = 7200;
    if (*p == '/') {
        ++p;
        if (!parseHms(p, 167, &r->time)) return false;
    }
    return true;
}

bool parseTz(const char *s, Tz *out)
{
    *out = Tz{};
    if (s == nullptr) return false;
    const char *p = s;
    Tz tz;
    int32_t west;
    if (!parseName(p) || !parseHms(p, 24, &west)) return false;
    tz.stdOff = -west;
    if (*p == '\0') {
        *out = tz;
        return true;
    }
    if (!parseName(p)) return false;
    tz.hasDst = true;
    tz.dstOff = tz.stdOff + 3600;
    if (*p != ',' && *p != '\0') {
        if (!parseHms(p, 24, &west)) return false;
        tz.dstOff = -west;
    }
    if (*p == '\0') {
        // No rule: the US rule, as glibc and newlib assume.
        tz.start = TzRule{TzRule::MonthWeekDay, 0, 3, 2, 0, 7200};
        tz.end = TzRule{TzRule::MonthWeekDay, 0, 11, 1, 0, 7200};
    } else {
        if (*p++ != ',' || !parseRule(p, &tz.start) || *p++ != ',' || !parseRule(p, &tz.end) || *p != '\0')
            return false;
    }
    *out = tz;
    return true;
}

// Local midnight of the rule's day in `year`, as days since 1970.
static int64_t ruleDay(const TzRule &r, int year)
{
    switch (r.kind) {
    case TzRule::Julian1: {
        const int extra = isLeap(year) && r.day >= 60 ? 1 : 0;
        return daysFromCivil(year, 1, 1) + r.day - 1 + extra;
    }
    case TzRule::Julian0: return daysFromCivil(year, 1, 1) + r.day;
    case TzRule::MonthWeekDay: break;
    }
    const LocalDate d = nthWeekday(year, r.month, r.week == 5 ? -1 : r.week, r.wday);
    return d.days();
}

int32_t tzOffset(const Tz &tz, int64_t utc)
{
    if (!tz.hasDst) return tz.stdOff;
    // The year as standard time sees it; transitions sit well inside a year
    // for every rule in use, so the neighbours need not be consulted.
    const int64_t local = utc + tz.stdOff;
    int y, m, d;
    civilFromDays(local >= 0 ? local / 86400 : (local - 86399) / 86400, &y, &m, &d);
    const int64_t start = ruleDay(tz.start, y) * 86400 + tz.start.time - tz.stdOff;  // given in standard time
    const int64_t end = ruleDay(tz.end, y) * 86400 + tz.end.time - tz.dstOff;        // given in DST
    const bool dst = start < end ? (utc >= start && utc < end) : (utc < end || utc >= start);
    return dst ? tz.dstOff : tz.stdOff;
}

}  // namespace hb::time
