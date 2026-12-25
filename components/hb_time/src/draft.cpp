// Pure: no ESP-IDF beyond cJSON (tests/ compiles this file on the host).

#include "hb_draft.h"

#include <cstdio>
#include <cstring>

#include "hb_remind.h"
#include "hb_zones.h"

namespace hb::time {

using namespace hb::json;

static cJSON *child(cJSON *obj, const char *key) { return cJSON_GetObjectItemCaseSensitive(obj, key); }

static void setOrRemove(cJSON *obj, const char *key, const char *text)
{
    if (text != nullptr && text[0] != '\0') setStr(obj, key, text);
    else remove(obj, key);
}

static void setObject(cJSON *obj, const char *key, cJSON *value)
{
    if (value == nullptr) return;
    if (child(obj, key) != nullptr) cJSON_ReplaceItemInObjectCaseSensitive(obj, key, value);
    else cJSON_AddItemToObject(obj, key, value);
}

static void setDate(cJSON *obj, const char *key, const LocalDate &d)
{
    char buf[16];
    formatDateIso(buf, sizeof buf, d);
    setStr(obj, key, buf);
}

void setDaysArray(cJSON *obj, const char *key, uint8_t mask)
{
    cJSON *arr = cJSON_CreateArray();
    if (arr == nullptr) return;
    for (int i = 1; i <= 7; ++i)  // Monday first, as people write them
        if (mask & (1u << (i % 7))) cJSON_AddItemToArray(arr, cJSON_CreateString(weekdayName(i % 7)));
    setObject(obj, key, arr);
}

// ---- repeat presets ---------------------------------------------------------------

const char *repeatPresetName(RepeatPreset p)
{
    static const char *const kNames[kRepeatPresets] = {"None",    "Daily",           "Weekdays",
                                                       "Weekly",  "Every 2 weeks",   "Monthly (same day)",
                                                       "Monthly (same weekday)", "Yearly", "Custom"};
    return kNames[(int)p];
}

// The nth weekday of `d` in its month: 1–4, or -1 when it is the last (so a
// "5th Friday" start keeps meaning the last Friday in shorter months).
static int8_t nthOf(const LocalDate &d)
{
    if (d.day + 7 > daysInMonth(d.year, d.month)) return -1;
    return (int8_t)((d.day - 1) / 7 + 1);
}

static uint8_t weeklyMask(const Repeat &r, const LocalDate &start)
{
    return r.days != 0 ? r.days : (uint8_t)(1u << weekday(start));
}

// Same occurrences from the same start (the file's spelling aside).
static bool sameRule(const Repeat &a, const Repeat &b, const LocalDate &start)
{
    if (a.freq != b.freq || a.interval != b.interval || a.until != b.until || a.count != b.count ||
        a.fromCompletion != b.fromCompletion)
        return false;
    if (a.freq == Repeat::Freq::Weekly && weeklyMask(a, start) != weeklyMask(b, start)) return false;
    if (a.freq == Repeat::Freq::Monthly && (a.nth != b.nth || (a.nth != 0 && a.weekday != b.weekday))) return false;
    return true;
}

RepeatPreset repeatPresetOf(const Repeat &r, bool custom, const LocalDate &start)
{
    if (custom) return RepeatPreset::Custom;
    if (!r.repeats()) return RepeatPreset::None;
    for (int i = 1; i < (int)RepeatPreset::Custom; ++i) {
        const auto p = (RepeatPreset)i;
        Repeat built = repeatFromPreset(p, start, r.until);
        built.fromCompletion = r.fromCompletion;
        if (sameRule(built, r, start)) return p;
    }
    return RepeatPreset::Custom;
}

Repeat repeatFromPreset(RepeatPreset p, const LocalDate &start, const LocalDate &until)
{
    Repeat r;
    r.until = until;
    switch (p) {
    case RepeatPreset::None:
    case RepeatPreset::Custom: return Repeat{};
    case RepeatPreset::Daily: r.freq = Repeat::Freq::Daily; break;
    case RepeatPreset::Weekdays:
        r.freq = Repeat::Freq::Weekly;
        r.days = 0x3E;
        break;
    case RepeatPreset::Weekly: r.freq = Repeat::Freq::Weekly; break;
    case RepeatPreset::Fortnightly:
        r.freq = Repeat::Freq::Weekly;
        r.interval = 2;
        break;
    case RepeatPreset::MonthlyDay: r.freq = Repeat::Freq::Monthly; break;
    case RepeatPreset::MonthlyNth:
        r.freq = Repeat::Freq::Monthly;
        r.nth = nthOf(start);
        r.weekday = (int8_t)weekday(start);
        break;
    case RepeatPreset::Yearly: r.freq = Repeat::Freq::Yearly; break;
    }
    return r;
}

static cJSON *repeatJson(const Repeat &r, bool todo)
{
    cJSON *o = cJSON_CreateObject();
    if (o == nullptr) return nullptr;
    static const char *const kFreq[] = {"", "daily", "weekly", "monthly", "yearly"};
    setStr(o, "freq", kFreq[(int)r.freq]);
    if (r.interval != 1) setNum(o, "interval", r.interval);
    if (r.freq == Repeat::Freq::Weekly && r.days != 0) setDaysArray(o, "days", r.days);
    if (r.nth != 0) {
        setNum(o, "nth", r.nth);
        setStr(o, "weekday", weekdayName(r.weekday));
    }
    if (r.until.valid()) setDate(o, "until", r.until);
    if (r.count > 0) setNum(o, "count", r.count);
    if (todo && !r.fromCompletion) setStr(o, "from", "due");
    return o;
}

// Rewrites "repeat" only when the rule really changed, so a rule written by
// hand ("days": ["fr"] where the start is a Friday) keeps its spelling.
static void writeRepeat(cJSON *node, RepeatPreset p, const Repeat &old, bool oldCustom, const LocalDate &oldStart,
                        const LocalDate &start, const LocalDate &until, bool todo, bool fromCompletion)
{
    if (p == RepeatPreset::Custom) return;  // LESSONS H46: never touched
    if (p == RepeatPreset::None) {
        remove(node, "repeat");
        if (!todo) remove(node, "exceptions");
        return;
    }
    Repeat r = repeatFromPreset(p, start, until);
    r.fromCompletion = todo && fromCompletion;
    if (!oldCustom && old.repeats() && start == oldStart && sameRule(r, old, start)) return;
    setObject(node, "repeat", repeatJson(r, todo));
}

// ---- remind presets ----------------------------------------------------------------

const char *remindPresetName(RemindPreset p)
{
    static const char *const kNames[kRemindPresets] = {"None",   "At start", "5 min before",  "10 min before",
                                                       "15 min before", "30 min before", "1 hour before",
                                                       "2 hours before", "The day before", "On the day", "Custom"};
    return kNames[(int)p];
}

static const RemindPreset kTimedPresets[] = {
    RemindPreset::None,  RemindPreset::AtStart, RemindPreset::Min5,  RemindPreset::Min10,     RemindPreset::Min15,
    RemindPreset::Min30, RemindPreset::Hour1,   RemindPreset::Hour2, RemindPreset::DayBefore,
};
static const RemindPreset kDayPresets[] = {RemindPreset::None, RemindPreset::SameDay, RemindPreset::DayBefore};

int remindPresetsFor(bool timed, const RemindPreset **out)
{
    *out = timed ? kTimedPresets : kDayPresets;
    return timed ? (int)(sizeof kTimedPresets / sizeof kTimedPresets[0]) : (int)(sizeof kDayPresets / sizeof kDayPresets[0]);
}

Remind remindFromPreset(RemindPreset p, bool timed)
{
    Remind r;
    static const int kBefore[] = {0, 0, 5, 10, 15, 30, 60, 120};  // by RemindPreset
    switch (p) {
    case RemindPreset::None:
    case RemindPreset::Custom: break;
    case RemindPreset::DayBefore:
        r.kind = Remind::Kind::DayAt;
        r.daysBefore = 1;
        r.at = timed ? 9 * 60 : 18 * 60;
        break;
    case RemindPreset::SameDay:
        r.kind = Remind::Kind::DayAt;
        r.daysBefore = 0;
        r.at = 9 * 60;
        break;
    default:
        r.kind = Remind::Kind::Before;
        r.before = kBefore[(int)p];
        break;
    }
    return r;
}

static bool sameRemind(const Remind &a, const Remind &b)
{
    if (a.kind != b.kind) return false;
    if (a.kind == Remind::Kind::Before) return a.before == b.before;
    if (a.kind == Remind::Kind::DayAt) return a.daysBefore == b.daysBefore && a.at == b.at;
    return true;
}

RemindPreset remindPresetOf(const Remind &r, bool timed)
{
    if (r.kind == Remind::Kind::None) return RemindPreset::None;
    const RemindPreset *list;
    const int n = remindPresetsFor(timed, &list);
    for (int i = 1; i < n; ++i)
        if (sameRemind(remindFromPreset(list[i], timed), r)) return list[i];
    return RemindPreset::Custom;
}

static cJSON *remindJson(const Remind &r)
{
    cJSON *o = cJSON_CreateObject();
    if (o == nullptr) return nullptr;
    if (r.kind == Remind::Kind::Before) {
        setNum(o, "before", r.before);
    } else {
        setNum(o, "daysBefore", r.daysBefore);
        char at[8];
        formatWall(at, sizeof at, r.at);
        setStr(o, "at", at);
    }
    return o;
}

static void writeRemind(cJSON *node, RemindPreset p, bool timed, const Remind &old)
{
    if (p == RemindPreset::Custom) return;
    const Remind r = remindFromPreset(p, timed);
    if (r.kind == Remind::Kind::None) {
        remove(node, "remind");
        return;
    }
    if (sameRemind(r, old) && child(node, "remind") != nullptr) return;
    setObject(node, "remind", remindJson(r));
}

// ---- entries -------------------------------------------------------------------------

void draftFromEntry(const Entry &e, int16_t homeZone, EntryDraft *d)
{
    *d = EntryDraft{};
    copyUtf8(d->title, sizeof d->title, e.title());
    d->timed = e.timed;
    d->date = e.date;
    if (e.timed) {
        d->start = e.start;
        d->minutes = e.minutes;
    }
    d->days = e.days;
    d->zone = e.zone >= 0 ? e.zone : homeZone;
    d->repeat = repeatPresetOf(e.repeat, e.custom, e.date);
    d->until = e.repeat.until;
    d->remind = remindPresetOf(e.remind, e.timed);
    copyUtf8(d->location, sizeof d->location, str(e.node, "location", ""));
    copyUtf8(d->note, sizeof d->note, str(e.node, "note", ""));
}

void draftNewEntry(const LocalDate &date, WallMinutes now, bool today, int16_t homeZone, EntryDraft *d)
{
    *d = EntryDraft{};
    d->date = date;
    d->zone = homeZone;
    d->start = today && now >= 0 && now < 23 * 60 ? (WallMinutes)((now / 60 + 1) * 60) : (WallMinutes)540;
    d->remind = RemindPreset::Min15;
}

static void writeEntryFields(cJSON *node, const EntryDraft &d, const Entry *old)
{
    setStr(node, "title", d.title);
    const Entry blank;
    const Entry &o = old != nullptr ? *old : blank;
    if (d.timed) {
        char start[24];
        formatDateTime(start, sizeof start, d.date, d.start);
        setStr(node, "start", start);
        if (const Zone *z = zoneAt(d.zone)) setStr(node, "zone", z->iana);
        setNum(node, "minutes", d.minutes);
        remove(node, "date");
        remove(node, "days");
    } else {
        setDate(node, "date", d.date);
        if (d.days > 1) setNum(node, "days", d.days);
        else remove(node, "days");
        remove(node, "start");
        remove(node, "zone");
        remove(node, "minutes");
    }
    const bool sameShape = old != nullptr && old->ok && old->timed == d.timed;
    writeRepeat(node, d.repeat, o.repeat, o.custom, o.date, d.date, d.until, false, false);
    // A Custom reminder is kept only while the shape is unchanged: a "before"
    // means nothing to an all-day entry.
    writeRemind(node, d.remind == RemindPreset::Custom && !sameShape ? RemindPreset::None : d.remind, d.timed,
                sameShape ? o.remind : Remind{});
    setOrRemove(node, "location", d.location);
    setOrRemove(node, "note", d.note);
}

cJSON *entryFromDraft(const EntryDraft &d)
{
    cJSON *node = cJSON_CreateObject();
    if (node != nullptr) writeEntryFields(node, d, nullptr);
    return node;
}

void applyEntry(cJSON *node, const EntryDraft &d)
{
    Entry old;
    parseEntry(node, &old);
    writeEntryFields(node, d, &old);
    Entry now;
    parseEntry(node, &now);
    const bool sameTiming = now.timed == old.timed && now.date == old.date && now.start == old.start &&
                            now.zone == old.zone && sameRemind(now.remind, old.remind) &&
                            sameRule(now.repeat, old.repeat, now.date);
    if (!sameTiming) setSnooze(node, 0);
}

static cJSON *exceptionsArray(cJSON *node)
{
    cJSON *arr = child(node, "exceptions");
    if (arr != nullptr && cJSON_IsArray(arr)) return arr;
    if (arr != nullptr) cJSON_DeleteItemFromObjectCaseSensitive(node, "exceptions");
    return cJSON_AddArrayToObject(node, "exceptions");
}

static void dropException(cJSON *arr, const LocalDate &original)
{
    cJSON *x = arr != nullptr ? arr->child : nullptr;
    while (x != nullptr) {
        cJSON *next = x->next;
        LocalDate d;
        if (cJSON_IsObject(x) && parseDate(str(x, "date", ""), &d) && d == original)
            cJSON_Delete(cJSON_DetachItemViaPointer(arr, x));
        x = next;
    }
}

void applyOccurrence(cJSON *node, const Entry &e, const LocalDate &original, const EntryDraft &d)
{
    cJSON *arr = exceptionsArray(node);
    if (arr == nullptr) return;
    dropException(arr, original);
    cJSON *x = cJSON_CreateObject();
    if (x == nullptr) return;
    setDate(x, "date", original);
    int fields = 0;
    if (e.timed) {
        if (d.date != original || d.start != e.start) {
            char start[24];
            formatDateTime(start, sizeof start, d.date, d.start);
            setStr(x, "start", start);
            ++fields;
        }
        if (d.minutes != e.minutes) {
            setNum(x, "minutes", d.minutes);
            ++fields;
        }
    } else if (d.date != original) {
        setDate(x, "moveTo", d.date);
        ++fields;
    }
    if (strcmp(d.title, e.title()) != 0) {
        setStr(x, "title", d.title);
        ++fields;
    }
    if (d.remind != RemindPreset::Custom) {
        const Remind r = remindFromPreset(d.remind, e.timed);
        if (!sameRemind(r, e.remind)) {
            cJSON *rj = r.kind == Remind::Kind::None ? cJSON_CreateNull() : remindJson(r);
            if (rj != nullptr) cJSON_AddItemToObject(x, "remind", rj);
            ++fields;
        }
    }
    if (fields == 0) {
        cJSON_Delete(x);  // the occurrence is the rule's again
    } else {
        cJSON_AddItemToArray(arr, x);
    }
    if (cJSON_GetArraySize(arr) == 0) cJSON_DeleteItemFromObjectCaseSensitive(node, "exceptions");
}

void cancelOccurrence(cJSON *node, const LocalDate &original)
{
    cJSON *arr = exceptionsArray(node);
    if (arr == nullptr) return;
    dropException(arr, original);
    cJSON *x = cJSON_CreateObject();
    if (x == nullptr) return;
    setDate(x, "date", original);
    setBool(x, "cancel", true);
    cJSON_AddItemToArray(arr, x);
}

void draftFromOccurrence(const Entry &e, const Occurrence &o, int16_t homeZone, const Tz &home, EntryDraft *d)
{
    draftFromEntry(e, homeZone, d);
    (void)home;
    d->date = o.date;
    copyUtf8(d->title, sizeof d->title, o.title != nullptr ? o.title : e.title());
    d->remind = remindPresetOf(o.remind, e.timed);
    for (const Exception &x : e.exceptions) {
        if (x.original != o.original || x.cancel) continue;
        if (e.timed && x.date.valid() && x.start >= 0) d->start = x.start;
        d->minutes = (int32_t)num(x.node, "minutes", d->minutes);
    }
}

// ---- to-dos ----------------------------------------------------------------------------

void draftFromTodo(const Todo &t, TodoDraft *d)
{
    *d = TodoDraft{};
    copyUtf8(d->title, sizeof d->title, t.title());
    copyUtf8(d->list, sizeof d->list, str(t.node, "list", ""));
    d->due = t.due;
    d->priority = t.priority;
    d->repeat = repeatPresetOf(t.repeat, t.custom, t.anchor.valid() ? t.anchor : t.due);
    if (d->repeat == RepeatPreset::Weekdays || d->repeat == RepeatPreset::Fortnightly ||
        d->repeat == RepeatPreset::MonthlyNth)
        d->repeat = RepeatPreset::Custom;  // not offered for to-dos: kept as written
    d->fromCompletion = t.custom || !t.repeat.repeats() || t.repeat.fromCompletion;
    d->timeKind = t.timeKind;
    if (t.time >= 0) d->time = t.time;
    d->remind = remindPresetOf(t.remind, t.timeKind != TodoTime::None);
    copyUtf8(d->note, sizeof d->note, str(t.node, "note", ""));
}

static void writeTodoFields(cJSON *node, const TodoDraft &d, const Todo *old)
{
    const Todo blank;
    const Todo &o = old != nullptr ? *old : blank;
    setStr(node, "title", d.title);
    setOrRemove(node, "list", d.list);
    if (d.due.valid()) setDate(node, "due", d.due);
    else remove(node, "due");
    if (d.priority != 2 || child(node, "priority") != nullptr) setNum(node, "priority", d.priority);
    const LocalDate oldStart = o.anchor.valid() ? o.anchor : o.due;
    // A repeating to-do needs a due date to count from.
    const RepeatPreset rp = d.due.valid() ? d.repeat : (d.repeat == RepeatPreset::Custom ? d.repeat : RepeatPreset::None);
    if (rp != RepeatPreset::Custom && rp != RepeatPreset::None && old != nullptr && o.repeat.repeats() &&
        d.due == o.due && repeatPresetOf(o.repeat, o.custom, oldStart) == rp && o.repeat.fromCompletion == d.fromCompletion) {
        // Unchanged: keep the rule and its anchor as written.
    } else {
        writeRepeat(node, rp, o.repeat, o.custom, oldStart, d.due, LocalDate{}, true, d.fromCompletion);
    }
    const bool timed = d.due.valid() && d.timeKind != TodoTime::None;
    if (timed) {
        char hm[8];
        formatWall(hm, sizeof hm, d.time);
        setStr(node, "time", hm);
        setStr(node, "timeKind", d.timeKind == TodoTime::By ? "by" : "at");
    } else {
        remove(node, "time");
        remove(node, "timeKind");
    }
    // A Custom reminder survives only while the item stays timed / untimed.
    const bool wasTimed = old != nullptr && o.timeKind != TodoTime::None;
    RemindPreset remindP = d.due.valid() ? d.remind : RemindPreset::None;
    if (remindP == RemindPreset::Custom && old != nullptr && wasTimed != timed) remindP = RemindPreset::None;
    writeRemind(node, remindP, timed, o.remind);
    setOrRemove(node, "note", d.note);
}

cJSON *todoFromDraft(const TodoDraft &d)
{
    cJSON *node = cJSON_CreateObject();
    if (node != nullptr) writeTodoFields(node, d, nullptr);
    return node;
}

void applyTodo(cJSON *node, const TodoDraft &d)
{
    Todo old;
    parseTodo(node, &old);
    writeTodoFields(node, d, &old);
    if (old.due != d.due || old.time != d.time || old.timeKind != d.timeKind) setSnooze(node, 0);
}

void undoDone(cJSON *node) { remove(node, "done"); }

// ---- alarms ------------------------------------------------------------------------------

static const char *const kToneNames[kTones] = {"chime", "bell", "beeps", "rising"};

const char *toneName(Tone t) { return kToneNames[(int)t]; }

Tone toneOf(const cJSON *node)
{
    const char *s = str(node, "tone", "chime");
    for (int i = 0; i < kTones; ++i)
        if (strcmp(s, kToneNames[i]) == 0) return (Tone)i;
    return Tone::Chime;
}

void draftFromAlarm(const Alarm &a, AlarmDraft *d)
{
    *d = AlarmDraft{};
    copyUtf8(d->label, sizeof d->label, a.title());
    d->time = a.time >= 0 ? a.time : 420;
    d->days = a.days;
    d->date = a.date;
    d->tone = toneOf(a.node);
    d->snooze = a.snooze;
    d->enabled = a.enabled;
}

static void writeAlarmFields(cJSON *node, const AlarmDraft &d)
{
    setStr(node, "label", d.label[0] ? d.label : "Alarm");
    char hm[8];
    formatWall(hm, sizeof hm, d.time);
    setStr(node, "time", hm);
    if (d.days != 0) {
        setDaysArray(node, "days", d.days);
        remove(node, "date");
    } else {
        remove(node, "days");
        setDate(node, "date", d.date);
    }
    // An unknown tone in the file stays unless the user picked another.
    if (toneOf(node) != d.tone) setStr(node, "tone", toneName(d.tone));
    setNum(node, "snooze", d.snooze);
    setBool(node, "enabled", d.enabled);
}

cJSON *alarmFromDraft(const AlarmDraft &d)
{
    cJSON *node = cJSON_CreateObject();
    if (node != nullptr) writeAlarmFields(node, d);
    return node;
}

void applyAlarm(cJSON *node, const AlarmDraft &d)
{
    writeAlarmFields(node, d);
    setSnooze(node, 0);
}

LocalDate nextOnceDate(WallMinutes time, const LocalDate &today, WallMinutes nowMinutes)
{
    return time > nowMinutes ? today : addDays(today, 1);
}

// ---- habits and notes --------------------------------------------------------------------

void draftFromHabit(const Habit &h, HabitDraft *d)
{
    *d = HabitDraft{};
    copyUtf8(d->name, sizeof d->name, h.title());
    d->days = h.days;
}

cJSON *habitFromDraft(const HabitDraft &d, const LocalDate &today)
{
    cJSON *node = cJSON_CreateObject();
    if (node == nullptr) return nullptr;
    applyHabit(node, d);
    cJSON_AddArrayToObject(node, "done");
    setDate(node, "created", today);
    return node;
}

void applyHabit(cJSON *node, const HabitDraft &d)
{
    setStr(node, "name", d.name);
    setDaysArray(node, "days", d.days != 0 ? d.days : 0x7F);
}

void draftFromNote(const Note &n, NoteDraft *d)
{
    *d = NoteDraft{};
    copyUtf8(d->text, sizeof d->text, n.title());
    d->pinned = n.pinned;
}

cJSON *noteFromDraft(const NoteDraft &d, int64_t nowUtc)
{
    cJSON *node = cJSON_CreateObject();
    if (node == nullptr) return nullptr;
    applyNote(node, d);
    char buf[24];
    formatInstant(buf, sizeof buf, nowUtc);
    setStr(node, "created", buf);
    return node;
}

void applyNote(cJSON *node, const NoteDraft &d)
{
    setStr(node, "text", d.text);
    setBool(node, "pinned", d.pinned);
}

bool sameDraft(const EntryDraft &a, const EntryDraft &b)
{
    return strcmp(a.title, b.title) == 0 && a.timed == b.timed && a.date == b.date && a.start == b.start &&
           a.minutes == b.minutes && a.days == b.days && a.zone == b.zone && a.repeat == b.repeat &&
           a.until == b.until && a.remind == b.remind && strcmp(a.location, b.location) == 0 &&
           strcmp(a.note, b.note) == 0;
}

bool sameDraft(const TodoDraft &a, const TodoDraft &b)
{
    return strcmp(a.title, b.title) == 0 && strcmp(a.list, b.list) == 0 && a.due == b.due &&
           a.priority == b.priority && a.repeat == b.repeat && a.fromCompletion == b.fromCompletion &&
           a.remind == b.remind && a.timeKind == b.timeKind && a.time == b.time && strcmp(a.note, b.note) == 0;
}

}  // namespace hb::time
