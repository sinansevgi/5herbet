#pragma once

// hb_app_time — bar cell 3: the world clock with its map, alarms, and the
// stopwatch / countdown / pomodoro timers (docs/apps/time.md).

#include "hb_geo.h"
#include "hb_shell.h"

namespace hb::app::time {

const hb::shell::App *app();

// Links from elsewhere (the dashboard).
void showWorld();
void showAlarms();
void showTimers();

// Plays a sample of an alarm tone off the UI task (main wires it to the alert
// daemon): the Tone choice in the alarm dialog calls it.
void setTonePreview(void (*play)(int tone));

// Supplies the last good GPS fix for Home sunrise / sunset when under 24 h old
// (docs/units/module-gnss.md §6 D3).
void setHereSource(bool (*getFix)(hb::time::SavedGpsFix *out));

}  // namespace hb::app::time
