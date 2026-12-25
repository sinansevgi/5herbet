// Pure: no ESP-IDF beyond cJSON (tests/ compiles this file on the host).

#include "hb_web_api.h"

#include <cmath>
#include <cstring>

namespace hb::webapi {

using namespace hb::time;

// ---- reading fields ----------------------------------------------------------------

static const cJSON *field(const cJSON *j, const char *key) { return cJSON_GetObjectItemCaseSensitive(j, key); }

bool cleanText(const char *s, size_t size, bool lines)
{
    const auto *p = reinterpret_cast<const unsigned char *>(s);
    size_t n = 0;
    while (p[n] != 0) {
        const unsigned char c = p[n];
        int more = 0;
        uint32_t cp = c;
        if (c < 0x80) {
            if ((c < 0x20 && !(lines && (c == '\n' || c == '\t'))) || c == 0x7F) return false;
        } else if (c >= 0xC2 && c <= 0xDF) more = 1, cp = c & 0x1F;
        else if (c >= 0xE0 && c <= 0xEF) more = 2, cp = c & 0x0F;
        else if (c >= 0xF0 && c <= 0xF4) more = 3, cp = c & 0x07;
        else return false;
        for (int i = 1; i <= more; ++i) {
            if ((p[n + i] & 0xC0) != 0x80) return false;  // the terminator too
            cp = cp << 6 | (p[n + i] & 0x3F);
        }
        if ((more == 2 && cp < 0x800) || (more == 3 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        n += (size_t)more + 1;
        if (n >= size) return false;
    }
    return true;
}

// Absent leaves `out` as it is.
static bool text(const cJSON *j, const char *key, char *out, size_t size, bool lines)
{
    const cJSON *f = field(j, key);
    if (f == nullptr) return true;
    if (!cJSON_IsString(f) || !cleanText(f->valuestring, size, lines)) return false;
    strcpy(out, f->valuestring);
    return true;
}

static bool whole(const cJSON *j, const char *key, int32_t min, int32_t max, int32_t *out)
{
    const cJSON *f = field(j, key);
    if (f == nullptr) return true;
    if (!cJSON_IsNumber(f) || !(f->valuedouble >= min && f->valuedouble <= max) || f->valuedouble != std::floor(f->valuedouble))
        return false;
    *out = (int32_t)f->valuedouble;
    return true;
}

static bool flag(const cJSON *j, const char *key, bool *out)
{
    const cJSON *f = field(j, key);
    if (f == nullptr) return true;
    if (!cJSON_IsBool(f)) return false;
    *out = cJSON_IsTrue(f);
    return true;
}

static bool sensible(const LocalDate &d) { return d.valid() && d.year >= 1970 && d.year <= 2199; }

// "" is no date, where that is allowed.
static bool date(const cJSON *j, const char *key, bool mayBeEmpty, LocalDate *out)
{
    const cJSON *f = field(j, key);
    if (f == nullptr) return true;
    if (!cJSON_IsString(f)) return false;
    if (f->valuestring[0] == '\0') {
        *out = LocalDate{};
        return mayBeEmpty;
    }
    LocalDate d;
    if (!parseDate(f->valuestring, &d) || !sensible(d)) return false;
    *out = d;
    return true;
}

static bool wall(const cJSON *j, const char *key, WallMinutes *out)
{
    const cJSON *f = field(j, key);
    if (f == nullptr) return true;
    WallMinutes m;
    if (!cJSON_IsString(f) || !parseWall(f->valuestring, &m) || m < 0 || m >= 1440) return false;
    *out = m;
    return true;
}

static constexpr RepeatPreset kTodoRepeats[] = {RepeatPreset::None, RepeatPreset::Daily, RepeatPreset::Weekly,
                                                RepeatPreset::MonthlyDay, RepeatPreset::Yearly};

// Custom only where the record's is Custom already (R9).
static bool repeat(const cJSON *j, bool todo, RepeatPreset *out)
{
    const bool wasCustom = *out == RepeatPreset::Custom;
    int32_t v = (int32_t)*out;
    if (!whole(j, "repeat", 0, kRepeatPresets - 1, &v)) return false;
    const auto p = (RepeatPreset)v;
    if (p == RepeatPreset::Custom) return wasCustom;
    if (todo) {
        bool offered = false;
        for (RepeatPreset o : kTodoRepeats) offered = offered || o == p;
        if (!offered) return false;
    }
    *out = p;
    return true;
}

static bool remind(const cJSON *j, bool timed, RemindPreset *out)
{
    const bool wasCustom = *out == RemindPreset::Custom;
    int32_t v = (int32_t)*out;
    if (!whole(j, "remind", 0, kRemindPresets - 1, &v)) return false;
    const auto p = (RemindPreset)v;
    if (p == RemindPreset::Custom) return wasCustom;
    const RemindPreset *offered = nullptr;
    const int n = remindPresetsFor(timed, &offered);
    for (int i = 0; i < n; ++i)
        if (offered[i] == p) {
            *out = p;
            return true;
        }
    return false;
}

static bool blank(const char *s)
{
    for (; *s; ++s)
        if (*s != ' ') return false;
    return true;
}

const char *entryFromJson(const cJSON *j, EntryDraft *d)
{
    if (!cJSON_IsObject(j)) return "Not an entry";
    if (!text(j, "title", d->title, sizeof d->title, false)) return "The title is too long";
    if (blank(d->title)) return "Give it a title";
    if (!flag(j, "timed", &d->timed)) return "Not an entry";
    if (!date(j, "date", false, &d->date) || !sensible(d->date)) return "That is not a date";
    if (!wall(j, "start", &d->start)) return "That is not a time";
    if (!whole(j, "minutes", 0, 7 * 1440, &d->minutes)) return "It can last up to 7 days";
    if (!whole(j, "days", 1, 60, &d->days)) return "It can last 1 to 60 days";
    if (!repeat(j, false, &d->repeat)) return "That repeat is not known";
    if (!date(j, "until", true, &d->until)) return "That is not a last day";
    if (d->repeat == RepeatPreset::None) d->until = LocalDate{};
    if (d->repeat != RepeatPreset::Custom && d->until.valid() && d->until < d->date) return "The last day is before the first";
    if (!remind(j, d->timed, &d->remind)) return "That reminder does not fit this entry";
    if (!text(j, "location", d->location, sizeof d->location, false)) return "The place is too long";
    if (!text(j, "note", d->note, sizeof d->note, true)) return "The note is too long (511 letters)";
    return nullptr;
}

const char *todoFromJson(const cJSON *j, TodoDraft *d)
{
    if (!cJSON_IsObject(j)) return "Not a to-do";
    if (!text(j, "title", d->title, sizeof d->title, false)) return "The title is too long";
    if (blank(d->title)) return "Give it a title";
    if (!text(j, "list", d->list, sizeof d->list, false)) return "The list's name is too long";
    if (!date(j, "due", true, &d->due)) return "That is not a date";
    int32_t v = d->priority;
    if (!whole(j, "priority", 1, 3, &v)) return "The priority is 1, 2 or 3";
    d->priority = (int8_t)v;
    if (!repeat(j, true, &d->repeat)) return "That repeat is not known";
    if (!flag(j, "fromCompletion", &d->fromCompletion)) return "Not a to-do";
    v = (int32_t)d->timeKind;
    if (!whole(j, "timeKind", 0, 2, &v)) return "Not a to-do";
    d->timeKind = (TodoTime)v;
    if (!wall(j, "time", &d->time)) return "That is not a time";
    if (!d->due.valid()) {  // nothing to count from
        if (d->repeat != RepeatPreset::Custom && d->repeat != RepeatPreset::None) return "To repeat, it needs a date";
        d->timeKind = TodoTime::None;
        if (d->remind != RemindPreset::Custom) d->remind = RemindPreset::None;
    } else if (!remind(j, d->timeKind != TodoTime::None, &d->remind)) {
        return "That reminder does not fit this to-do";
    }
    if (!text(j, "note", d->note, sizeof d->note, true)) return "The note is too long (511 letters)";
    return nullptr;
}

const char *habitFromJson(const cJSON *j, HabitDraft *d)
{
    if (!cJSON_IsObject(j)) return "Not a habit";
    if (!text(j, "name", d->name, sizeof d->name, false)) return "The name is too long";
    if (blank(d->name)) return "Give it a name";
    int32_t v = d->days;
    if (!whole(j, "days", 1, 0x7F, &v)) return "Choose at least one day";
    d->days = (uint8_t)v;
    return nullptr;
}

const char *noteFromJson(const cJSON *j, NoteDraft *d)
{
    if (!cJSON_IsObject(j)) return "Not a note";
    if (!text(j, "text", d->text, sizeof d->text, true)) return "The note is too long (255 letters)";
    if (blank(d->text)) return "The note is empty";
    if (!flag(j, "pinned", &d->pinned)) return "Not a note";
    return nullptr;
}

// ---- writing -------------------------------------------------------------------------

static void putDate(cJSON *j, const char *key, const LocalDate &d)
{
    char s[16] = "";
    if (d.valid()) formatDateIso(s, sizeof s, d);
    cJSON_AddStringToObject(j, key, s);
}

static void putWall(cJSON *j, const char *key, WallMinutes m)
{
    char s[8] = "";
    if (m >= 0) formatWall(s, sizeof s, m);
    cJSON_AddStringToObject(j, key, s);
}

cJSON *toJson(const EntryDraft &d)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "title", d.title);
    cJSON_AddBoolToObject(j, "timed", d.timed);
    putDate(j, "date", d.date);
    putWall(j, "start", d.start);
    cJSON_AddNumberToObject(j, "minutes", d.minutes);
    cJSON_AddNumberToObject(j, "days", d.days);
    cJSON_AddNumberToObject(j, "repeat", (int)d.repeat);
    putDate(j, "until", d.until);
    cJSON_AddNumberToObject(j, "remind", (int)d.remind);
    cJSON_AddStringToObject(j, "location", d.location);
    cJSON_AddStringToObject(j, "note", d.note);
    return j;
}

cJSON *toJson(const TodoDraft &d)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "title", d.title);
    cJSON_AddStringToObject(j, "list", d.list);
    putDate(j, "due", d.due);
    cJSON_AddNumberToObject(j, "priority", d.priority);
    cJSON_AddNumberToObject(j, "repeat", (int)d.repeat);
    cJSON_AddBoolToObject(j, "fromCompletion", d.fromCompletion);
    cJSON_AddNumberToObject(j, "timeKind", (int)d.timeKind);
    putWall(j, "time", d.time);
    cJSON_AddNumberToObject(j, "remind", (int)d.remind);
    cJSON_AddStringToObject(j, "note", d.note);
    return j;
}

cJSON *toJson(const HabitDraft &d)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "name", d.name);
    cJSON_AddNumberToObject(j, "days", d.days);
    return j;
}

cJSON *toJson(const NoteDraft &d)
{
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "text", d.text);
    cJSON_AddBoolToObject(j, "pinned", d.pinned);
    return j;
}

cJSON *toJson(const AgendaRow &r)
{
    const bool todo = r.kind == AgendaRow::Kind::Todo;
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "kind", todo ? "todo" : "entry");
    cJSON_AddStringToObject(j, "id", r.id);
    cJSON_AddStringToObject(j, "title", r.title);
    putDate(j, "day", r.day);
    if (todo) {
        cJSON_AddBoolToObject(j, "done", r.done);
        cJSON_AddNumberToObject(j, "priority", r.priority);
        cJSON_AddNumberToObject(j, "timeKind", (int)r.todoTime);
    } else {
        putDate(j, "original", r.original);
        cJSON_AddBoolToObject(j, "allDay", r.allDay);
        cJSON_AddBoolToObject(j, "continued", r.continued);
        cJSON_AddBoolToObject(j, "repeating", r.repeating);
    }
    if (r.startLocal >= 0) putWall(j, "start", r.startLocal);
    if (r.endLocal >= 0) putWall(j, "end", r.endLocal % 1440);
    return j;
}

static void offer(cJSON *to, const char *key, const RemindPreset *p, int n)
{
    cJSON *a = cJSON_AddArrayToObject(to, key);
    for (int i = 0; i < n; ++i) cJSON_AddItemToArray(a, cJSON_CreateNumber((int)p[i]));
}

cJSON *presets()
{
    cJSON *j = cJSON_CreateObject();
    cJSON *a = cJSON_AddArrayToObject(j, "repeat");
    for (int i = 0; i < kRepeatPresets; ++i) cJSON_AddItemToArray(a, cJSON_CreateString(repeatPresetName((RepeatPreset)i)));
    a = cJSON_AddArrayToObject(j, "remind");
    for (int i = 0; i < kRemindPresets; ++i) cJSON_AddItemToArray(a, cJSON_CreateString(remindPresetName((RemindPreset)i)));
    a = cJSON_AddArrayToObject(j, "todoRepeat");
    for (RepeatPreset p : kTodoRepeats) cJSON_AddItemToArray(a, cJSON_CreateNumber((int)p));
    const RemindPreset *p = nullptr;
    int n = remindPresetsFor(true, &p);
    offer(j, "remindTimed", p, n);
    n = remindPresetsFor(false, &p);
    offer(j, "remindDay", p, n);
    return j;
}

bool dayRange(const char *from, const char *to, LocalDate *a, LocalDate *b)
{
    return parseDate(from, a) && parseDate(to, b) && sensible(*a) && sensible(*b) && *a <= *b && b->days() - a->days() < kMaxDays;
}

// ---- sheets --------------------------------------------------------------------------

cJSON *sheetToJson(const hb::sheet::Sheet &s, bool comma)
{
    using namespace hb::sheet;
    cJSON *j = cJSON_CreateObject();
    const int rows = s.usedRows(), cols = s.usedCols();
    cJSON_AddNumberToObject(j, "rows", rows);
    cJSON_AddNumberToObject(j, "cols", cols);
    cJSON *w = cJSON_AddArrayToObject(j, "widths");
    for (int c = 0; c < kCols; ++c) cJSON_AddItemToArray(w, cJSON_CreateNumber(s.width(c)));
    cJSON *cells = cJSON_AddArrayToObject(j, "cells");
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < cols; ++c) {
            const Cell *cell = s.at(r, c);
            if (cell == nullptr || cell->input.empty()) continue;
            const Text shown = s.display(r, c, comma);
            cJSON *one = cJSON_CreateArray();
            cJSON_AddItemToArray(one, cJSON_CreateNumber(r));
            cJSON_AddItemToArray(one, cJSON_CreateNumber(c));
            cJSON_AddItemToArray(one, cJSON_CreateString(hb::sheet::shown(cell->input, comma).c_str()));
            cJSON_AddItemToArray(one, cJSON_CreateString(shown.c_str()));
            cJSON_AddItemToArray(one, cJSON_CreateBool(cell->value.kind == Kind::Number));
            cJSON_AddItemToArray(cells, one);
        }
    return j;
}

const char *cellsFromJson(const cJSON *cells, hb::sheet::Sheet *s, bool comma)
{
    if (!cJSON_IsArray(cells)) return "Not cells";
    for (int pass = 0; pass < 2; ++pass) {  // all checked before the first is set
        const cJSON *one;
        cJSON_ArrayForEach(one, cells)
        {
            const cJSON *r = cJSON_GetArrayItem(one, 0), *c = cJSON_GetArrayItem(one, 1), *t = cJSON_GetArrayItem(one, 2);
            if (pass == 0) {
                if (!cJSON_IsNumber(r) || !cJSON_IsNumber(c) || !cJSON_IsString(t) || r->valuedouble != r->valueint ||
                    c->valuedouble != c->valueint || !hb::sheet::valid(r->valueint, c->valueint))
                    return "Outside the sheet (26 columns, 999 rows)";
                if (!cleanText(t->valuestring, hb::sheet::kMaxInput + 1, true)) return "A cell holds up to 500 letters";
            } else {
                s->set(r->valueint, c->valueint, hb::sheet::canonical(t->valuestring, comma));
            }
        }
    }
    return nullptr;
}

}  // namespace hb::webapi
