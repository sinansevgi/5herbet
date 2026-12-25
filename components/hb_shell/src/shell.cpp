#include "hb_shell.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "hb_bar_model.h"
#include "hb_audio.h"
#include "hb_keys_list.h"
#include "hb_board.h"
#include "hb_alert.h"
#include "hb_dialog.h"
#include "hb_icons.h"
#include "hb_keymap.h"
#include "hb_lock.h"
#include "hb_net.h"
#include "hb_settings.h"
#include "settings_table.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::shell {

static const char *TAG = "shell";
static const char *kNvsBar = "bar";  // the pinned app ids, "agenda,time,word,data"

using theme::Font;
using theme::Role;
using namespace hb::keymap;

// One per app: resident content, created on first show and kept.
struct AppState {
    const App *app = nullptr;
    lv_obj_t *content = nullptr;
    int zoom = 1;  // per app, 0..3
};

static AppState s_system;
static AppState s_apps[kMaxApps];  // pinnable, registration order (= Extras order)
static AppState s_extras;          // the folder; the shell's own app
static AppState *s_cur = nullptr;
static BarModel s_model;
static lv_obj_t *s_cells[kSlots] = {};

static lv_obj_t *s_screen = nullptr;
static lv_obj_t *s_contentArea = nullptr;
static lv_obj_t *s_toolbar = nullptr;
static lv_obj_t *s_title = nullptr;
static lv_obj_t *s_subtitle = nullptr;
static lv_obj_t *s_tools[kToolCount] = {};
static lv_obj_t *s_clock = nullptr;
static lv_obj_t *s_status = nullptr;
static lv_obj_t *s_toast = nullptr;
static lv_timer_t *s_toastTimer = nullptr;
static bool s_toolbarVisible = true;

static void switchToState(AppState *st);
static void rebuildBar();
static void fillExtras();

void setSystemApp(const App *app) { s_system.app = app; }

void registerApp(const App *app)
{
    if (s_model.appCount >= kMaxApps) {
        ESP_LOGE(TAG, "more than %d apps: %s not registered", kMaxApps, app->name);
        return;
    }
    s_apps[s_model.appCount].app = app;
    s_model.ids[s_model.appCount++] = app->id;
}

const App *currentApp() { return s_cur ? s_cur->app : nullptr; }

static int appIndex(const AppState *st) { return st >= s_apps && st < s_apps + s_model.appCount ? (int)(st - s_apps) : -1; }

// ---- Toast --------------------------------------------------------------------

void toast(const char *text)
{
    lv_label_set_text(s_toast, text);
    lv_obj_remove_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_toast);
    if (s_toastTimer != nullptr) lv_timer_delete(s_toastTimer);
    s_toastTimer = lv_timer_create(
        [](lv_timer_t *) {
            lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
            s_toastTimer = nullptr;
        },
        3000, nullptr);
    lv_timer_set_repeat_count(s_toastTimer, 1);
}

// ---- Toolbar --------------------------------------------------------------------

static void toolClicked(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    const App *app = currentApp();
    if (app != nullptr && i < app->toolCount && app->tools[i].run != nullptr) app->tools[i].run();
}

void setViewTitle(const char *view)
{
    if (s_subtitle == nullptr) return;
    if (view == nullptr || view[0] == 0) {
        lv_obj_add_flag(s_subtitle, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_label_set_text(s_subtitle, view);
    lv_obj_remove_flag(s_subtitle, LV_OBJ_FLAG_HIDDEN);
}

static void fillToolbar()
{
    const App *app = currentApp();
    lv_label_set_text(s_title, app->name);
    setViewTitle(nullptr);
    for (int i = 0; i < kToolCount; ++i) {
        lv_obj_t *b = s_tools[i];
        if (i < app->toolCount) {
            lv_label_set_text(lv_obj_get_child(b, 0), app->tools[i].symbol);
            lv_label_set_text(lv_obj_get_child(b, 1), app->tools[i].label);
            lv_label_set_text(lv_obj_get_child(b, 2), app->tools[i].shortcut != nullptr ? app->tools[i].shortcut : "");
            lv_obj_remove_flag(b, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

// The status line under the clock: battery, keyboard, Wi-Fi. Wi-Fi is read
// every 2 s (a copy under hb_net's mutex); the battery every 10 s (I²C).
static StatusMark s_statusMark = nullptr;  // e.g. the Map's TRK, wired in main
static void updateStatus(lv_timer_t *)
{
    static int tick = 0;
    static char battery[24] = "--";
    if (tick++ % 5 == 0) {
        float volts = 0, mA = 0;
        if (hb::board::readPower(&volts, &mA) == ESP_OK) {
            // 2S Li-ion, rough linear estimate 6.4–8.4 V (LESSONS G34: 2S detected).
            if (volts > 5.0f) {
                int pct = (int)((volts - 6.4f) / 2.0f * 100.0f);
                pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
                snprintf(battery, sizeof(battery), "%d%%%s", pct, mA < -20 ? "+" : "");
            } else {
                snprintf(battery, sizeof(battery), "USB");
            }
        } else {
            snprintf(battery, sizeof(battery), "--");  // unknown, never an old number
        }
    }
    const hb::net::State net = hb::net::status().state;
    // Connected: the mark. Joining: the mark with dots. Otherwise nothing —
    // no network is a normal state, not a warning (PROJECT.md §1.6).
    const char *wifi = net == hb::net::State::Connected    ? LV_SYMBOL_WIFI
                       : net == hb::net::State::Connecting ? LV_SYMBOL_WIFI "..."
                                                           : "";
    // Recording, or something playing (Listen, a memo): its mark, never a mystery.
    const hb::audio::Play play = hb::audio::playStatus().state;
    const char *sound = hb::audio::recordStatus().active    ? "REC"
                        : play == hb::audio::Play::Playing  ? LV_SYMBOL_PLAY
                        : play == hb::audio::Play::Paused ? LV_SYMBOL_PAUSE
                                                          : "";
    const char *mark = s_statusMark != nullptr ? s_statusMark() : "";
    lv_label_set_text_fmt(s_status, "%s  %s  %s  %s%s%s", battery, hb::input::tab5KeyboardConnected() ? "KB" : "",
                          wifi, sound, sound[0] && mark[0] ? " " : "", mark);
}

static void placeClock()
{
    if (s_clock != nullptr) lv_obj_delete(s_clock);
    const int top = 70 + kToolCount * 92 + 2;
    if (hb::settings::get(hb::settings::Key::ClockFace) == 1) {
        s_clock = hb::widgets::digitalClockCreate(s_toolbar, kToolbarW - 12, 150);
        lv_obj_set_pos(s_clock, 6, top);
    } else {
        s_clock = hb::widgets::clockCreate(s_toolbar, 150);
        lv_obj_set_pos(s_clock, (kToolbarW - 150) / 2, top);
    }
    // A tap on the clock opens Time, from any app (DECISIONS 2026-10-17, M6 scope).
    lv_obj_add_flag(s_clock, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_clock, [](lv_event_t *) { switchToApp("time"); }, LV_EVENT_CLICKED, nullptr);
}

void applyClockFace()
{
    if (s_toolbar != nullptr) placeClock();
}

// Changes toolbar button `i` of `app` while it is on screen (Play <-> Pause);
// the app's table comes back on the next switch, so the app sets it again.
void setToolFace(const App *app, int i, const char *symbol, const char *label, const char *shortcut)
{
    if (app == nullptr || app != currentApp() || i < 0 || i >= app->toolCount || i >= kToolCount || s_tools[i] == nullptr)
        return;
    lv_obj_t *sym = lv_obj_get_child(s_tools[i], 0), *lab = lv_obj_get_child(s_tools[i], 1);
    if (strcmp(lv_label_get_text(sym), symbol) != 0) lv_label_set_text(sym, symbol);
    if (strcmp(lv_label_get_text(lab), label) != 0) lv_label_set_text(lab, label);
    lv_obj_t *key = lv_obj_get_child(s_tools[i], 2);
    if (shortcut != nullptr && key != nullptr && strcmp(lv_label_get_text(key), shortcut) != 0)
        lv_label_set_text(key, shortcut);
}

static lv_obj_t *buildToolbar(lv_obj_t *scr)
{
    lv_obj_t *tb = lv_obj_create(scr);
    lv_obj_remove_style_all(tb);
    lv_obj_add_style(tb, theme::field(), 0);
    lv_obj_set_pos(tb, kContentW, 0);
    lv_obj_set_size(tb, kToolbarW, kContentH);
    lv_obj_add_style(tb, theme::rule(), 0);
    lv_obj_set_style_border_side(tb, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_remove_flag(tb, LV_OBJ_FLAG_SCROLLABLE);

    // Title: tap = menu (PROJECT.md §5.1).
    lv_obj_t *title = lv_obj_create(tb);
    lv_obj_remove_style_all(title);
    lv_obj_add_style(title, theme::recessed(), 0);
    lv_obj_set_pos(title, 0, 0);
    lv_obj_set_size(title, kToolbarW, 64);
    lv_obj_add_flag(title, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(title, [](lv_event_t *) { menuOpen() ? closeMenu() : openMenu(); }, LV_EVENT_CLICKED,
                        nullptr);
    lv_obj_set_flex_flow(title, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(title, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(title, 0, 0);
    s_title = lv_label_create(title);
    lv_obj_set_style_text_font(s_title, theme::font(Font::Title), 0);
    s_subtitle = lv_label_create(title);
    lv_obj_set_style_text_font(s_subtitle, theme::font(Font::Fine), 0);
    lv_obj_add_style(s_subtitle, theme::muted(), 0);
    lv_obj_set_width(s_subtitle, kToolbarW - 16);  // a book's title is often longer: "..."
    lv_label_set_long_mode(s_subtitle, LV_LABEL_LONG_DOT);
    lv_obj_set_height(s_subtitle, theme::font(Font::Fine)->line_height);
    lv_obj_set_style_text_align(s_subtitle, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_flag(s_subtitle, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < kToolCount; ++i) {
        lv_obj_t *b = lv_obj_create(tb);
        lv_obj_remove_style_all(b);
        lv_obj_add_style(b, theme::raised(), 0);
        lv_obj_set_pos(b, 6, 70 + i * 92);
        lv_obj_set_size(b, kToolbarW - 12, 86);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *icon = lv_label_create(b);
        lv_obj_set_style_text_font(icon, theme::icons(), 0);
        lv_obj_t *label = lv_label_create(b);
        lv_obj_set_style_text_font(label, theme::font(Font::BodyBold), 0);
        lv_obj_t *key = lv_label_create(b);
        lv_obj_set_style_text_font(key, theme::font(Font::Fine), 0);
        lv_obj_add_style(key, theme::muted(), 0);
        lv_obj_set_style_pad_row(b, 0, 0);
        lv_obj_add_event_cb(b, toolClicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_tools[i] = b;
    }

    s_toolbar = tb;
    placeClock();

    s_status = lv_label_create(tb);
    lv_obj_set_style_text_font(s_status, theme::font(Font::Fine), 0);
    lv_obj_add_style(s_status, theme::muted(), 0);
    lv_obj_align(s_status, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_timer_create(updateStatus, 2000, nullptr);
    return tb;
}

void setToolbarVisible(bool visible)
{
    s_toolbarVisible = visible;
    if (visible) lv_obj_remove_flag(s_toolbar, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_toolbar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_width(s_contentArea, visible ? kContentW : kScreenW);
}

bool toolbarVisible() { return s_toolbarVisible; }

// ---- The bar: model, saving -------------------------------------------------------

// Cell 0 System, cells 1..7 the pinned apps, cell 8 Extras.
static AppState *stateForCell(int cell)
{
    if (cell == 0) return &s_system;
    if (cell == kSlots - 1) return &s_extras;
    const int p = cell - 1;
    return p < s_model.pinnedCount ? &s_apps[s_model.pinned[p]] : nullptr;
}

// The cell that lights up for an app: an unpinned app lives in Extras.
static int cellFor(const AppState *st)
{
    if (st == &s_system) return 0;
    const int i = appIndex(st);
    const int p = i >= 0 ? s_model.barPosition(i) : -1;
    return p >= 0 ? p + 1 : kSlots - 1;
}

static void saveBar()
{
    char buf[256];
    if (s_model.save(buf, sizeof(buf))) hb::settings::setBlob(kNvsBar, buf, strlen(buf));
    ESP_LOGI(TAG, "bar: %s", buf);
}

// Every change goes through here: save, redraw the bar, refresh Extras.
static void barChanged()
{
    saveBar();
    rebuildBar();
    fillExtras();
}

// ---- App bar ------------------------------------------------------------------------

static lv_obj_t *s_barObj = nullptr;

static void cellShortClicked(lv_event_t *e) { switchTo((int)(intptr_t)lv_event_get_user_data(e)); }

static void cellLongPressed(lv_event_t *e)
{
    const int cell = (int)(intptr_t)lv_event_get_user_data(e);
    AppState *st = stateForCell(cell);
    const int i = st ? appIndex(st) : -1;
    if (i >= 0) openAppActions(s_model.ids[i]);
    else toast(cell == 0 ? "System stays first" : cell == kSlots - 1 ? "Extras stays last" : "Pin apps from Extras");
}

static void updateBarChecked()
{
    const int active = s_cur != nullptr ? cellFor(s_cur) : -1;
    for (int cell = 0; cell < kSlots; ++cell) {
        if (cell == active) lv_obj_add_state(s_cells[cell], LV_STATE_CHECKED);
        else lv_obj_remove_state(s_cells[cell], LV_STATE_CHECKED);
    }
}

static void rebuildBar()
{
    for (int cell = 0; cell < kSlots; ++cell) {
        lv_obj_t *c = s_cells[cell];
        lv_obj_clean(c);
        lv_obj_remove_state(c, LV_STATE_CHECKED);
        const AppState *st = stateForCell(cell);
        if (st == nullptr || st->app == nullptr) {
            lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);  // an empty cell: nothing to press
            continue;
        }
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *icon = lv_label_create(c);
        lv_label_set_text(icon, st->app->symbol);
        lv_obj_set_style_text_font(icon, theme::icons(), 0);
        lv_obj_t *label = lv_label_create(c);
        lv_label_set_text(label, st->app->name);
        lv_obj_set_style_text_font(label, theme::font(Font::BodyBold), 0);
    }
    updateBarChecked();
}

static lv_obj_t *buildAppBar(lv_obj_t *scr)
{
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_remove_style_all(bar);
    lv_obj_add_style(bar, theme::recessed(), 0);
    lv_obj_set_pos(bar, 0, kContentH);
    lv_obj_set_size(bar, kScreenW, kAppBarH);
    lv_obj_add_style(bar, theme::rule(), 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < kSlots; ++i) {
        const int x0 = i * kScreenW / kSlots, x1 = (i + 1) * kScreenW / kSlots;
        lv_obj_t *cell = lv_obj_create(bar);
        lv_obj_remove_style_all(cell);
        lv_obj_add_style(cell, theme::accent(), LV_STATE_CHECKED);  // the one accent (PROJECT.md §5.2)
        lv_obj_set_pos(cell, x0, 2);
        lv_obj_set_size(cell, x1 - x0, kAppBarH - 2);
        lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(cell, 4, 0);
        lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
        // A short tap switches; a long press opens pin/move (LVGL sends
        // SHORT_CLICKED only when there was no long press).
        lv_obj_add_event_cb(cell, cellShortClicked, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(cell, cellLongPressed, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
        s_cells[i] = cell;
    }
    s_barObj = bar;
    rebuildBar();
    return bar;
}

// ---- Extras: a folder of every app not on the bar ------------------------------------

static lv_group_t *s_extrasGroup = nullptr;
static lv_obj_t *s_extrasGrid = nullptr;
static lv_obj_t *s_extrasEmpty = nullptr;

static void openExtra(void *p)
{
    // A long press opened the pin dialog; the release still clicks. Ignore it.
    if (hb::dialog::isOpen()) return;
    switchToState(&s_apps[(intptr_t)p]);
}

static void extraLongPressed(lv_event_t *e)
{
    openAppActions(s_model.ids[(intptr_t)lv_event_get_user_data(e)]);
}

static void fillExtras()
{
    if (s_extrasGrid == nullptr) return;
    lv_obj_clean(s_extrasGrid);
    int ex[kMaxApps];
    const int n = s_model.extras(ex, kMaxApps);
    for (int k = 0; k < n; ++k) {
        const App *a = s_apps[ex[k]].app;
        lv_obj_t *cell = hb::widgets::gridAdd(s_extrasGrid, a->symbol, a->name, openExtra, (void *)(intptr_t)ex[k]);
        lv_obj_add_event_cb(cell, extraLongPressed, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)ex[k]);
    }
    if (n == 0) lv_obj_remove_flag(s_extrasEmpty, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_extrasEmpty, LV_OBJ_FLAG_HIDDEN);
}

static void extrasCreate(lv_obj_t *content)
{
    s_extrasGroup = lv_group_create();
    lv_obj_t *head = lv_label_create(content);
    lv_label_set_text(head, "Extras");
    lv_obj_set_style_text_font(head, theme::font(Font::Heading), 0);
    lv_obj_set_pos(head, 24, 16);
    lv_obj_t *hint = lv_label_create(content);
    lv_label_set_text(hint, "Tap to open. Long-press (or Ctrl+K) to pin to the bar.");
    lv_obj_add_style(hint, theme::muted(), 0);
    lv_obj_set_style_text_font(hint, theme::font(Font::Body), 0);
    lv_obj_set_pos(hint, 24, 70);
    s_extrasGrid = hb::widgets::gridCreate(content, s_extrasGroup, 5, 190, 140);
    lv_obj_set_pos(s_extrasGrid, 12, 110);
    s_extrasEmpty = lv_label_create(content);
    lv_label_set_text(s_extrasEmpty, "Every app is on the bar.");
    lv_obj_set_style_text_font(s_extrasEmpty, theme::font(Font::Large), 0);
    lv_obj_set_pos(s_extrasEmpty, 24, 140);
    fillExtras();
}

static lv_group_t *extrasGroup() { return s_extrasGroup; }

// The focused Extras cell's app, for Ctrl+K while the folder is open.
static int focusedExtra()
{
    lv_obj_t *f = s_extrasGroup ? lv_group_get_focused(s_extrasGroup) : nullptr;
    if (f == nullptr || lv_obj_get_parent(f) != s_extrasGrid) return -1;
    int ex[kMaxApps];
    const int n = s_model.extras(ex, kMaxApps);
    const int k = (int)lv_obj_get_index(f);
    return k < n ? ex[k] : -1;
}

static const App kExtrasApp = {
    "extras", "Extras", HB_ICON_EXTRAS, nullptr, 0, nullptr, 0, extrasCreate, nullptr, nullptr, nullptr, extrasGroup,
    nullptr,
};

// ---- Pin / unpin / move ------------------------------------------------------------

static int s_actionApp = -1;

static void actionDone(bool) {}  // the dialog's own Close: nothing to undo

// Closing runs the dialog's Done — the caller's `after` (back to the App bar
// page) or nothing.
static void afterAction() { hb::dialog::close(false); }

static void togglePin(int i)
{
    if (i < 0) return;
    char msg[64];
    const char *name = s_apps[i].app->name;
    if (s_model.isPinned(i)) {
        s_model.unpin(i);
        snprintf(msg, sizeof(msg), "%s moved to Extras", name);
    } else if (s_model.pin(i)) {
        snprintf(msg, sizeof(msg), "%s pinned to the bar", name);
    } else {
        snprintf(msg, sizeof(msg), "The bar is full (%d apps) - move one to Extras first", kMaxPinned);
        toast(msg);
        return;
    }
    barChanged();
    toast(msg);
}

void openAppActions(const char *id, hb::dialog::Done after)
{
    const int i = s_model.indexOf(id);
    if (i < 0) return;
    s_actionApp = i;
    const bool pinned = s_model.isPinned(i);
    lv_obj_t *body = hb::dialog::open(s_apps[i].app->name, 640, after ? after : actionDone);
    hb::dialog::hideButtons();
    char where[48];
    if (pinned) snprintf(where, sizeof(where), "On the bar, Alt+%d", s_model.barPosition(i) + 2);
    else snprintf(where, sizeof(where), "In Extras");
    hb::dialog::addInfo(body, "", where);
    hb::dialog::addAction(body, "", pinned ? "Move to Extras" : "Pin to the bar", [](void *) {
        togglePin(s_actionApp);
        afterAction();
    }, nullptr);
    if (pinned) {
        hb::dialog::addAction(body, "", "Move left", [](void *) {
            if (s_model.move(s_actionApp, -1)) barChanged();
            afterAction();
        }, nullptr);
        hb::dialog::addAction(body, "", "Move right", [](void *) {
            if (s_model.move(s_actionApp, 1)) barChanged();
            afterAction();
        }, nullptr);
    }
}

static hb::dialog::Done s_barPageBack = nullptr;

static void barPageAgain(bool) { openAppBarPage(s_barPageBack); }

void openAppBarPage(hb::dialog::Done back)
{
    s_barPageBack = back;
    lv_obj_t *body = hb::dialog::open("App bar", 760, back);
    hb::dialog::hideButtons();
    lv_obj_t *list = hb::widgets::listCreate(body, hb::dialog::group(), 1);
    lv_obj_set_height(list, 400);
    // Bar order first, then Extras.
    int order[kMaxApps], n = 0;
    for (int p = 0; p < s_model.pinnedCount; ++p) order[n++] = s_model.pinned[p];
    n += s_model.extras(order + n, kMaxApps - n);
    for (int k = 0; k < n; ++k) {
        const int i = order[k];
        char where[32];
        const int p = s_model.barPosition(i);
        if (p >= 0) snprintf(where, sizeof(where), "on the bar, Alt+%d", p + 2);
        else snprintf(where, sizeof(where), "in Extras");
        hb::widgets::listAddRow(list, s_apps[i].app->symbol, s_apps[i].app->name, where, nullptr,
                                [](void *ix) { openAppActions(s_model.ids[(intptr_t)ix], barPageAgain); },
                                (void *)(intptr_t)i);
    }
    hb::dialog::addInfo(body, "", "System stays first and Extras last.");
}

// ---- Switching ---------------------------------------------------------------------

static void switchToState(AppState *st)
{
    if (st == nullptr || st->app == nullptr || st == s_cur) return;
    closeMenu();
    hb::dialog::close(false);
    if (s_cur != nullptr) {
        if (s_cur->app->onHide != nullptr) s_cur->app->onHide();
        lv_obj_add_flag(s_cur->content, LV_OBJ_FLAG_HIDDEN);
    }
    s_cur = st;
    if (st->content == nullptr) {
        st->content = lv_obj_create(s_contentArea);
        lv_obj_remove_style_all(st->content);
        lv_obj_set_size(st->content, LV_PCT(100), LV_PCT(100));
        st->app->create(st->content);
        if (st->app->onZoom != nullptr) st->app->onZoom(st->zoom);
    }
    lv_obj_remove_flag(st->content, LV_OBJ_FLAG_HIDDEN);
    updateBarChecked();  // moves the accent
    fillToolbar();
    lv_indev_set_group(hb::input::keypad(), st->app->group != nullptr ? st->app->group() : nullptr);
    if (st->app->onShow != nullptr) st->app->onShow();
    ESP_LOGI(TAG, "app: %s", st->app->name);
}

void switchTo(int cell)
{
    if (cell >= 0 && cell < kSlots) switchToState(stateForCell(cell));
}

void switchToApp(const char *id)
{
    if (s_system.app && strcmp(s_system.app->id, id) == 0) {
        switchToState(&s_system);
        return;
    }
    const int i = s_model.indexOf(id);
    if (i >= 0) switchToState(&s_apps[i]);
}

// ---- Menu bar (PROJECT.md §5.1: every command with its shortcut) ---------------------
//
// Every app's menus, then the shell's own "App bar" menu.

static void pinCurrent()
{
    if (s_cur == &s_extras) {
        const int i = focusedExtra();
        if (i >= 0) togglePin(i);
        else toast("Select an app in Extras first");
        return;
    }
    const int i = appIndex(s_cur);
    if (i >= 0) togglePin(i);
    else toast("System stays on the bar");
}

static void barPageFromMenu() { openAppBarPage(nullptr); }

static const MenuItem kPinItems[] = {
    {"Pin to / remove from the bar", "Ctrl+K", 'k', kCtrl, pinCurrent},
    {"App bar...", nullptr, 0, 0, barPageFromMenu},
};
static const Menu kBarMenu = {"App bar", kPinItems, 2};

static int menuCount() { return currentApp()->menuCount + 1; }
static const Menu &menuAt(int m) { return m < currentApp()->menuCount ? currentApp()->menus[m] : kBarMenu; }

static lv_obj_t *s_menu = nullptr;  // the overlay
static lv_obj_t *s_menuTitles[8] = {};
static lv_obj_t *s_menuPane = nullptr;
static int s_menuIndex = 0, s_itemIndex = 0;

bool menuOpen() { return s_menu != nullptr; }

void closeMenu()
{
    if (s_menu == nullptr) return;
    ESP_LOGI(TAG, "menu closed");
    lv_obj_delete(s_menu);
    s_menu = nullptr;
    s_menuPane = nullptr;
}

static void showPane();

static void runItem(int m, int i)
{
    const MenuItem &item = menuAt(m).items[i];
    closeMenu();
    if (item.run != nullptr) item.run();
}

static void showPane()
{
    for (int m = 0; m < menuCount() && m < 8; ++m) {
        if (m == s_menuIndex) lv_obj_add_state(s_menuTitles[m], LV_STATE_CHECKED);
        else lv_obj_remove_state(s_menuTitles[m], LV_STATE_CHECKED);
    }
    if (s_menuPane != nullptr) lv_obj_delete(s_menuPane);
    const Menu &menu = menuAt(s_menuIndex);
    s_menuPane = lv_obj_create(s_menu);
    lv_obj_remove_style_all(s_menuPane);
    lv_obj_add_style(s_menuPane, theme::raised(), 0);
    lv_obj_set_style_border_width(s_menuPane, 3, 0);
    lv_obj_set_size(s_menuPane, 520, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_menuPane, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_menuPane, 6, 0);
    lv_obj_align_to(s_menuPane, s_menuTitles[s_menuIndex], LV_ALIGN_OUT_BOTTOM_LEFT, 0, 2);
    for (int i = 0; i < menu.count; ++i) {
        lv_obj_t *row = lv_obj_create(s_menuPane);
        lv_obj_remove_style_all(row);
        lv_obj_add_style(row, theme::selected(), LV_STATE_CHECKED);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(row, 14, 0);
        lv_obj_set_style_pad_ver(row, 8, 0);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        if (i == s_itemIndex) lv_obj_add_state(row, LV_STATE_CHECKED);
        lv_obj_t *l = lv_label_create(row);
        lv_label_set_text(l, menu.items[i].label);
        lv_obj_set_style_text_font(l, theme::font(Font::Body), 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        if (menu.items[i].shortcut != nullptr) {
            lv_obj_t *k = lv_label_create(row);
            lv_label_set_text(k, menu.items[i].shortcut);
            lv_obj_set_style_text_font(k, theme::font(Font::Body), 0);
            lv_obj_align(k, LV_ALIGN_RIGHT_MID, 0, 0);  // right-aligned, as the Psion
        }
        lv_obj_add_event_cb(
            row, [](lv_event_t *e) { runItem(s_menuIndex, (int)(intptr_t)lv_event_get_user_data(e)); },
            LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}

void openMenu()
{
    if (currentApp() == nullptr || s_menu != nullptr) return;
    hb::dialog::close(false);
    s_menu = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_menu);
    lv_obj_set_size(s_menu, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(s_menu, LV_OBJ_FLAG_CLICKABLE);  // tap outside closes
    lv_obj_add_event_cb(s_menu, [](lv_event_t *e) {
        if (lv_event_get_target_obj(e) == s_menu) closeMenu();
    }, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *bar = lv_obj_create(s_menu);
    lv_obj_remove_style_all(bar);
    lv_obj_add_style(bar, theme::raised(), 0);
    lv_obj_set_pos(bar, 8, 8);
    lv_obj_set_size(bar, kContentW - 16, 56);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(bar, 10, 0);
    lv_obj_set_style_pad_column(bar, 6, 0);
    for (int m = 0; m < menuCount() && m < 8; ++m) {
        lv_obj_t *t = lv_obj_create(bar);
        lv_obj_remove_style_all(t);
        lv_obj_add_style(t, theme::selected(), LV_STATE_CHECKED);
        lv_obj_set_size(t, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(t, 16, 0);
        lv_obj_set_style_pad_ver(t, 8, 0);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *l = lv_label_create(t);
        lv_label_set_text(l, menuAt(m).title);
        lv_obj_set_style_text_font(l, theme::font(Font::BodyBold), 0);
        lv_obj_add_event_cb(t, [](lv_event_t *e) {
            s_menuIndex = (int)(intptr_t)lv_event_get_user_data(e);
            s_itemIndex = 0;
            showPane();
        }, LV_EVENT_CLICKED, (void *)(intptr_t)m);
        s_menuTitles[m] = t;
    }
    lv_obj_update_layout(bar);
    s_menuIndex = 0;
    s_itemIndex = 0;
    showPane();
    ESP_LOGI(TAG, "menu open (%s)", currentApp()->name);
}

static bool menuKey(uint32_t code)
{
    const int menus = menuCount();
    const int items = menuAt(s_menuIndex).count;
    switch (code) {
        case kKeyEsc: closeMenu(); return true;
        case kKeyLeft: s_menuIndex = (s_menuIndex + menus - 1) % menus; s_itemIndex = 0; showPane(); return true;
        case kKeyRight: s_menuIndex = (s_menuIndex + 1) % menus; s_itemIndex = 0; showPane(); return true;
        case kKeyUp: s_itemIndex = (s_itemIndex + items - 1) % items; showPane(); return true;
        case kKeyDown: s_itemIndex = (s_itemIndex + 1) % items; showPane(); return true;
        case kKeyEnter: runItem(s_menuIndex, s_itemIndex); return true;
        default: return true;  // the menu owns the keyboard while open
    }
}

// ---- Keys (runs on the LVGL task, lock held) -----------------------------------------

static void zoomBy(int d)
{
    AppState &s = *s_cur;
    if (s.app->onZoom == nullptr) return;
    const int z = s.zoom + d;
    if (z < 0 || z >= theme::kZoomLevels) return;
    s.zoom = z;
    s.app->onZoom(z);
    char msg[24];
    snprintf(msg, sizeof(msg), "Zoom %d of %d", z + 1, theme::kZoomLevels);
    toast(msg);
}

struct GlobalShortcut {
    uint32_t code;
    uint8_t mods;
    Action run;
    const char *keys;
    const char *does;
};
static GlobalShortcut s_globals[4] = {};

// The shell's own global keys, as docs/SHORTCUTS.md §1 lists them (the
// shortcut list is built from this table and the apps' menus).
static const hb::keys::Line kShellKeys[] = {
    {"Alt+H", "This list of keyboard shortcuts"},
    {"Alt+1 ... Alt+9", "Switch to the app in that bar cell"},
    {"Ctrl+Space", "Open / close the menu bar"},
    {"Esc", "Back / cancel / close"},
    {"Ctrl+T", "Toolbar on / off"},
    {"Ctrl++  Ctrl+-", "Zoom in / out"},
    {"Alt++  Alt+-", "Screen brightness up / down"},
    {"Alt+P", "Pause / resume what plays"},
    {"Ctrl+K", "Pin the app to the bar / move it to Extras"},
    {"Ctrl+L", "Lock keys and screen (for the bag)"},
    {"Ctrl+U  Ctrl+U", "Unlock (twice within a second)"},
    {"Enter / Esc (alert)", "Dismiss an alert"},
    {"Ctrl+S (alert)", "Snooze an alert"},
};

void setStatusMark(StatusMark fn) { s_statusMark = fn; }

void setGlobalShortcut(uint32_t code, uint8_t mods, Action run, const char *keys, const char *does)
{
    for (GlobalShortcut &g : s_globals) {
        if (g.run == nullptr || (g.code == code && g.mods == mods)) {
            g = GlobalShortcut{code, mods, run, keys, does};
            return;
        }
    }
}

// ---- The shortcut list, Alt+H (DECISIONS 2026-12-19) --------------------------------

namespace {

// One app's lines from its menus (and toolbar commands not in a menu), in
// `store`; the descriptions live in `text` so the Lines can point at them.
struct AppKeys {
    hb::keys::Line lines[48];
    std::string text[48];
    int count = 0;
};

void collectApp(const App *a, AppKeys *k)
{
    k->count = 0;
    auto add = [k](const char *keys, const char *label) {
        if (keys == nullptr || keys[0] == '\0' || k->count >= 48) return;
        k->text[k->count] = hb::keys::describe(label);
        k->lines[k->count] = {keys, k->text[k->count].c_str()};
        ++k->count;
    };
    for (int m = 0; m < a->menuCount; ++m)
        for (int i = 0; i < a->menus[m].count; ++i) add(a->menus[m].items[i].shortcut, a->menus[m].items[i].label);
    const int fromMenus = k->count;  // toolbar buttons that repeat a menu item are left out
    for (int t = 0; t < a->toolCount; ++t)
        if (a->tools[t].shortcut && !hb::keys::listed(k->lines, fromMenus, a->tools[t].shortcut))
            add(a->tools[t].shortcut, a->tools[t].label);
}

// The sections in order: `first` (the app on screen) first, then the global
// keys, then System and every other app. `keep` holds the per-app lines.
int buildSections(const App *first, hb::keys::Section *out, int max, AppKeys *keep, hb::keys::Line *globals,
                  std::string *titles)
{
    int n = 0, used = 0;
    auto addApp = [&](const App *a, const char *suffix) {
        if (a == nullptr || n >= max || used >= kMaxApps + 1) return;
        collectApp(a, &keep[used]);
        titles[n] = std::string(a->name) + suffix;
        out[n] = {titles[n].c_str(), keep[used].lines, keep[used].count};
        ++used;
        ++n;
    };
    addApp(first, " (this app)");
    int g = 0;
    for (const hb::keys::Line &l : kShellKeys) globals[g++] = l;
    for (const GlobalShortcut &gs : s_globals)
        if (gs.run != nullptr && gs.keys != nullptr) globals[g++] = {gs.keys, gs.does};
    titles[n] = "Everywhere";
    out[n++] = {titles[n - 1].c_str(), globals, g};
    if (s_system.app != first) addApp(s_system.app, "");
    for (int i = 0; i < s_model.appCount; ++i)
        if (s_apps[i].app != first) addApp(s_apps[i].app, "");
    return n;
}

constexpr int kMaxSections = kMaxApps + 3;
constexpr int kMaxGlobals = sizeof kShellKeys / sizeof kShellKeys[0] + 4;

struct KeysScratch {
    hb::keys::Section sections[kMaxSections];
    AppKeys apps[kMaxApps + 1];
    hb::keys::Line globals[kMaxGlobals];
    std::string titles[kMaxSections];
};

}  // namespace

std::string shortcutsMarkdown()
{
    auto *k = new KeysScratch();  // PSRAM by size (malloc's rule)
    const int n = buildSections(nullptr, k->sections, kMaxSections, k->apps, k->globals, k->titles);
    std::string md = hb::keys::markdown(k->sections, n);
    delete k;
    return md;
}

// Each section is a heading and two multi-line labels (keys | what they do):
// ~3 objects a section, not one row per shortcut (LVGL objects are internal RAM).
static lv_obj_t *s_keysBody = nullptr;

static bool shortcutsKey(uint32_t code, uint8_t mods)
{
    if (mods != 0 || s_keysBody == nullptr) return false;
    const int page = lv_obj_get_height(s_keysBody) - 60;
    int dy = 0;
    switch (code) {
        case hb::keymap::kKeyDown: dy = 60; break;
        case hb::keymap::kKeyUp: dy = -60; break;
        case hb::keymap::kKeyPageDown:
        case hb::keymap::kKeyRight: dy = page; break;  // the Tab5 keyboard has no PgUp / PgDn
        case hb::keymap::kKeyPageUp:
        case hb::keymap::kKeyLeft: dy = -page; break;
        default: return false;
    }
    // Clamp to the content: scroll_by would run past either end.
    const int top = lv_obj_get_scroll_top(s_keysBody), bottom = lv_obj_get_scroll_bottom(s_keysBody);
    if (dy > bottom) dy = bottom;
    if (-dy > top) dy = -top;
    if (dy != 0) lv_obj_scroll_by(s_keysBody, 0, -dy, LV_ANIM_OFF);
    return true;
}

void openShortcuts()
{
    auto *k = new KeysScratch();
    const int n = buildSections(currentApp(), k->sections, kMaxSections, k->apps, k->globals, k->titles);
    lv_obj_t *body = hb::dialog::open("Keyboard shortcuts   (Up / Down, Left / Right a page)", 1000,
                                      [](bool) { s_keysBody = nullptr; });
    hb::dialog::hideButtons();
    hb::dialog::setKeyHandler(shortcutsKey);
    for (int i = 0; i < n; ++i) {
        const hb::keys::Section &s = k->sections[i];
        if (s.count == 0) continue;
        lv_obj_t *h = lv_label_create(body);
        lv_label_set_text(h, s.title);
        lv_obj_set_style_text_font(h, theme::font(Font::Title), 0);
        lv_obj_set_style_pad_top(h, i == 0 ? 0 : 14, 0);
        // One table a section: a long description wraps onto more lines and
        // its row grows, so keys and descriptions stay side by side.
        lv_obj_t *t = lv_table_create(body);
        lv_obj_remove_style_all(t);
        lv_obj_remove_flag(t, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_table_set_column_count(t, 2);
        lv_table_set_row_count(t, (uint32_t)s.count);
        lv_table_set_column_width(t, 0, 300);
        lv_table_set_column_width(t, 1, 640);
        lv_obj_set_style_text_font(t, theme::font(Font::Body), LV_PART_ITEMS);
        lv_obj_set_style_pad_ver(t, 3, LV_PART_ITEMS);
        lv_obj_set_style_pad_hor(t, 0, LV_PART_ITEMS);
        for (int j = 0; j < s.count; ++j) {
            lv_table_set_cell_value(t, (uint32_t)j, 0, s.lines[j].keys);
            lv_table_set_cell_value(t, (uint32_t)j, 1, s.lines[j].does);
        }
    }
    delete k;
    // The body is the dialog's scroller (it gets a fixed height when too tall).
    s_keysBody = body;
}

// ---- Brightness, Alt+= / Alt+- (docs/SHORTCUTS.md §1) ---------------------------
// The backlight follows every press at once; the setting (an NVS commit) is
// written once the keys rest for a second, not on each auto-repeat.

static lv_timer_t *s_brightSave = nullptr;
static int32_t s_brightPending = -1;

static void stepBrightness(int dir)
{
    const int32_t now = s_brightPending >= 0 ? s_brightPending : hb::settings::get(hb::settings::Key::Brightness);
    s_brightPending = hb::settings::brightnessStep(now, dir);
    hb::board::setBrightness(s_brightPending);
    char msg[24];
    snprintf(msg, sizeof msg, "Brightness %d%%", (int)s_brightPending);
    toast(msg);
    if (s_brightSave == nullptr) {
        s_brightSave = lv_timer_create([](lv_timer_t *t) {
            lv_timer_pause(t);
            if (s_brightPending >= 0) hb::settings::set(hb::settings::Key::Brightness, s_brightPending);
            s_brightPending = -1;
        }, 1000, nullptr);
    }
    lv_timer_reset(s_brightSave);
    lv_timer_resume(s_brightSave);
}

static bool s_takeover = false;
static bool s_lockOwed = false;

void setTakeover(bool on)
{
    if (s_takeover == on) return;
    s_takeover = on;
    if (on) closeMenu();
    if (!on && s_lockOwed) hb::lock::lockNow();
    s_lockOwed = false;
}

static bool globalKey(const hb::input::KeyEvent &ev)
{
    if (!ev.pressed || s_cur == nullptr) return false;
    const uint32_t c = ev.key.code;
    const uint8_t m = ev.key.mods;

    if (m == kCtrl && c == 'l') {  // the bag lock: in every app, over a dialog, a menu or an alert
        bagLock();
        return true;
    }
    if (hb::alert::handleKey(c, m)) return true;  // an alert is above everything, the lock too

    if (hb::lock::locked()) {  // only the PIN field and its Enter, nothing else
        if (hb::dialog::isOpen() && hb::dialog::handleKey(c, m)) return true;
        return isCommand(ev.key);
    }
    if (s_takeover && !(m == kAlt && (c == '=' || c == '+' || c == '-'))) {
        if (hb::dialog::isOpen() && hb::dialog::handleKey(c, m)) return true;
        return isCommand(ev.key);
    }

    if (m == kAlt && c >= '1' && c <= '9') {  // app bar, Alt+1…9 by position
        switchTo((int)(c - '1'));
        return true;
    }
    if (m == kAlt && c == 'h') {  // the shortcut list, from any app
        openShortcuts();
        return true;
    }
    if (m == kAlt && c == 'p') {  // pause / resume what plays, from any app (docs/apps/listen.md)
        const hb::audio::PlayStatus st = hb::audio::playStatus();
        if (st.state == hb::audio::Play::Stopped) {
            toast("Nothing is playing");
        } else {
            hb::audio::pause(st.state == hb::audio::Play::Playing);
            toast(st.state == hb::audio::Play::Playing ? "Paused - Alt+P resumes" : "Playing");
        }
        updateStatus(nullptr);
        return true;
    }
    if (m == kAlt && (c == '=' || c == '+' || c == '-')) {  // brightness, over a menu or dialog too
        stepBrightness(c == '-' ? -1 : 1);
        return true;
    }
    if (m == kCtrl && c == ' ') {  // menu, Ctrl+Space
        menuOpen() ? closeMenu() : openMenu();
        return true;
    }
    if (menuOpen()) return menuKey(c);
    if (hb::dialog::isOpen()) {
        if (hb::dialog::handleKey(c, m)) return true;
        return isCommand(ev.key);  // a chord is never text, even in a dialog
    }
    if (m == kCtrl && c >= 'a' && c <= 'z' && currentApp()->takesCtrl != nullptr && currentApp()->takesCtrl(ev)) return true;
    if (m == kCtrl && c == 't') {
        setToolbarVisible(!s_toolbarVisible);
        return true;
    }
    if (m == kCtrl && (c == '=' || c == '+')) {
        zoomBy(1);
        return true;
    }
    if (m == kCtrl && c == '-') {
        zoomBy(-1);
        return true;
    }
    if (m == kCtrl && c == 'k') {  // pin / unpin (the shell's App bar menu)
        pinCurrent();
        return true;
    }
    for (const GlobalShortcut &g : s_globals) {
        if (g.run != nullptr && g.code == c && g.mods == m) {
            g.run();
            return true;
        }
    }
    const App *app = currentApp();
    for (int i = 0; i < app->menuCount; ++i) {  // the app's own shortcuts
        for (int j = 0; j < app->menus[i].count; ++j) {
            const MenuItem &item = app->menus[i].items[j];
            if (item.code != 0 && item.code == c && item.mods == m) {
                if (item.run != nullptr) item.run();
                return true;
            }
        }
    }
    if (app->onKey != nullptr && app->onKey(ev)) return true;
    return false;  // to the focused widget
}

// ---- Sleep ---------------------------------------------------------------------------

void applyScreenSettings()
{
    if (!hb::input::asleep()) hb::board::setBrightness(hb::settings::get(hb::settings::Key::Brightness));
}

// While asleep, a transparent shield over everything takes the first touch:
// it wakes the screen and goes no further, as the first key does in hb_input.
static lv_obj_t *s_shield = nullptr;

static void wake();

static void removeShield()
{
    if (s_shield == nullptr) return;
    lv_obj_delete_async(s_shield);  // may be called from the shield's own event
    s_shield = nullptr;
}

static uint32_t s_sleptAt = 0;  // lv_tick when the screen went off

// The bag lock: asleep, plus hb_input swallowing every key. The shield stays
// up (lv_layer_sys is above alerts), so no touch reaches anything either.
static bool s_bag = false;
static std::atomic<int64_t> s_bagSinceUs{0};  // esp_timer time; 0 = not locked
static void bagPanel(const char *hint);
static bool s_touchWake = false;  // the shield took the waking touch (else a key)

static void goToSleep(const char *why)
{
    if (hb::input::asleep()) return;
    {
        s_sleptAt = lv_tick_get();
        hb::board::setBrightness(0);
        hb::input::setAsleep(true);
        s_shield = lv_obj_create(lv_layer_sys());
        lv_obj_remove_style_all(s_shield);
        lv_obj_set_size(s_shield, LV_PCT(100), LV_PCT(100));
        lv_obj_add_flag(s_shield, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(
            s_shield,
            [](lv_event_t *) {
                if (s_bag) {
                    bagPanel("Slide to unlock, or press Ctrl+U twice");
                    return;
                }
                if (!hb::input::asleep()) return;
                hb::input::setAsleep(false);
                s_touchWake = true;
                wake();
            },
            LV_EVENT_PRESSED, nullptr);
        ESP_LOGI(TAG, "screen asleep (%s)", why);
    }
}

void sleepNow() { goToSleep("on request"); }

static void sleepTimer(lv_timer_t *)
{
    const int32_t after = hb::settings::get(hb::settings::Key::SleepSeconds);
    if (after == 0 || hb::input::asleep() || hb::alert::isOpen()) return;  // an alert stays lit
    // Activity is the more recent of a key (hb_input) and any LVGL input —
    // touch included (it used to count keys only: the screen slept while
    // being touched).
    uint32_t idle = hb::input::idleMs();
    const uint32_t lvIdle = lv_display_get_inactive_time(nullptr);
    if (lvIdle < idle) idle = lvIdle;
    if (idle > (uint32_t)after * 1000u) goToSleep("timeout");
}

// ---- Bag lock --------------------------------------------------------------------------

static lv_obj_t *s_bagPanel = nullptr;
static lv_obj_t *s_bagHint = nullptr;
static lv_timer_t *s_bagDark = nullptr;
constexpr uint32_t kBagPanelMs = 6000, kBagAlertMs = 30000;

static void bagUnlock();

// Lights the screen for `ms`, then dark again (the lock stays).
static bool s_bagLit = false;
static void bagLight(uint32_t ms)
{
    if (!s_bagLit) hb::board::setBrightness(hb::settings::get(hb::settings::Key::Brightness));
    s_bagLit = true;
    if (s_bagDark == nullptr) {
        s_bagDark = lv_timer_create(
            [](lv_timer_t *t) {
                lv_timer_pause(t);
                s_bagLit = false;
                if (!s_bag) return;
                hb::board::setBrightness(0);
                if (s_bagPanel != nullptr) lv_obj_add_flag(s_bagPanel, LV_OBJ_FLAG_HIDDEN);
            },
            ms, nullptr);
    }
    lv_timer_set_period(s_bagDark, ms);
    lv_timer_reset(s_bagDark);
    lv_timer_resume(s_bagDark);
}

// The lock panel: says how to unlock, and carries the touch way — a slider
// that only moves by dragging its knob (a tap on the track does nothing).
static void bagPanel(const char *hint)
{
    if (s_bagPanel == nullptr) {
        s_bagPanel = lv_obj_create(lv_layer_sys());
        lv_obj_remove_style_all(s_bagPanel);
        lv_obj_add_style(s_bagPanel, theme::field(), 0);
        lv_obj_set_style_bg_opa(s_bagPanel, LV_OPA_COVER, 0);
        lv_obj_set_size(s_bagPanel, LV_PCT(100), LV_PCT(100));
        lv_obj_add_flag(s_bagPanel, LV_OBJ_FLAG_CLICKABLE);  // nothing falls through to the shield
        lv_obj_remove_flag(s_bagPanel, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(s_bagPanel, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(s_bagPanel, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(s_bagPanel, 40, 0);

        lv_obj_t *title = lv_label_create(s_bagPanel);
        lv_label_set_text(title, "Locked");
        lv_obj_set_style_text_font(title, theme::font(Font::BodyBold), 0);

        s_bagHint = lv_label_create(s_bagPanel);
        lv_obj_add_style(s_bagHint, theme::muted(), 0);

        lv_obj_t *s = lv_slider_create(s_bagPanel);
        lv_obj_set_size(s, 640, 48);
        lv_slider_set_range(s, 0, 100);
        lv_obj_add_flag(s, LV_OBJ_FLAG_ADV_HITTEST);  // the knob only
        lv_obj_add_style(s, theme::raised(), LV_PART_MAIN);  // framed: the track must be seen
        lv_obj_add_style(s, theme::inkFill(), LV_PART_INDICATOR);
        lv_obj_add_style(s, theme::inkFill(), LV_PART_KNOB);
        lv_obj_set_style_pad_all(s, 12, LV_PART_KNOB);
        lv_obj_add_event_cb(
            s,
            [](lv_event_t *e) {
                lv_obj_t *sl = lv_event_get_target_obj(e);
                if (lv_slider_get_value(sl) >= 95) bagUnlock();
                else lv_slider_set_value(sl, 0, LV_ANIM_OFF);
            },
            LV_EVENT_RELEASED, nullptr);
        // Dragging keeps the panel lit.
        lv_obj_add_event_cb(s, [](lv_event_t *) { bagLight(kBagPanelMs); }, LV_EVENT_VALUE_CHANGED, nullptr);
    }
    lv_label_set_text(s_bagHint, hint);
    lv_obj_remove_flag(s_bagPanel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_bagPanel);
    bagLight(kBagPanelMs);
}

static void bagEngage(const char *why)
{
    if (s_bag) return;
    closeMenu();
    goToSleep(why);  // screen off and the shield up (a no-op when already asleep)
    s_bag = true;
    s_bagSinceUs = esp_timer_get_time();
    hb::input::setAsleep(true);
    hb::input::setLocked(true);
    if (hb::settings::get(hb::settings::Key::BagLocked) != 1) hb::settings::set(hb::settings::Key::BagLocked, 1);
    ESP_LOGI(TAG, "bag lock on (%s)", why);
}

static void bagUnlock()
{
    if (!s_bag) return;
    s_bag = false;
    s_bagSinceUs = 0;
    hb::input::setLocked(false);
    hb::input::setAsleep(false);
    hb::settings::set(hb::settings::Key::BagLocked, 0);
    if (s_bagDark != nullptr) lv_timer_pause(s_bagDark);
    s_bagLit = false;
    if (s_bagPanel != nullptr) {
        lv_obj_delete_async(s_bagPanel);  // may be called from its slider's event
        s_bagPanel = nullptr;
        s_bagHint = nullptr;
    }
    ESP_LOGI(TAG, "bag lock off");
    wake();  // the shield goes, the screen lights, the PIN lock shows when set
}

void bagLock() { bagEngage("Ctrl+L"); }
bool bagLocked() { return s_bag; }
int64_t bagLockedSeconds()
{
    const int64_t since = s_bagSinceUs;
    return since == 0 ? -1 : (esp_timer_get_time() - since) / 1000000;
}

// hb_input, LVGL task: the first Ctrl+U of the pair, or the unlock itself.
static void bagKey(bool unlocked)
{
    if (unlocked) bagUnlock();
    else bagPanel("Press Ctrl+U again to unlock");
}

void wakeScreen()
{
    if (s_bag) {  // an alert while locked: light it, answer it after unlocking
        if (s_bagPanel != nullptr) lv_obj_add_flag(s_bagPanel, LV_OBJ_FLAG_HIDDEN);
        bagLight(kBagAlertMs);
        return;
    }
    lv_display_trigger_activity(nullptr);  // the sleep timer starts counting again
    if (!hb::input::asleep()) return;
    hb::input::setAsleep(false);
    wake();
}

static void wake()
{
    const uint32_t asleepMs = lv_tick_elaps(s_sleptAt);
    ESP_LOGI(TAG, "woken by a %s (swallowed) after %u s", s_touchWake ? "touch" : "key", (unsigned)(asleepMs / 1000));
    s_touchWake = false;
    removeShield();
    // The device shows what is next (PROJECT.md §1.3): after a long sleep the
    // screen wakes to System's dashboard; the other apps keep their state.
    const int32_t rule = hb::settings::get(hb::settings::Key::WakeDash);
    if (s_takeover) {
        hb::board::setBrightness(hb::settings::get(hb::settings::Key::Brightness));
        s_lockOwed = hb::lock::enabled();
        return;
    }
    if (rule == 1 || (rule == 0 && asleepMs >= 10u * 60u * 1000u)) switchTo(0);
    hb::board::setBrightness(hb::settings::get(hb::settings::Key::Brightness));
    hb::lock::lockNow();  // the waking key or touch is already swallowed
}

// ---- Start -----------------------------------------------------------------------------

static void loadBar()
{
    char buf[256] = {};
    size_t len = sizeof(buf) - 1;
    const bool saved = hb::settings::getBlob(kNvsBar, buf, &len) == ESP_OK;
    if (saved) buf[len] = '\0';
    s_model.load(saved ? buf : kDefaultPinned);
    ESP_LOGI(TAG, "bar: %s (%s)", saved ? buf : kDefaultPinned, saved ? "saved" : "default");
}

palette::Correction correctionFromSettings()
{
    using hb::settings::Key;
    palette::Correction c;
    c.on = hb::settings::get(Key::PanelOn) != 0;
    c.r = (int16_t)hb::settings::get(Key::PanelGainR);
    c.g = (int16_t)hb::settings::get(Key::PanelGainG);
    c.b = (int16_t)hb::settings::get(Key::PanelGainB);
    c.gamma = (int16_t)hb::settings::get(Key::PanelGamma);
    c.sat = (int16_t)hb::settings::get(Key::PanelSat);
    c.lift = (int16_t)hb::settings::get(Key::PanelLift);
    return c;
}

esp_err_t start()
{
    if (s_system.app == nullptr) return ESP_ERR_INVALID_STATE;
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    theme::setCorrection(correctionFromSettings());
    theme::init(static_cast<theme::Theme>(hb::settings::get(hb::settings::Key::Theme)));
    s_extras.app = &kExtrasApp;
    loadBar();

    s_screen = lv_screen_active();
    lv_obj_remove_style_all(s_screen);
    lv_obj_add_style(s_screen, theme::field(), 0);
    lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    s_contentArea = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_contentArea);
    lv_obj_set_pos(s_contentArea, 0, 0);
    lv_obj_set_size(s_contentArea, kContentW, kContentH);
    lv_obj_remove_flag(s_contentArea, LV_OBJ_FLAG_SCROLLABLE);

    buildToolbar(s_screen);
    buildAppBar(s_screen);

    s_toast = lv_label_create(s_screen);
    lv_obj_add_style(s_toast, theme::selected(), 0);
    lv_obj_set_style_pad_hor(s_toast, 16, 0);
    lv_obj_set_style_pad_ver(s_toast, 8, 0);
    lv_obj_set_style_text_font(s_toast, theme::font(Font::BodyBold), 0);
    lv_obj_align(s_toast, LV_ALIGN_BOTTOM_LEFT, 16, -(kAppBarH + 16));
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    hb::input::setGlobalHandler(globalKey);
    hb::input::setWakeHandler(wake);
    hb::input::setLockedHandler(bagKey);
    lv_timer_create(sleepTimer, 1000, nullptr);

    switchToState(&s_system);
    updateStatus(nullptr);
    hb::lock::lockNow();  // when a PIN is set, the device starts locked
    // Locked when it went off, or switched on by the RTC for a reminder
    // (main sets the key): it starts locked, and says so for a moment.
    if (hb::settings::get(hb::settings::Key::BagLocked) == 1) {
        bagEngage("still locked at boot");
        bagPanel("Slide to unlock, or press Ctrl+U twice");
    }
    lvgl_port_unlock();
    applyScreenSettings();
    return ESP_OK;
}

}  // namespace hb::shell
