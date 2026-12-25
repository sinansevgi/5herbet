// Pure: no ESP-IDF beyond cJSON (tests/ compiles this file on the host).

#include "hb_schedule.h"

#include <algorithm>
#include <cstring>

#include "hb_habits.h"
#include "hb_zones.h"

namespace hb::time {

using namespace hb::json;

static const cJSON *item(const cJSON *obj, const char *key) { return cJSON_GetObjectItemCaseSensitive(obj, key); }

const char *Entry::id() const { return str(node, "id", ""); }
const char *Entry::title() const { return str(node, "title", ""); }
const char *Todo::id() const { return str(node, "id", ""); }
const char *Todo::title() const { return str(node, "title", ""); }
const char *Alarm::id() const { return str(node, "id", ""); }
const char *Alarm::title() const { return str(node, "label", ""); }

// ---- fields ----------------------------------------------------------------

static int64_t instantField(const cJSON *obj, const char *key)
{
    int64_t t = 0;
    return parseInstant(str(obj, key, nullptr), &t) ? t : 0;
}

static LocalDate dateField(const cJSON *obj, const char *key)
{
    LocalDate d;
    return parseDate(str(obj, key, nullptr), &d) ? d : LocalDate{};
}

static uint8_t daysMask(const cJSON *arr, bool *ok)
{
    uint8_t mask = 0;
    const cJSON *v;
    cJSON_ArrayForEach(v, arr)
    {
        const int wd = cJSON_IsString(v) ? parseWeekday(v->valuestring) : -1;
        if (wd < 0) {
            *ok = false;
            continue;
        }
        mask |= (uint8_t)(1u << wd);
    }
    return mask;
}

static bool parseRemind(const cJSON *obj, Remind *out)
{
    *out = Remind{};
    if (obj == nullptr || cJSON_IsNull(obj)) return true;
    if (!cJSON_IsObject(obj)) return false;
    const cJSON *b = item(obj, "before");
    if (cJSON_IsNumber(b)) {
        out->kind = Remind::Kind::Before;
        out->before = (int32_t)b->valuedouble;
        return out->before >= 0 && out->before <= 60 * 24 * 60;
    }
    const cJSON *db = item(obj, "daysBefore"), *at = item(obj, "at");
    if (db == nullptr && at == nullptr) return false;
    out->kind = Remind::Kind::DayAt;
    if (db != nullptr) {
        if (!cJSON_IsNumber(db) || db->valuedouble < 0 || db->valuedouble > 365) return false;
        out->daysBefore = (int16_t)db->valuedouble;
    }
    if (at != nullptr && !(cJSON_IsString(at) && parseWall(at->valuestring, &out->at))) return false;
    return true;
}

bool parseRepeat(const cJSON *obj, Repeat *out)
{
    *out = Repeat{};
    if (obj == nullptr || cJSON_IsNull(obj)) return true;
    if (!cJSON_IsObject(obj)) return false;
    bool ok = true;
    const char *f = str(obj, "freq", "");
    if (strcmp(f, "daily") == 0) out->freq = Repeat::Freq::Daily;
    else if (strcmp(f, "weekly") == 0) out->freq = Repeat::Freq::Weekly;
    else if (strcmp(f, "monthly") == 0) out->freq = Repeat::Freq::Monthly;
    else if (strcmp(f, "yearly") == 0) out->freq = Repeat::Freq::Yearly;
    else return false;
    const cJSON *v;
    cJSON_ArrayForEach(v, obj)
    {
        const char *k = v->string;
        if (strcmp(k, "freq") == 0 || strcmp(k, "anchor") == 0) {
            continue;
        } else if (strcmp(k, "interval") == 0) {
            ok &= cJSON_IsNumber(v) && v->valuedouble >= 1 && v->valuedouble <= 1000 &&
                  v->valuedouble == (double)(int)v->valuedouble;
            if (ok) out->interval = (int32_t)v->valuedouble;
        } else if (strcmp(k, "days") == 0 && out->freq == Repeat::Freq::Weekly && cJSON_IsArray(v)) {
            out->days = daysMask(v, &ok);
        } else if (strcmp(k, "nth") == 0 && out->freq == Repeat::Freq::Monthly && cJSON_IsNumber(v)) {
            const int n = (int)v->valuedouble;
            ok &= (n >= 1 && n <= 5) || n == -1;
            out->nth = (int8_t)n;
        } else if (strcmp(k, "weekday") == 0 && out->freq == Repeat::Freq::Monthly && cJSON_IsString(v)) {
            out->weekday = (int8_t)parseWeekday(v->valuestring);
            ok &= out->weekday >= 0;
        } else if (strcmp(k, "until") == 0) {
            ok &= cJSON_IsString(v) && parseDate(v->valuestring, &out->until);
        } else if (strcmp(k, "count") == 0) {
            ok &= cJSON_IsNumber(v) && v->valuedouble >= 1 && v->valuedouble <= 100000;
            if (ok) out->count = (int32_t)v->valuedouble;
        } else if (strcmp(k, "from") == 0 && cJSON_IsString(v)) {
            if (strcmp(v->valuestring, "completion") == 0) out->fromCompletion = true;
            else ok &= strcmp(v->valuestring, "due") == 0;
        } else {
            ok = false;  // a key (or a key's type) this firmware does not know
        }
    }
    if ((out->nth != 0) != (out->weekday >= 0)) ok = false;
    if (out->until.valid() && out->count > 0) ok = false;
    return ok;
}

// ---- records ---------------------------------------------------------------

void parseEntry(cJSON *node, Entry *e)
{
    *e = Entry{};
    e->node = node;
    e->lastFired = instantField(node, "lastFired");
    e->snoozeUntil = instantField(node, "snoozeUntil");
    bool ok = parseRemind(item(node, "remind"), &e->remind);
    const char *start = str(node, "start", nullptr);
    const char *date = str(node, "date", nullptr);
    if (start != nullptr && date == nullptr) {
        e->timed = true;
        ok &= parseDateTime(start, &e->date, &e->start);
        e->minutes = (int32_t)num(node, "minutes", 0);
        ok &= e->minutes >= 0 && e->minutes <= 366 * 24 * 60;
        e->zone = (int16_t)zoneIndex(str(node, "zone", ""));
    } else if (date != nullptr && start == nullptr) {
        ok &= parseDate(date, &e->date);
        e->days = (int32_t)num(node, "days", 1);
        ok &= e->days >= 1 && e->days <= 366;
    } else {
        ok = false;
    }
    const cJSON *rep = item(node, "repeat");
    if (!parseRepeat(rep, &e->repeat)) {
        e->custom = true;
        e->repeat = Repeat{};  // only the first occurrence
    }
    const cJSON *exc = array(node, "exceptions");
    const cJSON *x;
    cJSON_ArrayForEach(x, exc)
    {
        Exception ex;
        ex.node = x;
        if (!cJSON_IsObject(x) || !parseDate(str(x, "date", nullptr), &ex.original)) continue;
        ex.cancel = cJSON_IsTrue(item(x, "cancel"));
        if (const char *s = str(x, "start", nullptr); s != nullptr && e->timed)
            if (!parseDateTime(s, &ex.date, &ex.start)) ex.date = LocalDate{};
        if (const char *s = str(x, "moveTo", nullptr); s != nullptr && !e->timed)
            if (!parseDate(s, &ex.date)) ex.date = LocalDate{};
        e->exceptions.push_back(ex);
    }
    e->ok = ok;
}

void parseTodo(cJSON *node, Todo *t)
{
    *t = Todo{};
    t->node = node;
    t->lastFired = instantField(node, "lastFired");
    t->snoozeUntil = instantField(node, "snoozeUntil");
    bool ok = parseRemind(item(node, "remind"), &t->remind);
    t->due = dateField(node, "due");
    ok &= item(node, "due") == nullptr || cJSON_IsNull(item(node, "due")) || t->due.valid();
    WallMinutes tm = -1;
    if (t->due.valid() && parseWall(str(node, "time", nullptr), &tm)) {
        t->time = tm;
        t->timeKind = std::strcmp(str(node, "timeKind", "at"), "by") == 0 ? TodoTime::By : TodoTime::At;
    }
    t->priority = (int8_t)num(node, "priority", 2);
    if (t->priority < 1 || t->priority > 3) t->priority = 2;
    t->doneDate = dateField(node, "done");
    t->done = t->doneDate.valid() || cJSON_IsTrue(item(node, "done"));
    t->lastDone = dateField(node, "lastDone");
    const cJSON *rep = item(node, "repeat");
    Repeat r;
    if (!parseRepeat(rep, &r)) {
        t->custom = true;
    } else {
        t->repeat = r;
        // To-dos count from completion unless they say "from": "due".
        if (r.repeats() && str(rep, "from", nullptr) == nullptr) t->repeat.fromCompletion = true;
    }
    t->anchor = dateField(rep, "anchor");
    if (!t->anchor.valid()) t->anchor = t->due;
    t->ok = ok;
}

void parseAlarm(cJSON *node, Alarm *a)
{
    *a = Alarm{};
    a->node = node;
    a->lastFired = instantField(node, "lastFired");
    a->snoozeUntil = instantField(node, "snoozeUntil");
    bool ok = parseWall(str(node, "time", nullptr), &a->time);
    const cJSON *days = array(node, "days");
    if (days != nullptr && cJSON_GetArraySize(days) > 0) {
        a->days = daysMask(days, &ok);
    } else {
        a->date = dateField(node, "date");
        ok &= a->date.valid();
    }
    a->enabled = !cJSON_IsFalse(item(node, "enabled"));
    a->snooze = (int32_t)num(node, "snooze", 5);
    if (a->snooze < 1 || a->snooze > 60) a->snooze = 5;
    a->ok = ok;
}

static void parseItem(cJSON *node, Entry *out) { parseEntry(node, out); }
static void parseItem(cJSON *node, Todo *out) { parseTodo(node, out); }
static void parseItem(cJSON *node, Alarm *out) { parseAlarm(node, out); }
static void parseItem(cJSON *node, Habit *out) { parseHabit(node, out); }
static void parseItem(cJSON *node, Note *out) { parseNote(node, out); }

// ---- the book --------------------------------------------------------------

template <typename T>
void Book<T>::clear()
{
    items_.clear();
    root_.reset(cJSON_CreateObject());
    cJSON_AddNumberToObject(root_.get(), "schema", kScheduleSchema);
    array_ = cJSON_AddArrayToObject(root_.get(), key_);
    dirty = false;
    readOnly = false;
}

template <typename T>
Load Book<T>::load(const char *text, size_t len, IdFn newId)
{
    clear();
    Doc doc = parse(text, len);
    if (!doc || !cJSON_IsObject(doc.get())) return Load::Malformed;
    const int64_t schema = hb::json::schema(doc.get());
    if (schema > kScheduleSchema) {
        readOnly = true;
        return Load::NewerSchema;
    }
    if (schema < 1) return Load::Malformed;
    cJSON *arr = cJSON_GetObjectItemCaseSensitive(doc.get(), key_);
    if (arr != nullptr && !cJSON_IsArray(arr)) return Load::Malformed;
    if (arr == nullptr) arr = cJSON_AddArrayToObject(doc.get(), key_);
    root_ = std::move(doc);
    array_ = arr;
    cJSON *node;
    cJSON_ArrayForEach(node, array_)
    {
        if (!cJSON_IsObject(node)) continue;
        const char *id = str(node, "id", "");
        bool fresh = id[0] == '\0';
        for (const T &other : items_)
            if (strcmp(other.id(), id) == 0) fresh = true;
        if (fresh) {
            char buf[24];
            do newId(buf, sizeof buf);
            while (find(buf) != nullptr);
            setStr(node, "id", buf);
            dirty = true;
        }
        items_.emplace_back();
        parseItem(node, &items_.back());
    }
    return Load::Ok;
}

template <typename T>
Text Book<T>::save() const
{
    return print(root_.get());
}

template <typename T>
T *Book<T>::find(const char *id)
{
    for (T &x : items_)
        if (strcmp(x.id(), id) == 0) return &x;
    return nullptr;
}

template <typename T>
const T *Book<T>::find(const char *id) const
{
    for (const T &x : items_)
        if (strcmp(x.id(), id) == 0) return &x;
    return nullptr;
}

template <typename T>
T *Book<T>::add(cJSON *obj, IdFn newId)
{
    if (!cJSON_IsObject(obj)) {
        cJSON_Delete(obj);
        return nullptr;
    }
    const char *id = str(obj, "id", "");
    if (id[0] == '\0' || find(id) != nullptr) {
        char buf[24];
        do newId(buf, sizeof buf);
        while (find(buf) != nullptr);
        setStr(obj, "id", buf);
    }
    cJSON_AddItemToArray(array_, obj);
    items_.emplace_back();
    parseItem(obj, &items_.back());
    dirty = true;
    return &items_.back();
}

template <typename T>
bool Book<T>::remove(const char *id)
{
    for (size_t i = 0; i < items_.size(); ++i) {
        if (strcmp(items_[i].id(), id) != 0) continue;
        cJSON *node = items_[i].node;
        items_.erase(items_.begin() + (ptrdiff_t)i);
        cJSON_Delete(cJSON_DetachItemViaPointer(array_, node));
        dirty = true;
        return true;
    }
    return false;
}

template <typename T>
void Book<T>::changed(T &x)
{
    parseItem(x.node, &x);
    dirty = true;
}

template class Book<Entry>;
template class Book<Todo>;
template class Book<Alarm>;
template class Book<Habit>;
template class Book<Note>;

// ---- occurrences -----------------------------------------------------------

void zoneRules(int16_t zone, const Tz &home, Tz *out)
{
    const Zone *z = zoneAt(zone);
    if (z == nullptr || !parseTz(z->posix, out)) *out = home;
}

static int64_t wallToUtc(const LocalDate &d, WallMinutes m, const Tz &tz)
{
    return localToUtc(d.year, d.month, d.day, m / 60, m % 60, 0, tz);
}

static bool fill(const Entry &e, const Tz &zone, const Tz &home, const LocalDate &original, const Exception *ex,
                 Occurrence *o)
{
    o->original = original;
    o->date = original;
    o->title = e.title();
    o->remind = e.remind;
    WallMinutes start = e.start;
    int32_t minutes = e.minutes;
    if (ex != nullptr) {
        if (ex->cancel) return false;
        o->override = ex->node;
        if (ex->date.valid()) {
            o->date = ex->date;
            if (e.timed && ex->start >= 0) start = ex->start;
        }
        o->title = str(ex->node, "title", o->title);
        minutes = (int32_t)num(ex->node, "minutes", minutes);
        if (const cJSON *r = item(ex->node, "remind"); r != nullptr) {
            Remind rm;
            if (parseRemind(r, &rm)) o->remind = rm;
        }
    }
    if (e.timed) {
        o->startUtc = wallToUtc(o->date, start, zone);
        o->endUtc = o->startUtc + (int64_t)minutes * 60;
    } else {
        o->startUtc = wallToUtc(o->date, 0, home);
        o->endUtc = wallToUtc(addDays(o->date, e.days), 0, home);
    }
    return true;
}

void expand(const Entry &e, const LocalDate &from, const LocalDate &to, const Tz &home, Vec<Occurrence> *out)
{
    if (!e.ok || to < from) return;
    const size_t first = out->size();
    Tz zone;
    zoneRules(e.zone, home, &zone);
    auto exceptionFor = [&e](const LocalDate &d) -> const Exception * {
        for (const Exception &x : e.exceptions)
            if (x.original == d) return &x;
        return nullptr;
    };
    Occurrences it(e.repeat, e.date, from);
    LocalDate d;
    while (it.next(&d) && d <= to) {
        const Exception *ex = exceptionFor(d);
        if (ex != nullptr && ex->date.valid() && !ex->cancel) {
            if (ex->date < from || ex->date > to) continue;  // moved out of the window
        }
        Occurrence o;
        if (fill(e, zone, home, d, ex, &o)) out->push_back(o);
    }
    // Occurrences moved into the window from outside it.
    for (const Exception &x : e.exceptions) {
        if (x.cancel || !x.date.valid() || x.date < from || x.date > to) continue;
        if (x.original >= from && x.original <= to) continue;  // already seen
        if (nextOccurrence(e.repeat, e.date, addDays(x.original, -1)) != x.original) continue;  // not a real occurrence
        Occurrence o;
        if (fill(e, zone, home, x.original, &x, &o)) out->push_back(o);
    }
    std::stable_sort(out->begin() + (ptrdiff_t)first, out->end(),
                     [](const Occurrence &a, const Occurrence &b) { return a.startUtc < b.startUtc; });
}

// ---- mutations -------------------------------------------------------------

void setLastFired(cJSON *node, int64_t utc)
{
    char buf[24];
    formatInstant(buf, sizeof buf, utc);
    setStr(node, "lastFired", buf);
}

void setSnooze(cJSON *node, int64_t utc)
{
    if (utc == 0) {
        remove(node, "snoozeUntil");
        return;
    }
    char buf[24];
    formatInstant(buf, sizeof buf, utc);
    setStr(node, "snoozeUntil", buf);
}

void markDone(Todos &book, Todo &t, const LocalDate &today)
{
    char buf[16];
    formatDateIso(buf, sizeof buf, today);
    const LocalDate next =
        t.repeat.repeats() && t.due.valid() ? nextDueAfterCompletion(t.repeat, t.anchor, t.due, today) : LocalDate{};
    if (next.valid()) {
        setStr(t.node, "lastDone", buf);
        if (!t.repeat.fromCompletion) {
            // Keep the anchor so later due dates are counted from it.
            cJSON *rep = cJSON_GetObjectItemCaseSensitive(t.node, "repeat");
            if (rep != nullptr && item(rep, "anchor") == nullptr) {
                char a[16];
                formatDateIso(a, sizeof a, t.anchor);
                setStr(rep, "anchor", a);
            }
        }
        char nb[16];
        formatDateIso(nb, sizeof nb, next);
        setStr(t.node, "due", nb);
        setSnooze(t.node, 0);
    } else {
        setStr(t.node, "done", buf);
        setSnooze(t.node, 0);
    }
    book.changed(t);
}

}  // namespace hb::time
