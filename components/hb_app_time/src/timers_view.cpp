// Time: the Timers view — stopwatch, countdown, pomodoro side by side
// (docs/apps/time.md "Timers"). The state lives in the store (time/state.json);
// the digits tick at 10 Hz from the copies, only while this view is shown.

#include <cstdio>
#include <cstring>

#include "hb_dialog.h"
#include "hb_keymap.h"
#include "time_ui.h"

namespace hb::app::time {

using namespace hb::keymap;
using namespace hb::time;

static lv_obj_t *s_swValue = nullptr, *s_cdValue = nullptr, *s_poValue = nullptr;
static const int32_t kPresets[] = {60, 180, 300, 600, 900, 1800};
constexpr int kPresetCount = sizeof kPresets / sizeof kPresets[0];

static void fmtMs(char *buf, size_t len, int64_t ms, bool tenths)
{
    if (ms < 0) ms = 0;
    const int64_t s = ms / 1000;
    if (tenths)
        snprintf(buf, len, "%02lld:%02lld:%02lld.%lld", (long long)(s / 3600), (long long)(s / 60 % 60),
                 (long long)(s % 60), (long long)(ms / 100 % 10));
    else if (s >= 3600)
        snprintf(buf, len, "%lld:%02lld:%02lld", (long long)(s / 3600), (long long)(s / 60 % 60), (long long)(s % 60));
    else
        snprintf(buf, len, "%02lld:%02lld", (long long)(s / 60), (long long)(s % 60));
}

// Changes the state and redraws at once, so the next key works on the new
// state (quick Down presses stepped from a stale copy).
static void edit(void (*fn)(TimeState &, int64_t, const LocalDate &, void *), void *ctx = nullptr)
{
    if (!scheduleEditTimers(fn, ctx)) hb::shell::toast("Not saved - time/state.json is read-only");
    rebuild();
}

// A panel: title, the big digits, a status line, the keys.
static lv_obj_t *panel(lv_obj_t *parent, int x, int w, int h, const char *title, Kind kind, lv_obj_t **value,
                       const char *status, const char *keys)
{
    lv_obj_t *p = plainBox(parent);
    lv_obj_set_pos(p, x, 8);
    lv_obj_set_size(p, w, h);
    lv_obj_add_style(p, hb::theme::rule(), 0);
    lv_obj_set_style_radius(p, 6, 0);
    lv_obj_set_style_pad_all(p, 14, 0);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(p, 8, 0);
    // Focus is a thick frame; the digits stay ink on the page.
    lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, LV_STATE_CHECKED);
    lv_obj_set_style_border_width(p, 5, LV_STATE_CHECKED);
    lv_obj_set_style_text_color(p, hb::theme::color(hb::theme::Role::Ink), LV_STATE_CHECKED);
    label(p, title, Font::Title);
    *value = label(p, "", Font::Hero);
    label(p, status, Font::Body);
    lv_obj_t *k = label(p, keys, Font::Fine);
    lv_obj_add_style(k, hb::theme::muted(), 0);
    lv_label_set_long_mode(k, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(k, w - 28);
    g_focus->add(p, kind);
    return p;
}

void buildTimers(lv_obj_t *parent)
{
    const int W = lv_obj_get_content_width(g.root), h = lv_obj_get_content_height(g.root) - 16;
    const int w = (W - 32) / 3;
    const int64_t now = g.now;
    char status[64];

    // Stopwatch, with its laps.
    const Stopwatch &sw = *g.stopwatch;
    snprintf(status, sizeof status, "%s", sw.running() ? "Running" : sw.accMs > 0 ? "Stopped" : "Ready");
    lv_obj_t *p = panel(parent, 8, w, h, "Stopwatch", kStopwatch, &s_swValue, status,
                        sw.running() ? "[Enter] stop   [Space] lap" : "[Enter] start   [Space] reset");
    int64_t total = 0;
    for (size_t i = 0; i < sw.laps.size(); ++i) total += sw.laps[i];
    int64_t run = total;
    for (int i = (int)sw.laps.size() - 1, shown = 0; i >= 0 && shown < 8; --i, ++shown) {
        char lap[24], tot[24], line[64];
        fmtMs(lap, sizeof lap, sw.laps[(size_t)i], true);
        fmtMs(tot, sizeof tot, run, true);
        run -= sw.laps[(size_t)i];
        snprintf(line, sizeof line, "%2d   %s   %s", i + 1, lap + 3, tot + 3);  // mm:ss.t
        label(p, line, Font::Body, true);
    }

    // Countdown.
    const Countdown &cd = g.countdown;
    char len[24];
    fmtMs(len, sizeof len, (int64_t)cd.lengthS * 1000, false);
    snprintf(status, sizeof status, "%s - %s", len, cd.running() ? "running" : cd.paused() ? "paused" : "ready");
    panel(parent, 16 + w, w, h, "Countdown", kCountdown, &s_cdValue, status,
          cd.running() ? "[Enter] pause   [Space] reset"
          : cd.paused() ? "[Enter] resume   [Space] reset"
                        : "[Enter] start   [Up/Down] length   [Ctrl+O] any length");

    // Pomodoro.
    const Pomodoro &po = g.pomodoro;
    if (po.phase == Pomodoro::Phase::Off)
        snprintf(status, sizeof status, "%ld / %ld / %ld min - %ld done today", (long)po.workMin, (long)po.breakMin,
                 (long)po.longMin, (long)(po.todayDate == g.today ? po.today : 0));
    else
        snprintf(status, sizeof status, "%s%s - session %ld - %ld today", pomodoroPhaseName(po.phase),
                 po.pausedS >= 0 ? " (paused)" : "", (long)po.session, (long)po.today);
    panel(parent, 24 + 2 * w, w, h, "Pomodoro", kPomodoro, &s_poValue, status,
          po.phase == Pomodoro::Phase::Off ? "[Enter] start   [Ctrl+O] lengths" : "[Enter] pause / resume   [Space] stop");
    (void)now;
    timersTick();
}

void timersTick()
{
    const int64_t ms = nowMs();
    char buf[32];
    if (s_swValue != nullptr && lv_obj_is_valid(s_swValue)) {
        fmtMs(buf, sizeof buf, g.stopwatch->elapsedMs(ms), true);
        lv_label_set_text(s_swValue, buf);
    }
    if (s_cdValue != nullptr && lv_obj_is_valid(s_cdValue)) {
        fmtMs(buf, sizeof buf, (int64_t)g.countdown.remaining(ms / 1000) * 1000, false);
        lv_label_set_text(s_cdValue, buf);
    }
    if (s_poValue != nullptr && lv_obj_is_valid(s_poValue)) {
        fmtMs(buf, sizeof buf, (int64_t)g.pomodoro.remaining(ms / 1000) * 1000, false);
        lv_label_set_text(s_poValue, buf);
    }
}

// ---- keys ----------------------------------------------------------------------------------

// Up: the next longer preset, Down: the next shorter (wrapping round).
static void countdownStep(int dir)
{
    const int32_t cur = g.countdown.lengthS;
    int32_t len = dir > 0 ? kPresets[0] : kPresets[kPresetCount - 1];
    if (dir > 0) {
        for (int i = 0; i < kPresetCount; ++i)
            if (kPresets[i] > cur) {
                len = kPresets[i];
                break;
            }
    } else {
        for (int i = kPresetCount - 1; i >= 0; --i)
            if (kPresets[i] < cur) {
                len = kPresets[i];
                break;
            }
    }
    edit([](TimeState &s, int64_t, const LocalDate &, void *p) {
        s.countdown.lengthS = *static_cast<int32_t *>(p);
        s.dirty = true;
    }, &len);
}

bool timersKey(uint32_t code)
{
    const hb::focus::Item *it = g_focus->focused();
    const uint8_t kind = it != nullptr ? it->kind : (uint8_t)kStopwatch;
    switch (code) {
        case kKeyLeft: g_focus->step(-1); return true;
        case kKeyRight: g_focus->step(1); return true;
        case kKeyUp:
        case kKeyDown:
            if (kind == kCountdown && !g.countdown.running() && !g.countdown.paused())
                countdownStep(code == kKeyUp ? 1 : -1);
            return true;
        case kKeyEnter:
            if (kind == kStopwatch) {
                int64_t ms = nowMs();
                edit([](TimeState &s, int64_t, const LocalDate &, void *p) { stopwatchToggle(s, *static_cast<int64_t *>(p)); },
                     &ms);
            } else if (kind == kCountdown) {
                if (g.countdown.running() || g.countdown.paused())
                    edit([](TimeState &s, int64_t now, const LocalDate &, void *) { countdownPause(s, now); });
                else
                    edit([](TimeState &s, int64_t now, const LocalDate &, void *) {
                        countdownStart(s, s.countdown.lengthS, now);
                    });
            } else {
                if (g.pomodoro.phase == Pomodoro::Phase::Off)
                    edit([](TimeState &s, int64_t now, const LocalDate &today, void *) { pomodoroStart(s, now, today); });
                else
                    edit([](TimeState &s, int64_t now, const LocalDate &, void *) { pomodoroPause(s, now); });
            }
            return true;
        case ' ':
            if (kind == kStopwatch) {
                int64_t ms = nowMs();
                if (g.stopwatch->running())
                    edit([](TimeState &s, int64_t, const LocalDate &, void *p) { stopwatchLap(s, *static_cast<int64_t *>(p)); },
                         &ms);
                else
                    edit([](TimeState &s, int64_t, const LocalDate &, void *) { stopwatchReset(s); });
            } else if (kind == kCountdown) {
                edit([](TimeState &s, int64_t, const LocalDate &, void *) { countdownReset(s); });
            } else {
                edit([](TimeState &s, int64_t, const LocalDate &, void *) { pomodoroStop(s); });
            }
            return true;
        default: return false;
    }
}

// ---- lengths (Ctrl+O) ---------------------------------------------------------------------------

static int32_t s_min, s_sec, s_work, s_break, s_long, s_every;

void timerSettings()
{
    const hb::focus::Item *it = g_focus->focused();
    if (it != nullptr && it->kind == kPomodoro) {
        s_work = g.pomodoro.workMin;
        s_break = g.pomodoro.breakMin;
        s_long = g.pomodoro.longMin;
        s_every = g.pomodoro.every;
        lv_obj_t *body = hb::dialog::open("Pomodoro lengths", 760, [](bool ok) {
            if (!ok) return;
            edit([](TimeState &s, int64_t, const LocalDate &, void *) {
                s.pomodoro.workMin = s_work;
                s.pomodoro.breakMin = s_break;
                s.pomodoro.longMin = s_long;
                s.pomodoro.every = s_every;
                s.dirty = true;
            });
        });
        hb::dialog::focus(hb::dialog::addNumber(body, "Work", &s_work, 1, 240, "min"));
        hb::dialog::addNumber(body, "Break", &s_break, 1, 120, "min");
        hb::dialog::addNumber(body, "Long break", &s_long, 1, 240, "min");
        hb::dialog::addNumber(body, "Long break after", &s_every, 1, 12, "sessions");
        return;
    }
    s_min = g.countdown.lengthS / 60;
    s_sec = g.countdown.lengthS % 60;
    lv_obj_t *body = hb::dialog::open("Countdown length", 700, [](bool ok) {
        if (!ok) return;
        int32_t len = s_min * 60 + s_sec;
        if (len < 1) len = 1;
        edit([](TimeState &s, int64_t, const LocalDate &, void *p) {
            s.countdown.lengthS = *static_cast<int32_t *>(p);
            s.dirty = true;
        }, &len);
    });
    hb::dialog::focus(hb::dialog::addNumber(body, "Minutes", &s_min, 0, 999, "min"));
    hb::dialog::addNumber(body, "Seconds", &s_sec, 0, 59, "s");
}

}  // namespace hb::app::time
