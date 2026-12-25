#include "schedule_wiring.h"

#include <sys/time.h>

#include <cstdio>
#include <atomic>
#include <cstring>
#include <ctime>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hb_alert.h"
#include "hb_alerts.h"
#include "hb_audio.h"
#include "hb_board.h"
#include "hb_clock.h"
#include "hb_schedule_store.h"
#include "hb_settings.h"

namespace wiring {

static const char *TAG = "wiring";

// Answers come back with a token; the token finds the Fired copy it was made
// from (never a pointer into the store — LESSONS H43).
constexpr uint32_t kSlots = 16;
static hb::time::Fired *s_fired = nullptr;  // PSRAM ring
static uint32_t s_next = 0;
static SemaphoreHandle_t s_mutex = nullptr;

static int64_t nowUtc()
{
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return tv.tv_sec;
}

// "Tue 20.10.2026 09:45" in the home zone and International's formats.
static void when(char *buf, size_t len, int64_t utc)
{
    const time_t t = (time_t)utc;
    struct tm l;
    localtime_r(&t, &l);
    static const char *const kDays[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    char date[16], hm[16];
    hb::time::formatDate(date, sizeof date, l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, hb::time::dateOrder());
    hb::time::formatTime(hm, sizeof hm, l.tm_hour, l.tm_min, hb::time::clock24h());
    snprintf(buf, len, "%s %s %s", kDays[l.tm_wday], date, hm);
}

// ---- the ringer (docs/apps/time.md "Ringing") -----------------------------------------
//
// A clock alarm or a countdown repeats its tone about every 3 s for a minute,
// or until answered; an alarm left unanswered snoozes itself once. It rides
// the daemon (its tick and wake hints), never a task of its own, never the
// UI task. Reminders and pomodoro phases chime once.

constexpr int64_t kRingS = 60, kRepeatS = 3;
constexpr int kMinAlarmVolume = 30;  // a muted device must still wake its owner

struct Ringer {
    bool active = false;
    int64_t until = 0;
    int tone = 0;
    bool autoSnooze = false;
    uint32_t token = 0;
    hb::time::Fired fired;
};
static Ringer s_ring;  // under s_mutex

static int alarmVolume()
{
    const int v = (int)hb::settings::get(hb::settings::Key::Volume);
    return v < kMinAlarmVolume ? kMinAlarmVolume : v;
}

// A tone sample asked for by the alarm dialog (0 = none, else tone + 1).
static std::atomic<int> s_preview{0};

void previewTone(int tone)
{
    s_preview = tone + 1;
    hb::alerts::wake();
}

static void ringerTick(int64_t now)
{
    if (s_mutex == nullptr) return;
    if (const int p = s_preview.exchange(0); p > 0)
        hb::audio::playTone(p - 1, alarmVolume());  // as loud as the alarm will be
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    Ringer r = s_ring;
    if (r.active && now >= r.until) s_ring.active = false;
    xSemaphoreGive(s_mutex);
    if (!r.active) return;
    if (now >= r.until) {
        if (r.autoSnooze) {
            const bool ok = hb::time::scheduleSnooze(r.fired, r.fired.snoozeMinutes);
            ESP_LOGI(TAG, "alarm %s unanswered for %lld s: snoozed %ld min%s", r.fired.id, (long long)kRingS,
                     (long)r.fired.snoozeMinutes, ok ? "" : " (record gone)");
        }
        return;
    }
    hb::audio::playTone(r.tone, alarmVolume());
    hb::alerts::wakeAt(now + kRepeatS);
}

bool ringing()
{
    if (s_mutex == nullptr) return false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool on = s_ring.active;
    xSemaphoreGive(s_mutex);
    return on;
}

static void startRinging(const hb::time::Fired &f, uint32_t token, int tone, bool autoSnooze)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_ring.active = true;
    s_ring.until = nowUtc() + kRingS;
    s_ring.tone = tone;
    s_ring.autoSnooze = autoSnooze;
    s_ring.token = token;
    s_ring.fired = f;
    xSemaphoreGive(s_mutex);
}

// The alarm's tone, read from its record (the alert holds a copy of the id).
static int alarmTone(const char *id)
{
    struct Ctx {
        const char *id;
        int tone;
    } ctx{id, 0};
    hb::time::scheduleRead(
        [](const hb::time::Books &b, void *p) {
            auto *c = static_cast<Ctx *>(p);
            if (const hb::time::Alarm *a = b.alarms->find(c->id)) c->tone = (int)hb::time::toneOf(a->node);
        },
        &ctx);
    return ctx.tone;
}

static void sink(const hb::time::Fired *ring, size_t ringCount, const hb::time::Fired *missed, size_t missedCount)
{
    using hb::time::Fired;
    bool chime = false;
    for (size_t i = 0; i < ringCount; ++i) {
        const Fired &f = ring[i];
        const bool timer = f.kind == Fired::Kind::Timer;
        const bool countdown = timer && strcmp(f.id, "countdown") == 0;
        hb::alert::Alert a;
        snprintf(a.heading, sizeof a.heading, "%s",
                 f.kind == Fired::Kind::Alarm ? "Alarm" : countdown ? "Countdown" : timer ? "Pomodoro" : "Reminder");
        char at[48];
        when(at, sizeof at, f.kind == Fired::Kind::Alarm || timer ? f.due : f.event);
        snprintf(a.text, sizeof a.text, "%s\n%s%s", f.title[0] ? f.title : "(no title)", at,
                 f.snoozed ? "  (snoozed)" : "");
        a.canSnooze = !timer;  // a timer is settled when it rings
        a.snoozeMinutes = f.snoozeMinutes;
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        a.token = s_next++;
        s_fired[a.token % kSlots] = f;
        xSemaphoreGive(s_mutex);
        if (f.kind == Fired::Kind::Alarm) startRinging(f, a.token, alarmTone(f.id), true);
        else if (countdown) startRinging(f, a.token, 2 /* beeps */, false);
        else chime = true;
        hb::alert::post(a);
    }
    if (missedCount > 0) {
        hb::alert::Alert a;
        snprintf(a.heading, sizeof a.heading, "While you were away");
        int n = snprintf(a.text, sizeof a.text, "%u reminder%s:", (unsigned)missedCount, missedCount == 1 ? "" : "s");
        for (size_t i = 0; i < missedCount && n > 0 && (size_t)n < sizeof a.text; ++i) {
            char at[48];
            when(at, sizeof at, missed[i].due);
            n += snprintf(a.text + n, sizeof a.text - (size_t)n, "\n- %s  (%s)", missed[i].title, at);
        }
        a.canSnooze = false;
        a.token = UINT32_MAX;  // nothing to answer
        hb::alert::post(a);
    }
    if (chime) hb::audio::playTone(0, hb::settings::get(hb::settings::Key::Volume));  // 0: the chime
    ringerTick(nowUtc());  // an alarm's first ring at once
}

// LVGL task, lock held: short, and never waits on the LVGL lock.
static void answer(uint32_t token, bool snooze)
{
    if (token == UINT32_MAX) return;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (s_ring.active && s_ring.token == token) s_ring.active = false;  // answered: the ringing stops
    const bool live = s_next - token <= kSlots;
    hb::time::Fired f = s_fired[token % kSlots];
    xSemaphoreGive(s_mutex);
    if (!live) return;  // overwritten by sixteen newer alerts: the copy is gone
    const bool ok = snooze ? hb::time::scheduleSnooze(f, f.snoozeMinutes) : hb::time::scheduleDismiss(f);
    if (!ok) ESP_LOGW(TAG, "%s: record %s is gone", snooze ? "snooze" : "dismiss", f.id);
}

void connectSchedule()
{
    s_fired = static_cast<hb::time::Fired *>(heap_caps_calloc(kSlots, sizeof(hb::time::Fired), MALLOC_CAP_SPIRAM));
    s_mutex = xSemaphoreCreateMutex();
    if (s_fired == nullptr || s_mutex == nullptr) {
        ESP_LOGE(TAG, "out of memory: alerts not connected");
        return;
    }
    hb::alert::setAnswer(answer);
    hb::time::setAlertSink(sink);
    hb::alerts::addTickHook(ringerTick);
}

static void listOne(const char *kind, const char *id, const char *title, bool ok)
{
    ESP_LOGI(TAG, "  %-5s %s%s \"%s\"", kind, id, ok ? "" : " (inert)", title);
}

void cmdSched(const char *args)
{
    using namespace hb::time;
    char id[24] = {}, text[96] = {};
    int minutes = 0, h = 0, m = 0;
    char days[40] = {};
    if (sscanf(args, "add %d %95[^\n]", &minutes, text) == 2) {
        const bool ok = scheduleAddEntry(nowUtc() + (int64_t)minutes * 60, 15, 0, text, id, sizeof id);
        ESP_LOGI(TAG, "sched add: %s %s", ok ? "ok" : "FAILED", id);
    } else if (sscanf(args, "alarm %d:%d %39[a-z,] %95[^\n]", &h, &m, days, text) == 4 && strchr(days, ',') != nullptr) {
        uint8_t mask = 0;
        for (char *tok = strtok(days, ","); tok; tok = strtok(nullptr, ",")) {
            const int wd = parseWeekday(tok);
            if (wd >= 0) mask |= (uint8_t)(1u << wd);
        }
        const bool ok = scheduleAddAlarm(h, m, mask, text, id, sizeof id);
        ESP_LOGI(TAG, "sched alarm: %s %s", ok ? "ok" : "FAILED", id);
    } else if (sscanf(args, "alarm %d:%d %95[^\n]", &h, &m, text) == 3) {
        const bool ok = scheduleAddAlarm(h, m, 0, text, id, sizeof id);
        ESP_LOGI(TAG, "sched alarm: %s %s", ok ? "ok" : "FAILED", id);
    } else if (sscanf(args, "del %23s", id) == 1) {
        ESP_LOGI(TAG, "sched del %s: %s", id, scheduleRemove(id) ? "ok" : "not found");
    } else if (strcmp(args, "list") == 0) {
        scheduleForEach(listOne);
    } else if (strcmp(args, "tick") == 0) {
        hb::alerts::wake();
    } else if (strcmp(args, "selftest") == 0) {
        // Asked for by hand, so no marker needed; it still refuses on a
        // non-empty schedule (LESSONS C19).
        scheduleSelfTest();
    }
    const ScheduleStatus st = scheduleStatus();
    ESP_LOGI(TAG, "sched: %d entries, %d to-dos, %d alarms; card %d, read-only %d, unsaved %d; clock %s", st.entries,
             st.todos, st.alarms, (int)st.card, (int)st.readOnly, (int)st.unsaved, sourceName(clockSource()));
    auto *next = static_cast<Fired *>(heap_caps_calloc(5, sizeof(Fired), MALLOC_CAP_SPIRAM));
    if (next == nullptr) return;
    const size_t n = scheduleUpcoming(next, 5, 14LL * 86400);
    for (size_t i = 0; i < n; ++i) {
        char at[48];
        when(at, sizeof at, next[i].due);
        ESP_LOGI(TAG, "  next: %s  %s \"%s\"", at, next[i].id, next[i].title);
    }
    heap_caps_free(next);
}

}  // namespace wiring
