#pragma once

// The schedule store — hb_time's platform half for entries, to-dos and alarms
// (spec docs/apps/time-engine.md "Stores"; LESSONS C17–C19, H43, H44). No
// logic here: the model is hb_schedule.h, the decision hb_remind.h.
//
// Files: /sd/5herbet/agenda/entries.json, agenda/todos.json, agenda/habits.json,
// agenda/notes.json, time/alarms.json, time/state.json (world clock, timers).
// Mutations change memory, mark dirty and wake the daemon; the daemon's flush
// hook writes (never the UI task). Lock order everywhere: flush, then data.
// Every function is safe before scheduleStart() (empty answers).

#include <cstddef>
#include <cstdint>

#include "hb_draft.h"
#include "hb_remind.h"
#include "hb_timers.h"

namespace hb::time {

// Boot step 5 (PROJECT.md §4.4): after the card is mounted (or found absent),
// before hb::alerts::start(). Prepares the directories (recovery pass),
// loads the files and registers the daemon hooks.
void scheduleStart();

// Where alerts go (main wires the shell): called on the daemon task with
// copies, no lock held. Rings one by one; misses as one summary.
using AlertSink = void (*)(const Fired *ring, size_t ringCount, const Fired *missed, size_t missedCount);
void setAlertSink(AlertSink sink);

// From an alert. False when the record is gone.
bool scheduleSnooze(const Fired &f, int minutes);
bool scheduleDismiss(const Fired &f);

struct ScheduleStatus {
    int entries = 0, todos = 0, alarms = 0, habits = 0, notes = 0;
    bool card = false;      // the files are on a card
    bool readOnly = false;  // a file is newer or unreadable: not written
    bool unsaved = false;   // a change could not be written
};
ScheduleStatus scheduleStatus();

// ---- for the apps (M6) ------------------------------------------------------------

// Called after every change made through this API, and after a zone change,
// on the changing task (the LVGL task, the console, the daemon). Keep it to
// setting a flag: a view rebuilds from its own LVGL timer. At most eight.
using ScheduleListener = void (*)();
void onScheduleChange(ScheduleListener fn);

// Read access: fn runs on the caller's task with the data lock held and must
// copy what it needs (hb_agenda_query does) and not call back into the store.
struct Books {
    const Entries *entries;
    const Todos *todos;
    const Alarms *alarms;
    const Habits *habits;
    const Notes *notes;
    const TimeState *timers;  // world clock choices, countdown, pomodoro, stopwatch
    Tz home;
    int16_t homeZone;  // kZones index, -1 if not in the list
    int64_t now;       // UTC
    LocalDate today;   // in the home zone
    bool trusted;      // the clock
};
void scheduleRead(void (*fn)(const Books &b, void *ctx), void *ctx);

// Mutations. False when the record is gone, its file is read-only (newer
// firmware or unreadable), or memory ran out. A new or edited record "has
// seen now": reminder instants already past never ring for it (the same rule
// as a new record, spec "Reminders").
bool scheduleNewEntry(const EntryDraft &d, char *id, size_t idLen);
bool scheduleEditEntry(const char *id, const EntryDraft &d);
bool scheduleEditOccurrence(const char *id, const LocalDate &original, const EntryDraft &d);
bool scheduleCancelOccurrence(const char *id, const LocalDate &original);
bool scheduleNewTodo(const TodoDraft &d, char *id, size_t idLen);
bool scheduleEditTodo(const char *id, const TodoDraft &d);
// Ticks a to-do off today (a repeating one moves its due date), or unticks a
// done one-off.
bool scheduleTickTodo(const char *id, bool done);
bool scheduleNewAlarm(const AlarmDraft &d, char *id, size_t idLen);
bool scheduleEditAlarm(const char *id, const AlarmDraft &d);
bool scheduleEnableAlarm(const char *id, bool enabled);
bool scheduleNewHabit(const HabitDraft &d, char *id, size_t idLen);
bool scheduleEditHabit(const char *id, const HabitDraft &d);
bool scheduleTickHabit(const char *id, const LocalDate &day, bool done);
bool scheduleNewNote(const NoteDraft &d, char *id, size_t idLen);
bool scheduleEditNote(const char *id, const NoteDraft &d);
// Changes time/state.json: fn runs with the data lock held (no calls back
// into the store), gets `now` (UTC s) and today (home zone). False when the
// file is read-only.
bool scheduleEditTimers(void (*fn)(TimeState &s, int64_t now, const LocalDate &today, void *ctx), void *ctx);

// For the console and self-test. A timed entry
// starting at `startUtc` in the home zone; an alarm at hh:mm, on `days`
// (bit per tm_wday) or once (next hh:mm). `id` receives the new id.
bool scheduleAddEntry(int64_t startUtc, int minutes, int remindBefore, const char *title, char *id, size_t idLen);
bool scheduleAddAlarm(int hour, int minute, uint8_t days, const char *label, char *id, size_t idLen);
bool scheduleRemove(const char *id);  // any kind of record
// A file (a memo's card path) attached to an entry or to-do, or unlinked from
// it (the file itself stays); hb_attach.h. Timing is untouched, so nothing
// re-arms. False when the item is gone or read-only, or attach was refused.
bool scheduleAttachFile(const char *id, const char *path);
bool scheduleDetachFile(const char *id, const char *path);
size_t scheduleUpcoming(Fired *out, size_t max, int64_t horizonS);
// The next instant anything rings — reminders, alarms, the countdown, the
// pomodoro — within `horizonS`, or 0. For the RTC wake (hb_power_plan.h).
int64_t scheduleNextDue(int64_t horizonS);
// Calls fn for every record (on the caller's task, data lock held: fn must
// not call back into the store).
void scheduleForEach(void (*fn)(const char *kind, const char *id, const char *title, bool ok));

// Behind /sd/5herbet/SELFTEST (PROJECT.md §9): refuses unless every schedule
// file is empty, and says why (LESSONS C19). Logs each check; the log is the
// result, not the tally (LESSONS C20).
void scheduleSelfTest();

}  // namespace hb::time
