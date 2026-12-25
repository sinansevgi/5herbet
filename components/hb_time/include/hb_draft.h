#pragma once

// Drafts: a record as the fields its dialog edits (docs/apps/agenda.md
// "Dialogs", time.md "Alarm dialog"). Pure: no ESP-IDF beyond cJSON.
//
// A dialog fills a draft from a record (draftFrom…), the user edits it, and
// OK writes it back (apply…) into the record's own node — so fields the
// dialog does not show, and fields this firmware does not know, stay as they
// were. A repeat rule or reminder no preset expresses is *Custom*: while the
// draft says Custom, apply leaves it byte-for-byte (LESSONS H46).

#include <cstddef>
#include <cstdint>

#include "hb_habits.h"
#include "hb_schedule.h"

namespace hb::time {

// ---- presets -------------------------------------------------------------------

enum class RepeatPreset : uint8_t {
    None,
    Daily,
    Weekdays,     // weekly, Mon–Fri
    Weekly,       // weekly on the start's weekday
    Fortnightly,  // every 2 weeks on the start's weekday
    MonthlyDay,   // monthly on the start's month-day
    MonthlyNth,   // monthly on the start's nth weekday (5th → last)
    Yearly,
    Custom,       // anything else: kept untouched
};
constexpr int kRepeatPresets = 9;
const char *repeatPresetName(RepeatPreset p);  // "Weekdays", "Every 2 weeks", …

// What a rule anchored on `start` is, as a preset (Custom if none fits).
RepeatPreset repeatPresetOf(const Repeat &r, bool custom, const LocalDate &start);
// The rule a preset means for an entry starting on `start`.
Repeat repeatFromPreset(RepeatPreset p, const LocalDate &start, const LocalDate &until);

// Reminder presets. Timed entries: minutes before. All-day entries and to-dos:
// a day and a wall time.
enum class RemindPreset : uint8_t {
    None,
    AtStart,     // timed: 0 min before
    Min5,
    Min10,
    Min15,
    Min30,
    Hour1,
    Hour2,
    DayBefore,   // timed and all-day: the day before at 18:00 (all-day) / 09:00 (timed)
    SameDay,     // all-day and to-dos: on the day at 09:00
    Custom,
};
constexpr int kRemindPresets = 11;
const char *remindPresetName(RemindPreset p);
RemindPreset remindPresetOf(const Remind &r, bool timed);
Remind remindFromPreset(RemindPreset p, bool timed);
// The presets a dialog offers for timed / all-day records, in order.
int remindPresetsFor(bool timed, const RemindPreset **out);

// ---- entries -------------------------------------------------------------------

struct EntryDraft {
    char title[128] = {};
    bool timed = true;
    LocalDate date;
    WallMinutes start = 540;
    int32_t minutes = 60;
    int32_t days = 1;
    int16_t zone = -1;  // zone index (hb_zones.h zoneAt); -1 = home
    RepeatPreset repeat = RepeatPreset::None;
    LocalDate until;    // invalid = forever
    RemindPreset remind = RemindPreset::None;
    char location[128] = {};
    char note[512] = {};
};

// `homeZone`: kZones index of the home zone, used when the entry has none.
void draftFromEntry(const Entry &e, int16_t homeZone, EntryDraft *out);
// A new entry on `date`: timed at the next round hour if today, else 09:00.
void draftNewEntry(const LocalDate &date, WallMinutes now, bool today, int16_t homeZone, EntryDraft *out);
// A new node from a draft (caller owns it; Book::add takes it). Null on OOM.
cJSON *entryFromDraft(const EntryDraft &d);
// Writes the draft into an existing entry's node; Custom repeat / remind kept.
// Clears a pending snooze when the timing changed.
void applyEntry(cJSON *node, const EntryDraft &d);

// "This one": the occurrence originally on `original` gets an exception
// holding only what differs from the entry (moved start, title, minutes,
// remind). An existing exception for that date is replaced.
void applyOccurrence(cJSON *node, const Entry &e, const LocalDate &original, const EntryDraft &d);
// "This one" deleted: a cancel exception for `original`.
void cancelOccurrence(cJSON *node, const LocalDate &original);
// The draft of one occurrence (exception overrides applied).
void draftFromOccurrence(const Entry &e, const Occurrence &o, int16_t homeZone, const Tz &home, EntryDraft *out);

// ---- to-dos --------------------------------------------------------------------

struct TodoDraft {
    char title[128] = {};
    char list[48] = {};  // "" = Inbox
    LocalDate due;       // invalid = none
    int8_t priority = 2;
    RepeatPreset repeat = RepeatPreset::None;  // None/Daily/Weekly/MonthlyDay/Yearly/Custom
    bool fromCompletion = true;
    RemindPreset remind = RemindPreset::None;  // untimed: None/SameDay/DayBefore; timed: minutes before; Custom
    TodoTime timeKind = TodoTime::None;        // needs a due date
    WallMinutes time = 17 * 60;
    char note[512] = {};
};

void draftFromTodo(const Todo &t, TodoDraft *out);

// The same as the user sees them: text compared up to its end (a text field
// may leave bytes after the terminator), every other field by value.
bool sameDraft(const EntryDraft &a, const EntryDraft &b);
bool sameDraft(const TodoDraft &a, const TodoDraft &b);
cJSON *todoFromDraft(const TodoDraft &d);
void applyTodo(cJSON *node, const TodoDraft &d);
// Unticks a done one-off to-do.
void undoDone(cJSON *node);

// ---- alarms --------------------------------------------------------------------

enum class Tone : uint8_t { Chime, Bell, Beeps, Rising };
constexpr int kTones = 4;
const char *toneName(Tone t);  // as in the file: "chime" …
Tone toneOf(const cJSON *alarmNode);

struct AlarmDraft {
    char label[64] = {};
    WallMinutes time = 420;
    uint8_t days = 0;  // bit per tm_wday; 0 = once on `date`
    LocalDate date;
    Tone tone = Tone::Chime;
    int32_t snooze = 5;
    bool enabled = true;
};

void draftFromAlarm(const Alarm &a, AlarmDraft *out);
cJSON *alarmFromDraft(const AlarmDraft &d);
// Re-enabling or retiming clears lastFired's hold only by moving the alarm;
// a pending snooze is cleared.
void applyAlarm(cJSON *node, const AlarmDraft &d);
// A once-alarm's date: today if `time` is still ahead of `nowMinutes`, else tomorrow.
LocalDate nextOnceDate(WallMinutes time, const LocalDate &today, WallMinutes nowMinutes);

// ---- habits and notes ------------------------------------------------------------

struct HabitDraft {
    char name[64] = {};
    uint8_t days = 0x7F;
};
void draftFromHabit(const Habit &h, HabitDraft *out);
cJSON *habitFromDraft(const HabitDraft &d, const LocalDate &today);
void applyHabit(cJSON *node, const HabitDraft &d);

struct NoteDraft {
    char text[256] = {};
    bool pinned = true;
};
void draftFromNote(const Note &n, NoteDraft *out);
cJSON *noteFromDraft(const NoteDraft &d, int64_t nowUtc);
void applyNote(cJSON *node, const NoteDraft &d);

// Weekday mask helpers for the files: ["mo", "tu", …], Monday first.
void setDaysArray(cJSON *obj, const char *key, uint8_t mask);

}  // namespace hb::time
