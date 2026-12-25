// Agenda: the app descriptor, view switching, keys, refresh
// (docs/apps/agenda.md).

#include "hb_app_agenda.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>

#include "agenda_ui.h"
#include "esp_log.h"
#include "hb_clock.h"
#include "hb_icons.h"
#include "hb_keymap.h"

namespace hb::app::agenda {

static const char *TAG = "agenda";

using namespace hb::keymap;

State g;
hb::time::Rows *g_rows = nullptr;
hb::focus::List *g_focus = nullptr;
JournalLinks g_journal = {};
MemoLinks g_memo = {};

static std::atomic<bool> s_changed{true};  // set by the store, on any task
static bool s_visible = false;
static bool s_rebuildPending = false;
static View s_back = View::Week;  // where Esc returns from a pushed Day view
static bool s_pushed = false;

void requestRebuild()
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

template <typename T, typename... A>
static T *psramNew(A... a)
{
    void *mem = cJSON_malloc(sizeof(T));  // PSRAM (cJSON's hooks), like everything that scales
    return mem ? new (mem) T(a...) : nullptr;
}

// ---- helpers ------------------------------------------------------------------------------

void fmtTime(char *buf, size_t len, WallMinutes m)
{
    hb::time::formatTime(buf, len, m / 60, m % 60, hb::time::clock24h());
}

void fmtDate(char *buf, size_t len, const LocalDate &d)
{
    hb::time::formatDate(buf, len, d.year, d.month, d.day, hb::time::dateOrder());
}

const char *dayName(int wday)
{
    static const char *const k[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    return k[(wday % 7 + 7) % 7];
}

const char *monthName(int month)
{
    static const char *const k[12] = {"January", "February", "March",     "April",   "May",      "June",
                                      "July",    "August",   "September", "October", "November", "December"};
    return k[(month + 11) % 12];
}

const lv_font_t *rowFont() { return hb::theme::bodyAtZoom(g.zoom); }

LocalDate weekStartOf(const LocalDate &d)
{
    return hb::time::addDays(d, -hb::time::weekColumn(hb::time::weekday(d), hb::time::weekStart()));
}

LocalDate dayOf(const hb::focus::Item &it) { return LocalDate::fromDays(it.data); }

int addStop(lv_obj_t *obj, Kind kind, int index, const LocalDate &day)
{
    return g_focus->add(obj, kind, index, (int32_t)day.days());
}

// ---- rebuild ---------------------------------------------------------------------------------

static void readAll(const hb::time::Books &b, void *)
{
    g.today = b.today;
    g.trusted = b.trusted;
    g.nowWall = hb::time::homeWall(b.now, b.home);
    if (!g.focus.valid()) g.focus = b.today;
    g_rows->clear();
    readView(b);
}

static void publishTitle()
{
    static const char *const kNames[] = {"Week", "Day", "Month", "Lists"};
    if (s_visible) hb::shell::setViewTitle(kNames[(int)g.view]);
}

void rebuild()
{
    if (g.root == nullptr) return;
    publishTitle();
    s_changed = false;
    // Keep the focus on the same record (or day) across the rebuild.
    char keepId[24] = {};
    int32_t keepDay = (int32_t)g.focus.days();
    if (const hb::focus::Item *it = g_focus->focused(); it != nullptr && it->kind == kRow &&
                                                        it->index < (int)g_rows->size()) {
        snprintf(keepId, sizeof keepId, "%s", (*g_rows)[(size_t)it->index].id);
        keepDay = it->data;
    }

    const uint32_t t0 = esp_log_timestamp();
    hb::time::scheduleRead(readAll, nullptr);
    const uint32_t t1 = esp_log_timestamp();

    if (g.page != nullptr) lv_obj_delete(g.page);
    g_focus->clear();
    lv_obj_update_layout(g.root);  // views size themselves from the content area
    g.page = plainBox(g.root);
    lv_obj_set_size(g.page, LV_PCT(100), LV_PCT(100));
    switch (g.view) {
        case View::Week: buildWeek(g.page); break;
        case View::Day: buildDay(g.page); break;
        case View::Month: buildMonth(g.page); break;
        case View::Lists: buildLists(g.page); break;
    }

    int target = -1;
    for (size_t i = 0; i < g_focus->size() && target < 0 && keepId[0]; ++i) {
        const hb::focus::Item &it = (*g_focus)[i];
        if (it.kind == kRow && it.data == keepDay && strcmp((*g_rows)[(size_t)it.index].id, keepId) == 0)
            target = (int)i;
    }
    if (target < 0 && g.view == View::Lists) target = g_focus->find(kList, g.list);
    if (target < 0) target = g_focus->find(kDay, -1, (int32_t)g.focus.days());
    g_focus->focus(target < 0 ? 0 : target);
    ESP_LOGI(TAG, "view %d built: %u rows, %u stops; read %u ms, draw %u ms", (int)g.view, (unsigned)g_rows->size(),
             (unsigned)g_focus->size(), (unsigned)(t1 - t0), (unsigned)(esp_log_timestamp() - t1));
}

static void setView(View v)
{
    s_pushed = false;
    g.view = v;
    rebuild();
}

void moveFocusDate(int days)
{
    g.focus = hb::time::addDays(g.focus, days);
    rebuild();
}

// The period step of each view: a week, a day, a month.
static void step(int dir)
{
    switch (g.view) {
        case View::Week: moveFocusDate(7 * dir); break;
        case View::Day: moveFocusDate(dir); break;
        case View::Month:
            g.focus = hb::time::addMonthsClamped(g.focus, dir);
            rebuild();
            break;
        case View::Lists: break;
    }
}

static void activate(const hb::focus::Item &it)
{
    if (it.kind == kRow) {
        if (it.index < (int)g_rows->size()) editRow((*g_rows)[(size_t)it.index]);
        return;
    }
    if (it.kind == kList) {
        g.list = it.index;
        rebuild();
        return;
    }
    if (it.kind == kEmpty) {
        newTodo();
        return;
    }
    if (it.kind == kJournal) {
        if (g_journal.open != nullptr) g_journal.open(g.focus, it.index < 0 && g.focus == g.today);
        return;
    }
    if (g.view == View::Day) {  // the page's title: a new entry on this day
        newEntry(g.focus);
        return;
    }
    s_back = g.view;
    g.focus = dayOf(it);
    g.view = View::Day;
    s_pushed = true;
    rebuild();
}

// The Day page keeps its date: an overdue to-do on it carries its own.
static void moved(const hb::focus::Item &it)
{
    if (g.view == View::Week || g.view == View::Month) g.focus = dayOf(it);
}

// ---- commands ----------------------------------------------------------------------------------

static void cmdNew()
{
    if (g.view == View::Lists) newTodo();
    else newEntry(g.focus);
}
static void cmdEdit() { g_focus->activateCurrent(); }

static const AgendaRow *focusedRow()
{
    const hb::focus::Item *it = g_focus->focused();
    if (it == nullptr || it->kind != kRow || it->index >= (int)g_rows->size()) return nullptr;
    return &(*g_rows)[(size_t)it->index];
}

static void cmdDelete()
{
    if (const AgendaRow *r = focusedRow()) deleteRow(*r);
    else hb::shell::toast("Select an entry first");
}

static void cmdTick()
{
    const AgendaRow *r = focusedRow();
    if (r == nullptr || r->kind != AgendaRow::Kind::Todo) return;
    if (!hb::time::scheduleTickTodo(r->id, !r->done)) hb::shell::toast("Not changed - the list is read-only");
    else requestRebuild();
}

static void cmdView()
{
    static const View kNext[] = {View::Day, View::Month, View::Lists, View::Week};
    setView(kNext[(int)g.view]);
}

static void cmdToday()
{
    g.focus = g.today;
    if (g.view == View::Lists) g.view = View::Week;
    rebuild();
}

static void cmdShowDone()
{
    g.showDone = !g.showDone;
    if (g.view != View::Lists) g.view = View::Lists;
    rebuild();
    hb::shell::toast(g.showDone ? "Showing done items" : "Hiding done items");
}

static const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_EYE_OPEN, "View", cmdView, "Ctrl+W/D/M"},
    {LV_SYMBOL_HOME, "Today", cmdToday, "Ctrl+Y"},
    {LV_SYMBOL_RIGHT, "Go to", goToDate, "Ctrl+G"},
    {LV_SYMBOL_PLUS, "New", cmdNew, "Ctrl+N"},
};

static const hb::shell::MenuItem kFileItems[] = {
    {"New entry / item", "Ctrl+N", 'n', kCtrl, cmdNew},
    {"Edit", "Enter", 0, 0, cmdEdit},
    {"Delete", "Ctrl+X", 'x', kCtrl, cmdDelete},
    {"Tick an item", "Space", 0, 0, cmdTick},
    {"Clear done items of this list", "Ctrl+E", 'e', kCtrl, [] {
         if (g.view == View::Lists) clearDone();
     }},
};
static const hb::shell::MenuItem kViewItems[] = {
    {"Week", "Ctrl+W", 'w', kCtrl, [] { setView(View::Week); }},
    {"Day", "Ctrl+D", 'd', kCtrl, [] { setView(View::Day); }},
    {"Month", "Ctrl+M", 'm', kCtrl, [] { setView(View::Month); }},
    {"Lists", "Ctrl+J", 'j', kCtrl, [] { setView(View::Lists); }},
    {"Show done items", "Ctrl+.", '.', kCtrl, cmdShowDone},
    {"Toolbar on/off", "Ctrl+T", 0, 0, [] { hb::shell::setToolbarVisible(!hb::shell::toolbarVisible()); }},
};
static const hb::shell::MenuItem kGoItems[] = {
    {"Today", "Ctrl+Y", 'y', kCtrl, cmdToday},
    {"Go to date...", "Ctrl+G", 'g', kCtrl, goToDate},
    {"Previous week / day / month", "Ctrl+Left", kKeyLeft, kCtrl, [] { step(-1); }},
    {"Next week / day / month", "Ctrl+Right", kKeyRight, kCtrl, [] { step(1); }},
};
static const hb::shell::Menu kMenus[] = {
    {"File", kFileItems, 5},
    {"View", kViewItems, 6},
    {"Go", kGoItems, 4},
};

static bool onKey(const hb::input::KeyEvent &ev)
{
    if (ev.key.mods != 0) return false;
    const uint32_t c = ev.key.code;
    switch (c) {
        case kKeyEsc:
            if (s_pushed) {
                s_pushed = false;
                g.view = s_back;
                rebuild();
            }
            return true;  // at a root view Esc does nothing (PROJECT.md §4.2)
        case kKeyPageUp: step(-1); return true;
        case kKeyPageDown: step(1); return true;
        case kKeyEnter: cmdEdit(); return true;
        case ' ': cmdTick(); return true;
        case kKeyDel:
        case kKeyBackspace: cmdDelete(); return true;
        default: return viewKey(c);
    }
}

static void create(lv_obj_t *content)
{
    g_rows = psramNew<hb::time::Rows>();
    g_focus = psramNew<hb::focus::List>(activate, moved);
    allocDrafts();
    g.root = content;
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    // Swipes page through weeks / days / months (touch complete).
    lv_obj_add_event_cb(
        content,
        [](lv_event_t *) {
            const lv_dir_t d = lv_indev_get_gesture_dir(lv_indev_active());
            if (d == LV_DIR_LEFT) step(1);
            else if (d == LV_DIR_RIGHT) step(-1);
        },
        LV_EVENT_GESTURE, nullptr);
    hb::time::onScheduleChange([] { s_changed = true; });
    // Changes made on other tasks and the day rolling over reach the view
    // here, on the LVGL task, while it is shown.
    lv_timer_create(
        [](lv_timer_t *) {
            static int lastDay = -1;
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
    publishTitle();
    if (g.view == View::Day && g_journal.read != nullptr) s_changed = true;  // the journal may have grown in Word
    if (s_changed) rebuild();
}

static void onHide() { s_visible = false; }

static void onZoom(int level)
{
    if (level == g.zoom) return;  // the shell sets it once right after create()
    g.zoom = level;
    if (g.root != nullptr) rebuild();
}

static const hb::shell::App kApp = {
    "agenda", "Agenda", HB_ICON_AGENDA, kTools, 4, kMenus, 3, create, onShow, onHide, onKey, nullptr, onZoom,
};

const hb::shell::App *app() { return &kApp; }

void showLists()
{
    hb::shell::switchToApp("agenda");
    s_pushed = false;
    g.view = View::Lists;
    if (g.root != nullptr) rebuild();
}

void setJournalLinks(const JournalLinks &links) { g_journal = links; }
void setMemoLinks(const MemoLinks &links) { g_memo = links; }
bool (*g_here)(hb::time::SavedGpsFix *out) = nullptr;
void setHereSource(bool (*getFix)(hb::time::SavedGpsFix *out)) { g_here = getFix; }

void showDay(const LocalDate &day)
{
    hb::shell::switchToApp("agenda");
    g.focus = day;
    s_pushed = false;
    g.view = View::Day;
    if (g.root != nullptr) rebuild();
}

}  // namespace hb::app::agenda
