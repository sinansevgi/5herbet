#pragma once

// The clock service — hb_time's platform half (PROJECT.md §8). No logic here:
// trust is decided by hb_clock_trust.h, formats by hb_format.h.
//
// The system clock (POSIX time) is UTC; the home zone is applied as TZ. Every
// accepted set also writes the RTC (UTC) and persists the epoch to NVS.
// Thread-safe: SNTP calls clockSet() from the network worker, the UI from the
// LVGL task.

#include <cstdint>

#include "hb_clock_trust.h"
#include "hb_format.h"
#include "hb_zones.h"

namespace hb::time {

// Boot step 1/5 (PROJECT.md §4.4): apply the saved zone, then offer the RTC.
// Needs hb::settings::init() and hb::board::initBus() first.
void clockInit();

// Offers a time from a source. Returns true when it was applied. Logged
// either way. Never call with the LVGL lock held if a listener takes it.
bool clockSet(Source s, int64_t utc);

Source clockSource();
int64_t clockLastSetUtc();  // 0 = never this boot
Source clockLastSetSource();

// Called after every accepted set or zone change, on the caller's task. At
// most four; for screens to refresh (they take the LVGL lock themselves).
using ClockListener = void (*)();
void onClockChange(ClockListener fn);

// The home zone (International). Saved by IANA name in NVS.
const Zone &homeZone();
void setHomeZone(const char *iana);

// International formats, read from settings.
bool clock24h();
DateOrder dateOrder();
WeekStart weekStart();

// A wall-clock time in the home zone -> UTC (hb_zone_convert's rules:
// repeated hour -> first, skipped hour -> the transition instant).
int64_t homeLocalToUtc(int year, int month, int day, int hour, int minute, int second);
// The home zone's UTC offset at `utc`, in seconds east.
int32_t homeOffset(int64_t utc);

// The build-time floor (DECISIONS 2026-10-17).
int64_t buildEpoch();

}  // namespace hb::time
