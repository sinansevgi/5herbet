// Pure: no ESP-IDF beyond cJSON (tests/ compiles this file on the host).

#include "hb_remind.h"

#include <algorithm>
#include <cstring>

namespace hb::time {

using hb::json::Vec;

void copyUtf8(char *dst, size_t len, const char *src)
{
    if (len == 0) return;
    size_t n = strlen(src);
    if (n >= len) {
        n = len - 1;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) --n;  // back to a lead byte
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static LocalDate dateOf(int64_t utc, int32_t offset)
{
    const int64_t l = utc + offset;
    return LocalDate::fromDays(l >= 0 ? l / 86400 : (l - 86399) / 86400);
}

static int64_t wallToUtc(const LocalDate &d, WallMinutes m, const Tz &tz)
{
    return localToUtc(d.year, d.month, d.day, m / 60, m % 60, 0, tz);
}

static int64_t reminderAt(const Remind &r, int64_t start, const LocalDate &day, const Tz &home)
{
    if (r.kind == Remind::Kind::Before) return start - (int64_t)r.before * 60;
    return wallToUtc(addDays(day, -r.daysBefore), r.at, home);
}

static int leadDays(const Remind &r)
{
    return r.kind == Remind::Kind::Before ? r.before / (24 * 60) + 1 : r.daysBefore + 1;
}

// Calls fn(due, event) for each reminder instant of the record in (after, until].
template <typename F>
static void eachReminder(const Entry &e, int64_t after, int64_t until, const Tz &home, Vec<Occurrence> &scratch, F fn)
{
    if (!e.ok) return;
    // The window reaches as far ahead as the longest lead (an exception may
    // carry its own), plus two days for any zone's offset.
    int lead = leadDays(e.remind);
    for (const Exception &x : e.exceptions) {
        if (cJSON_GetObjectItemCaseSensitive(x.node, "remind") != nullptr) lead = std::max(lead, 367);
    }
    scratch.clear();
    expand(e, addDays(dateOf(after, 0), -2), addDays(dateOf(until, 0), lead + 2), home, &scratch);
    for (const Occurrence &o : scratch) {
        if (o.remind.kind == Remind::Kind::None) continue;
        const int64_t d = reminderAt(o.remind, o.startUtc, o.date, home);
        if (d > after && d <= until) fn(d, o.startUtc, o.title);
    }
}

template <typename F>
static void eachReminder(const Todo &t, int64_t after, int64_t until, const Tz &home, F fn)
{
    if (!t.ok || t.done || !t.due.valid() || t.remind.kind == Remind::Kind::None) return;
    // A timed item (by / at a time) counts "minutes before" from that time;
    // its event is that time. Otherwise the event is the end of its due day:
    // until then a late reminder still helps.
    const bool timed = t.timeKind != TodoTime::None && t.time >= 0;
    const int64_t start = wallToUtc(t.due, timed ? t.time : 0, home);
    const int64_t d = reminderAt(t.remind, start, t.due, home);
    const int64_t event = timed ? start : wallToUtc(addDays(t.due, 1), 0, home);
    if (d > after && d <= until) fn(d, event, t.title());
}

template <typename F>
static void eachReminder(const Alarm &a, int64_t after, int64_t until, const Tz &home, F fn)
{
    if (!a.ok || !a.enabled) return;
    if (a.days == 0) {
        const int64_t d = wallToUtc(a.date, a.time, home);
        if (d > after && d <= until) fn(d, d, a.title());
        return;
    }
    Repeat weekly;
    weekly.freq = Repeat::Freq::Weekly;
    weekly.days = a.days;
    const LocalDate anchor{2000, 1, 3};  // a Monday long ago
    const int32_t off = tzOffset(home, after);
    Occurrences it(weekly, anchor, addDays(dateOf(after, off), -1));
    const LocalDate last = addDays(dateOf(until, tzOffset(home, until)), 1);
    LocalDate day;
    while (it.next(&day) && day <= last) {
        const int64_t d = wallToUtc(day, a.time, home);
        if (d > after && d <= until) fn(d, d, a.title());
    }
}

namespace {

struct Latest {
    int64_t due = 0, event = 0;
    const char *title = nullptr;
    bool snoozed = false;
    void offer(int64_t d, int64_t ev, const char *t)
    {
        if (d > due) {
            due = d;
            event = ev;
            title = t;
            snoozed = false;
        }
    }
};

}  // namespace

static void record(Fired::Kind kind, const char *id, const Latest &l, int32_t snoozeMin, int64_t now,
                   TickResult *out)
{
    Fired f;
    f.kind = kind;
    copyUtf8(f.id, sizeof f.id, id);
    copyUtf8(f.title, sizeof f.title, l.title ? l.title : "");
    f.due = l.due;
    f.event = l.event;
    f.snoozed = l.snoozed;
    f.snoozeMinutes = snoozeMin;
    const bool ring = now - l.due <= kLateLimitS || now < l.event;
    (ring ? out->ring : out->missed).push_back(f);
}

// The common part: first trusted sight, snooze, lastFired. True if changed.
template <typename T>
static bool settle(T &x, const Latest &found, int64_t now)
{
    if (x.lastFired == 0) {
        setLastFired(x.node, now);
        return true;
    }
    if (found.due == 0) return false;
    setLastFired(x.node, found.due);
    if (x.snoozeUntil != 0 && x.snoozeUntil <= now) setSnooze(x.node, 0);
    return true;
}

template <typename T>
static void offerSnooze(const T &x, int64_t after, int64_t now, Latest *l)
{
    if (x.snoozeUntil > after && x.snoozeUntil <= now && x.snoozeUntil >= l->due) {
        l->due = x.snoozeUntil;
        l->event = x.snoozeUntil;
        l->title = x.title();
        l->snoozed = true;
    }
}

void remindTick(Entries *entries, Todos *todos, Alarms *alarms, int64_t now, bool trusted, const Tz &home,
                TickResult *out)
{
    if (!trusted) return;
    Vec<Occurrence> scratch;
    if (entries != nullptr) {
        for (size_t i = 0; i < entries->size(); ++i) {
            Entry &e = (*entries)[i];
            if (!e.ok) continue;
            const int64_t after = std::max(e.lastFired, now - kLookbackS);
            Latest l;
            if (e.lastFired != 0) {
                eachReminder(e, after, now, home, scratch, [&l](int64_t d, int64_t ev, const char *t) { l.offer(d, ev, t); });
                offerSnooze(e, after, now, &l);
            }
            if (e.lastFired != 0 && l.due != 0) record(Fired::Kind::Entry, e.id(), l, 5, now, out);
            if (settle(e, l, now)) entries->changed(e);
        }
    }
    if (todos != nullptr) {
        for (size_t i = 0; i < todos->size(); ++i) {
            Todo &t = (*todos)[i];
            if (!t.ok) continue;
            const int64_t after = std::max(t.lastFired, now - kLookbackS);
            Latest l;
            if (t.lastFired != 0) {
                eachReminder(t, after, now, home, [&l](int64_t d, int64_t ev, const char *s) { l.offer(d, ev, s); });
                offerSnooze(t, after, now, &l);
            }
            if (t.lastFired != 0 && l.due != 0) record(Fired::Kind::Todo, t.id(), l, 5, now, out);
            if (settle(t, l, now)) todos->changed(t);
        }
    }
    if (alarms != nullptr) {
        for (size_t i = 0; i < alarms->size(); ++i) {
            Alarm &a = (*alarms)[i];
            if (!a.ok) continue;
            const int64_t after = std::max(a.lastFired, now - kLookbackS);
            Latest l;
            if (a.lastFired != 0) {
                eachReminder(a, after, now, home, [&l](int64_t d, int64_t ev, const char *s) { l.offer(d, ev, s); });
                offerSnooze(a, after, now, &l);
            }
            const bool fired = a.lastFired != 0 && l.due != 0;
            if (fired) record(Fired::Kind::Alarm, a.id(), l, a.snooze, now, out);
            const bool onceDone = fired && !l.snoozed && a.days == 0;
            if (onceDone) hb::json::setBool(a.node, "enabled", false);  // a once-alarm that rang is kept, off
            if (settle(a, l, now) || onceDone) alarms->changed(a);
        }
    }
    auto byDue = [](const Fired &a, const Fired &b) { return a.due < b.due; };
    std::stable_sort(out->ring.begin(), out->ring.end(), byDue);
    std::stable_sort(out->missed.begin(), out->missed.end(), byDue);
}

void upcoming(Entries *entries, Todos *todos, Alarms *alarms, int64_t from, int64_t to, const Tz &home,
              Vec<Fired> *out, size_t max)
{
    Vec<Occurrence> scratch;
    auto add = [out](Fired::Kind k, const char *id) {
        return [out, k, id](int64_t d, int64_t ev, const char *t) {
            Fired f;
            f.kind = k;
            copyUtf8(f.id, sizeof f.id, id);
            copyUtf8(f.title, sizeof f.title, t);
            f.due = d;
            f.event = ev;
            out->push_back(f);
        };
    };
    // A pending snooze is an instant like any other.
    auto snoozed = [from, to](const auto &x, auto fn) {
        if (x.snoozeUntil > from && x.snoozeUntil <= to) fn(x.snoozeUntil, x.snoozeUntil, x.title());
    };
    // Nothing at or before a record's lastFired will ring (a clock moved back).
    auto after = [from](int64_t lastFired) { return std::max(from, lastFired); };
    if (entries)
        for (size_t i = 0; i < entries->size(); ++i) {
            const Entry &e = (*entries)[i];
            eachReminder(e, after(e.lastFired), to, home, scratch, add(Fired::Kind::Entry, e.id()));
            snoozed(e, add(Fired::Kind::Entry, e.id()));
        }
    if (todos)
        for (size_t i = 0; i < todos->size(); ++i) {
            const Todo &t = (*todos)[i];
            eachReminder(t, after(t.lastFired), to, home, add(Fired::Kind::Todo, t.id()));
            snoozed(t, add(Fired::Kind::Todo, t.id()));
        }
    if (alarms)
        for (size_t i = 0; i < alarms->size(); ++i) {
            const Alarm &a = (*alarms)[i];
            eachReminder(a, after(a.lastFired), to, home, add(Fired::Kind::Alarm, a.id()));
            snoozed(a, add(Fired::Kind::Alarm, a.id()));
        }
    std::stable_sort(out->begin(), out->end(), [](const Fired &a, const Fired &b) { return a.due < b.due; });
    if (out->size() > max) out->resize(max);
}

template <typename T>
static bool withRecord(Book<T> *book, const char *id, int64_t until)
{
    if (book == nullptr) return false;
    T *x = book->find(id);
    if (x == nullptr) return false;
    if (until == 0 && x->snoozeUntil == 0) return true;  // nothing to clear
    setSnooze(x->node, until);
    book->changed(*x);
    return true;
}

bool snoozeFired(const Fired &f, int64_t until, Entries *entries, Todos *todos, Alarms *alarms)
{
    switch (f.kind) {
    case Fired::Kind::Entry: return withRecord(entries, f.id, until);
    case Fired::Kind::Todo: return withRecord(todos, f.id, until);
    case Fired::Kind::Alarm: return withRecord(alarms, f.id, until);
    case Fired::Kind::Timer: return true;  // settled when it rang (hb_timers.h); never snoozed
    }
    return false;
}

bool dismissFired(const Fired &f, Entries *entries, Todos *todos, Alarms *alarms)
{
    // A once-alarm is done when dismissed: it goes (user, 2026-10-17).
    if (f.kind == Fired::Kind::Alarm && alarms != nullptr) {
        const Alarm *a = alarms->find(f.id);
        if (a != nullptr && a->days == 0) return alarms->remove(f.id);
    }
    return snoozeFired(f, 0, entries, todos, alarms);
}

}  // namespace hb::time
