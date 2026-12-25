// Pure: no ESP-IDF beyond cJSON (tests/ compiles this file on the host).

#include "hb_agenda_query.h"

#include <algorithm>
#include <cstring>

#include "hb_remind.h"

namespace hb::time {

using hb::json::Vec;

LocalDate homeDate(int64_t utc, const Tz &home)
{
    const int64_t l = utc + tzOffset(home, utc);
    return LocalDate::fromDays(l >= 0 ? l / 86400 : (l - 86399) / 86400);
}

WallMinutes homeWall(int64_t utc, const Tz &home)
{
    const int64_t l = utc + tzOffset(home, utc);
    const int64_t s = l - (l >= 0 ? l / 86400 : (l - 86399) / 86400) * 86400;
    return (WallMinutes)(s / 60);
}

static void fromEntry(const Entry &e, const Occurrence &o, int16_t homeZone, AgendaRow *r)
{
    r->kind = AgendaRow::Kind::Entry;
    copyUtf8(r->id, sizeof r->id, e.id());
    copyUtf8(r->title, sizeof r->title, o.title != nullptr ? o.title : e.title());
    r->original = o.original;
    r->allDay = !e.timed;
    r->startUtc = o.startUtc;
    r->endUtc = o.endUtc;
    r->repeating = e.repeat.repeats();
    r->custom = e.custom;
    r->exception = o.override != nullptr;
    r->remind = o.remind.kind != Remind::Kind::None;
    r->otherZone = e.timed && e.zone >= 0 && e.zone != homeZone;
}

static void fromTodo(const Todo &t, AgendaRow *r)
{
    r->kind = AgendaRow::Kind::Todo;
    copyUtf8(r->id, sizeof r->id, t.id());
    copyUtf8(r->title, sizeof r->title, t.title());
    r->day = t.due;
    r->allDay = true;
    r->repeating = t.repeat.repeats();
    r->custom = t.custom;
    r->remind = t.remind.kind != Remind::Kind::None && t.due.valid();
    r->priority = t.priority;
    r->done = t.done;
    if (t.timeKind != TodoTime::None && t.time >= 0) {
        r->todoTime = t.timeKind;
        r->startLocal = t.time;
        r->endLocal = t.time;
        r->allDay = t.timeKind != TodoTime::At;  // "at" items sit among the timed entries
    }
}

// Where a row sorts within its day: all-day, timed (entries and "at"
// to-dos, by time), to-dos.
static int band(const AgendaRow &r)
{
    if (r.kind == AgendaRow::Kind::Todo) return r.todoTime == TodoTime::At ? 1 : 2;
    return r.allDay ? 0 : 1;
}

static void sortDays(Rows *rows, size_t first)
{
    std::stable_sort(rows->begin() + (ptrdiff_t)first, rows->end(), [](const AgendaRow &a, const AgendaRow &b) {
        if (a.day != b.day) return a.day < b.day;
        if (band(a) != band(b)) return band(a) < band(b);
        switch (band(a)) {
        case 0: return strcmp(a.title, b.title) < 0;
        case 1: return a.startLocal != b.startLocal ? a.startLocal < b.startLocal : a.startUtc < b.startUtc;
        default:
            if (a.done != b.done) return !a.done;
            return a.priority < b.priority;
        }
    });
}

void queryDays(const Entries *entries, const Todos *todos, const LocalDate &from, const LocalDate &to,
               const Tz &home, int16_t homeZone, Rows *out)
{
    if (to < from) return;
    const size_t first = out->size();
    Vec<Occurrence> occ;
    for (size_t i = 0; entries != nullptr && i < entries->size(); ++i) {
        const Entry &e = (*entries)[i];
        if (!e.ok) continue;
        occ.clear();
        if (e.timed) {
            // The entry's own dates differ from home's by at most a day; a
            // long one may have started well before `from`.
            const int64_t span = e.minutes / (24 * 60) + 2;
            expand(e, addDays(from, -span), addDays(to, 1), home, &occ);
            for (const Occurrence &o : occ) {
                const LocalDate s = homeDate(o.startUtc, home);
                const LocalDate f = homeDate(o.endUtc > o.startUtc ? o.endUtc - 1 : o.startUtc, home);
                for (LocalDate d = std::max(s, from); d <= f && d <= to; d = addDays(d, 1)) {
                    AgendaRow r;
                    fromEntry(e, o, homeZone, &r);
                    r.day = d;
                    r.continued = d > s;
                    r.startLocal = d == s ? homeWall(o.startUtc, home) : 0;
                    r.endLocal = d == f ? (o.endUtc > o.startUtc ? homeWall(o.endUtc - 1, home) + 1 : r.startLocal)
                                        : (WallMinutes)(24 * 60);
                    out->push_back(r);
                }
            }
        } else {
            expand(e, addDays(from, -(e.days - 1)), to, home, &occ);
            for (const Occurrence &o : occ) {
                for (int32_t k = 0; k < e.days; ++k) {
                    const LocalDate d = addDays(o.date, k);
                    if (d < from || d > to) continue;
                    AgendaRow r;
                    fromEntry(e, o, homeZone, &r);
                    r.day = d;
                    r.continued = k > 0;
                    r.dayOfSpan = k + 1;
                    r.spanDays = e.days;
                    out->push_back(r);
                }
            }
        }
    }
    for (size_t i = 0; todos != nullptr && i < todos->size(); ++i) {
        const Todo &t = (*todos)[i];
        if (!t.ok || !t.due.valid() || t.due < from || t.due > to) continue;
        AgendaRow r;
        fromTodo(t, &r);
        out->push_back(r);
    }
    sortDays(out, first);
}

void countDays(const Entries *entries, const Todos *todos, const LocalDate &from, const LocalDate &to,
               const Tz &home, Vec<int> *perDay)
{
    perDay->assign(to < from ? 0 : (size_t)(to.days() - from.days() + 1), 0);
    Rows rows;
    queryDays(entries, todos, from, to, home, -1, &rows);
    for (const AgendaRow &r : rows)
        if (!(r.kind == AgendaRow::Kind::Todo && r.done)) ++(*perDay)[(size_t)(r.day.days() - from.days())];
}

void nextRows(const Entries *entries, int64_t now, const Tz &home, int horizonDays, size_t max, Rows *out)
{
    const LocalDate today = homeDate(now, home);
    Rows all;
    Vec<Occurrence> occ;
    for (size_t i = 0; entries != nullptr && i < entries->size(); ++i) {
        const Entry &e = (*entries)[i];
        if (!e.ok) continue;
        occ.clear();
        expand(e, addDays(today, -1), addDays(today, horizonDays), home, &occ);
        for (const Occurrence &o : occ) {
            if (e.timed ? o.startUtc <= now : o.date <= today) continue;
            AgendaRow r;
            fromEntry(e, o, -1, &r);
            r.day = e.timed ? homeDate(o.startUtc, home) : o.date;
            if (e.timed) {
                r.startLocal = homeWall(o.startUtc, home);
                r.endLocal = homeWall(o.endUtc, home);
            }
            all.push_back(r);
            break;  // the first future occurrence of each entry is enough
        }
    }
    std::stable_sort(all.begin(), all.end(),
                     [](const AgendaRow &a, const AgendaRow &b) { return a.startUtc < b.startUtc; });
    for (size_t i = 0; i < all.size() && i < max; ++i) out->push_back(all[i]);
}

void sortTodoRows(Rows *rows, const LocalDate &today, WallMinutes nowWall)
{
    for (AgendaRow &r : *rows)
        r.overdue = !r.done && r.day.valid() &&
                    (r.day < today || (r.day == today && r.todoTime != TodoTime::None && r.startLocal <= nowWall));
    std::stable_sort(rows->begin(), rows->end(), [](const AgendaRow &a, const AgendaRow &b) {
        if (a.done != b.done) return !a.done;
        if (a.overdue != b.overdue) return a.overdue;
        if (a.day.valid() != b.day.valid()) return a.day.valid();
        if (a.day != b.day) return a.day < b.day;
        // Within a day: timed items by their time, then the day's others.
        const int at = a.todoTime != TodoTime::None ? a.startLocal : 24 * 60;
        const int bt = b.todoTime != TodoTime::None ? b.startLocal : 24 * 60;
        if (at != bt) return at < bt;
        return a.priority < b.priority;
    });
}

static bool inList(const Todo &t, const char *list)
{
    return list == nullptr || strcmp(hb::json::str(t.node, "list", ""), list) == 0;
}

void todoRows(const Todos *todos, const char *list, const LocalDate &today, WallMinutes nowWall, bool showDone,
              Rows *out)
{
    Rows rows;
    for (size_t i = 0; todos != nullptr && i < todos->size(); ++i) {
        const Todo &t = (*todos)[i];
        if (!t.ok || !inList(t, list)) continue;
        if (t.done && !showDone && t.doneDate != today) continue;
        AgendaRow r;
        fromTodo(t, &r);
        rows.push_back(r);
    }
    sortTodoRows(&rows, today, nowWall);
    out->insert(out->end(), rows.begin(), rows.end());
}

void dueRows(const Todos *todos, const LocalDate &today, WallMinutes nowWall, Rows *out)
{
    Rows rows;
    for (size_t i = 0; todos != nullptr && i < todos->size(); ++i) {
        const Todo &t = (*todos)[i];
        if (!t.ok || t.done || !t.due.valid() || t.due > today) continue;
        AgendaRow r;
        fromTodo(t, &r);
        rows.push_back(r);
    }
    sortTodoRows(&rows, today, nowWall);
    out->insert(out->end(), rows.begin(), rows.end());
}

void todoLists(const Todos *todos, Vec<const char *> *out)
{
    for (size_t i = 0; todos != nullptr && i < todos->size(); ++i) {
        const char *l = hb::json::str((*todos)[i].node, "list", "");
        bool seen = false;
        for (const char *x : *out) seen |= strcmp(x, l) == 0;
        if (!seen) out->push_back(l);
    }
}

}  // namespace hb::time
