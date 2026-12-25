// The clock service: platform glue only. Decisions live in clock_trust.cpp.

#include "hb_clock.h"

#include <sys/time.h>

#include <cstdlib>
#include <cstring>
#include <ctime>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hb_board.h"
#include "hb_settings.h"
#include "hb_zone_convert.h"

namespace hb::time {

static const char *TAG = "clock";
static const char *kNvsZone = "tz";          // IANA name, no terminator
static const char *kNvsEpoch = "clk_epoch";  // int64 UTC, the persisted floor

static SemaphoreHandle_t s_mutex = nullptr;
static Source s_source = Source::None;
static Source s_lastSource = Source::None;
static int64_t s_lastSet = 0;
static int64_t s_persisted = 0;  // last epoch written to NVS (and the RTC floor)
static const Zone *s_zone = nullptr;
static ClockListener s_listeners[4] = {};
static esp_timer_handle_t s_timer = nullptr;

int64_t buildEpoch() { return HB_BUILD_EPOCH; }

static int64_t nowUtc()
{
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return tv.tv_sec;
}

static void applyZone(const Zone &z)
{
    s_zone = &z;
    setenv("TZ", z.posix, 1);
    tzset();
}

static void notify()
{
    for (ClockListener fn : s_listeners)
        if (fn) fn();
}

static void persist(int64_t utc)
{
    if (hb::settings::setBlob(kNvsEpoch, &utc, sizeof(utc)) == ESP_OK) s_persisted = utc;
}

// Once a minute: keep the persisted floor fresh (at most hourly, flash wear).
static void onTick(void *)
{
    if (!trusted(s_source)) return;
    const int64_t now = nowUtc();
    if (shouldPersist(now, s_persisted, false)) persist(now);
}

static void logLocal(const char *what, Source src, int64_t utc)
{
    const time_t t = (time_t)utc;
    struct tm l;
    localtime_r(&t, &l);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &l);
    ESP_LOGI(TAG, "%s from %s: %s %s (UTC %lld)", what, sourceName(src), buf, s_zone ? s_zone->iana : "",
             (long long)utc);
}

void clockInit()
{
    s_mutex = xSemaphoreCreateMutex();

    char iana[64] = {};
    size_t len = sizeof(iana) - 1;
    if (hb::settings::getBlob(kNvsZone, iana, &len) != ESP_OK) iana[0] = '\0';
    applyZone(zoneByIana(iana));

    int64_t saved = 0;
    len = sizeof(saved);
    if (hb::settings::getBlob(kNvsEpoch, &saved, &len) == ESP_OK && len == sizeof(saved)) s_persisted = saved;
    ESP_LOGI(TAG, "zone %s (%s); build floor %lld, persisted floor %lld", s_zone->iana, s_zone->posix,
             (long long)buildEpoch(), (long long)s_persisted);

    int64_t rtc = 0;
    const esp_err_t err = hb::board::rtcRead(&rtc);
    if (err == ESP_OK) {
        clockSet(Source::Rtc, rtc);
    } else {
        ESP_LOGW(TAG, "RTC gives no time (%s): clock not set", err == ESP_ERR_INVALID_STATE
                                                                  ? "VLF: oscillator stopped"
                                                                  : esp_err_to_name(err));
    }

    const esp_timer_create_args_t args = {.callback = onTick,
                                          .arg = nullptr,
                                          .dispatch_method = ESP_TIMER_TASK,
                                          .name = "clock",
                                          .skip_unhandled_events = true};
    if (esp_timer_create(&args, &s_timer) == ESP_OK) esp_timer_start_periodic(s_timer, 60ULL * 1000 * 1000);
}

bool clockSet(Source src, int64_t utc)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const Verdict v = decide(src, utc, buildEpoch(), s_persisted);
    if (v != Verdict::Apply) {
        xSemaphoreGive(s_mutex);
        ESP_LOGW(TAG, "rejected %s time %lld: %s", sourceName(src), (long long)utc,
                 v == Verdict::BeforeBuild ? "before the firmware's build" : "behind the persisted epoch");
        return false;
    }
    const int64_t before = nowUtc();
    const struct timeval tv = {.tv_sec = (time_t)utc, .tv_usec = 0};
    settimeofday(&tv, nullptr);
    s_source = src;
    s_lastSource = src;
    s_lastSet = utc;
    if (src != Source::Rtc) hb::board::rtcWrite(utc);  // the RTC already holds its own time
    persist(utc);
    xSemaphoreGive(s_mutex);

    logLocal("clock set", src, utc);
    if (trusted(src) && before > buildEpoch() && (utc - before > 2 || before - utc > 2))
        ESP_LOGI(TAG, "clock moved %+lld s", (long long)(utc - before));
    notify();
    return true;
}

Source clockSource() { return s_source; }
int64_t clockLastSetUtc() { return s_lastSet; }
Source clockLastSetSource() { return s_lastSource; }

void onClockChange(ClockListener fn)
{
    for (ClockListener &slot : s_listeners) {
        if (slot == nullptr) {
            slot = fn;
            return;
        }
    }
    ESP_LOGE(TAG, "no free clock listener slot");
}

const Zone &homeZone() { return s_zone ? *s_zone : zoneByIana(nullptr); }

void setHomeZone(const char *iana)
{
    const Zone &z = zoneByIana(iana);
    if (s_mutex != nullptr) xSemaphoreTake(s_mutex, portMAX_DELAY);
    applyZone(z);
    hb::settings::setBlob(kNvsZone, z.iana, strlen(z.iana));
    if (s_mutex != nullptr) xSemaphoreGive(s_mutex);
    ESP_LOGI(TAG, "home zone %s (%s)", z.iana, z.posix);
    notify();
}

int32_t homeOffset(int64_t utc)
{
    // newlib's struct tm has no tm_gmtoff: render, then difference.
    const time_t t = (time_t)utc;
    struct tm l;
    localtime_r(&t, &l);
    const int64_t wall = daysFromCivil(l.tm_year + 1900, l.tm_mon + 1, l.tm_mday) * 86400 + l.tm_hour * 3600 +
                         l.tm_min * 60 + l.tm_sec;
    return (int32_t)(wall - utc);
}

int64_t homeLocalToUtc(int year, int month, int day, int hour, int minute, int second)
{
    return localToUtc(year, month, day, hour, minute, second, homeOffset);
}

bool clock24h() { return hb::settings::get(hb::settings::Key::Clock24h) != 0; }
DateOrder dateOrder() { return static_cast<DateOrder>(hb::settings::get(hb::settings::Key::DateOrder)); }
WeekStart weekStart() { return static_cast<WeekStart>(hb::settings::get(hb::settings::Key::WeekStart)); }

}  // namespace hb::time
