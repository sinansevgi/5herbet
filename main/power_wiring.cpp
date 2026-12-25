#include "power_wiring.h"

#include <atomic>
#include <cstring>
#include <ctime>

#include "esp_log.h"
#include "esp_system.h"
#include "hb_usb.h"
#include "hb_web.h"
#include "hb_alerts.h"
#include "hb_audio.h"
#include "hb_board.h"
#include "hb_clock.h"
#include "hb_power_plan.h"
#include "hb_schedule_store.h"
#include "hb_settings.h"
#include "hb_shell.h"
#include "schedule_wiring.h"

namespace wiring {

static const char *TAG = "power";

// All on the alert daemon's task, except the flags.
static int64_t s_armed = -1;        // the RTC alarm as last written; -1 = not yet
static int64_t s_due = 0;           // the next reminder, as last planned
static int64_t s_plannedAt = 0;
static std::atomic<bool> s_dirty{true};  // the schedule changed: plan again
static bool s_offFailed = false;    // power stayed on (USB): not tried again while locked
static std::atomic<bool> s_offAsked{false};  // `power off` from the console
static std::atomic<bool> s_goingOff{false};  // powering off: the alarm is not touched
static std::atomic<bool> s_rearm{false};     // what the RTC holds is not s_armed
constexpr int64_t kReplanS = 600;
constexpr int64_t kNearS = 35LL * 86400, kFarS = 400LL * 86400;

void powerBoot()
{
    ESP_LOGI(TAG, "reset reason %d", (int)esp_reset_reason());
    bool fired = false;
    if (hb::board::rtcAlarmTake(&fired) != ESP_OK) return;
    if (!fired) return;
    ESP_LOGI(TAG, "switched on by the RTC alarm: starting locked");
    hb::settings::set(hb::settings::Key::BagLocked, 1);
}

static void plan(int64_t now)
{
    // The far search expands a year of repeats: only when the near one is empty.
    s_due = hb::time::scheduleNextDue(kNearS);
    if (s_due == 0) s_due = hb::time::scheduleNextDue(kFarS);
    s_plannedAt = now;
}

// On whichever task powers off (the menu: the UI's). An alarm that stood down
// because the device was on is armed after all.
static void goingOff(bool going)
{
    if (!going) {
        s_rearm = true;
        s_goingOff = false;
        return;
    }
    s_goingOff = true;
    if (!hb::time::trusted(hb::time::clockSource())) return;
    const int64_t alarm = hb::time::rtcWakeFor((int64_t)time(nullptr), hb::time::scheduleNextDue(kNearS), true);
    if (alarm == 0) return;  // none, or beyond the near search: armed already
    if (hb::board::rtcAlarmSet(alarm) == ESP_OK) ESP_LOGI(TAG, "RTC wake armed for UTC %lld, for the power-off", (long long)alarm);
}

static void arm(int64_t now)
{
    if (s_goingOff) return;
    if (s_rearm.exchange(false)) s_armed = -1;
    const bool trusted = hb::time::trusted(hb::time::clockSource());
    const int64_t alarm = trusted ? hb::time::rtcWakeFor(now, s_due) : 0;
    if (alarm == s_armed) return;
    if (hb::board::rtcAlarmSet(alarm) != ESP_OK) return;  // logged; tried again next tick
    s_armed = alarm;
    if (alarm == 0) {
        ESP_LOGI(TAG, "RTC wake: none (%s)", !trusted ? "clock not set" : s_due == 0 ? "nothing scheduled" : "on, and the next reminder is close");
    } else {
        ESP_LOGI(TAG, "RTC wake armed for UTC %lld, %lld s before the next reminder", (long long)alarm,
                 (long long)(s_due - alarm));
    }
}

static bool busy()
{
    if (ringing()) return true;
    if (hb::audio::recordStatus().active) return true;
    if (hb::usb::busy()) return true;  // a copy
    return hb::audio::playStatus().state == hb::audio::Play::Playing;
}

static void powerOffNow(const char *why)
{
    ESP_LOGW(TAG, "powering off (%s); RTC wake %lld", why, (long long)s_armed);
    hb::alerts::flushNow();  // every store's pending changes first
    hb::board::powerOff();   // returns only if the power stayed on
    s_offFailed = true;
}

static void tick(int64_t now)
{
    if (s_dirty.exchange(false) || now - s_plannedAt >= kReplanS || now < s_plannedAt || (s_due != 0 && s_due <= now))
        plan(now);
    arm(now);
    if (s_offAsked.exchange(false)) {
        powerOffNow("console");
        return;
    }

    // Web desk works on with the screen locked: no power-off under a browser.
    const int64_t lockedFor = hb::web::deskWanted() ? -1 : hb::shell::bagLockedSeconds();
    if (lockedFor < 0) {
        s_offFailed = false;
        return;
    }
    if (s_offFailed) return;
    hb::time::OffInputs in;
    in.now = now;
    in.lockedForS = lockedFor;
    in.setting = hb::settings::get(hb::settings::Key::LockOff);
    in.nextDue = s_due;
    in.clockTrusted = hb::time::trusted(hb::time::clockSource());
    in.busy = busy();
    if (hb::time::shouldPowerOff(in)) powerOffNow("locked");
}

void connectPower()
{
    hb::time::onScheduleChange([] { s_dirty = true; });
    hb::time::onClockChange([] { s_dirty = true; });
    hb::board::onPowerOff(goingOff);
    hb::alerts::addTickHook(tick);
}

void cmdPower(const char *args)
{
    if (strncmp(args, "off", 3) == 0) {
        // The console runs on the UI task: the daemon does it on its next tick.
        s_offAsked = true;
        hb::alerts::wake();
        return;
    }
    ESP_LOGI(TAG, "next reminder UTC %lld; RTC wake armed %lld; locked for %lld s; power-off setting %ld%s",
             (long long)s_due, (long long)s_armed, (long long)hb::shell::bagLockedSeconds(),
             (long)hb::settings::get(hb::settings::Key::LockOff), s_offFailed ? "; power-off failed (USB power)" : "");
}

}  // namespace wiring
