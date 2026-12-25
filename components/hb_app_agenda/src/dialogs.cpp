// Agenda: the entry and go-to dialogs (docs/apps/agenda.md "Dialogs"). The
// entry dialog edits a draft (PSRAM); OK applies it in one store mutation,
// Esc discards it. Its rows depend on two choices (timed / all-day,
// repeating or not), so it is rebuilt when either changes.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <strings.h>

#include "agenda_ui.h"
#include "hb_attach.h"
#include "hb_dialog.h"
#include "hb_keymap.h"
#include "hb_zones.h"

namespace hb::app::agenda {

using namespace hb::keymap;
using namespace hb::time;

enum class Mode : uint8_t { New, All, One };

static EntryDraft *s_entry = nullptr;
static char s_id[24] = {};
static LocalDate s_original;
static Mode s_mode = Mode::New;
static int16_t s_homeZone = -1;
static int s_focusField = 0;  // which field to focus after a rebuild (0 = the title)
static LocalDate s_goto;

static TodoDraft *s_todo = nullptr;
static bool s_todoNew = true;

// The open item's attached memos (hb_attach.h), copied when it is loaded.
struct Files {
    int count = 0;
    char path[kMaxFiles][kMaxFilePath + 1] = {};
};
static Files *s_files = nullptr;  // PSRAM
// The drafts as loaded: Play / Record memo save only a changed dialog, so an
// unchanged one writes nothing just before the memo is read (DECISIONS
// 2026-12-20: a read during a store flush can fail).
static EntryDraft *s_entryWas = nullptr;
static TodoDraft *s_todoWas = nullptr;

void allocDrafts()
{
    void *mem = cJSON_malloc(sizeof(EntryDraft));
    s_entry = mem ? new (mem) EntryDraft() : nullptr;
    mem = cJSON_malloc(sizeof(TodoDraft));
    s_todo = mem ? new (mem) TodoDraft() : nullptr;
    mem = cJSON_malloc(sizeof(Files));
    s_files = mem ? new (mem) Files() : nullptr;
    mem = cJSON_malloc(sizeof(EntryDraft));
    s_entryWas = mem ? new (mem) EntryDraft() : nullptr;
    mem = cJSON_malloc(sizeof(TodoDraft));
    s_todoWas = mem ? new (mem) TodoDraft() : nullptr;
}

static void rememberDrafts()
{
    if (s_entryWas != nullptr && s_entry != nullptr) memcpy(s_entryWas, s_entry, sizeof *s_entry);
    if (s_todoWas != nullptr && s_todo != nullptr) memcpy(s_todoWas, s_todo, sizeof *s_todo);
}
static bool draftChanged(bool todo)
{
    if (todo) return s_todoWas == nullptr || !sameDraft(*s_todoWas, *s_todo);
    return s_entryWas == nullptr || !sameDraft(*s_entryWas, *s_entry);
}

static void copyFiles(const cJSON *node)
{
    if (s_files == nullptr) return;
    s_files->count = 0;
    const int n = fileCount(node);
    for (int i = 0; i < n && s_files->count < kMaxFiles; ++i) {
        const char *p = fileAt(node, i);
        if (p != nullptr) snprintf(s_files->path[s_files->count++], kMaxFilePath + 1, "%s", p);
    }
}
static void clearFiles()
{
    if (s_files != nullptr) s_files->count = 0;
}

// Runs fn after the current event: a choice's handler must not delete its
// own dialog while it is still running.
static void later(void (*fn)()) { lv_async_call([](void *p) { reinterpret_cast<void (*)()>(p)(); }, (void *)fn); }

static void notSaved() { hb::shell::toast("Not saved - the file is read-only or the entry is gone"); }

static void openEntry();
static void reopenEntry(int focus)
{
    s_focusField = focus;
    later(openEntry);
}

static const char *const kDurNames[] = {"15 min", "30 min", "45 min", "1 h", "1 h 30", "2 h", "3 h", "4 h"};
static const int32_t kDurMin[] = {15, 30, 45, 60, 90, 120, 180, 240};
constexpr int kDurPresets = 8;
static char s_durCustom[24];

static const char *s_repeatNames[kRepeatPresets];
static RepeatPreset s_repeatValues[kRepeatPresets];
static const char *s_remindNames[kRemindPresets];
static RemindPreset s_remindValues[kRemindPresets];

static void entryDone(bool ok)
{
    if (!ok) return;
    EntryDraft &d = *s_entry;
    if (d.title[0] == '\0') {
        hb::shell::toast("An entry needs a title");
        reopenEntry(0);
        return;
    }
    bool saved = false;
    switch (s_mode) {
        case Mode::New: saved = scheduleNewEntry(d, nullptr, 0); break;
        case Mode::All: saved = scheduleEditEntry(s_id, d); break;
        case Mode::One: saved = scheduleEditOccurrence(s_id, s_original, d); break;
    }
    if (!saved) notSaved();
    else {
        g.focus = d.date;
        requestRebuild();
    }
}

static void askDelete(const char *title, bool repeating);

// ---- memos (DECISIONS 2026-12-20) -------------------------------------------------------------
// Play and Record memo keep the dialog's changes (saved as OK does), then
// act; Remove discards them, as Delete does.

static bool s_memoTodo = false;  // the open dialog is a to-do's
static int s_memoIndex = -1;     // -1: record a new one
static char s_memoPath[kMaxFilePath + 1];

static void memoName(const char *path, char *out, size_t n)
{
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    size_t len = strlen(name);
    if (len > 4 && strcasecmp(name + len - 4, ".wav") == 0) len -= 4;
    snprintf(out, n, "%.*s", (int)len, name);
}

static void memoAct(void *p)
{
    const char *title = s_memoTodo ? s_todo->title : s_entry->title;
    if (title[0] == '\0') {
        hb::shell::toast(s_memoTodo ? "An item needs a title" : "An entry needs a title");
        return;
    }
    s_memoIndex = (int)(intptr_t)p;
    if (s_memoIndex >= 0) snprintf(s_memoPath, sizeof s_memoPath, "%s", s_files->path[s_memoIndex]);
    hb::dialog::close(draftChanged(s_memoTodo));  // changes are saved, as OK does
    later([] {
        if (s_memoIndex >= 0) {
            if (g_memo.play != nullptr) g_memo.play(s_memoPath);
        } else if (g_memo.recordFor != nullptr && g_memo.recordFor(s_id)) {
            requestRebuild();
        }
    });
}

static void askRemoveMemo(void *)
{
    lv_obj_t *body = hb::dialog::open("Remove a memo", 720);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "", "The memo stays in Record; only its link here goes.");
    for (int i = 0; i < s_files->count; ++i) {
        char name[96];
        memoName(s_files->path[i], name, sizeof name);
        hb::dialog::addAction(body, "", name, [](void *p) {
            const int i = (int)(intptr_t)p;
            hb::dialog::close(false);
            if (scheduleDetachFile(s_id, s_files->path[i])) {
                hb::shell::toast("Removed - the memo stays in Record");
                requestRebuild();
            } else {
                notSaved();
            }
        }, (void *)(intptr_t)i);
    }
    hb::dialog::addAction(body, "", "Cancel (Esc)", [](void *) { hb::dialog::close(false); }, nullptr);
}

static void addMemoRows(lv_obj_t *body, bool todo)
{
    s_memoTodo = todo;
    if (s_files == nullptr || g_memo.play == nullptr) return;
    for (int i = 0; i < s_files->count; ++i) {
        char name[96], text[112];
        memoName(s_files->path[i], name, sizeof name);
        snprintf(text, sizeof text, LV_SYMBOL_PLAY "  %s", name);
        hb::dialog::addAction(body, i == 0 ? "Memos" : "", text, memoAct, (void *)(intptr_t)i);
    }
    hb::dialog::addAction(body, s_files->count == 0 ? "Memos" : "", "Record memo  (Alt+M stops)", memoAct, (void *)(intptr_t)-1);
    if (s_files->count > 0) hb::dialog::addAction(body, "", "Remove a memo...", askRemoveMemo, nullptr);
}

static void openEntry()
{
    EntryDraft &d = *s_entry;
    const char *title = s_mode == Mode::New ? "New entry" : s_mode == Mode::One ? "Edit this one" : "Edit entry";
    lv_obj_t *body = hb::dialog::open(title, 900, entryDone);
    // Focus stops to return to after a rebuild: a text area, or a choice's box
    // (the parent of the value label addChoice returns).
    lv_obj_t *fields[4] = {};
    fields[0] = hb::dialog::addText(body, "Title", d.title, sizeof d.title, false);
    if (s_mode != Mode::One) {
        static const char *const kKinds[] = {"Timed", "All day"};
        fields[1] = lv_obj_get_parent(hb::dialog::addChoice(body, "Kind", kKinds, 2, d.timed ? 0 : 1, [](int32_t i) {
            s_entry->timed = i == 0;
            // A reminder preset of the other shape means nothing here.
            const RemindPreset *list;
            const int n = remindPresetsFor(s_entry->timed, &list);
            bool fits = false;
            for (int k = 0; k < n; ++k) fits |= list[k] == s_entry->remind;
            if (!fits) s_entry->remind = RemindPreset::None;
            reopenEntry(1);
        }));
    }
    hb::dialog::addDate(body, d.timed ? "Date" : "First day", &d.date);
    if (d.timed) {
        hb::dialog::addTime(body, "Time", &d.start);
        static const char *names[kDurPresets + 1];
        int sel = -1;
        for (int i = 0; i < kDurPresets; ++i) {
            names[i] = kDurNames[i];
            if (kDurMin[i] == d.minutes) sel = i;
        }
        int count = kDurPresets;
        if (sel < 0) {  // a length no preset has: offered as it is
            snprintf(s_durCustom, sizeof s_durCustom, "%ld min", (long)d.minutes);
            names[kDurPresets] = s_durCustom;
            sel = count++;
        }
        hb::dialog::addChoice(body, "Duration", names, count, sel, [](int32_t i) {
            if (i < kDurPresets) s_entry->minutes = kDurMin[i];
        });
        if (const Zone *zz = zoneAt(d.zone); zz != nullptr && d.zone != s_homeZone) {
            char z[64];
            snprintf(z, sizeof z, "%s time (%s)", zz->city, zz->iana);
            hb::dialog::addInfo(body, "Zone", z);
        }
    } else {
        hb::dialog::addNumber(body, "Days", &d.days, 1, 60, "days");
    }
    if (s_mode != Mode::One) {
        int count = 0, sel = 0;
        for (int i = 0; i < kRepeatPresets; ++i) {
            const auto p = (RepeatPreset)i;
            if (p == RepeatPreset::Custom && d.repeat != RepeatPreset::Custom) continue;
            if (p == d.repeat) sel = count;
            s_repeatValues[count] = p;
            s_repeatNames[count++] = repeatPresetName(p);
        }
        fields[2] = lv_obj_get_parent(hb::dialog::addChoice(body, "Repeat", s_repeatNames, count, sel, [](int32_t i) {
            const bool was = s_entry->repeat != RepeatPreset::None;
            s_entry->repeat = s_repeatValues[i];
            if (was != (s_entry->repeat != RepeatPreset::None)) reopenEntry(2);
        }));
        if (d.repeat != RepeatPreset::None && d.repeat != RepeatPreset::Custom) {
            static const char *const kUntil[] = {"Forever", "Until a date"};
            fields[3] = lv_obj_get_parent(
                hb::dialog::addChoice(body, "Ends", kUntil, 2, d.until.valid() ? 1 : 0, [](int32_t i) {
                    s_entry->until = i == 0 ? LocalDate{} : addDays(s_entry->date, 90);
                    reopenEntry(3);
                }));
            if (d.until.valid()) hb::dialog::addDate(body, "Last day", &d.until);
        } else if (d.repeat == RepeatPreset::Custom) {
            hb::dialog::addInfo(body, "", "A rule written by hand - kept as it is.");
        }
    }
    const RemindPreset *list;
    const int n = remindPresetsFor(d.timed, &list);
    int count = 0, rsel = 0;
    for (int i = 0; i < n; ++i) {
        if (list[i] == d.remind) rsel = count;
        s_remindValues[count] = list[i];
        s_remindNames[count++] = remindPresetName(list[i]);
    }
    if (d.remind == RemindPreset::Custom) {
        rsel = count;
        s_remindValues[count] = RemindPreset::Custom;
        s_remindNames[count++] = "Custom (as written)";
    }
    hb::dialog::addChoice(body, "Remind", s_remindNames, count, rsel,
                          [](int32_t i) { s_entry->remind = s_remindValues[i]; });
    hb::dialog::addText(body, "Location", d.location, sizeof d.location, false);
    hb::dialog::addText(body, "Note", d.note, sizeof d.note, false);
    if (s_mode != Mode::New) addMemoRows(body, false);
    if (s_mode != Mode::New) {
        hb::dialog::addButton("[Ctrl+X] Delete", [](void *) { askDelete(s_entry->title, s_mode == Mode::One); },
                              nullptr);
        hb::dialog::setKeyHandler([](uint32_t c, uint8_t m) {
            if (m != kCtrl || c != 'x') return false;
            later([] { askDelete(s_entry->title, s_mode == Mode::One); });
            return true;
        });
    }
    hb::dialog::focus(fields[s_focusField] ? fields[s_focusField] : fields[0]);
    s_focusField = 0;
}

void newEntry(const LocalDate &day)
{
    struct Ctx {
        LocalDate day;
    } ctx{day};
    scheduleRead(
        [](const Books &b, void *p) {
            s_homeZone = b.homeZone;
            const auto *c = static_cast<Ctx *>(p);
            draftNewEntry(c->day, homeWall(b.now, b.home), c->day == b.today, b.homeZone, s_entry);
        },
        &ctx);
    s_mode = Mode::New;
    clearFiles();
    s_id[0] = '\0';
    s_focusField = 0;
    openEntry();
}

// Loads the draft of the whole entry (All) or of one occurrence (One).
static bool load(Mode mode)
{
    struct Ctx {
        Mode mode;
        bool found;
    } ctx{mode, false};
    scheduleRead(
        [](const Books &b, void *p) {
            auto *c = static_cast<Ctx *>(p);
            s_homeZone = b.homeZone;
            const Entry *e = b.entries->find(s_id);
            if (e == nullptr) return;
            copyFiles(e->node);  // a repeating entry's memos are the whole entry's
            if (c->mode == Mode::All) {
                draftFromEntry(*e, b.homeZone, s_entry);
                c->found = true;
                return;
            }
            // The occurrence may have moved: search a window around its rule date.
            hb::json::Vec<Occurrence> occ;
            expand(*e, addDays(s_original, -400), addDays(s_original, 400), b.home, &occ);
            for (const Occurrence &o : occ) {
                if (o.original != s_original) continue;
                draftFromOccurrence(*e, o, b.homeZone, b.home, s_entry);
                c->found = true;
            }
        },
        &ctx);
    if (!ctx.found) hb::shell::toast("That entry is gone");
    return ctx.found;
}

static void openOne(void *)
{
    if (!load(Mode::One)) return;
    rememberDrafts();
    s_mode = Mode::One;
    openEntry();
}

static void openAll(void *)
{
    if (!load(Mode::All)) return;
    rememberDrafts();
    s_mode = Mode::All;
    openEntry();
}

void editRow(const AgendaRow &r)
{
    if (r.kind == AgendaRow::Kind::Todo) {
        editTodo(r.id);
        return;
    }
    snprintf(s_id, sizeof s_id, "%s", r.id);
    s_original = r.original;
    s_focusField = 0;
    if (!r.repeating || r.custom) {
        openAll(nullptr);
        return;
    }
    // A repeating entry: this occurrence, or the whole series? (agenda.md)
    lv_obj_t *body = hb::dialog::open("A repeating entry", 640);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "", r.title);
    hb::dialog::addAction(body, "", "Change this one", openOne, nullptr);
    hb::dialog::addAction(body, "", "Change all of them", openAll, nullptr);
}

// ---- delete -------------------------------------------------------------------------------------

static void deleteAll(void *)
{
    hb::dialog::close(false);
    if (!scheduleRemove(s_id)) notSaved();
    else requestRebuild();
}

static void deleteOne(void *)
{
    hb::dialog::close(false);
    if (!scheduleCancelOccurrence(s_id, s_original)) notSaved();
    else requestRebuild();
}

static void askDelete(const char *title, bool repeating)
{
    lv_obj_t *body = hb::dialog::open("Delete?", 640);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "", title);
    if (repeating) {
        hb::dialog::addAction(body, "", "Delete this one", deleteOne, nullptr);
        hb::dialog::addAction(body, "", "Delete all of them", deleteAll, nullptr);
    } else {
        hb::dialog::addAction(body, "", "Delete", deleteAll, nullptr);
    }
}

void deleteRow(const AgendaRow &r)
{
    snprintf(s_id, sizeof s_id, "%s", r.id);
    s_original = r.original;
    askDelete(r.title, r.kind == AgendaRow::Kind::Entry && r.repeating && !r.custom);
}

// ---- the list item dialog (DECISIONS 2026-10-18: items may carry a time) ------------------------

static const RepeatPreset kTodoRepeat[] = {RepeatPreset::None, RepeatPreset::Daily, RepeatPreset::Weekly,
                                           RepeatPreset::MonthlyDay, RepeatPreset::Yearly, RepeatPreset::Custom};
static const char *const kTodoRepeatNames[] = {"None", "Daily", "Weekly", "Monthly", "Yearly", "Custom (as written)"};
static const char *const kTimeKinds[] = {"Any time that day", "By a time", "At a time"};

static void openTodo();

static void reopenTodo(int focus)
{
    s_focusField = focus;
    later(openTodo);
}

static void todoDone(bool ok)
{
    if (!ok) return;
    if (s_todo->title[0] == '\0') {
        hb::shell::toast("An item needs a title");
        reopenTodo(0);
        return;
    }
    if (!(s_todoNew ? scheduleNewTodo(*s_todo, nullptr, 0) : scheduleEditTodo(s_id, *s_todo)))
        hb::shell::toast("Not saved - the list file is read-only or the item is gone");
    else
        requestRebuild();
}

static void openTodo()
{
    TodoDraft &d = *s_todo;
    const bool timed = d.due.valid() && d.timeKind != TodoTime::None;
    lv_obj_t *body = hb::dialog::open(s_todoNew ? "New item" : "Edit item", 900, todoDone);
    lv_obj_t *fields[4] = {};
    fields[0] = hb::dialog::addText(body, "Title", d.title, sizeof d.title, false);
    hb::dialog::addText(body, "List (empty = Inbox)", d.list, sizeof d.list, false);
    static const char *const kDue[] = {"No due date", "On a date"};
    fields[1] = lv_obj_get_parent(hb::dialog::addChoice(body, "Due", kDue, 2, d.due.valid() ? 1 : 0, [](int32_t i) {
        s_todo->due = i == 0 ? LocalDate{} : g.today;
        reopenTodo(1);
    }));
    if (d.due.valid()) {
        hb::dialog::addDate(body, "Due date", &d.due);
        fields[2] = lv_obj_get_parent(
            hb::dialog::addChoice(body, "Time", kTimeKinds, 3, (int)d.timeKind, [](int32_t i) {
                const bool was = s_todo->timeKind != TodoTime::None;
                s_todo->timeKind = (TodoTime)i;
                // Reminder presets differ for timed and untimed items.
                if (was != (i != 0)) s_todo->remind = RemindPreset::None;
                reopenTodo(2);  // the time row appears, goes, or is relabelled (Deadline / At)
            }));
        if (timed) hb::dialog::addTime(body, d.timeKind == TodoTime::By ? "Deadline" : "At", &d.time);
    }
    static const char *const kPrio[] = {"High", "Normal", "Low"};
    hb::dialog::addChoice(body, "Priority", kPrio, 3, d.priority - 1,
                          [](int32_t i) { s_todo->priority = (int8_t)(i + 1); });
    if (d.due.valid()) {
        int sel = 0;
        for (int i = 0; i < 6; ++i)
            if (kTodoRepeat[i] == d.repeat) sel = i;
        fields[3] = lv_obj_get_parent(hb::dialog::addChoice(
            body, "Repeat", kTodoRepeatNames, d.repeat == RepeatPreset::Custom ? 6 : 5, sel, [](int32_t i) {
                const bool was = s_todo->repeat != RepeatPreset::None;
                s_todo->repeat = kTodoRepeat[i];
                if (was != (s_todo->repeat != RepeatPreset::None)) reopenTodo(3);
            }));
        if (d.repeat != RepeatPreset::None && d.repeat != RepeatPreset::Custom) {
            static const char *const kFrom[] = {"When I tick it", "From the due date"};
            hb::dialog::addChoice(body, "Next one counts", kFrom, 2, d.fromCompletion ? 0 : 1,
                                  [](int32_t i) { s_todo->fromCompletion = i == 0; });
        }
        // Timed: minutes before the time; untimed: on the day / the day before.
        const RemindPreset *list;
        const int n = remindPresetsFor(timed, &list);
        int count = 0, rsel = 0;
        for (int i = 0; i < n; ++i) {
            if (list[i] == d.remind) rsel = count;
            s_remindValues[count] = list[i];
            s_remindNames[count++] = remindPresetName(list[i]);
        }
        if (d.remind == RemindPreset::Custom) {
            rsel = count;
            s_remindValues[count] = RemindPreset::Custom;
            s_remindNames[count++] = "Custom (as written)";
        }
        hb::dialog::addChoice(body, "Remind", s_remindNames, count, rsel,
                              [](int32_t i) { s_todo->remind = s_remindValues[i]; });
    }
    hb::dialog::addText(body, "Note", d.note, sizeof d.note, false);
    if (!s_todoNew) addMemoRows(body, true);
    if (!s_todoNew) {
        hb::dialog::addButton("[Ctrl+X] Delete", [](void *) { askDelete(s_todo->title, false); }, nullptr);
        hb::dialog::setKeyHandler([](uint32_t c, uint8_t m) {
            if (m != kCtrl || c != 'x') return false;
            later([] { askDelete(s_todo->title, false); });
            return true;
        });
    }
    hb::dialog::focus(fields[s_focusField] ? fields[s_focusField] : fields[0]);
    s_focusField = 0;
}

void newTodo()
{
    *s_todo = TodoDraft{};
    // A new item goes into the list in view.
    if (g.view == View::Lists && g.list >= 0) snprintf(s_todo->list, sizeof s_todo->list, "%s", g.lists[g.list]);
    // From a day page: due that day.
    if (g.view == View::Day) s_todo->due = g.focus;
    s_todoNew = true;
    clearFiles();
    s_id[0] = '\0';
    s_focusField = 0;
    openTodo();
}

void editTodo(const char *id)
{
    snprintf(s_id, sizeof s_id, "%s", id);
    bool found = false;
    scheduleRead(
        [](const Books &b, void *p) {
            const Todo *t = b.todos->find(s_id);
            if (t == nullptr) return;
            draftFromTodo(*t, s_todo);
            copyFiles(t->node);
            *static_cast<bool *>(p) = true;
        },
        &found);
    if (!found) {
        hb::shell::toast("That item is gone");
        return;
    }
    s_todoNew = false;
    s_focusField = 0;
    rememberDrafts();
    openTodo();
}

// ---- go to ----------------------------------------------------------------------------------------

void goToDate()
{
    s_goto = g.focus.valid() ? g.focus : g.today;
    lv_obj_t *body = hb::dialog::open("Go to date", 760, [](bool ok) {
        if (!ok) return;
        g.focus = s_goto;
        rebuild();
    });
    hb::dialog::focus(hb::dialog::addDate(body, "Date", &s_goto));
}

}  // namespace hb::app::agenda
