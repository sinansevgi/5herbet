#pragma once

// hb_alerts — the reminder daemon's task (PROJECT.md §4.3; LESSONS H43, H44;
// spec docs/apps/time-engine.md "Daemon"). The one deliberate task purchase
// for the time engine: reminders fire whatever app is in front.
//
// Every tick (30 s, or at once after wake()) runs the tick hooks, then the
// flush hooks. Domains register both — the reminder decision and their
// stores' background writes — so no store needs a task of its own and no
// write happens on the UI task. The service knows nothing of what the hooks
// do (dependencies point down; domains reach it, never the reverse).
//
// Safe before start(): hooks can be added, wake() is a no-op.

#include <cstdint>

#include "esp_err.h"

namespace hb::alerts {

constexpr uint32_t kTickMs = 30000;
constexpr int kMaxHooks = 12;  // of each kind

using TickHook = void (*)(int64_t nowUtc);
using FlushHook = void (*)();

// Before start(). False when the table is full.
bool addTickHook(TickHook fn);
bool addFlushHook(FlushHook fn);

// Starts the task (boot step 5, after the stores loaded).
esp_err_t start();

// Runs a tick now (an edit, a clock set, a zone change). Any task; never blocks.
void wake();

// A tick hook's hint: the next instant (UTC seconds) something is due, so the
// tick lands on it rather than up to kTickMs late. Kept until that tick runs;
// the earliest hint wins. Any task.
void wakeAt(int64_t utc);

// Runs the flush hooks on the caller's task (self-test, power-off).
void flushNow();

}  // namespace hb::alerts
