// Time: the app descriptor, view switching, keys, refresh (docs/apps/time.md).

#include "hb_app_time.h"

#include <sys/time.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>

#include "esp_log.h"
#include "hb_clock.h"
#include "hb_icons.h"
#include "hb_keymap.h"
#include "time_ui.h"

namespace hb::app::time {

static const char *TAG = "time";

using namespace hb::keymap;

State g;
hb::focus::List *g_focus = nullptr;
void (*g_previewTone)(int tone) = nullptr;
bool (*g_hereSource)(hb::time::SavedGpsFix *out) = nullptr;

void setTonePreview(void (*play)(int tone)) { g_previewTone = play; }
void setHereSource(bool (*getFix)(hb::time::SavedGpsFix *out)) { g_hereSource = getFix; }

static std::atomic<bool> s_changed{true};
static bool s_visible = false;
static bool s_rebuildPending = false;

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

int64_t nowMs()
{
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

void fmtTime(char *buf, size_t len, WallMinutes m)
{
    hb::time::formatTime(buf, len, m / 60, m % 60, hb::time::clock24h());
}

const char *dayName(int wday)
{
    static const char *const k[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    return k[(wday % 7 + 7) % 7];
}

void fmtOffset(char *buf, size_t len, int32_t seconds)
{
    const char sign = seconds < 0 ? '-' : '+';
    const int32_t a = seconds < 0 ? -seconds : seconds;
    snprintf(buf, len, "%c%ldh%02ldm", sign, (long)(a / 3600), (long)(a % 3600 / 60));
}

// ---- the copies --------------------------------------------------------------------------

static void readAll(const hb::time::Books &b, void *)
{
    g.now = b.now;
    g.today = b.today;
    g.trusted = b.trusted;
    g.home = b.home;
    g.world = b.timers->world;
    g.countdown = b.timers->countdown;
    g.pomodoro = b.timers->pomodoro;
    *g.stopwatch = b.timers->stopwatch;
    g.readOnly = b.timers->readOnly;
    g.alarms->clear();
    for (size_t i = 0; i < b.alarms->size(); ++i) {
        const hb::time::Alarm &a = (*b.alarms)[i];
        if (!a.ok) continue;
        AlarmRow r{};
        hb::time::copyUtf8(r.id, sizeof r.id, a.id());
        hb::time::copyUtf8(r.label, sizeof r.label, a.title());
        r.time = a.time;
        r.days = a.days;
        r.date = a.date;
        r.enabled = a.enabled;
        r.tone = hb::time::toneOf(a.node);
        r.snooze = a.snooze;
        g.alarms->push_back(r);
    }
}

void read()
{
    s_changed = false;
    hb::time::scheduleRead(readAll, nullptr);
}

void rebuild()
{
    if (g.root == nullptr) return;
    if (s_visible) {
        static const char *const kNames[] = {"World clock", "Alarms", "Timers"};
        hb::shell::setViewTitle(kNames[(int)g.view]);
    }
    const int keep = g_focus->current();
    const uint8_t keepKind = g_focus->focused() ? g_focus->focused()->kind : 0xFF;
    const uint32_t t0 = esp_log_timestamp();
    read();
    if (g.page != nullptr) lv_obj_delete(g.page);
    g_focus->clear();
    lv_obj_update_layout(g.root);
    g.page = plainBox(g.root);
    lv_obj_set_size(g.page, LV_PCT(100), LV_PCT(100));
    switch (g.view) {
        case View::World: buildWorld(g.page); break;
        case View::Alarms: buildAlarms(g.page); break;
        case View::Timers: buildTimers(g.page); break;
    }
    // The same stop again when the view kept its shape (a tick, an edit).
    int target = 0;
    if (keep >= 0 && keep < (int)g_focus->size() && (*g_focus)[(size_t)keep].kind == keepKind) target = keep;
    g_focus->focus(target);
    ESP_LOGI(TAG, "view %d built in %u ms", (int)g.view, (unsigned)(esp_log_timestamp() - t0));
}

static void setView(View v)
{
    if (g.view != v) g_focus->clear();
    g.view = v;
    rebuild();
}

void activate(const hb::focus::Item &it)
{
    switch (it.kind) {
        case kHome: openFinder(true, 0); break;
        case kCity:
        case kMap: openFinder(false, 0); break;
        case kPin:
            if (it.index < g.world.pinnedCount) {
                char slug[hb::time::kSlugLen];
                snprintf(slug, sizeof slug, "%s", g.world.pinned[it.index]);
                hb::time::scheduleEditTimers(
                    [](hb::time::TimeState &s, int64_t, const LocalDate &, void *p) {
                        hb::time::copyUtf8(s.world.city, sizeof s.world.city, static_cast<const char *>(p));
                        s.dirty = true;
                    },
                    slug);
                requestRebuild();
            }
            break;
        case kAlarm:
            if (it.index < (int)g.alarms->size()) editAlarm((*g.alarms)[(size_t)it.index]);
            break;
        case kNoAlarm: newAlarm(); break;
        default: break;  // the timers act on Enter / Space in timersKey
    }
}

// ---- commands ------------------------------------------------------------------------------

static void cmdNewAlarm()
{
    if (g.view != View::Alarms) setView(View::Alarms);
    newAlarm();
}

static const hb::shell::Tool kTools[] = {
    {HB_ICON_INTERNATIONAL, "World", [] { setView(View::World); }, "Ctrl+W"},
    {LV_SYMBOL_BELL, "Alarms", [] { setView(View::Alarms); }, "Ctrl+A"},
    {LV_SYMBOL_LOOP, "Timers", [] { setView(View::Timers); }, "Ctrl+R"},
    {LV_SYMBOL_PLUS, "New alarm", cmdNewAlarm, "Ctrl+N"},
};

static const hb::shell::MenuItem kViewItems[] = {
    {"World clock", "Ctrl+W", 'w', kCtrl, [] { setView(View::World); }},
    {"Alarms", "Ctrl+A", 'a', kCtrl, [] { setView(View::Alarms); }},
    {"Timers", "Ctrl+R", 'r', kCtrl, [] { setView(View::Timers); }},
    {"Toolbar on/off", "Ctrl+T", 0, 0, [] { hb::shell::setToolbarVisible(!hb::shell::toolbarVisible()); }},
};
static const hb::shell::MenuItem kCityItems[] = {
    {"Find a city...", "Ctrl+F", 'f', kCtrl, [] {
         setView(View::World);
         openFinder(false, 0);
     }},
    {"Set home city...", "Ctrl+O", 'o', kCtrl, [] {
         if (g.view == View::Timers) timerSettings();
         else openFinder(true, 0);
     }},
    {"Pin / unpin the city", "Ctrl+P", 'p', kCtrl, pinCity},
    {"Swap home and city", "Ctrl+E", 'e', kCtrl, swapCities},
};
static const hb::shell::MenuItem kAlarmItems[] = {
    {"New alarm", "Ctrl+N", 'n', kCtrl, cmdNewAlarm},
    {"Edit", "Enter", 0, 0, [] { g_focus->activateCurrent(); }},
    {"On / off", "Space", 0, 0, toggleFocusedAlarm},
    {"Delete", "Ctrl+X", 'x', kCtrl, deleteFocusedAlarm},
};
static const hb::shell::MenuItem kTimerItems[] = {
    {"Start / pause", "Enter", 0, 0, [] { timersKey(kKeyEnter); }},
    {"Lap / reset / stop", "Space", 0, 0, [] { timersKey(' '); }},
    {"Lengths...", "Ctrl+O", 0, 0, timerSettings},
};
static const hb::shell::Menu kMenus[] = {
    {"View", kViewItems, 4},
    {"City", kCityItems, 4},
    {"Alarm", kAlarmItems, 4},
    {"Timer", kTimerItems, 3},
};

static bool onKey(const hb::input::KeyEvent &ev)
{
    if (ev.key.mods != 0) return false;
    const uint32_t c = ev.key.code;
    if (c == kKeyEsc && g.view != View::World) return true;  // every view is a root: Esc does nothing
    switch (g.view) {
        case View::World: return worldKey(c);
        case View::Alarms: return alarmsKey(c);
        case View::Timers: return timersKey(c);
    }
    return false;
}

static void create(lv_obj_t *content)
{
    void *mem = cJSON_malloc(sizeof(hb::focus::List));
    g_focus = mem ? new (mem) hb::focus::List(activate) : nullptr;
    mem = cJSON_malloc(sizeof(hb::time::Stopwatch));
    g.stopwatch = mem ? new (mem) hb::time::Stopwatch() : nullptr;
    mem = cJSON_malloc(sizeof(hb::json::Vec<AlarmRow>));
    g.alarms = mem ? new (mem) hb::json::Vec<AlarmRow>() : nullptr;
    g.root = content;
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    hb::time::onScheduleChange([] { s_changed = true; });
    // Store changes (any task) and the clocks: once a second, while shown.
    lv_timer_create(
        [](lv_timer_t *) {
            if (!s_visible) return;
            if (s_changed) rebuild();
            else if (g.view == View::World) worldTick();
        },
        1000, nullptr);
    // The running timers' digits: 10 Hz, only while the Timers view is shown.
    lv_timer_create(
        [](lv_timer_t *) {
            if (!s_visible || g.view != View::Timers) return;
            if (s_changed) rebuild();
            else timersTick();
        },
        100, nullptr);
    rebuild();
}

static void onShow()
{
    s_visible = true;
    rebuild();  // the time moved while hidden
}

static void onHide() { s_visible = false; }

static const hb::shell::App kApp = {
    "time", "Time", HB_ICON_TIME, kTools, 4, kMenus, 4, create, onShow, onHide, onKey, nullptr, nullptr,
};

const hb::shell::App *app() { return &kApp; }

static void show(View v)
{
    g.view = v;
    hb::shell::switchToApp("time");
    if (g.root != nullptr) rebuild();
}

void showWorld() { show(View::World); }
void showAlarms() { show(View::Alarms); }
void showTimers() { show(View::Timers); }

}  // namespace hb::app::time
