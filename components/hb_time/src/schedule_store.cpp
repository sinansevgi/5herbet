// Platform: locks, files, the daemon hooks. No logic (hb_schedule / hb_remind).

#include "hb_schedule_store.h"

#include <sys/time.h>

#include <cstdio>
#include <cstring>
#include <new>

#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hb_alerts.h"
#include "hb_attach.h"
#include "hb_clock.h"
#include "hb_store.h"
#include "hb_zones.h"

namespace hb::time {

static const char *TAG = "sched";

static const char *kEntriesPath = "/sd/5herbet/agenda/entries.json";
static const char *kTodosPath = "/sd/5herbet/agenda/todos.json";
static const char *kAlarmsPath = "/sd/5herbet/time/alarms.json";
static const char *kHabitsPath = "/sd/5herbet/agenda/habits.json";
static const char *kNotesPath = "/sd/5herbet/agenda/notes.json";
static const char *kStatePath = "/sd/5herbet/time/state.json";

// Lock order: s_flush, then s_data (LESSONS C18). Created by scheduleStart().
static SemaphoreHandle_t s_data = nullptr;
static SemaphoreHandle_t s_flush = nullptr;
static Entries *s_entries = nullptr;  // PSRAM objects, made once
static Todos *s_todos = nullptr;
static Alarms *s_alarms = nullptr;
static Habits *s_habits = nullptr;
static Notes *s_notes = nullptr;
static TimeState *s_state = nullptr;
static bool s_card = false;
static uint8_t s_unsaved = 0;  // bit per file
static AlertSink s_sink = nullptr;
static ScheduleListener s_listeners[8] = {};  // one per view that shows the schedule

namespace {
struct Lock {
    SemaphoreHandle_t m;
    explicit Lock(SemaphoreHandle_t mutex) : m(mutex) { xSemaphoreTake(m, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(m); }
};
}  // namespace

static int64_t nowUtc()
{
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return tv.tv_sec;
}

static void newId(char *buf, size_t len) { snprintf(buf, len, "%08lx", (unsigned long)esp_random()); }

static Tz homeTz()
{
    Tz tz;
    parseTz(homeZone().posix, &tz);
    return tz;
}

template <typename T>
static T *makeBook(const char *key)
{
    void *mem = cJSON_malloc(sizeof(T));  // PSRAM, like everything that scales with the user
    return mem ? new (mem) T(key) : nullptr;
}

// ---- load and flush ----------------------------------------------------------

template <typename T>
static void loadBook(Book<T> &b, const char *path)
{
    b.clear();
    if (!s_card) return;
    hb::store::Buffer buf;
    size_t len = 0;
    const esp_err_t err = hb::store::readAll(path, &buf, &len, 2 * 1024 * 1024);
    if (err == ESP_ERR_NOT_FOUND) {
        ESP_LOGI(TAG, "%s: none yet", path);
        return;
    }
    if (err != ESP_OK) {
        b.readOnly = true;  // like a newer schema: used read-only, never overwritten
        ESP_LOGE(TAG, "%s: unreadable (%s) — not written this boot", path, esp_err_to_name(err));
        return;
    }
    switch (b.load(buf.get(), len, newId)) {
    case Load::Ok: break;
    case Load::Malformed:
        ESP_LOGE(TAG, "%s: malformed — kept aside, starting empty", path);
        hb::store::quarantine(path, nowUtc());
        b.clear();
        return;
    case Load::NewerSchema:
        ESP_LOGW(TAG, "%s: written by newer firmware — read-only", path);
        return;
    }
    int inert = 0;
    for (size_t i = 0; i < b.size(); ++i) {
        if (!b[i].ok) {
            ++inert;
            ESP_LOGW(TAG, "%s: record %s not understood — kept, inert", path, b[i].id());
        }
    }
    ESP_LOGI(TAG, "%s: %u records%s", path, (unsigned)b.size(), inert ? " (some inert)" : "");
}

template <typename T>
static void flushBook(Book<T> &b, const char *path, uint8_t bit)
{
    hb::json::Text text;
    {
        Lock d(s_data);
        if (!b.dirty || b.readOnly) return;
        b.dirty = false;  // cleared at the snapshot (LESSONS C18)
        if (!s_card) {
            if (!(s_unsaved & bit)) ESP_LOGW(TAG, "%s: no card — changes not saved", path);
            s_unsaved |= bit;
            return;
        }
        text = b.save();
        if (!text) {
            b.dirty = true;
            ESP_LOGE(TAG, "%s: out of memory printing", path);
            return;
        }
    }
    const esp_err_t err = hb::store::writeAtomic(path, text.get(), strlen(text.get()));
    if (err != ESP_OK) {
        Lock d(s_data);
        b.dirty = true;  // put back on failure; the next tick retries
        if (!(s_unsaved & bit)) ESP_LOGE(TAG, "%s: write failed (%s) — will retry", path, esp_err_to_name(err));
        s_unsaved |= bit;
        return;
    }
    if (s_unsaved & bit) ESP_LOGI(TAG, "%s: saved again", path);
    s_unsaved &= (uint8_t)~bit;
}

static void loadState(const char *path)
{
    s_state->clear();
    if (!s_card) return;
    hb::store::Buffer buf;
    size_t len = 0;
    const esp_err_t err = hb::store::readAll(path, &buf, &len, 256 * 1024);
    if (err == ESP_ERR_NOT_FOUND) {
        ESP_LOGI(TAG, "%s: none yet", path);
        return;
    }
    if (err != ESP_OK) {
        s_state->readOnly = true;
        ESP_LOGE(TAG, "%s: unreadable (%s) — not written this boot", path, esp_err_to_name(err));
        return;
    }
    switch (s_state->load(buf.get(), len)) {
    case Load::Ok: ESP_LOGI(TAG, "%s: loaded", path); break;
    case Load::Malformed:
        ESP_LOGE(TAG, "%s: malformed — kept aside, starting empty", path);
        hb::store::quarantine(path, nowUtc());
        s_state->clear();
        break;
    case Load::NewerSchema: ESP_LOGW(TAG, "%s: written by newer firmware — read-only", path); break;
    }
}

static void flushState(const char *path, uint8_t bit)
{
    hb::json::Text text;
    {
        Lock d(s_data);
        if (!s_state->dirty || s_state->readOnly) return;
        s_state->dirty = false;  // cleared at the snapshot (LESSONS C18)
        if (!s_card) {
            if (!(s_unsaved & bit)) ESP_LOGW(TAG, "%s: no card — changes not saved", path);
            s_unsaved |= bit;
            return;
        }
        text = s_state->save();
        if (!text) {
            s_state->dirty = true;
            return;
        }
    }
    const esp_err_t err = hb::store::writeAtomic(path, text.get(), strlen(text.get()));
    if (err != ESP_OK) {
        Lock d(s_data);
        s_state->dirty = true;
        if (!(s_unsaved & bit)) ESP_LOGE(TAG, "%s: write failed (%s) — will retry", path, esp_err_to_name(err));
        s_unsaved |= bit;
        return;
    }
    s_unsaved &= (uint8_t)~bit;
}

static void flushHook()
{
    if (s_flush == nullptr) return;
    Lock f(s_flush);
    flushBook(*s_entries, kEntriesPath, 1);
    flushBook(*s_todos, kTodosPath, 2);
    flushBook(*s_alarms, kAlarmsPath, 4);
    flushBook(*s_habits, kHabitsPath, 8);
    flushBook(*s_notes, kNotesPath, 16);
    flushState(kStatePath, 32);
}

static const char *kindName(Fired::Kind k)
{
    return k == Fired::Kind::Entry ? "entry" : k == Fired::Kind::Todo ? "to-do" : k == Fired::Kind::Alarm ? "alarm" : "timer";
}

static void tickHook(int64_t now)
{
    if (s_data == nullptr) return;
    TickResult r;
    hb::json::Vec<Fired> next;
    {
        Lock d(s_data);
        const Tz home = homeTz();
        remindTick(s_entries, s_todos, s_alarms, now, trusted(clockSource()), home, &r);
        const int64_t l = now + tzOffset(home, now);
        timerTick(*s_state, now, trusted(clockSource()), LocalDate::fromDays(l >= 0 ? l / 86400 : (l - 86399) / 86400),
                  &r);
        // The next instant within one heartbeat: tick exactly then.
        upcoming(s_entries, s_todos, s_alarms, now, now + hb::alerts::kTickMs / 1000, home, &next, 1);
        const int64_t t = timerNextDue(*s_state, now);
        if (t > now && t <= now + hb::alerts::kTickMs / 1000 && (next.empty() || t < next[0].due)) {
            Fired f;
            f.due = t;
            next.insert(next.begin(), f);
        }
    }
    if (!next.empty()) hb::alerts::wakeAt(next[0].due);
    for (const Fired &f : r.ring)
        ESP_LOGI(TAG, "ring %s %s \"%s\" due %lld (%lld s late)%s", kindName(f.kind), f.id, f.title,
                 (long long)f.due, (long long)(now - f.due), f.snoozed ? " snoozed" : "");
    for (const Fired &f : r.missed)
        ESP_LOGI(TAG, "missed %s %s \"%s\" due %lld", kindName(f.kind), f.id, f.title, (long long)f.due);
    if (!r.ring.empty() || !r.missed.empty()) {
        // The tick changed records (lastFired, a finished countdown, the next
        // pomodoro phase): views show the new state.
        for (ScheduleListener fn : s_listeners)
            if (fn) fn();
    }
    if (s_sink != nullptr && (!r.ring.empty() || !r.missed.empty()))
        s_sink(r.ring.data(), r.ring.size(), r.missed.data(), r.missed.size());
}

void scheduleStart()
{
    if (s_data != nullptr) return;
    s_entries = makeBook<Entries>("entries");
    s_todos = makeBook<Todos>("todos");
    s_alarms = makeBook<Alarms>("alarms");
    s_habits = makeBook<Habits>("habits");
    s_notes = makeBook<Notes>("notes");
    if (void *mem = cJSON_malloc(sizeof(TimeState))) s_state = new (mem) TimeState();
    if (!s_entries || !s_todos || !s_alarms || !s_habits || !s_notes || !s_state) {
        ESP_LOGE(TAG, "out of memory");
        return;
    }
    s_card = hb::store::available() && hb::store::prepareDir("agenda") == ESP_OK &&
             hb::store::prepareDir("time") == ESP_OK;
    if (!s_card) ESP_LOGW(TAG, "no card: the schedule lives in memory only");
    loadBook(*s_entries, kEntriesPath);
    loadBook(*s_todos, kTodosPath);
    loadBook(*s_alarms, kAlarmsPath);
    loadBook(*s_habits, kHabitsPath);
    loadBook(*s_notes, kNotesPath);
    loadState(kStatePath);
    s_flush = xSemaphoreCreateMutex();
    s_data = xSemaphoreCreateMutex();
    hb::alerts::addTickHook(tickHook);
    hb::alerts::addFlushHook(flushHook);
    onClockChange([] {
        hb::alerts::wake();  // a set clock or a new zone: decide now
        for (ScheduleListener fn : s_listeners)
            if (fn) fn();  // and views show the new zone
    });
    // Views drawn before the files were loaded (the dashboard at boot) redraw.
    for (ScheduleListener fn : s_listeners)
        if (fn) fn();
}

void setAlertSink(AlertSink sink) { s_sink = sink; }

// ---- requests ------------------------------------------------------------------

bool scheduleSnooze(const Fired &f, int minutes)
{
    if (s_data == nullptr) return false;
    bool ok;
    {
        Lock d(s_data);
        ok = snoozeFired(f, nowUtc() + (int64_t)minutes * 60, s_entries, s_todos, s_alarms);
    }
    hb::alerts::wake();
    return ok;
}

bool scheduleDismiss(const Fired &f)
{
    if (s_data == nullptr) return false;
    bool ok;
    {
        Lock d(s_data);
        ok = dismissFired(f, s_entries, s_todos, s_alarms);
    }
    hb::alerts::wake();
    return ok;
}

ScheduleStatus scheduleStatus()
{
    ScheduleStatus st;
    if (s_data == nullptr) return st;
    Lock d(s_data);
    st.entries = (int)s_entries->size();
    st.todos = (int)s_todos->size();
    st.alarms = (int)s_alarms->size();
    st.habits = (int)s_habits->size();
    st.notes = (int)s_notes->size();
    st.card = s_card;
    st.readOnly = s_entries->readOnly || s_todos->readOnly || s_alarms->readOnly || s_habits->readOnly ||
                  s_notes->readOnly || s_state->readOnly;
    st.unsaved = s_unsaved != 0;
    return st;
}

// A new record has seen "now": its past reminders never ring (spec "Reminders").
static void born(cJSON *obj)
{
    if (trusted(clockSource())) setLastFired(obj, nowUtc());
}

// After a mutation, with no lock held: decide reminders now, tell the views.
static void changed()
{
    hb::alerts::wake();
    for (ScheduleListener fn : s_listeners)
        if (fn) fn();
}

bool scheduleAddEntry(int64_t startUtc, int minutes, int remindBefore, const char *title, char *id, size_t idLen)
{
    if (s_data == nullptr) return false;
    const Tz home = homeTz();
    const int64_t local = startUtc + tzOffset(home, startUtc);
    const int64_t days = local >= 0 ? local / 86400 : (local - 86399) / 86400;
    char start[24];
    formatDateTime(start, sizeof start, LocalDate::fromDays(days), (WallMinutes)((local - days * 86400) / 60));
    cJSON *obj = cJSON_CreateObject();
    if (obj == nullptr) return false;
    hb::json::setStr(obj, "title", title);
    hb::json::setStr(obj, "start", start);
    hb::json::setStr(obj, "zone", homeZone().iana);
    hb::json::setNum(obj, "minutes", minutes);
    if (remindBefore >= 0) {
        cJSON *r = cJSON_AddObjectToObject(obj, "remind");
        if (r) cJSON_AddNumberToObject(r, "before", remindBefore);
    }
    born(obj);
    bool ok;
    {
        Lock d(s_data);
        Entry *e = s_entries->readOnly ? (cJSON_Delete(obj), nullptr) : s_entries->add(obj, newId);
        ok = e != nullptr && e->ok;
        if (e && id) snprintf(id, idLen, "%s", e->id());
    }
    changed();
    return ok;
}

bool scheduleAddAlarm(int hour, int minute, uint8_t days, const char *label, char *id, size_t idLen)
{
    if (s_data == nullptr || hour < 0 || hour > 23 || minute < 0 || minute > 59) return false;
    cJSON *obj = cJSON_CreateObject();
    if (obj == nullptr) return false;
    hb::json::setStr(obj, "label", label);
    char hm[8];
    formatWall(hm, sizeof hm, (WallMinutes)(hour * 60 + minute));
    hb::json::setStr(obj, "time", hm);
    if (days != 0) {
        cJSON *arr = cJSON_AddArrayToObject(obj, "days");
        for (int wd = 1; wd <= 7; ++wd)  // Monday first, as people write them
            if (arr && (days & (1u << (wd % 7)))) cJSON_AddItemToArray(arr, cJSON_CreateString(weekdayName(wd % 7)));
    } else {
        // Once: the next hh:mm in the home zone.
        const Tz home = homeTz();
        const int64_t now = nowUtc();
        const int64_t local = now + tzOffset(home, now);
        LocalDate today = LocalDate::fromDays(local >= 0 ? local / 86400 : (local - 86399) / 86400);
        if (localToUtc(today.year, today.month, today.day, hour, minute, 0, home) <= now) today = addDays(today, 1);
        char date[12];
        formatDateIso(date, sizeof date, today);
        hb::json::setStr(obj, "date", date);
    }
    hb::json::setBool(obj, "enabled", true);
    born(obj);
    bool ok;
    {
        Lock d(s_data);
        Alarm *a = s_alarms->readOnly ? (cJSON_Delete(obj), nullptr) : s_alarms->add(obj, newId);
        ok = a != nullptr && a->ok;
        if (a && id) snprintf(id, idLen, "%s", a->id());
    }
    changed();
    return ok;
}

bool scheduleRemove(const char *id)
{
    if (s_data == nullptr) return false;
    bool ok;
    {
        Lock d(s_data);
        ok = (!s_entries->readOnly && s_entries->remove(id)) || (!s_todos->readOnly && s_todos->remove(id)) ||
             (!s_alarms->readOnly && s_alarms->remove(id)) || (!s_habits->readOnly && s_habits->remove(id)) ||
             (!s_notes->readOnly && s_notes->remove(id));
    }
    if (ok) changed();
    return ok;
}

size_t scheduleUpcoming(Fired *out, size_t max, int64_t horizonS)
{
    if (s_data == nullptr) return 0;
    hb::json::Vec<Fired> v;
    const int64_t now = nowUtc();
    {
        Lock d(s_data);
        upcoming(s_entries, s_todos, s_alarms, now, now + horizonS, homeTz(), &v, max);
    }
    for (size_t i = 0; i < v.size(); ++i) out[i] = v[i];
    return v.size();
}

int64_t scheduleNextDue(int64_t horizonS)
{
    if (s_data == nullptr) return 0;
    hb::json::Vec<Fired> v;
    const int64_t now = nowUtc();
    Lock d(s_data);
    upcoming(s_entries, s_todos, s_alarms, now, now + horizonS, homeTz(), &v, 1);
    const int64_t t = timerNextDue(*s_state, now);
    const int64_t r = v.empty() ? 0 : v[0].due;
    return t > now && t <= now + horizonS && (r == 0 || t < r) ? t : r;
}

void scheduleForEach(void (*fn)(const char *kind, const char *id, const char *title, bool ok))
{
    if (s_data == nullptr) return;
    Lock d(s_data);
    for (size_t i = 0; i < s_entries->size(); ++i) fn("entry", (*s_entries)[i].id(), (*s_entries)[i].title(), (*s_entries)[i].ok);
    for (size_t i = 0; i < s_todos->size(); ++i) fn("to-do", (*s_todos)[i].id(), (*s_todos)[i].title(), (*s_todos)[i].ok);
    for (size_t i = 0; i < s_alarms->size(); ++i) fn("alarm", (*s_alarms)[i].id(), (*s_alarms)[i].title(), (*s_alarms)[i].ok);
    for (size_t i = 0; i < s_habits->size(); ++i) fn("habit", (*s_habits)[i].id(), (*s_habits)[i].title(), (*s_habits)[i].ok);
    for (size_t i = 0; i < s_notes->size(); ++i) fn("note", (*s_notes)[i].id(), (*s_notes)[i].title(), (*s_notes)[i].ok);
}

// ---- for the apps ----------------------------------------------------------------

void onScheduleChange(ScheduleListener fn)
{
    for (ScheduleListener &slot : s_listeners) {
        if (slot == nullptr) {
            slot = fn;
            return;
        }
    }
    ESP_LOGE(TAG, "onScheduleChange: no free slot");
}

void scheduleRead(void (*fn)(const Books &b, void *ctx), void *ctx)
{
    Books b{};
    b.home = homeTz();
    b.homeZone = (int16_t)zoneIndex(homeZone().iana);
    b.now = nowUtc();
    b.trusted = trusted(clockSource());
    {
        const int64_t l = b.now + tzOffset(b.home, b.now);
        b.today = LocalDate::fromDays(l >= 0 ? l / 86400 : (l - 86399) / 86400);
    }
    if (s_data == nullptr) {
        // Before scheduleStart(): empty books (readers are safe before start).
        static const Entries kE("entries");
        static const Todos kT("todos");
        static const Alarms kA("alarms");
        static const Habits kH("habits");
        static const Notes kN("notes");
        static const TimeState kS;
        b.entries = &kE;
        b.todos = &kT;
        b.alarms = &kA;
        b.habits = &kH;
        b.notes = &kN;
        b.timers = &kS;
        fn(b, ctx);
        return;
    }
    Lock d(s_data);
    b.entries = s_entries;
    b.todos = s_todos;
    b.alarms = s_alarms;
    b.habits = s_habits;
    b.notes = s_notes;
    b.timers = s_state;
    fn(b, ctx);
}

static LocalDate today()
{
    const Tz home = homeTz();
    const int64_t now = nowUtc();
    const int64_t l = now + tzOffset(home, now);
    return LocalDate::fromDays(l >= 0 ? l / 86400 : (l - 86399) / 86400);
}

// Adds a node made from a draft: born now, id copied out.
template <typename T>
static bool addNew(Book<T> &book, cJSON *obj, char *id, size_t idLen, bool reminds)
{
    if (s_data == nullptr || obj == nullptr) {
        cJSON_Delete(obj);
        return false;
    }
    if (reminds) born(obj);
    bool ok;
    {
        Lock d(s_data);
        T *x = book.readOnly ? nullptr : book.add(obj, newId);
        if (book.readOnly) cJSON_Delete(obj);
        ok = x != nullptr && x->ok;
        if (x != nullptr && id != nullptr) snprintf(id, idLen, "%s", x->id());
    }
    changed();
    return ok;
}

// Runs fn(record) on the record with this id, then re-derives it and marks
// its file dirty. `reborn`: the record has seen now (spec "Reminders").
template <typename T, typename F>
static bool editOne(Book<T> &book, const char *id, bool reborn, F fn)
{
    if (s_data == nullptr) return false;
    {
        Lock d(s_data);
        T *x = book.readOnly ? nullptr : book.find(id);
        if (x == nullptr) return false;
        fn(*x);
        if (reborn) born(x->node);
        book.changed(*x);
    }
    changed();
    return true;
}

bool scheduleNewEntry(const EntryDraft &d, char *id, size_t idLen)
{
    return addNew(*s_entries, entryFromDraft(d), id, idLen, true);
}

bool scheduleEditEntry(const char *id, const EntryDraft &d)
{
    return editOne(*s_entries, id, true, [&](Entry &e) { applyEntry(e.node, d); });
}

bool scheduleEditOccurrence(const char *id, const LocalDate &original, const EntryDraft &d)
{
    return editOne(*s_entries, id, true, [&](Entry &e) { applyOccurrence(e.node, e, original, d); });
}

bool scheduleCancelOccurrence(const char *id, const LocalDate &original)
{
    return editOne(*s_entries, id, false, [&](Entry &e) { cancelOccurrence(e.node, original); });
}

bool scheduleNewTodo(const TodoDraft &d, char *id, size_t idLen)
{
    return addNew(*s_todos, todoFromDraft(d), id, idLen, true);
}

bool scheduleEditTodo(const char *id, const TodoDraft &d)
{
    return editOne(*s_todos, id, true, [&](Todo &t) { applyTodo(t.node, d); });
}

bool scheduleTickTodo(const char *id, bool done)
{
    const LocalDate day = today();
    return editOne(*s_todos, id, false, [&](Todo &t) {
        if (done && !t.done) markDone(*s_todos, t, day);
        else if (!done && t.done) undoDone(t.node);
    });
}

// Entries first, then to-dos: ids are unique across the books.
template <typename F>
static bool editItem(const char *id, F fn)
{
    bool ok = false;
    if (editOne(*s_entries, id, false, [&](Entry &e) { ok = fn(e.node); })) return ok;
    if (editOne(*s_todos, id, false, [&](Todo &t) { ok = fn(t.node); })) return ok;
    return false;
}

bool scheduleAttachFile(const char *id, const char *path)
{
    return editItem(id, [&](cJSON *node) { return attachFile(node, path); });
}

bool scheduleDetachFile(const char *id, const char *path)
{
    return editItem(id, [&](cJSON *node) { return detachFile(node, path); });
}

bool scheduleNewAlarm(const AlarmDraft &d, char *id, size_t idLen)
{
    return addNew(*s_alarms, alarmFromDraft(d), id, idLen, true);
}

bool scheduleEditAlarm(const char *id, const AlarmDraft &d)
{
    return editOne(*s_alarms, id, true, [&](Alarm &a) { applyAlarm(a.node, d); });
}

bool scheduleEnableAlarm(const char *id, bool enabled)
{
    // Re-enabled: the days it was off never ring (no "while you were away").
    return editOne(*s_alarms, id, enabled, [&](Alarm &a) {
        hb::json::setBool(a.node, "enabled", enabled);
        setSnooze(a.node, 0);
    });
}

bool scheduleNewHabit(const HabitDraft &d, char *id, size_t idLen)
{
    return addNew(*s_habits, habitFromDraft(d, today()), id, idLen, false);
}

bool scheduleEditHabit(const char *id, const HabitDraft &d)
{
    return editOne(*s_habits, id, false, [&](Habit &h) { applyHabit(h.node, d); });
}

bool scheduleTickHabit(const char *id, const LocalDate &day, bool done)
{
    const LocalDate now = today();
    return editOne(*s_habits, id, false, [&](Habit &h) { habitSet(*s_habits, h, day, done, now); });
}

bool scheduleNewNote(const NoteDraft &d, char *id, size_t idLen)
{
    return addNew(*s_notes, noteFromDraft(d, nowUtc()), id, idLen, false);
}

bool scheduleEditNote(const char *id, const NoteDraft &d)
{
    return editOne(*s_notes, id, false, [&](Note &n) { applyNote(n.node, d); });
}

bool scheduleEditTimers(void (*fn)(TimeState &s, int64_t now, const LocalDate &today, void *ctx), void *ctx)
{
    if (s_data == nullptr) return false;
    {
        Lock d(s_data);
        if (s_state->readOnly) return false;
        fn(*s_state, nowUtc(), today(), ctx);
    }
    changed();  // the daemon re-plans its next wake (a countdown's end)
    return true;
}

// ---- self-test -----------------------------------------------------------------

static int s_checks = 0, s_failed = 0;

static void check(bool ok, const char *what)
{
    ++s_checks;
    if (!ok) ++s_failed;
    if (ok) ESP_LOGI(TAG, "selftest: ok   %s", what);
    else ESP_LOGE(TAG, "selftest: FAIL %s", what);
}

template <typename T>
static bool sameAsFile(const Book<T> &mem, const char *path, const char *key)
{
    hb::store::Buffer buf;
    size_t len = 0;
    if (hb::store::readAll(path, &buf, &len) != ESP_OK) return false;
    Book<T> disk(key);
    if (disk.load(buf.get(), len, newId) != Load::Ok || disk.dirty) return false;
    hb::json::Text a = mem.save(), b = disk.save();
    return a && b && strcmp(a.get(), b.get()) == 0;
}

void scheduleSelfTest()
{
    if (s_data == nullptr) return;
    const ScheduleStatus st = scheduleStatus();
    if (!st.card || st.readOnly || st.entries || st.todos || st.alarms || st.habits || st.notes) {
        ESP_LOGE(TAG,
                 "selftest: REFUSED — it only runs on an empty schedule on a card (card %d, read-only %d, "
                 "entries %d, to-dos %d, alarms %d, habits %d, notes %d). Nothing was touched.",
                 (int)st.card, (int)st.readOnly, st.entries, st.todos, st.alarms, st.habits, st.notes);
        return;
    }
    s_checks = s_failed = 0;
    ESP_LOGI(TAG, "selftest: start");
    char ids[3][24] = {};
    const int64_t now = nowUtc();
    check(scheduleAddEntry(now + 3 * 86400, 30, 10, "Selftest meeting", ids[0], sizeof ids[0]), "add a timed entry");
    check(scheduleAddAlarm(6, 45, 0x3E, "Selftest weekday alarm", ids[1], sizeof ids[1]), "add a weekday alarm");
    check(scheduleAddAlarm(23, 59, 0, "Selftest once alarm (çğış)", ids[2], sizeof ids[2]), "add a once alarm");
    check(scheduleStatus().entries == 1 && scheduleStatus().alarms == 2, "counts after adding");

    hb::alerts::flushNow();
    check(hb::store::exists(kEntriesPath) && hb::store::exists(kAlarmsPath), "files written");
    {
        Lock d(s_data);
        check(!s_entries->dirty && !s_alarms->dirty, "dirty marks cleared");
        check(sameAsFile(*s_entries, kEntriesPath, "entries"), "entries.json reads back identical");
        check(sameAsFile(*s_alarms, kAlarmsPath, "alarms"), "alarms.json reads back identical");
    }

    // Recovery (LESSONS C17): a power cut between remove and rename leaves only
    // the .tmp -> promoted; one before the remove leaves both -> .tmp dropped.
    const char *target = "/sd/5herbet/agenda/selftest.json";
    const char *tmp = "/sd/5herbet/agenda/selftest.json.tmp";
    const char *v1 = "{\"schema\":1,\"v\":1}";
    const char *v2 = "{\"schema\":1,\"v\":2,\"partial\":";
    hb::store::removeFile(target);
    check(hb::store::writeUnsafeForTest(tmp, v1, strlen(v1)) == ESP_OK, "stage a lone .tmp");
    hb::store::prepareDir("agenda");
    check(hb::store::exists(target) && !hb::store::exists(tmp), "lone .tmp promoted");
    check(hb::store::writeUnsafeForTest(tmp, v2, strlen(v2)) == ESP_OK, "stage a partial .tmp beside its target");
    hb::store::prepareDir("agenda");
    hb::store::Buffer buf;
    size_t len = 0;
    check(!hb::store::exists(tmp) && hb::store::readAll(target, &buf, &len) == ESP_OK && len == strlen(v1) &&
              memcmp(buf.get(), v1, len) == 0,
          "partial .tmp dropped, target intact");
    check(hb::store::removeFile(target) == ESP_OK, "remove the staged file");

    // Upcoming sees what was made; deleting removes only our ids (LESSONS C19).
    hb::json::Vec<Fired> up(8);  // PSRAM, not the main task's stack
    const size_t n = scheduleUpcoming(up.data(), up.size(), 8 * 86400);
    bool sawEntry = false;
    for (size_t i = 0; i < n; ++i) sawEntry |= strcmp(up[i].id, ids[0]) == 0;
    check(!trusted(clockSource()) || sawEntry, "the entry's reminder is upcoming");
    for (const char *id : {ids[0], ids[1], ids[2]}) check(scheduleRemove(id), "remove a record it made");
    hb::alerts::flushNow();
    check(scheduleStatus().entries == 0 && scheduleStatus().alarms == 0, "empty again");
    {
        Lock d(s_data);
        check(sameAsFile(*s_entries, kEntriesPath, "entries") && sameAsFile(*s_alarms, kAlarmsPath, "alarms"),
              "files empty again");
    }
    ESP_LOGI(TAG, "selftest: %d checks, %d failed — read the log above for any other error", s_checks, s_failed);
}

}  // namespace hb::time
