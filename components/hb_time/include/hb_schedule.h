#pragma once

// The schedule model: Agenda entries, to-dos, clock alarms (spec:
// docs/apps/time-engine.md). Pure: no ESP-IDF beyond cJSON.
//
// Each file's parsed cJSON tree is the record of truth: every record keeps its
// own node, so fields this firmware does not know — and repeat rules it cannot
// read ("Custom", LESSONS H46) — are written back unchanged. The structs are a
// typed view, re-derived from the node after every change. Strings (id,
// title) are read from the node, never copied into the struct.
//
// Not thread-safe: the store (platform) serialises access.

#include <cstddef>
#include <cstdint>

#include "hb_calendar.h"
#include "hb_json.h"
#include "hb_recur.h"
#include "hb_tz.h"

namespace hb::time {

constexpr int kScheduleSchema = 1;

// When a record reminds (spec "Reminders").
struct Remind {
    enum class Kind : uint8_t { None, Before, DayAt };
    Kind kind = Kind::None;
    int32_t before = 0;      // Before: minutes before the start
    int16_t daysBefore = 0;  // DayAt: on the day this many days before …
    WallMinutes at = 540;    // … at this wall time (default 09:00)
};

// One change to one occurrence of a repeating entry, by its original date.
struct Exception {
    LocalDate original;
    bool cancel = false;
    LocalDate date;          // moved-to date (timed: from "start"; all-day: "moveTo"); invalid = not moved
    WallMinutes start = -1;  // timed: moved-to time
    const cJSON *node = nullptr;  // overrides: "title", "minutes", "remind"
};

struct Entry {
    cJSON *node = nullptr;
    bool ok = false;     // understood; otherwise kept but inert (logged by the store)
    bool timed = false;  // timed (start + zone + minutes) or all-day (date + days)
    LocalDate date;      // timed: the first start's date; all-day: the first day
    WallMinutes start = -1;
    int32_t minutes = 0;
    int32_t days = 1;
    int16_t zone = -1;  // zone index (hb_zones.h zoneAt); -1: none or unknown -> the home zone
    Repeat repeat;
    bool custom = false;  // "repeat" present but not understood: only the first occurrence
    Remind remind;
    int64_t lastFired = 0;  // UTC; 0 = never (set on the first trusted tick)
    int64_t snoozeUntil = 0;
    hb::json::Vec<Exception> exceptions;

    const char *id() const;
    const char *title() const;
};

// A list item's time on its due date (DECISIONS 2026-10-18): none (the date
// only), *by* a time (a deadline: overdue after it) or *at* a time (do it
// then: shown among the day's timed entries).
enum class TodoTime : uint8_t { None, By, At };

struct Todo {
    cJSON *node = nullptr;
    bool ok = false;
    LocalDate due;  // invalid = no due date (and no reminder)
    TodoTime timeKind = TodoTime::None;  // "timeKind": "by" | "at" (needs "time" and a due date)
    WallMinutes time = -1;               // "time": "17:00" — floating, like the due date
    int8_t priority = 2;  // 1 high … 3 low
    bool done = false;
    LocalDate doneDate, lastDone;
    Repeat repeat;
    LocalDate anchor;  // "repeat.anchor", default: due (keeps month-ends from drifting)
    bool custom = false;
    Remind remind;
    int64_t lastFired = 0, snoozeUntil = 0;

    const char *id() const;
    const char *title() const;
};

struct Alarm {
    cJSON *node = nullptr;
    bool ok = false;
    WallMinutes time = -1;
    uint8_t days = 0;  // weekdays (bit per tm_wday); 0 = once, on `date`
    LocalDate date;
    bool enabled = true;
    int32_t snooze = 5;  // minutes
    int64_t lastFired = 0, snoozeUntil = 0;

    const char *id() const;
    const char *title() const;  // the "label"
};

enum class Load : uint8_t {
    Ok,
    Malformed,    // not JSON or not an object: quarantine, start empty
    NewerSchema,  // a newer firmware's file: refuse, leave it alone (read-only)
};

// Ids for records that have none (written on a PC), and for new ones. The
// platform gives a random one; tests a counter.
using IdFn = void (*)(char *buf, size_t len);

// One file: "entries" in agenda/entries.json, "todos" in agenda/todos.json,
// "alarms" in time/alarms.json.
template <typename T>
class Book {
public:
    explicit Book(const char *arrayKey) : key_(arrayKey) { clear(); }

    // A record that is not an object is kept in the file and skipped.
    // Missing or duplicate ids get a fresh one (and the book turns dirty).
    Load load(const char *text, size_t len, IdFn newId);
    void clear();                    // empty, schema 1
    hb::json::Text save() const;     // pretty-printed
    bool empty() const { return items_.empty(); }
    size_t size() const { return items_.size(); }
    T &operator[](size_t i) { return items_[i]; }
    const T &operator[](size_t i) const { return items_[i]; }

    T *find(const char *id);
    const T *find(const char *id) const;
    // Takes ownership of `obj` (an object); gives it an id if it has none.
    T *add(cJSON *obj, IdFn newId);
    bool remove(const char *id);
    // After changing a record's node: re-derive its struct, mark dirty.
    void changed(T &item);

    bool dirty = false;
    bool readOnly = false;  // newer schema or unreadable: never written

private:
    const char *key_;
    hb::json::Doc root_;
    cJSON *array_ = nullptr;
    hb::json::Vec<T> items_;
};

using Entries = Book<Entry>;
using Todos = Book<Todo>;
using Alarms = Book<Alarm>;

// Re-derives the struct from its node (exposed for tests).
void parseEntry(cJSON *node, Entry *out);
void parseTodo(cJSON *node, Todo *out);
void parseAlarm(cJSON *node, Alarm *out);
// Fills `out` from a "repeat" object. False when it holds anything not
// understood (the rule is then Custom).
bool parseRepeat(const cJSON *obj, Repeat *out);

// A zone by index (hb_zones.h zoneAt), or the home zone for -1.
void zoneRules(int16_t zone, const Tz &home, Tz *out);

// One occurrence of an entry, exceptions applied.
struct Occurrence {
    LocalDate original;  // the rule's date (the exception key)
    LocalDate date;      // where it happens (moved or not)
    int64_t startUtc = 0;  // timed: the start; all-day: home-zone midnight of `date`
    int64_t endUtc = 0;
    const cJSON *override = nullptr;  // the exception's node, if any
    const char *title = nullptr;
    Remind remind;
};

// The entry's occurrences that start on a date in [from, to] (dates in the
// entry's own frame: its zone for timed, floating for all-day), appended to
// `out` in start order. Moved occurrences appear where they moved to.
void expand(const Entry &e, const LocalDate &from, const LocalDate &to, const Tz &home,
            hb::json::Vec<Occurrence> *out);

// Mutations that keep node and struct together.
void setLastFired(cJSON *node, int64_t utc);
void setSnooze(cJSON *node, int64_t utc);  // 0 clears
// Ticks a to-do off on `today`: a repeating one moves its due date
// (LESSONS H46: from completion or from the due date); otherwise done.
void markDone(Todos &book, Todo &t, const LocalDate &today);

}  // namespace hb::time
