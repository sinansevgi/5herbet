// Habits: daily habits, the last seven days and the streak
// (docs/apps/habits.md). Rebuilt from copies whenever the store changes.

#include "hb_app_habits.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>

#include "hb_dialog.h"
#include "hb_draft.h"
#include "hb_focus.h"
#include "hb_icons.h"
#include "hb_keymap.h"
#include "hb_schedule_store.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::app::habits {

using namespace hb::keymap;
using namespace hb::time;
using hb::theme::Font;
using hb::widgets::label;
using hb::widgets::plainBox;

enum Kind : uint8_t { kHabit, kEmpty };

// One habit, copied for drawing.
struct Row {
    char id[24];
    char name[64];
    uint8_t days;
    bool due[7], done[7];  // the last seven days, oldest first (6 = today)
    int streak;
};

static lv_obj_t *s_root = nullptr, *s_page = nullptr;
static hb::json::Vec<Row> *s_rows = nullptr;
static hb::focus::List *s_focus = nullptr;
static HabitDraft *s_draft = nullptr;
static LocalDate s_today;
static std::atomic<bool> s_changed{true};
static bool s_visible = false;
static bool s_rebuildPending = false;
static char s_id[24] = {};
static bool s_new = true;

static void rebuild();

static void requestRebuild()
{
    s_changed = true;
    if (!s_visible || s_rebuildPending) return;
    s_rebuildPending = true;
    lv_async_call(
        [](void *) {
            s_rebuildPending = false;
            if (s_visible && s_changed) rebuild();
        },
        nullptr);
}

static void read(const Books &b, void *)
{
    s_today = b.today;
    s_rows->clear();
    for (size_t i = 0; b.habits != nullptr && i < b.habits->size(); ++i) {
        const Habit &h = (*b.habits)[i];
        Row r{};
        copyUtf8(r.id, sizeof r.id, h.id());
        copyUtf8(r.name, sizeof r.name, h.title());
        r.days = h.days;
        for (int k = 0; k < 7; ++k) {
            const LocalDate d = addDays(b.today, k - 6);
            r.due[k] = habitDue(h, d);
            r.done[k] = habitDone(h, d);
        }
        r.streak = habitStreak(h, b.today);
        s_rows->push_back(r);
    }
}

static void build()
{
    static const char *const kDays[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    const int w = lv_obj_get_content_width(s_root), h = lv_obj_get_content_height(s_root);
    lv_obj_t *col = plainBox(s_page);
    lv_obj_set_pos(col, 16, 8);
    lv_obj_set_size(col, w - 32, h - 16);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 6, 0);
    lv_obj_add_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(col, LV_DIR_VER);
    hb::theme::scrollable(col);
    label(col, "Habits", Font::Heading);

    // Day names over the seven cells, today last.
    lv_obj_t *hdr = plainBox(col);
    lv_obj_set_size(hdr, w - 32, 24);
    for (int k = 0; k < 7; ++k) {
        lv_obj_t *l = label(hdr, k == 6 ? "Today" : kDays[weekday(addDays(s_today, k - 6))], Font::Fine, true);
        lv_obj_set_pos(l, 380 + k * 64, 0);
    }
    if (s_rows->empty()) {
        lv_obj_t *o = plainBox(col);
        lv_obj_set_size(o, w - 32, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(o, 8, 0);
        label(o, "No habits yet. Ctrl+N adds one - then tick it here or on the dashboard.", Font::Body, true);
        s_focus->add(o, kEmpty);
    }
    for (size_t i = 0; i < s_rows->size(); ++i) {
        const Row &r = (*s_rows)[i];
        lv_obj_t *o = plainBox(col);
        lv_obj_set_size(o, w - 32, 64);
        lv_obj_set_style_pad_hor(o, 8, 0);
        lv_obj_t *name = label(o, r.name, Font::Title);
        lv_obj_set_width(name, 350);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);
        for (int k = 0; k < 7; ++k) {
            if (!r.due[k]) continue;  // not due: blank
            lv_obj_t *cell = hb::widgets::checkbox(o, r.done[k], 44);
            lv_obj_set_style_border_width(cell, 2, 0);
            lv_obj_align(cell, LV_ALIGN_LEFT_MID, 372 + k * 64, 0);
            // A tap ticks that day (the last week only).
            lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(
                cell,
                [](lv_event_t *e) {
                    const int v = (int)(intptr_t)lv_event_get_user_data(e);
                    const size_t hi = (size_t)(v / 8);
                    const int k = v % 8;
                    if (hi >= s_rows->size()) return;
                    const Row &h = (*s_rows)[hi];
                    scheduleTickHabit(h.id, addDays(s_today, k - 6), !h.done[k]);
                    requestRebuild();
                },
                LV_EVENT_CLICKED, (void *)(intptr_t)(i * 8 + (size_t)k));
        }
        char st[24];
        snprintf(st, sizeof st, "%d day%s", r.streak, r.streak == 1 ? "" : "s");
        lv_obj_t *s = label(o, st, Font::Body, true);
        lv_obj_align(s, LV_ALIGN_RIGHT_MID, -8, 0);
        s_focus->add(o, kHabit, (int)i);
    }
}

static void rebuild()
{
    if (s_root == nullptr) return;
    s_changed = false;
    char keepId[24] = {};
    if (const hb::focus::Item *it = s_focus->focused(); it != nullptr && it->kind == kHabit &&
                                                         it->index < (int)s_rows->size())
        snprintf(keepId, sizeof keepId, "%s", (*s_rows)[(size_t)it->index].id);
    scheduleRead(read, nullptr);
    if (s_page != nullptr) lv_obj_delete(s_page);
    s_focus->clear();
    lv_obj_update_layout(s_root);
    s_page = plainBox(s_root);
    lv_obj_set_size(s_page, LV_PCT(100), LV_PCT(100));
    build();
    int target = 0;
    for (size_t i = 0; i < s_focus->size() && keepId[0]; ++i)
        if ((*s_focus)[i].kind == kHabit && strcmp((*s_rows)[(size_t)(*s_focus)[i].index].id, keepId) == 0)
            target = (int)i;
    s_focus->focus(target);
}

// ---- the dialog -----------------------------------------------------------------------------

static void deleteNow(void *)
{
    hb::dialog::close(false);
    if (!scheduleRemove(s_id)) hb::shell::toast("Not deleted - the habits file is read-only");
    else requestRebuild();
}

static void askDelete(const char *name)
{
    lv_obj_t *body = hb::dialog::open("Delete?", 640);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "", name);
    hb::dialog::addInfo(body, "", "Its history goes with it.");
    hb::dialog::addAction(body, "", "Delete", deleteNow, nullptr);
}

static void dialogDone(bool ok)
{
    if (!ok) return;
    if (s_draft->name[0] == '\0') {
        hb::shell::toast("A habit needs a name");
        return;
    }
    if (s_draft->days == 0) s_draft->days = 0x7F;
    if (!(s_new ? scheduleNewHabit(*s_draft, nullptr, 0) : scheduleEditHabit(s_id, *s_draft)))
        hb::shell::toast("Not saved - the habits file is read-only or the habit is gone");
    else
        requestRebuild();
}

static void openDialog()
{
    lv_obj_t *body = hb::dialog::open(s_new ? "New habit" : "Edit habit", 800, dialogDone);
    lv_obj_t *name = hb::dialog::addText(body, "Name", s_draft->name, sizeof s_draft->name, false);
    hb::dialog::addWeekdays(body, "Due on", &s_draft->days);
    hb::dialog::addInfo(body, "", "Days not due neither count nor break the streak.");
    if (!s_new) {
        hb::dialog::addButton("[Ctrl+X] Delete", [](void *) { askDelete(s_draft->name); }, nullptr);
        hb::dialog::setKeyHandler([](uint32_t c, uint8_t m) {
            if (m != kCtrl || c != 'x') return false;
            lv_async_call([](void *) { askDelete(s_draft->name); }, nullptr);
            return true;
        });
    }
    hb::dialog::focus(name);
}

static void cmdNew()
{
    *s_draft = HabitDraft{};
    s_new = true;
    s_id[0] = '\0';
    openDialog();
}

static const Row *focusedRow()
{
    const hb::focus::Item *it = s_focus->focused();
    if (it == nullptr || it->kind != kHabit || it->index >= (int)s_rows->size()) return nullptr;
    return &(*s_rows)[(size_t)it->index];
}

static void activate(const hb::focus::Item &it)
{
    if (it.kind != kHabit || it.index >= (int)s_rows->size()) {
        cmdNew();
        return;
    }
    const Row &r = (*s_rows)[(size_t)it.index];
    snprintf(s_id, sizeof s_id, "%s", r.id);
    *s_draft = HabitDraft{};
    snprintf(s_draft->name, sizeof s_draft->name, "%s", r.name);
    s_draft->days = r.days;
    s_new = false;
    openDialog();
}

static void cmdTick()
{
    const Row *r = focusedRow();
    if (r == nullptr) return;
    if (!r->due[6]) {
        hb::shell::toast("Not due today");
        return;
    }
    scheduleTickHabit(r->id, s_today, !r->done[6]);
    requestRebuild();
}

static void cmdDelete()
{
    const Row *r = focusedRow();
    if (r == nullptr) {
        hb::shell::toast("Select a habit first");
        return;
    }
    snprintf(s_id, sizeof s_id, "%s", r->id);
    askDelete(r->name);
}

static const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_PLUS, "New", cmdNew, "Ctrl+N"},
    {LV_SYMBOL_OK, "Tick", cmdTick, "Space"},
    {LV_SYMBOL_EDIT, "Edit", [] { s_focus->activateCurrent(); }, "Enter"},
    {LV_SYMBOL_TRASH, "Delete", cmdDelete, "Ctrl+X"},
};
static const hb::shell::MenuItem kFileItems[] = {
    {"New habit", "Ctrl+N", 'n', kCtrl, cmdNew},
    {"Edit", "Enter", 0, 0, [] { s_focus->activateCurrent(); }},
    {"Delete", "Ctrl+X", 'x', kCtrl, cmdDelete},
};
static const hb::shell::MenuItem kEditItems[] = {{"Tick today", "Space", 0, 0, cmdTick}};
static const hb::shell::Menu kMenus[] = {{"File", kFileItems, 3}, {"Edit", kEditItems, 1}};

static bool onKey(const hb::input::KeyEvent &ev)
{
    if (ev.key.mods != 0) return false;
    switch (ev.key.code) {
        case kKeyEsc: return true;
        case kKeyEnter: s_focus->activateCurrent(); return true;
        case ' ': cmdTick(); return true;
        case kKeyDel:
        case kKeyBackspace: cmdDelete(); return true;
        case kKeyDown: s_focus->step(1); return true;
        case kKeyUp: s_focus->step(-1); return true;
        default: return false;
    }
}

static void create(lv_obj_t *content)
{
    void *mem = cJSON_malloc(sizeof(hb::json::Vec<Row>));
    s_rows = mem ? new (mem) hb::json::Vec<Row>() : nullptr;
    mem = cJSON_malloc(sizeof(hb::focus::List));
    s_focus = mem ? new (mem) hb::focus::List(activate) : nullptr;
    mem = cJSON_malloc(sizeof(HabitDraft));
    s_draft = mem ? new (mem) HabitDraft() : nullptr;
    s_root = content;
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    onScheduleChange([] { s_changed = true; });
    lv_timer_create(
        [](lv_timer_t *) {
            static int lastDay = -1;  // the seven days move at midnight
            const time_t now = ::time(nullptr);
            struct tm l;
            localtime_r(&now, &l);
            if (l.tm_yday != lastDay) {
                if (lastDay != -1) s_changed = true;
                lastDay = l.tm_yday;
            }
            if (s_changed && s_visible) rebuild();
        },
        400, nullptr);
    rebuild();
}

static void onShow()
{
    s_visible = true;
    if (s_changed) rebuild();
}

static void onHide() { s_visible = false; }

static const hb::shell::App kApp = {
    "habits", "Habits", HB_ICON_HABITS, kTools, 4, kMenus, 2, create, onShow, onHide, onKey, nullptr, nullptr,
};

const hb::shell::App *app() { return &kApp; }

void show() { hb::shell::switchToApp("habits"); }

}  // namespace hb::app::habits
