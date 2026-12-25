// Platform: Web desk's requests (docs/apps/web-apps.md §6). The JSON is
// web_api.cpp's (pure, host-tested), sign-in and the change header hb_web's.
// Handlers run on the server's one task, one at a time.

#include "hb_web_apps.h"

#include <cstdio>
#include <cstring>

#include "hb_clock.h"
#include "hb_schedule_store.h"
#include "hb_settings.h"
#include "hb_store.h"
#include "hb_web_api.h"
#include "hb_web_call.h"
#include "hb_web_rules.h"
#include "routes.h"

extern const uint8_t kDeskStart[] asm("_binary_desk_gz_start");
extern const uint8_t kDeskEnd[] asm("_binary_desk_gz_end");

namespace hb::webapps {

using namespace hb::time;
using hb::web::Call;
using hb::web::Method;

static const char *kBad = "400 Bad Request";
static const char *kGone = "404 Not Found";
static const char *kFailed = "500 Internal Server Error";

static void reply(Call &c, const cJSON *j)
{
    const hb::json::Text t(cJSON_PrintUnformatted(j));
    if (t == nullptr) c.error(kFailed, "Out of memory");
    else c.json(t.get(), strlen(t.get()));
}

// ---- the stores ------------------------------------------------------------------------

static void metaGet(Call &c)
{
    const hb::json::Doc j(cJSON_CreateObject());
    struct Ctx {
        cJSON *j;
    } x{j.get()};
    scheduleRead(
        [](const Books &b, void *p) {
            char day[16] = "", now[8] = "";
            if (b.trusted) {
                formatDateIso(day, sizeof day, b.today);
                formatWall(now, sizeof now, homeWall(b.now, b.home));
            }
            cJSON *o = static_cast<Ctx *>(p)->j;
            cJSON_AddStringToObject(o, "today", day);  // "": the clock is not set
            cJSON_AddStringToObject(o, "now", now);
        },
        &x);
    const ScheduleStatus s = scheduleStatus();
    cJSON_AddBoolToObject(j.get(), "card", hb::store::available());
    cJSON_AddBoolToObject(j.get(), "readOnly", s.readOnly);
    cJSON_AddNumberToObject(j.get(), "weekStart", (int)weekStart());
    cJSON_AddItemToObject(j.get(), "presets", hb::webapi::presets());
    reply(c, j.get());
}

static void daysGet(Call &c)
{
    char from[16], to[16];
    struct Ctx {
        LocalDate a, b;
        Rows rows;
    } x;
    if (!c.arg("from", from, sizeof from) || !c.arg("to", to, sizeof to) || !hb::webapi::dayRange(from, to, &x.a, &x.b))
        return c.error(kBad, "Not a range of up to 42 days");
    scheduleRead(
        [](const Books &b, void *p) {
            Ctx &x = *static_cast<Ctx *>(p);
            queryDays(b.entries, b.todos, x.a, x.b, b.home, b.homeZone, &x.rows);
        },
        &x);
    const hb::json::Doc j(cJSON_CreateArray());
    for (const AgendaRow &r : x.rows) cJSON_AddItemToArray(j.get(), hb::webapi::toJson(r));
    reply(c, j.get());
}

static void listGet(Call &c)
{
    char kind[8];
    if (!c.arg("kind", kind, sizeof kind)) return c.error(kBad, "Which list?");
    const hb::json::Doc j(cJSON_CreateArray());
    struct Ctx {
        const char *kind;
        cJSON *out;
    } x{kind, j.get()};
    scheduleRead(
        [](const Books &b, void *p) {
            const Ctx &x = *static_cast<Ctx *>(p);
            auto add = [&](cJSON *o, const char *id) {
                cJSON_AddStringToObject(o, "id", id);
                cJSON_AddItemToArray(x.out, o);
            };
            if (strcmp(x.kind, "todo") == 0) {
                for (size_t i = 0; i < b.todos->size(); ++i) {
                    const Todo &t = (*b.todos)[i];
                    TodoDraft d;
                    draftFromTodo(t, &d);
                    cJSON *o = hb::webapi::toJson(d);
                    cJSON_AddBoolToObject(o, "done", t.done);
                    add(o, t.id());
                }
            } else if (strcmp(x.kind, "note") == 0) {
                for (size_t i = 0; i < b.notes->size(); ++i) {
                    const Note &n = (*b.notes)[i];
                    NoteDraft d;
                    draftFromNote(n, &d);
                    cJSON *o = hb::webapi::toJson(d);
                    cJSON_AddNumberToObject(o, "created", (double)n.created);
                    add(o, n.id());
                }
            } else if (strcmp(x.kind, "habit") == 0) {
                const LocalDate first = addDays(b.today, -13);
                for (size_t i = 0; i < b.habits->size(); ++i) {
                    const Habit &h = (*b.habits)[i];
                    HabitDraft d;
                    draftFromHabit(h, &d);
                    cJSON *o = hb::webapi::toJson(d);
                    cJSON_AddNumberToObject(o, "streak", habitStreak(h, b.today));
                    cJSON *last = cJSON_AddArrayToObject(o, "last");  // 14 days, today last: [date, due, done]
                    for (int n = 0; n < 14; ++n) {
                        const LocalDate day = addDays(first, n);
                        char s[16];
                        formatDateIso(s, sizeof s, day);
                        cJSON *one = cJSON_CreateArray();
                        cJSON_AddItemToArray(one, cJSON_CreateString(s));
                        cJSON_AddItemToArray(one, cJSON_CreateBool(habitDue(h, day)));
                        cJSON_AddItemToArray(one, cJSON_CreateBool(habitDone(h, day)));
                        cJSON_AddItemToArray(last, one);
                    }
                    add(o, h.id());
                }
            }
        },
        &x);
    reply(c, j.get());
}

// An entry as its dialog has it. Empty `id`: a new one on `on`. With `on`, that
// occurrence; without, the whole entry.
struct EntryAsk {
    const char *id;
    LocalDate on;
    EntryDraft *out;
    bool found = false;
};

static bool readEntry(const char *id, const LocalDate &on, EntryDraft *out)
{
    EntryAsk x{id, on, out};
    scheduleRead(
        [](const Books &b, void *p) {
            EntryAsk &x = *static_cast<EntryAsk *>(p);
            if (x.id[0] == '\0') {
                const LocalDate day = x.on.valid() ? x.on : b.today;
                draftNewEntry(day, homeWall(b.now, b.home), day == b.today, b.homeZone, x.out);
                x.found = true;
                return;
            }
            const Entry *e = b.entries->find(x.id);
            if (e == nullptr) return;
            if (!x.on.valid()) {
                draftFromEntry(*e, b.homeZone, x.out);
                x.found = true;
                return;
            }
            LocalDate at = x.on;  // expand() goes by where an occurrence was moved to
            for (const Exception &m : e->exceptions)
                if (m.original == x.on && m.date.valid()) at = m.date;
            hb::json::Vec<Occurrence> v;
            expand(*e, at, at, b.home, &v);
            for (const Occurrence &o : v)
                if (o.original == x.on) {
                    draftFromOccurrence(*e, o, b.homeZone, b.home, x.out);
                    x.found = true;
                    return;
                }
        },
        &x);
    return x.found;
}

template <typename Draft>
static bool readOther(const char *id, Draft *out)
{
    struct Ctx {
        const char *id;
        Draft *out;
        bool found;
    } x{id, out, id[0] == '\0'};
    scheduleRead(
        [](const Books &b, void *p) {
            Ctx &x = *static_cast<Ctx *>(p);
            auto from = [&](const auto *r, auto fn) {
                if (r != nullptr) fn(*r, x.out), x.found = true;
            };
            if constexpr (std::is_same_v<Draft, TodoDraft>) from(b.todos->find(x.id), draftFromTodo);
            else if constexpr (std::is_same_v<Draft, HabitDraft>) from(b.habits->find(x.id), draftFromHabit);
            else from(b.notes->find(x.id), draftFromNote);
        },
        &x);
    return x.found;
}

static void itemGet(Call &c)
{
    char kind[8], id[40] = "", on[16] = "";
    LocalDate day;
    if (!c.arg("kind", kind, sizeof kind)) return c.error(kBad, "What kind of item?");
    c.arg("id", id, sizeof id);
    if (c.arg("on", on, sizeof on) && on[0] != '\0' && !parseDate(on, &day)) return c.error(kBad, "That is not a date");
    hb::json::Doc j;
    if (strcmp(kind, "entry") == 0) {
        EntryDraft d;
        if (readEntry(id, day, &d)) j.reset(hb::webapi::toJson(d));
    } else if (strcmp(kind, "todo") == 0) {
        TodoDraft d;
        if (readOther(id, &d)) j.reset(hb::webapi::toJson(d));
    }
    if (j == nullptr) return c.error(kGone, "It is not there any more");
    reply(c, j.get());
}

template <typename Draft>
static const char *saveOther(const char *id, const cJSON *fields, const char *(*lay)(const cJSON *, Draft *),
                             bool (*make)(const Draft &, char *, size_t), bool (*edit)(const char *, const Draft &), bool *done)
{
    Draft d;
    if (!readOther(id, &d)) return "It is not there any more";
    if (const char *why = lay(fields, &d)) return why;
    *done = id[0] == '\0' ? make(d, nullptr, 0) : edit(id, d);
    return nullptr;
}

// {"op": "save" | "delete" | "tick", "kind", "id", "on", "done", "fields"}
static void itemPost(Call &c)
{
    const hb::json::Doc j = hb::json::parse(c.body, c.length);
    if (!cJSON_IsObject(j.get())) return c.error(kBad, "Not a request");
    const char *op = hb::json::str(j.get(), "op", ""), *kind = hb::json::str(j.get(), "kind", ""),
               *id = hb::json::str(j.get(), "id", ""), *on = hb::json::str(j.get(), "on", "");
    const cJSON *fields = cJSON_GetObjectItemCaseSensitive(j.get(), "fields");
    const bool tick = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j.get(), "done"));
    LocalDate day;
    if (on[0] != '\0' && !parseDate(on, &day)) return c.error(kBad, "That is not a date");
    const ScheduleStatus st = scheduleStatus();
    if (!st.card) return c.error("503 Service Unavailable", "No card in the Tab5");
    const bool entry = strcmp(kind, "entry") == 0;

    const char *why = nullptr;
    bool done = false;
    if (strcmp(op, "delete") == 0 && id[0] != '\0') {
        done = entry && day.valid() ? scheduleCancelOccurrence(id, day) : scheduleRemove(id);
    } else if (strcmp(op, "tick") == 0 && strcmp(kind, "todo") == 0) {
        done = scheduleTickTodo(id, tick);
    } else if (strcmp(op, "tick") == 0 && strcmp(kind, "habit") == 0 && day.valid()) {
        done = scheduleTickHabit(id, day, tick);
    } else if (strcmp(op, "save") != 0) {
        why = "Not a request";
    } else if (entry) {
        EntryDraft d;
        if (!readEntry(id, day, &d)) why = "It is not there any more";
        else if ((why = hb::webapi::entryFromJson(fields, &d)) == nullptr)
            done = id[0] == '\0' ? scheduleNewEntry(d, nullptr, 0)
                   : day.valid() ? scheduleEditOccurrence(id, day, d)
                                 : scheduleEditEntry(id, d);
    } else if (strcmp(kind, "todo") == 0) {
        why = saveOther<TodoDraft>(id, fields, hb::webapi::todoFromJson, scheduleNewTodo, scheduleEditTodo, &done);
    } else if (strcmp(kind, "habit") == 0) {
        why = saveOther<HabitDraft>(id, fields, hb::webapi::habitFromJson, scheduleNewHabit, scheduleEditHabit, &done);
    } else if (strcmp(kind, "note") == 0) {
        why = saveOther<NoteDraft>(id, fields, hb::webapi::noteFromJson, scheduleNewNote, scheduleEditNote, &done);
    } else {
        why = "Not a request";
    }
    if (why != nullptr) return c.error(kBad, why);
    if (!done) return c.error("409 Conflict", st.readOnly ? "This file is from a newer firmware: it is not changed"
                                                          : "It could not be saved: is it still there?");
    c.ok();
}

// ---- sheets ------------------------------------------------------------------------------

constexpr size_t kMaxSheet = 2 * 1024 * 1024;  // as the Sheet app

static bool sheetPath(const char *rel, char *out, size_t len)
{
    if (!hb::web::homePath(rel, out, len)) return false;
    const size_t n = strlen(out);
    return n > 4 && strcasecmp(out + n - 4, ".csv") == 0;
}

// Null, or why not. `whole`: false when a save would lose what did not fit.
static const char *readSheet(const char *path, hb::sheet::Sheet *s, bool *whole)
{
    hb::store::Buffer buf;
    size_t len = 0;
    const esp_err_t e = hb::store::readAll(path, &buf, &len, kMaxSheet);
    if (e == ESP_ERR_NOT_FOUND) return "No such sheet";
    if (e != ESP_OK) return "The sheet could not be read";
    const hb::sheet::LoadInfo info = s->loadCsv({buf.get(), len});
    *whole = !info.cut && !info.badUtf8;
    char side[hb::web::kMaxPath + 8];
    snprintf(side, sizeof side, "%s.sheet", path);
    if (hb::store::exists(side) && hb::store::readAll(side, &buf, &len) == ESP_OK) s->loadSide({buf.get(), len});
    return nullptr;
}

// As the Sheet app shows and takes them.
static bool comma() { return hb::settings::get(hb::settings::Key::DecimalComma) != 0; }

static void sheetGet(Call &c)
{
    char rel[hb::web::kMaxPath], path[hb::web::kMaxPath];
    if (!c.arg("path", rel, sizeof rel) || !sheetPath(rel, path, sizeof path)) return c.error(kBad, "Not a sheet");
    hb::sheet::Sheet s;
    bool whole = false;
    if (const char *why = readSheet(path, &s, &whole)) return c.error(kGone, why);
    const hb::json::Doc j(hb::webapi::sheetToJson(s, comma()));
    cJSON_AddBoolToObject(j.get(), "readOnly", !whole);
    reply(c, j.get());
}

// {"path", "cells": [[row, col, input], …]}; {"path", "new": true} makes one.
static void sheetPost(Call &c)
{
    const hb::json::Doc j = hb::json::parse(c.body, c.length);
    char path[hb::web::kMaxPath];
    if (!sheetPath(hb::json::str(j.get(), "path", ""), path, sizeof path)) return c.error(kBad, "Not a sheet's name");
    if (!hb::store::available()) return c.error("503 Service Unavailable", "No card in the Tab5");
    hb::sheet::Sheet s;
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j.get(), "new"))) {
        if (hb::store::exists(path)) return c.error("409 Conflict", "There is a sheet of that name already");
    } else {
        bool whole = false;
        if (const char *why = readSheet(path, &s, &whole)) return c.error(kGone, why);
        if (!whole) return c.error("409 Conflict", "This file is larger than a sheet, so it is not changed");
        if (const char *why = hb::webapi::cellsFromJson(hb::json::array(j.get(), "cells"), &s, comma())) return c.error(kBad, why);
    }
    const hb::sheet::Text csv = s.toCsv();
    if (hb::store::writeAtomic(path, csv.data(), csv.size()) != ESP_OK) return c.error(kFailed, "The card could not be written");
    const hb::json::Doc out(hb::webapi::sheetToJson(s, comma()));
    reply(c, out.get());
}

void init()
{
    hb::web::setDeskPage(kDeskStart, (size_t)(kDeskEnd - kDeskStart));
    hb::web::addRoute("/api/meta", Method::Get, metaGet);
    hb::web::addRoute("/api/days", Method::Get, daysGet);
    hb::web::addRoute("/api/items", Method::Get, listGet);
    hb::web::addRoute("/api/item", Method::Get, itemGet);
    hb::web::addRoute("/api/item", Method::Post, itemPost);
    hb::web::addRoute("/api/sheet", Method::Get, sheetGet);
    hb::web::addRoute("/api/sheet", Method::Post, sheetPost);
    hb::web::addRoute("/api/backup", Method::Get, backupGet);
    hb::web::addRoute("/api/restore", Method::Put, restorePut, true);
}

}  // namespace hb::webapps
