#pragma once

// Time's internals, shared by its files (not a public header). Each view is
// rebuilt from copies read under the store's lock (scheduleRead); the clocks
// and timers then tick on LVGL timers from those copies.

#include <cstddef>
#include <cstdint>

#include "hb_cities.h"
#include "hb_draft.h"
#include "hb_focus.h"
#include "hb_geo.h"
#include "hb_schedule_store.h"
#include "hb_shell.h"
#include "hb_theme.h"
#include "hb_timers.h"
#include "hb_widgets.h"
#include "lvgl.h"

namespace hb::app::time {

using hb::theme::Font;
using hb::time::City;
using hb::time::LocalDate;
using hb::time::WallMinutes;
using hb::widgets::label;
using hb::widgets::plainBox;

enum class View : uint8_t { World, Alarms, Timers };

// Focus stop kinds (hb::focus::Item::kind).
enum Kind : uint8_t {
    kHome, kCity, kMap, kPin,  // World
    kAlarm, kNoAlarm,          // Alarms
    kStopwatch, kCountdown, kPomodoro,  // Timers
};

// One alarm, copied for drawing.
struct AlarmRow {
    char id[24];
    char label[64];
    WallMinutes time;
    uint8_t days;
    LocalDate date;
    bool enabled;
    hb::time::Tone tone;
    int32_t snooze;
};

struct State {
    View view = View::World;
    lv_obj_t *root = nullptr, *page = nullptr;
    // The copies (scheduleRead).
    int64_t now = 0;
    LocalDate today;
    bool trusted = false;
    hb::time::Tz home;
    hb::time::WorldPrefs world;
    hb::time::Countdown countdown;
    hb::time::Pomodoro pomodoro;
    hb::time::Stopwatch *stopwatch = nullptr;  // PSRAM (its laps)
    hb::json::Vec<AlarmRow> *alarms = nullptr;
    bool readOnly = false;
};

extern State g;
extern void (*g_previewTone)(int tone);
extern bool (*g_hereSource)(hb::time::SavedGpsFix *out);
extern hb::focus::List *g_focus;

void rebuild();
void requestRebuild();
void read();  // refresh the copies only (the timers' 10 Hz path)
int64_t nowMs();
void fmtTime(char *buf, size_t len, WallMinutes m);
const char *dayName(int wday);
// "+1h00m", "-5h30m", "+0h00m".
void fmtOffset(char *buf, size_t len, int32_t seconds);

// world.cpp
void buildWorld(lv_obj_t *parent);
bool worldKey(uint32_t code);
void worldTick();  // once a second while shown: times, the map once a minute
void openFinder(bool asHome, uint32_t firstChar);
void pinCity();
void swapCities();
const City *homeCity();
const City *chosenCity();

// alarms.cpp
void buildAlarms(lv_obj_t *parent);
bool alarmsKey(uint32_t code);
void newAlarm();
void editAlarm(const AlarmRow &a);
void deleteFocusedAlarm();
void toggleFocusedAlarm();

// timers_view.cpp
void buildTimers(lv_obj_t *parent);
bool timersKey(uint32_t code);
void timersTick();  // 10 Hz while shown
void timerSettings();  // Ctrl+O: countdown length / pomodoro lengths

void activate(const hb::focus::Item &it);

}  // namespace hb::app::time
