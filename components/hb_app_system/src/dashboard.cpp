// System's root view: the dashboard (docs/apps/dashboard.md) — widgets the
// user switches on and orders, packed on a 4 × 3 grid of cells (dash_model.h),
// each drawn rather than written where a drawing says it faster: the day as a
// timeline, the month as a grid, habits as a week of dots, a running timer as
// a ring, pinned cities as dials.
//
// Drawn from copies read under the store's lock (scheduleRead). Rebuilt when
// the store changes, the minute turns or the theme changes; between those
// only the running timer's ring and digits change, once a second, and only
// while shown.

#include "dashboard.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>

#include "dash_model.h"
#include "esp_log.h"
#include "hb_agenda_query.h"
#include "hb_alerts.h"
#include "hb_app_system.h"
#include "hb_board.h"
#include "hb_cities.h"
#include "hb_clock.h"
#include "hb_dialog.h"
#include "hb_focus.h"
#include "hb_format.h"
#include "hb_icons.h"
#include "hb_keymap.h"
#include "hb_lock.h"
#include "hb_schedule_store.h"
#include "hb_settings.h"
#include "hb_shell.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::app::system {

static Links s_links = {};
void setLinks(const Links &links) { s_links = links; }

namespace dash { void setDemo(bool on); }
void setDashboardDemo(bool on) { dash::setDemo(on); }

namespace dash {

static const char *TAG = "dashboard";

using namespace hb::keymap;
using namespace hb::time;
using hb::theme::Font;
using hb::theme::Role;
using hb::widgets::label;
using hb::widgets::plainBox;

// ---- the copies ----------------------------------------------------------------------------

constexpr int kMaxDue = 8, kMaxHabits = 8, kMaxNotes = 6, kMaxHeads = 3;

struct HabitCopy {
    char id[24];
    char name[48];
    bool done;
    int streak;
    uint8_t dueMask, doneMask;  // the last 7 days, bit 6 = today
};
struct NoteCopy {
    char id[24];
    char text[96];
};

struct Snap {
    int64_t now = 0;
    LocalDate today;
    WallMinutes nowWall = 0;
    Tz home;
    bool trusted = false;
    char homeCity[48] = {};
    Rows next, todayRows, due;
    int dueTotal = 0, lateCount = 0;
    uint32_t busyDays = 0;  // this month: bit d-1 = day d has something on it
    HabitCopy habits[kMaxHabits];
    int habitCount = 0, habitsDue = 0, habitsDone = 0;
    bool anyHabit = false;
    bool hasAlarm = false;
    Fired alarm;
    Countdown countdown;
    Pomodoro pomodoro;
    int64_t swAccMs = 0, swStartMs = 0;
    char pinned[kMaxPinned][kSlugLen] = {};
    int pinnedCount = 0;
    NoteCopy notes[kMaxNotes];
    int noteCount = 0;
    Headline heads[kMaxHeads];
    int headCount = 0;
    size_t unreadAll = 0;
    bool card = false, readOnly = false, unsaved = false;
};
static Snap *s = nullptr;  // PSRAM

static void readAll(const Books &b, void *)
{
    s->now = b.now;
    s->today = b.today;
    s->nowWall = homeWall(b.now, b.home);
    s->home = b.home;
    s->trusted = b.trusted;
    const City *hc = cityBySlug(b.timers->world.home);
    if (hc == nullptr || std::strcmp(cityZone(*hc).iana, homeZone().iana) != 0) hc = cityForZone(homeZone().iana);
    snprintf(s->homeCity, sizeof s->homeCity, "%s", hc != nullptr ? hc->name : homeZone().city);

    s->next.clear();
    nextRows(b.entries, b.now, b.home, 14, 3, &s->next);
    s->todayRows.clear();
    queryDays(b.entries, b.todos, b.today, b.today, b.home, b.homeZone, &s->todayRows);
    // Today: entries and "do at" items; the rest of the to-dos are in Due.
    for (size_t i = 0; i < s->todayRows.size();) {
        const AgendaRow &r = s->todayRows[i];
        if (r.kind == AgendaRow::Kind::Todo && r.todoTime != TodoTime::At) s->todayRows.erase(s->todayRows.begin() + (ptrdiff_t)i);
        else ++i;
    }
    s->due.clear();
    dueRows(b.todos, b.today, s->nowWall, &s->due);
    s->dueTotal = (int)s->due.size();
    s->lateCount = 0;
    for (const AgendaRow &r : s->due)
        if (r.overdue) ++s->lateCount;
    if (s->due.size() > (size_t)kMaxDue) s->due.resize(kMaxDue);

    // The month's busy days (entries and to-dos), for the Month widget's marks.
    s->busyDays = 0;
    const LocalDate first{b.today.year, b.today.month, 1};
    const LocalDate last{b.today.year, b.today.month, (int8_t)daysInMonth(b.today.year, b.today.month)};
    hb::json::Vec<int> perDay;
    countDays(b.entries, b.todos, first, last, b.home, &perDay);
    for (size_t d = 0; d < perDay.size() && d < 31; ++d)
        if (perDay[d] > 0) s->busyDays |= 1u << d;

    s->habitCount = s->habitsDue = s->habitsDone = 0;
    s->anyHabit = b.habits->size() > 0;
    for (size_t i = 0; i < b.habits->size(); ++i) {
        const Habit &h = (*b.habits)[i];
        if (!h.ok || !habitDue(h, b.today)) continue;
        ++s->habitsDue;
        if (habitDone(h, b.today)) ++s->habitsDone;
        if (s->habitCount == kMaxHabits) continue;
        HabitCopy &c = s->habits[s->habitCount++];
        copyUtf8(c.id, sizeof c.id, h.id());
        copyUtf8(c.name, sizeof c.name, h.title());
        c.done = habitDone(h, b.today);
        c.streak = habitStreak(h, b.today);
        c.dueMask = c.doneMask = 0;
        for (int k = 0; k < 7; ++k) {
            const LocalDate d = addDays(b.today, k - 6);
            if (habitDue(h, d)) c.dueMask |= (uint8_t)(1u << k);
            if (habitDone(h, d)) c.doneMask |= (uint8_t)(1u << k);
        }
    }

    hb::json::Vec<Fired> up;
    upcoming(nullptr, nullptr, const_cast<Alarms *>(b.alarms), b.now, b.now + 8 * 86400, b.home, &up, 1);
    s->hasAlarm = !up.empty();
    if (s->hasAlarm) s->alarm = up[0];
    s->countdown = b.timers->countdown;
    s->pomodoro = b.timers->pomodoro;
    s->swAccMs = b.timers->stopwatch.accMs;
    s->swStartMs = b.timers->stopwatch.startMs;
    s->pinnedCount = b.timers->world.pinnedCount;
    std::memcpy(s->pinned, b.timers->world.pinned, sizeof s->pinned);

    s->noteCount = 0;
    for (size_t i = 0; i < b.notes->size() && s->noteCount < kMaxNotes; ++i) {
        const Note &n = (*b.notes)[i];
        if (!n.pinned) continue;
        NoteCopy &c = s->notes[s->noteCount++];
        copyUtf8(c.id, sizeof c.id, n.id());
        copyUtf8(c.text, sizeof c.text, n.title());
    }
}

// `dash demo` (console): sample copies in RAM instead of the books, to look
// at every widget with something in it. Nothing is written anywhere.
static std::atomic<bool> s_demo{false};
static std::atomic<bool> s_changed{true};  // the books changed: rebuild

static void demoRow(Rows *rows, const char *title, int start, int end, bool allDay = false)
{
    AgendaRow r;
    snprintf(r.title, sizeof r.title, "%s", title);
    r.day = s->today;
    r.allDay = allDay;
    r.startLocal = (WallMinutes)start;
    r.endLocal = (WallMinutes)end;
    r.startUtc = s->now + (int64_t)(start - s->nowWall) * 60;
    rows->push_back(r);
}

static void fillDemo()
{
    s->todayRows.clear();
    demoRow(&s->todayRows, "Mum's birthday", -1, -1, true);
    demoRow(&s->todayRows, "Standup", 9 * 60 + 30, 10 * 60);
    demoRow(&s->todayRows, "Lunch with Ali", 12 * 60 + 30, 13 * 60 + 30);
    demoRow(&s->todayRows, "Review", 15 * 60, 16 * 60);
    demoRow(&s->todayRows, "Dentist", 15 * 60 + 30, 16 * 60 + 30);
    demoRow(&s->todayRows, "Gym", 18 * 60 + 30, 19 * 60 + 30);
    s->next.clear();
    for (const AgendaRow &r : s->todayRows)
        if (!r.allDay && r.startLocal > s->nowWall) s->next.push_back(r);
    s->due.clear();
    demoRow(&s->due, "Pay rent", 0, 0);
    s->due[0].day = addDays(s->today, -2);
    s->due[0].overdue = true;
    demoRow(&s->due, "Call the bank", 17 * 60, 0);
    s->due[1].todoTime = TodoTime::By;
    s->due[1].priority = 1;
    demoRow(&s->due, "Buy milk", 0, 0);
    demoRow(&s->due, "Return library books", 0, 0);
    demoRow(&s->due, "Book flights", 0, 0);
    s->dueTotal = 6;
    s->lateCount = 1;
    s->busyDays = (1u << 1) | (1u << 6) | (1u << 13) | (1u << 17) | (1u << 19) | (1u << 22) | (1u << 27);
    const struct {
        const char *name;
        bool done;
        int streak;
        uint8_t due, doneM;
    } kHabits[] = {{"Walk", true, 12, 0x7F, 0x7F}, {"Read 20 pages", false, 3, 0x7F, 0x3B}, {"Stretch", false, 0, 0x55, 0x14}};
    s->habitCount = 0;
    for (const auto &h : kHabits) {
        HabitCopy &c = s->habits[s->habitCount++];
        snprintf(c.id, sizeof c.id, "demo");
        snprintf(c.name, sizeof c.name, "%s", h.name);
        c.done = h.done;
        c.streak = h.streak;
        c.dueMask = h.due;
        c.doneMask = h.doneM;
    }
    s->anyHabit = true;
    s->habitsDue = 3;
    s->habitsDone = 1;
    s->hasAlarm = true;
    s->alarm = Fired{};
    s->alarm.kind = Fired::Kind::Alarm;
    snprintf(s->alarm.title, sizeof s->alarm.title, "Wake up");
    s->alarm.due = s->now + (int64_t)(24 * 60 + 7 * 60 - s->nowWall) * 60;
    s->countdown = Countdown{};
    s->countdown.lengthS = 600;
    s->countdown.endUtc = s->now + 252;
    s->swStartMs = (s->now - 754) * 1000;
    s->swAccMs = 0;
    s->pomodoro.phase = Pomodoro::Phase::Off;
    const char *const kCities[] = {"london-gb", "new-york-us", "tokyo-jp"};
    s->pinnedCount = 3;
    for (int i = 0; i < 3; ++i) snprintf(s->pinned[i], sizeof s->pinned[i], "%s", kCities[i]);
    const char *const kNotes[] = {"Bring the charger to the office", "Wi-Fi code at the cabin: 4471"};
    s->noteCount = 2;
    for (int i = 0; i < 2; ++i) {
        snprintf(s->notes[i].id, sizeof s->notes[i].id, "demo");
        snprintf(s->notes[i].text, sizeof s->notes[i].text, "%s", kNotes[i]);
    }
    const struct {
        const char *title, *feed;
        int ago;
    } kHeads[] = {{"Raspberry Pi launches a new camera module", "Hackaday", 25 * 60},
                  {"Why the city's trams run on time", "BBC News", 3 * 3600},
                  {"ESP-IDF v5.5.6 released", "Espressif", 2 * 86400}};
    s->headCount = kMaxHeads;
    s->unreadAll = 42;
    for (int i = 0; i < kMaxHeads; ++i) {
        snprintf(s->heads[i].title, sizeof s->heads[i].title, "%s", kHeads[i].title);
        snprintf(s->heads[i].feed, sizeof s->heads[i].feed, "%s", kHeads[i].feed);
        s->heads[i].dateUtc = s->now - kHeads[i].ago;
    }
}

void setDemo(bool on)
{
    s_demo = on;
    s_changed = true;
}

// ---- formatting ----------------------------------------------------------------------------

static void fmtTime(char *buf, size_t len, WallMinutes m) { formatTime(buf, len, m / 60, m % 60, clock24h()); }

static void fmtDur(char *buf, size_t len, int64_t sec)
{
    if (sec < 0) sec = 0;
    if (sec >= 3600) snprintf(buf, len, "%lld:%02lld:%02lld", (long long)(sec / 3600), (long long)(sec / 60 % 60), (long long)(sec % 60));
    else snprintf(buf, len, "%02lld:%02lld", (long long)(sec / 60), (long long)(sec % 60));
}

// "in 55 min", "in 3 h 05", "in 2 days"
static void fmtIn(char *buf, size_t len, int64_t seconds)
{
    const int64_t m = (seconds + 59) / 60;
    if (m < 60) snprintf(buf, len, "in %lld min", (long long)m);
    else if (m < 24 * 60) snprintf(buf, len, "in %lld h %02lld", (long long)(m / 60), (long long)(m % 60));
    else snprintf(buf, len, "in %lld days", (long long)((m + 12 * 60) / (24 * 60)));
}

static const char *const kDayShort[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *const kDayLong[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char *const kMonths[12] = {"January", "February", "March",     "April",   "May",      "June",
                                        "July",    "August",   "September", "October", "November", "December"};

// ---- drawing helpers -----------------------------------------------------------------------

static lv_color_t ink(Role r) { return hb::theme::color(r); }

// Decoration: a box that never takes a tap (the card behind it does).
static lv_obj_t *deco(lv_obj_t *parent, int x, int y, int w, int h, Role fill)
{
    lv_obj_t *b = plainBox(parent);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, ink(fill), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    return b;
}

// Text in a fixed role (not a focus stop's: it does not follow the selection).
static lv_obj_t *text(lv_obj_t *parent, const char *t, Font f, Role r = Role::Ink)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, t != nullptr ? t : "");
    lv_obj_set_style_text_font(l, hb::theme::font(f), 0);
    lv_obj_set_style_text_color(l, ink(r), 0);
    return l;
}

// One line, "..." at the end, `w` wide.
static void oneLine(lv_obj_t *l, int w, Font f)
{
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, w, lv_font_get_line_height(hb::theme::font(f)));
}

// ---- the widget registry -------------------------------------------------------------------

enum WidgetId : uint8_t { wDay, wMonth, wDue, wHabits, wAlarm, wTimers, wWorld, wNotes, wClock, wHeads, wCount };

struct Card {
    WidgetId id;
    lv_obj_t *card;
    lv_obj_t *head;       // the header strip: the widget's first focus stop
    lv_obj_t *headRight;  // the header's right-hand detail label
    lv_obj_t *body;       // below the header; absolute positions inside
    int bw, bh;           // body size, px
};

struct Spec {
    const char *id, *name, *symbol, *about;
    bool on;                    // by default
    Want (*want)();             // cells now; {0, 0} = nothing to show
    void (*build)(Card &c);
    void (*open)(int index);    // Enter / tap: index -1 = the header
};

static Layout s_layout;
static Place s_place[wCount];

// ---- focus ---------------------------------------------------------------------------------

static lv_obj_t *s_root = nullptr, *s_page = nullptr;
static hb::focus::List *s_focus = nullptr;
static bool s_visible = false, s_longPressed = false, s_rebuildPending = false;
static int s_minute = -1;
static uint32_t s_feedsRev = 0, s_feedsAt = 0;
static uint32_t s_themeGen = 0;

static void rebuild();

static void requestRebuild()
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

static void openActions(int widget, bool fromPage);

static void longPressed(lv_event_t *e)
{
    s_longPressed = true;  // the release still clicks: activate() skips it
    openActions((int)(intptr_t)lv_event_get_user_data(e), false);
}

// A focus stop inside a widget (kind = widget id, index = its row; -1 = the header).
static void stop(lv_obj_t *obj, WidgetId w, int index)
{
    s_focus->add(obj, w, index);
    lv_obj_add_event_cb(obj, longPressed, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)w);
}

// A row stop: a strip `h` tall at y, the width of the body, laid out as a
// flex row. Its text follows the selection (hb::widgets::label).
static lv_obj_t *rowStop(Card &c, WidgetId w, int index, int y, int h)
{
    lv_obj_t *o = plainBox(c.body);
    lv_obj_set_pos(o, -4, y);
    lv_obj_set_size(o, c.bw + 8, h);
    lv_obj_set_style_radius(o, 4, 0);
    lv_obj_set_style_pad_hor(o, 4, 0);
    lv_obj_set_style_pad_column(o, 8, 0);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    stop(o, w, index);
    return o;
}

// A label inside a row stop: grows, one line.
static lv_obj_t *rowText(lv_obj_t *row, const char *t, Font f, bool muted = false)
{
    lv_obj_t *l = label(row, t, f, muted);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_height(l, lv_font_get_line_height(hb::theme::font(f)));
    return l;
}

// A centred empty state: a large icon over a muted line.
static void empty(Card &c, const char *symbol, const char *line)
{
    lv_obj_t *box = plainBox(c.body);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(box, c.bw, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(box, 6, 0);
    text(box, symbol, Font::Title, Role::InkFaint);
    lv_obj_t *l = text(box, line, Font::Body, Role::InkMuted);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, c.bw);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(box, LV_ALIGN_CENTER, 0, 0);
}

// ---- Day: today as a timeline ----------------------------------------------------------------

static WallMinutes rowEnd(const AgendaRow &r)
{
    if (r.kind == AgendaRow::Kind::Todo) return (WallMinutes)(r.startLocal + 30);
    if (r.endLocal < 0 || r.endLocal <= r.startLocal) return 24 * 60;  // runs past midnight
    return r.endLocal;
}

static Want wantDay() { return {2, 1}; }

static void buildDay(Card &c)
{
    char buf[128], hm[16];
    snprintf(buf, sizeof buf, "%s %d %s", kDayShort[weekday(s->today)], s->today.day, kMonths[s->today.month - 1]);
    lv_label_set_text(c.headRight, buf);

    // The hours shown: 07–22, stretched to cover today's items and now.
    int from = 7 * 60, to = 22 * 60;
    const int nowM = s->trusted ? s->nowWall : -1;
    if (nowM >= 0) {
        from = nowM / 60 * 60 < from ? nowM / 60 * 60 : from;
        to = (nowM / 60 + 1) * 60 > to ? (nowM / 60 + 1) * 60 : to;
    }
    int allDay = 0;
    for (const AgendaRow &r : s->todayRows) {
        if (r.allDay) {
            ++allDay;
            continue;
        }
        const int a = r.continued ? 0 : r.startLocal, b = rowEnd(r);
        if (a / 60 * 60 < from) from = a / 60 * 60;
        if ((b + 59) / 60 * 60 > to) to = (b + 59) / 60 * 60;
    }
    if (to > 24 * 60) to = 24 * 60;
    const int span = to - from > 60 ? to - from : 60;
    auto xOf = [&](int m) { return (int)((int64_t)(m - from) * c.bw / span); };

    int y = 0;
    if (allDay > 0) {
        // All-day items as one line of chips' text.
        int used = snprintf(buf, sizeof buf, "All day:");
        for (const AgendaRow &r : s->todayRows)
            if (r.allDay && used < (int)sizeof buf - 4) used += snprintf(buf + used, sizeof buf - (size_t)used, "  %s", r.title);
        lv_obj_t *l = text(c.body, buf, Font::Fine, Role::InkMuted);
        oneLine(l, c.bw, Font::Fine);
        lv_obj_set_pos(l, 0, y);
        y += 24;
    }

    // The track, with the past shaded, each item a block, and now a mark.
    const int trackH = 44;
    y += 10;  // room for the now mark's head
    lv_obj_t *track = deco(c.body, 0, y, c.bw, trackH, Role::BgRecessed);
    lv_obj_set_style_radius(track, 4, 0);
    lv_obj_set_style_border_color(track, ink(Role::Rule), 0);
    lv_obj_set_style_border_width(track, 1, 0);
    if (nowM > from) {
        lv_obj_t *past = deco(c.body, 0, y, xOf(nowM < to ? nowM : to), trackH, Role::InkFaint);
        lv_obj_set_style_bg_opa(past, LV_OPA_30, 0);
        lv_obj_set_style_radius(past, 4, 0);
    }
    int laneEnd[2] = {-1, -1};
    bool overlap = false;
    for (const AgendaRow &r : s->todayRows) {
        if (r.allDay) continue;
        const int a = r.continued ? 0 : r.startLocal;
        if (a < laneEnd[0]) overlap = true;
        laneEnd[0] = rowEnd(r) > laneEnd[0] ? rowEnd(r) : laneEnd[0];
    }
    laneEnd[0] = laneEnd[1] = -1;
    const int laneH = overlap ? (trackH - 10) / 2 : trackH - 10;
    for (const AgendaRow &r : s->todayRows) {
        if (r.allDay) continue;
        const int a = r.continued ? 0 : r.startLocal, b = rowEnd(r);
        const int lane = (overlap && a < laneEnd[0]) ? 1 : 0;
        laneEnd[lane] = b;
        int x0 = xOf(a < from ? from : a), x1 = xOf(b > to ? to : b);
        if (x1 - x0 < 6) x1 = x0 + 6;
        const bool past = nowM >= 0 && b <= nowM;
        lv_obj_t *blk = deco(c.body, x0, y + 5 + lane * (laneH + 0), x1 - x0 - 1, laneH, past ? Role::InkMuted : Role::Ink);
        lv_obj_set_style_radius(blk, 3, 0);
        if (x1 - x0 > 48) {
            lv_obj_t *t = text(blk, r.title, Font::Fine, Role::Bg);
            oneLine(t, x1 - x0 - 10, Font::Fine);
            lv_obj_align(t, LV_ALIGN_LEFT_MID, 5, 0);
        }
    }
    if (nowM >= from && nowM <= to) {
        const int x = xOf(nowM);
        deco(c.body, x - 1, y - 6, 3, trackH + 12, Role::Ink);
        lv_obj_t *dot = deco(c.body, x - 5, y - 10, 11, 11, Role::Ink);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    }
    y += trackH + 4;

    // Hour marks under the track.
    const int step = span <= 10 * 60 ? 120 : 180;
    for (int m = (from + step - 1) / step * step; m <= to; m += step) {
        const int x = xOf(m);
        deco(c.body, x, y - 4, 1, 6, Role::InkMuted);
        snprintf(hm, sizeof hm, "%02d", m / 60 % 24);
        lv_obj_t *l = text(c.body, hm, Font::Fine, Role::InkMuted);
        lv_obj_update_layout(l);
        const int lw = lv_obj_get_width(l);
        lv_obj_set_pos(l, x - lw / 2 < 0 ? 0 : (x + lw / 2 > c.bw ? c.bw - lw : x - lw / 2), y + 2);
    }
    y += 24;

    // What is on now, or next (today first, then the next days).
    const AgendaRow *cur = nullptr, *nxt = nullptr;
    for (const AgendaRow &r : s->todayRows) {
        if (r.allDay || nowM < 0) continue;
        if (cur == nullptr && r.startLocal <= nowM && rowEnd(r) > nowM && !r.continued) cur = &r;
        if (nxt == nullptr && r.startLocal > nowM) nxt = &r;
    }
    if (nxt == nullptr && !s->next.empty()) nxt = &s->next[0];
    lv_obj_t *line = rowStop(c, wDay, 0, y, c.bh - y > 34 ? 34 : c.bh - y);
    if (cur != nullptr) {
        fmtTime(hm, sizeof hm, rowEnd(*cur) % (24 * 60));
        label(line, "Now", Font::Body, true);
        rowText(line, cur->title, Font::BodyBold);
        snprintf(buf, sizeof buf, "until %s", hm);
        label(line, buf, Font::Body, true);
    } else if (nxt != nullptr) {
        if (nxt->allDay) snprintf(hm, sizeof hm, "%s", kDayShort[weekday(nxt->day)]);
        else if (nxt->day == s->today) fmtTime(hm, sizeof hm, nxt->startLocal);
        else {
            char t[12];
            fmtTime(t, sizeof t, nxt->startLocal);
            snprintf(hm, sizeof hm, "%s %s", kDayShort[weekday(nxt->day)], t);
        }
        label(line, hm, Font::Body, true);
        rowText(line, nxt->title, Font::BodyBold);
        if (!nxt->allDay) {
            fmtIn(buf, sizeof buf, nxt->startUtc - s->now);
            label(line, buf, Font::Body, true);
        }
    } else {
        rowText(line, "Nothing more today", Font::Body, true);
    }
    y += 38;

    // Grown taller: today's list under the timeline.
    for (size_t i = 0; i < s->todayRows.size() && y + 32 <= c.bh; ++i) {
        const AgendaRow &r = s->todayRows[i];
        if (r.allDay) continue;
        fmtTime(hm, sizeof hm, r.startLocal);
        lv_obj_t *o = rowStop(c, wDay, (int)i + 1, y, 32);
        const bool past = nowM >= 0 && rowEnd(r) <= nowM;
        label(o, hm, Font::Body, true);
        rowText(o, r.title, Font::Body, past);
        y += 32;
    }
}

static void openDay(int) { if (s_links.showDay) s_links.showDay(s->today); }

// ---- Month: this month's grid ----------------------------------------------------------------

static Want wantMonth() { return {1, 1}; }

static void buildMonth(Card &c)
{
    char buf[32];
    snprintf(buf, sizeof buf, "%d", s->today.year);
    lv_label_set_text(c.headRight, buf);
    lv_label_set_text(lv_obj_get_child(c.head, 0), kMonths[s->today.month - 1]);

    const WeekStart ws = weekStart();
    const LocalDate first{s->today.year, s->today.month, 1};
    const int lead = weekColumn(weekday(first), ws), days = daysInMonth(s->today.year, s->today.month);
    const int weeks = (lead + days + 6) / 7;
    const int cw = c.bw / 7, headH = 22;
    int pitch = (c.bh - headH) / weeks;
    if (pitch > 40) pitch = 40;
    const int x0 = (c.bw - cw * 7) / 2;
    static const char *const kInitials[7] = {"S", "M", "T", "W", "T", "F", "S"};
    for (int col = 0; col < 7; ++col) {
        int wd = 0;
        for (int d = 0; d < 7; ++d)
            if (weekColumn(d, ws) == col) wd = d;
        lv_obj_t *l = text(c.body, kInitials[wd], Font::Fine, Role::InkMuted);
        lv_obj_set_width(l, cw);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(l, x0 + col * cw, 0);
    }
    const int lineH = lv_font_get_line_height(hb::theme::font(Font::Fine));
    for (int d = 1; d <= days; ++d) {
        const int cell = lead + d - 1, col = cell % 7, row = cell / 7;
        const int x = x0 + col * cw, y = headH + row * pitch;
        const bool today = d == s->today.day, past = d < s->today.day;
        if (today) {
            lv_obj_t *box = deco(c.body, x + 2, y, cw - 4, pitch - 2, Role::SelectionBg);
            lv_obj_set_style_radius(box, 4, 0);
        }
        snprintf(buf, sizeof buf, "%d", d);
        lv_obj_t *l = text(c.body, buf, Font::Fine, today ? Role::SelectionInk : past ? Role::InkMuted : Role::Ink);
        lv_obj_set_width(l, cw);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(l, x, y + (pitch - 2 - lineH) / 2 - 2);
        if (s->busyDays & (1u << (d - 1))) {
            // Something on that day: a short bar under the number.
            deco(c.body, x + cw / 2 - 6, y + pitch - 6, 12, 2, today ? Role::SelectionInk : past ? Role::InkMuted : Role::Ink);
        }
    }
}

// ---- Due: to-dos due today and late ----------------------------------------------------------

static Want wantDue() { return {1, 1}; }

static void buildDue(Card &c)
{
    char buf[48];
    if (s->lateCount > 0) {
        snprintf(buf, sizeof buf, "%d late  %d", s->lateCount, s->dueTotal);
        lv_obj_set_style_text_color(c.headRight, ink(Role::Danger), 0);
    } else snprintf(buf, sizeof buf, "%d", s->dueTotal);
    lv_label_set_text(c.headRight, s->dueTotal > 0 ? buf : "");
    if (s->due.empty()) {
        empty(c, LV_SYMBOL_OK, "Nothing due");
        return;
    }
    constexpr int kRowH = 34;
    int fit = c.bh / kRowH;
    const bool more = s->dueTotal > fit;
    if (more) --fit;
    for (int i = 0; i < fit && i < (int)s->due.size(); ++i) {
        const AgendaRow &r = s->due[(size_t)i];
        lv_obj_t *o = rowStop(c, wDue, i, i * kRowH, kRowH);
        lv_obj_t *box = hb::widgets::checkbox(o, false, 18);
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(
            box,
            [](lv_event_t *e) {
                const int idx = (int)(intptr_t)lv_event_get_user_data(e);
                if (idx >= 0 && idx < (int)s->due.size()) {
                    if (!scheduleTickTodo(s->due[(size_t)idx].id, true)) hb::shell::toast("Not changed - read-only");
                    else requestRebuild();
                }
            },
            LV_EVENT_CLICKED, (void *)(intptr_t)i);
        rowText(o, r.title, r.priority == 1 ? Font::BodyBold : Font::Body);
        const int64_t late = s->today.days() - r.day.days();
        if (late > 0) {
            snprintf(buf, sizeof buf, "%lldd", (long long)late);
            lv_obj_t *l = label(o, buf, Font::Fine);
            lv_obj_set_style_text_color(l, ink(Role::Danger), 0);
        } else if (r.todoTime != TodoTime::None) {
            fmtTime(buf, sizeof buf, r.startLocal);
            lv_obj_t *l = label(o, buf, Font::Fine, true);
            if (r.overdue) lv_obj_set_style_text_color(l, ink(Role::Danger), 0);
        }
    }
    if (more) {
        snprintf(buf, sizeof buf, "+%d more", s->dueTotal - fit);
        lv_obj_t *l = text(c.body, buf, Font::Fine, Role::InkMuted);
        lv_obj_set_pos(l, 26, fit * kRowH + 6);
    }
}

static void openDue(int) { if (s_links.showLists) s_links.showLists(); }

// ---- Habits: today's, each with its last week as dots ---------------------------------------

static Want wantHabits() { return {2, 1}; }

static void buildHabits(Card &c)
{
    char buf[32];
    if (s->habitsDue > 0) {
        snprintf(buf, sizeof buf, "%d of %d today", s->habitsDone, s->habitsDue);
        lv_label_set_text(c.headRight, buf);
    }
    if (!s->anyHabit) {
        empty(c, HB_ICON_HABITS, "Add habits in the Habits app");
        return;
    }
    if (s->habitCount == 0) {
        empty(c, LV_SYMBOL_OK, "None due today");
        return;
    }
    constexpr int kRowH = 34, kDot = 12, kDotGap = 6;
    const int dots = c.bw >= 420 ? 7 : c.bw >= 300 ? 4 : 0;
    const lv_color_t sel = ink(Role::SelectionInk);
    const int fit = c.bh / kRowH;
    for (int i = 0; i < s->habitCount && i < fit; ++i) {
        const HabitCopy &h = s->habits[i];
        lv_obj_t *o = rowStop(c, wHabits, i, i * kRowH, kRowH);
        lv_obj_t *box = hb::widgets::checkbox(o, h.done, 18);
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(
            box,
            [](lv_event_t *e) {
                const int idx = (int)(intptr_t)lv_event_get_user_data(e);
                if (idx >= 0 && idx < s->habitCount) {
                    scheduleTickHabit(s->habits[idx].id, s->today, !s->habits[idx].done);
                    requestRebuild();
                }
            },
            LV_EVENT_CLICKED, (void *)(intptr_t)i);
        rowText(o, h.name, Font::Body);
        if (dots > 0) {
            // Oldest left, today right: filled = done, ring = due but missed,
            // a speck = not due that day.
            lv_obj_t *strip = plainBox(o);
            lv_obj_remove_flag(strip, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_size(strip, dots * kDot + (dots - 1) * kDotGap, kDot);
            for (int k = 7 - dots; k < 7; ++k) {
                const bool due = h.dueMask & (1u << k), done = h.doneMask & (1u << k);
                const int x = (k - (7 - dots)) * (kDot + kDotGap);
                lv_obj_t *d = plainBox(strip);
                lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
                if (!due && !done) {
                    lv_obj_set_pos(d, x + kDot / 2 - 2, kDot / 2 - 2);
                    lv_obj_set_size(d, 4, 4);
                    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
                    lv_obj_set_style_bg_color(d, ink(Role::InkFaint), 0);
                    lv_obj_set_style_bg_color(d, sel, LV_STATE_USER_2);
                    continue;
                }
                lv_obj_set_pos(d, x, 0);
                lv_obj_set_size(d, kDot, kDot);
                lv_obj_set_style_border_width(d, 2, 0);
                lv_obj_set_style_border_color(d, ink(Role::Ink), 0);
                lv_obj_set_style_border_color(d, sel, LV_STATE_USER_2);
                if (done) {
                    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
                    lv_obj_set_style_bg_color(d, ink(Role::Ink), 0);
                    lv_obj_set_style_bg_color(d, sel, LV_STATE_USER_2);
                }
            }
        }
        snprintf(buf, sizeof buf, "%d", h.streak);
        lv_obj_t *st = label(o, buf, Font::BodyBold, h.streak == 0);
        lv_obj_set_width(st, 36);
        lv_obj_set_style_text_align(st, LV_TEXT_ALIGN_RIGHT, 0);
    }
}

static void openHabits(int) { if (s_links.showHabits) s_links.showHabits(); }

// ---- Alarm: the next one, large -------------------------------------------------------------

static Want wantAlarm() { return s->hasAlarm ? Want{1, 1} : Want{0, 0}; }

static void buildAlarm(Card &c)
{
    char buf[64], hm[16];
    fmtIn(buf, sizeof buf, s->alarm.due - s->now);
    lv_label_set_text(c.headRight, buf);
    const LocalDate d = homeDate(s->alarm.due, s->home);
    fmtTime(hm, sizeof hm, homeWall(s->alarm.due, s->home));
    lv_obj_t *t = text(c.body, hm, Font::Hero);
    lv_obj_set_pos(t, 0, 4);
    const int64_t days = d.days() - s->today.days();
    snprintf(buf, sizeof buf, "%s", days == 0 ? "Today" : days == 1 ? "Tomorrow" : kDayLong[weekday(d)]);
    lv_obj_t *l = text(c.body, buf, Font::BodyBold);
    lv_obj_align_to(l, t, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 4);
    lv_obj_t *n = text(c.body, s->alarm.title, Font::Body, Role::InkMuted);
    oneLine(n, c.bw, Font::Body);
    lv_obj_align_to(n, l, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 2);
}

static void openAlarm(int) { if (s_links.showAlarms) s_links.showAlarms(); }

// ---- Timers: the running one as a ring ------------------------------------------------------

enum class Running : uint8_t { None, Countdown, Pomodoro, Stopwatch };

static Running primaryTimer()
{
    if (s->countdown.running() || s->countdown.paused()) return Running::Countdown;
    if (s->pomodoro.phase != Pomodoro::Phase::Off) return Running::Pomodoro;
    if (s->swStartMs != 0 || s->swAccMs > 0) return Running::Stopwatch;
    return Running::None;
}

static Want wantTimers() { return primaryTimer() != Running::None ? Want{1, 1} : Want{0, 0}; }

// Refreshed once a second.
static lv_obj_t *s_arc = nullptr, *s_arcTime = nullptr, *s_others[2] = {};
static Running s_otherKind[2] = {};

static void timerText(Running k, int64_t nowS, char *buf, size_t len, int32_t *permille)
{
    int64_t left = 0, total = 1;
    switch (k) {
        case Running::Countdown:
            left = s->countdown.remaining(nowS);
            total = s->countdown.lengthS > 0 ? s->countdown.lengthS : 1;
            break;
        case Running::Pomodoro:
            left = s->pomodoro.remaining(nowS);
            total = s->pomodoro.phaseLengthS(s->pomodoro.phase);
            if (total <= 0) total = 1;
            break;
        case Running::Stopwatch: {
            const int64_t ms = s->swAccMs + (s->swStartMs != 0 ? nowS * 1000 - s->swStartMs : 0);
            fmtDur(buf, len, ms / 1000);
            if (permille) *permille = (int32_t)(ms / 1000 % 60 * 1000 / 60);  // the second hand
            return;
        }
        default: buf[0] = '\0'; return;
    }
    fmtDur(buf, len, left);
    if (permille) *permille = (int32_t)(left * 1000 / total);
}

static const char *timerName(Running k)
{
    switch (k) {
        case Running::Countdown: return s->countdown.paused() ? "Countdown, paused" : "Countdown";
        case Running::Pomodoro: return s->pomodoro.endUtc == 0 ? "Pomodoro, paused" : pomodoroPhaseName(s->pomodoro.phase);
        case Running::Stopwatch: return s->swStartMs != 0 ? "Stopwatch" : "Stopwatch, stopped";
        default: return "";
    }
}

static void buildTimers(Card &c)
{
    const Running k = primaryTimer();
    lv_label_set_text(c.headRight, timerName(k));
    const int d = c.bh < 124 ? c.bh : 124;
    s_arc = lv_arc_create(c.body);
    lv_obj_remove_style_all(s_arc);
    lv_obj_remove_flag(s_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_arc, d, d);
    lv_obj_set_pos(s_arc, 0, (c.bh - d) / 2);
    lv_arc_set_bg_angles(s_arc, 0, 360);
    lv_arc_set_rotation(s_arc, 270);
    lv_arc_set_range(s_arc, 0, 1000);
    lv_obj_set_style_arc_width(s_arc, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arc, ink(Role::BgRecessed), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arc, 10, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_arc, ink(Role::Ink), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_arc, true, LV_PART_INDICATOR);
    s_arcTime = text(s_arc, "", Font::Title);
    lv_obj_center(s_arcTime);

    // The others, small, beside the ring.
    const int x = d + 12, w = c.bw - x;
    int y = (c.bh - d) / 2 + 8, n = 0;
    s_others[0] = s_others[1] = nullptr;
    const Running all[] = {Running::Countdown, Running::Pomodoro, Running::Stopwatch};
    for (Running o : all) {
        if (o == k || n == 2) continue;
        const bool on = (o == Running::Countdown && (s->countdown.running() || s->countdown.paused())) ||
                        (o == Running::Pomodoro && s->pomodoro.phase != Pomodoro::Phase::Off) ||
                        (o == Running::Stopwatch && (s->swStartMs != 0 || s->swAccMs > 0));
        if (!on || w < 80) continue;
        lv_obj_t *name = text(c.body, timerName(o), Font::Fine, Role::InkMuted);
        oneLine(name, w, Font::Fine);
        lv_obj_set_pos(name, x, y);
        s_others[n] = text(c.body, "", Font::BodyBold);
        lv_obj_set_pos(s_others[n], x, y + 22);
        s_otherKind[n++] = o;
        y += 56;
    }
    if (k == Running::Pomodoro && n == 0 && w >= 80) {
        char buf[32];
        snprintf(buf, sizeof buf, "%d today", (int)s->pomodoro.today);
        lv_obj_t *l = text(c.body, buf, Font::Body, Role::InkMuted);
        lv_obj_set_pos(l, x, y);
    }
}

static void updateTimers()
{
    if (s_arc == nullptr) return;
    const int64_t nowS = (int64_t)::time(nullptr);
    char buf[24];
    int32_t pm = 0;
    timerText(primaryTimer(), nowS, buf, sizeof buf, &pm);
    lv_label_set_text(s_arcTime, buf);
    lv_arc_set_value(s_arc, pm);
    for (int i = 0; i < 2; ++i)
        if (s_others[i] != nullptr) {
            timerText(s_otherKind[i], nowS, buf, sizeof buf, nullptr);
            lv_label_set_text(s_others[i], buf);
        }
}

static void openTimers(int) { if (s_links.showTimers) s_links.showTimers(); }

// ---- World: a dial per pinned city -----------------------------------------------------------

static Want wantWorld()
{
    if (s->pinnedCount == 0) return {0, 0};
    return s->pinnedCount <= 2 ? Want{1, 1} : Want{2, 1};
}

static void buildWorld(Card &c)
{
    lv_label_set_text(c.headRight, s->homeCity);
    const int n = s->pinnedCount, colW = c.bw / n;
    int dial = c.bh - 48;
    if (dial > colW - 12) dial = colW - 12;
    if (dial > 180) dial = 180;
    const int32_t homeOff = tzOffset(s->home, s->now);
    for (int i = 0; i < n; ++i) {
        const City *city = cityBySlug(s->pinned[i]);
        if (city == nullptr) continue;
        lv_obj_t *col = rowStop(c, wWorld, i, 0, c.bh);
        lv_obj_set_pos(col, i * colW, 0);
        lv_obj_set_size(col, colW, c.bh);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(col, 2, 0);
        lv_obj_t *dl = hb::widgets::clockCreate(col, dial);
        lv_obj_remove_flag(dl, LV_OBJ_FLAG_CLICKABLE);
        hb::widgets::clockSetZone(dl, cityZone(*city).posix);
        lv_obj_t *nm = label(col, city->name, Font::Fine);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
        lv_obj_set_style_max_width(nm, colW - 4, 0);
        Tz tz;
        parseTz(cityZone(*city).posix, &tz);
        const int32_t dOff = tzOffset(tz, s->now) - homeOff, a = dOff < 0 ? -dOff : dOff;
        char hm[16], off[32];
        fmtTime(hm, sizeof hm, homeWall(s->now, tz));
        if (a % 3600 == 0) snprintf(off, sizeof off, "%s  %c%ldh", hm, dOff < 0 ? '-' : '+', (long)(a / 3600));
        else snprintf(off, sizeof off, "%s  %c%ld:%02ld", hm, dOff < 0 ? '-' : '+', (long)(a / 3600), (long)(a % 3600 / 60));
        label(col, off, Font::Fine, true);
    }
}

static void openWorld(int) { if (s_links.showWorld) s_links.showWorld(); }

// ---- Notes: pinned notes as cards ------------------------------------------------------------

static Want wantNotes() { return {1, 1}; }

static void buildNotes(Card &c)
{
    lv_label_set_text(c.headRight, "Ctrl+N");
    if (s->noteCount == 0) {
        empty(c, LV_SYMBOL_EDIT, "Ctrl+N pins a note here");
        return;
    }
    const int lineH = lv_font_get_line_height(hb::theme::font(Font::Body));
    // Two lines each while they fit, else one.
    const int twoH = 2 * lineH + 10, oneH = lineH + 10, gap = 6;
    const int each = s->noteCount * (twoH + gap) <= c.bh ? twoH : oneH;
    int y = 0;
    for (int i = 0; i < s->noteCount && y + each <= c.bh; ++i) {
        lv_obj_t *o = plainBox(c.body);
        lv_obj_set_pos(o, 0, y);
        lv_obj_set_size(o, c.bw, each);
        lv_obj_add_style(o, hb::theme::recessed(), 0);
        lv_obj_set_style_radius(o, 6, 0);
        lv_obj_set_style_pad_hor(o, 8, 0);
        lv_obj_set_style_pad_ver(o, 5, 0);
        lv_obj_t *l = label(o, s->notes[i].text, Font::Body);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_size(l, c.bw - 16, each - 10);
        stop(o, wNotes, i);
        y += each + gap;
    }
}

static void editNote(int i);
static void openNotes(int index)
{
    if (index >= 0) editNote(index);
    else newNote();
}

// ---- Clock (off by default: the toolbar has one) ----------------------------------------

static Want wantClock() { return {1, 1}; }

static void buildClock(Card &c)
{
    const int d = c.bh < c.bw / 2 ? c.bh : c.bw / 2;
    lv_obj_t *dl = hb::widgets::clockCreate(c.body, d);
    lv_obj_remove_flag(dl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(dl, 0, (c.bh - d) / 2);
    char buf[32];
    lv_obj_t *wd = text(c.body, kDayLong[weekday(s->today)], Font::Body);
    lv_obj_set_pos(wd, d + 12, c.bh / 2 - 40);
    snprintf(buf, sizeof buf, "%d %s", s->today.day, kMonths[s->today.month - 1]);
    lv_obj_t *dt = text(c.body, buf, Font::BodyBold);
    oneLine(dt, c.bw - d - 12, Font::BodyBold);
    lv_obj_set_pos(dt, d + 12, c.bh / 2 - 12);
    lv_obj_t *ct = text(c.body, s->trusted ? s->homeCity : "time not set", Font::Fine, Role::InkMuted);
    oneLine(ct, c.bw - d - 12, Font::Fine);
    lv_obj_set_pos(ct, d + 12, c.bh / 2 + 16);
}

static void openClock(int) { if (s_links.showWorld) s_links.showWorld(); }

// ---- Headlines: Feeds' newest unread (when there are any) -------------------------------

// "12 min", "3 h", "2 d" (a date ahead of now is "now").
static void fmtAgo(char *buf, size_t len, int64_t seconds)
{
    const int64_t m = seconds > 0 ? seconds / 60 : 0;
    if (m < 1) snprintf(buf, len, "now");
    else if (m < 60) snprintf(buf, len, "%lld min", (long long)m);
    else if (m < 48 * 60) snprintf(buf, len, "%lld h", (long long)(m / 60));
    else snprintf(buf, len, "%lld d", (long long)(m / (24 * 60)));
}

static Want wantHeads() { return s->headCount > 0 ? Want{2, 1} : Want{0, 0}; }

static void buildHeads(Card &c)
{
    char buf[48];
    snprintf(buf, sizeof buf, "%u unread", (unsigned)s->unreadAll);
    lv_label_set_text(c.headRight, buf);
    constexpr int kRowH = 38;
    const int fit = c.bh / kRowH;
    for (int i = 0; i < fit && i < s->headCount; ++i) {
        const Headline &hl = s->heads[i];
        lv_obj_t *o = rowStop(c, wHeads, i, i * kRowH, kRowH);
        rowText(o, hl.title, Font::Body);
        lv_obj_t *f = label(o, hl.feed, Font::Fine, true);
        lv_label_set_long_mode(f, LV_LABEL_LONG_DOT);
        lv_obj_set_style_max_width(f, c.bw / 3, 0);
        fmtAgo(buf, sizeof buf, s->now - hl.dateUtc);
        label(o, buf, Font::Fine, true);
    }
}

static void openHeads(int index)
{
    if (s_demo) return;  // the sample rows are not in Feeds
    if (index >= 0 && s_links.openHeadline) s_links.openHeadline(index);
    else if (index < 0) hb::shell::switchToApp("feeds");
}

// Registration order is the default order (dash_model.h).
static const Spec kSpecs[wCount] = {
    {"day", "Today", HB_ICON_AGENDA, "today's timeline and what is next", true, wantDay, buildDay, openDay},
    {"month", "Month", HB_ICON_AGENDA, "this month, busy days marked", true, wantMonth, buildMonth, openDay},
    {"due", "Due", HB_ICON_LISTS, "to-dos due today and late", true, wantDue, buildDue, openDue},
    {"habits", "Habits", HB_ICON_HABITS, "today's habits and their week", true, wantHabits, buildHabits, openHabits},
    {"alarm", "Alarm", LV_SYMBOL_BELL, "the next alarm (when one is set)", true, wantAlarm, buildAlarm, openAlarm},
    {"timers", "Timers", HB_ICON_TIME, "a running timer (when one runs)", true, wantTimers, buildTimers, openTimers},
    {"world", "World", HB_ICON_INTERNATIONAL, "pinned cities (when any are)", true, wantWorld, buildWorld, openWorld},
    {"notes", "Notes", LV_SYMBOL_EDIT, "pinned notes", true, wantNotes, buildNotes, openNotes},
    {"clock", "Clock", HB_ICON_TIME, "a dial and the date", false, wantClock, buildClock, openClock},
    {"headlines", "Headlines", HB_ICON_FEEDS, "the newest unread in Feeds (when any are)", true, wantHeads, buildHeads, openHeads},
};

// ---- the user's layout, in NVS -------------------------------------------------------------

static constexpr const char *kNvsLayout = "dash_w";

static void loadLayout()
{
    s_layout = Layout{};
    for (const Spec &sp : kSpecs) s_layout.add(sp.id, sp.on);
    char buf[160] = {};
    size_t len = sizeof buf - 1;
    if (hb::settings::getBlob(kNvsLayout, buf, &len) == ESP_OK) {
        buf[len] = '\0';
        s_layout.load(buf);
    }
}

static void saveLayout()
{
    char buf[160];
    if (s_layout.save(buf, sizeof buf)) hb::settings::setBlob(kNvsLayout, buf, std::strlen(buf));
    requestRebuild();
}

// ---- the page ------------------------------------------------------------------------------

constexpr int kMargin = 12, kGap = 12, kHeadH = 34, kPad = 10;

static void cardClicked(lv_event_t *e)
{
    // A tap on a card outside its rows: as its header.
    const int i = s_focus->find((uint8_t)(intptr_t)lv_event_get_user_data(e), -1);
    if (i < 0) return;
    s_focus->focus(i);
    s_focus->activateCurrent();
}

static void buildCard(WidgetId w, const Place &p, int x0, int y0, int cellW, int cellH)
{
    const Spec &sp = kSpecs[w];
    Card c{};
    c.id = w;
    c.card = plainBox(s_page);
    lv_obj_set_pos(c.card, x0 + p.col * (cellW + kGap), y0 + p.row * (cellH + kGap));
    const int cw = p.w * cellW + (p.w - 1) * kGap, ch = p.h * cellH + (p.h - 1) * kGap;
    lv_obj_set_size(c.card, cw, ch);
    lv_obj_add_style(c.card, hb::theme::field(), 0);
    lv_obj_set_style_border_color(c.card, ink(Role::Rule), 0);
    lv_obj_set_style_border_width(c.card, 2, 0);
    lv_obj_set_style_radius(c.card, 10, 0);
    lv_obj_add_event_cb(c.card, cardClicked, LV_EVENT_CLICKED, (void *)(intptr_t)w);
    lv_obj_add_event_cb(c.card, longPressed, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)w);

    // The header: icon and name left, a detail right; the widget's first stop.
    c.head = plainBox(c.card);
    lv_obj_set_pos(c.head, 4, 4);
    lv_obj_set_size(c.head, cw - 12, kHeadH);
    lv_obj_set_style_radius(c.head, 6, 0);
    lv_obj_set_style_pad_hor(c.head, 8, 0);
    char title[48];
    snprintf(title, sizeof title, "%s", sp.name);
    lv_obj_t *name = label(c.head, title, Font::BodyBold);
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 26, 0);
    lv_obj_t *icon = label(c.head, sp.symbol, Font::Fine, true);
    lv_obj_align(icon, LV_ALIGN_LEFT_MID, 0, 0);
    c.headRight = label(c.head, "", Font::Fine, true);
    lv_obj_align(c.headRight, LV_ALIGN_RIGHT_MID, 0, 0);
    stop(c.head, w, -1);
    // (lv_obj_get_child(c.head, 0) is the name: Month retitles it.)

    c.bw = cw - 4 - 2 * kPad;
    c.bh = ch - 4 - kHeadH - 4 - 2 * kPad + 6;
    c.body = plainBox(c.card);
    lv_obj_remove_flag(c.body, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(c.body, kPad, kHeadH + 4 + kPad - 6);
    lv_obj_set_size(c.body, c.bw, c.bh);
    sp.build(c);
}

static void rebuild()
{
    if (s_root == nullptr) return;
    s_changed = false;
    s_themeGen = hb::theme::generation();
    const hb::focus::Item *was = s_focus->focused();
    const uint8_t keepKind = was ? was->kind : 0xFF;
    const int keepIndex = was ? was->index : -1;
    const uint32_t t0 = esp_log_timestamp();
    scheduleRead(readAll, nullptr);
    // Feeds have their own lock: read after the store's, never inside it.
    s->headCount = 0;
    s->unreadAll = 0;
    if (s_links.feedsRevision) s_feedsRev = s_links.feedsRevision();
    s_feedsAt = esp_log_timestamp();
    if (s_links.headlines) s->headCount = s_links.headlines(s->heads, kMaxHeads, &s->unreadAll);
    if (s_demo) fillDemo();
    const ScheduleStatus st = scheduleStatus();
    s->card = st.card;
    s->readOnly = st.readOnly;
    s->unsaved = st.unsaved;
    s_minute = (int)(s->now / 60);

    if (s_page != nullptr) lv_obj_delete(s_page);
    s_focus->clear();
    s_arc = nullptr;
    lv_obj_update_layout(s_root);
    const int w = lv_obj_get_content_width(s_root), h = lv_obj_get_content_height(s_root);
    s_page = plainBox(s_root);
    lv_obj_set_size(s_page, LV_PCT(100), LV_PCT(100));

    // A file that cannot be written is the one thing in colour.
    int warnH = 0;
    if (s->readOnly || s->unsaved) {
        lv_obj_t *l = text(s_page, s->readOnly ? "A file on the card is read-only - changes are not saved"
                                               : "Not saved yet - the card is busy or missing",
                           Font::Fine, Role::Danger);
        lv_obj_set_pos(l, kMargin, h - kMargin - 22);
        warnH = 28;
    }

    // The enabled widgets that have something to show, packed in order.
    Want want[wCount];
    WidgetId ids[wCount];
    int n = 0;
    for (int k = 0; k < s_layout.count; ++k) {
        const int wi = s_layout.order[k];
        if (!s_layout.on[wi]) continue;
        ids[n] = (WidgetId)wi;
        want[n++] = kSpecs[wi].want();
    }
    Place place[wCount];
    pack(want, n, place);
    for (Place &p : s_place) p = Place{};
    const int cellW = (w - 2 * kMargin - (kCols - 1) * kGap) / kCols;
    const int cellH = (h - warnH - 2 * kMargin - (kRows - 1) * kGap) / kRows;
    for (int i = 0; i < n; ++i) {
        if (!place[i].placed()) continue;
        s_place[ids[i]] = place[i];
        buildCard(ids[i], place[i], kMargin, kMargin, cellW, cellH);
    }
    if (s_focus->size() == 0) {
        lv_obj_t *l = text(s_page, "No widgets are switched on.  Ctrl+E chooses them.", Font::Body, Role::InkMuted);
        lv_obj_center(l);
    }
    updateTimers();

    // The same stop again; if its row went (ticked off), the nearest row of
    // the same widget, then its header — never back to the top.
    int target = -1;
    for (int i = (int)s_focus->size() - 1; target < 0 && i >= 0; --i) {
        const hb::focus::Item &it = (*s_focus)[(size_t)i];
        if (it.kind == keepKind && it.index <= keepIndex) target = i;
    }
    s_focus->focus(target < 0 ? 0 : target);
    ESP_LOGI(TAG, "built %d widgets in %u ms", n, (unsigned)(esp_log_timestamp() - t0));
}

// ---- keys: arrows move across the grid as it is drawn ---------------------------------------

static int firstStop(int w) { return s_focus->find((uint8_t)w); }

static int lastStop(int w)
{
    for (int i = (int)s_focus->size() - 1; i >= 0; --i)
        if ((*s_focus)[(size_t)i].kind == w) return i;
    return -1;
}

static void moveFocus(int dc, int dr)
{
    const hb::focus::Item *it = s_focus->focused();
    if (it == nullptr) return;
    const int cur = it->kind;
    if (dr != 0) {
        // Within the widget first.
        const int i = s_focus->current() + dr;
        if (i >= 0 && i < (int)s_focus->size() && (*s_focus)[(size_t)i].kind == cur) {
            s_focus->focus(i);
            return;
        }
    }
    const Place &p = s_place[cur];
    int best = -1, bestDist = 99, bestOverlap = -1;
    for (int w = 0; w < wCount; ++w) {
        const Place &q = s_place[w];
        if (w == cur || !q.placed() || firstStop(w) < 0) continue;
        int dist, overlap;
        if (dc != 0) {
            dist = dc > 0 ? q.col - (p.col + p.w) : p.col - (q.col + q.w);
            const int a = p.row > q.row ? p.row : q.row, b = (p.row + p.h < q.row + q.h) ? p.row + p.h : q.row + q.h;
            overlap = b - a;
        } else {
            dist = dr > 0 ? q.row - (p.row + p.h) : p.row - (q.row + q.h);
            const int a = p.col > q.col ? p.col : q.col, b = (p.col + p.w < q.col + q.w) ? p.col + p.w : q.col + q.w;
            overlap = b - a;
        }
        if (dist < 0 || overlap <= 0) continue;
        if (dist < bestDist || (dist == bestDist && overlap > bestOverlap)) {
            best = w;
            bestDist = dist;
            bestOverlap = overlap;
        }
    }
    if (best >= 0) s_focus->focus(dr < 0 ? lastStop(best) : firstStop(best));
}

// ---- actions -------------------------------------------------------------------------------

static NoteDraft *s_note = nullptr;
static char s_noteId[24];
static bool s_noteNew = true;

static void noteDone(bool ok)
{
    if (!ok || s_note->text[0] == '\0') return;
    if (!(s_noteNew ? scheduleNewNote(*s_note, nullptr, 0) : scheduleEditNote(s_noteId, *s_note)))
        hb::shell::toast("Not saved - notes.json is read-only");
    else
        requestRebuild();
}

static void openNote()
{
    lv_obj_t *body = hb::dialog::open(s_noteNew ? "New note" : "Edit note", 860, noteDone);
    lv_obj_t *t = hb::dialog::addText(body, "Note", s_note->text, sizeof s_note->text, false);
    static const char *const kPin[] = {"Not on the dashboard", "Pinned here"};
    hb::dialog::addChoice(body, "Show", kPin, 2, s_note->pinned ? 1 : 0, [](int32_t i) { s_note->pinned = i == 1; });
    hb::dialog::focus(t);
}

void newNote()
{
    *s_note = NoteDraft{};
    s_noteNew = true;
    openNote();
}

static void editNote(int i)
{
    if (i < 0 || i >= s->noteCount) return;
    *s_note = NoteDraft{};
    snprintf(s_note->text, sizeof s_note->text, "%s", s->notes[i].text);
    snprintf(s_noteId, sizeof s_noteId, "%s", s->notes[i].id);
    s_noteNew = false;
    openNote();
}

void deleteFocusedNote()
{
    const hb::focus::Item *it = s_focus->focused();
    if (it == nullptr || it->kind != wNotes || it->index < 0 || it->index >= s->noteCount) {
        hb::shell::toast("Select a note first");
        return;
    }
    snprintf(s_noteId, sizeof s_noteId, "%s", s->notes[it->index].id);
    lv_obj_t *body = hb::dialog::open("Delete note?", 700);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "", s->notes[it->index].text);
    hb::dialog::addAction(body, "", "Delete", [](void *) {
        hb::dialog::close(false);
        if (!scheduleRemove(s_noteId)) hb::shell::toast("Not deleted - notes.json is read-only");
        else requestRebuild();
    }, nullptr);
}

void askPowerOff()
{
    lv_obj_t *body = hb::dialog::open("Power off?", 760);
    hb::dialog::hideButtons();
    // What the RTC will switch the device on for (main keeps its alarm armed).
    Fired next[1];
    if (scheduleUpcoming(next, 1, 8 * 86400) == 1) {
        char line[160], hm[16];
        const time_t t = (time_t)next[0].due;
        struct tm l;
        localtime_r(&t, &l);
        formatTime(hm, sizeof hm, l.tm_hour, l.tm_min, clock24h());
        snprintf(line, sizeof line, "The device switches itself on, locked, for: %s %s %s \"%s\".",
                 next[0].kind == Fired::Kind::Alarm ? "alarm" : "reminder", kDayShort[l.tm_wday], hm, next[0].title);
        hb::dialog::addInfo(body, "", line);
    }
    hb::dialog::addAction(body, "", "Power off", [](void *) {
        hb::dialog::close(false);
        hb::alerts::flushNow();  // every store's pending changes first
        hb::board::powerOff();
        hb::shell::toast("Still on - USB power keeps the Tab5 running");
    }, nullptr);
}

static void activate(const hb::focus::Item &it)
{
    if (s_longPressed) {
        s_longPressed = false;  // the release of a long press
        return;
    }
    if (it.kind < wCount) kSpecs[it.kind].open(it.index);
}

// Space: tick a due item or today's habit.
static void tick()
{
    const hb::focus::Item *it = s_focus->focused();
    if (it == nullptr || it->index < 0) return;
    if (it->kind == wDue && it->index < (int)s->due.size()) {
        if (!scheduleTickTodo(s->due[(size_t)it->index].id, true)) hb::shell::toast("Not changed - read-only");
        else requestRebuild();
    } else if (it->kind == wHabits && it->index < s->habitCount) {
        scheduleTickHabit(s->habits[it->index].id, s->today, !s->habits[it->index].done);
        requestRebuild();
    }
}

bool key(uint32_t code)
{
    switch (code) {
        case kKeyEnter: s_focus->activateCurrent(); return true;
        case ' ': tick(); return true;
        case kKeyDown: moveFocus(0, 1); return true;
        case kKeyUp: moveFocus(0, -1); return true;
        case kKeyLeft: moveFocus(-1, 0); return true;
        case kKeyRight: moveFocus(1, 0); return true;
        case kKeyDel:
        case kKeyBackspace: deleteFocusedNote(); return true;
        default: return false;
    }
}

// ---- choosing widgets (Control panel > Dashboard, Ctrl+E, a long press) ---------------------

static hb::dialog::Done s_pageBack = nullptr;
static int s_pageFocus = 0;                    // the widget focused on the page
static lv_obj_t *s_pageRows[wCount] = {};      // by position in the order
static int s_actionWidget = 0;
static bool s_actionFromPage = false;

static int focusedOnPage()
{
    lv_obj_t *f = lv_group_get_focused(hb::dialog::group());
    for (int p = 0; p < s_layout.count; ++p)
        if (s_pageRows[p] == f && f != nullptr) return s_layout.order[p];
    return -1;
}

static bool pageKey(uint32_t code, uint8_t mods)
{
    const int w = focusedOnPage();
    if (w < 0) return false;
    s_pageFocus = w;
    if (code == ' ' && mods == 0) {
        s_layout.toggle(w);
    } else if ((code == kKeyUp || code == kKeyDown) && (mods & kCtrl)) {
        if (!s_layout.move(w, code == kKeyUp ? -1 : 1)) return true;
    } else return false;
    saveLayout();
    lv_async_call([](void *) { customise(s_pageBack); }, nullptr);  // not inside the key's own event
    return true;
}

void customise(hb::dialog::Done back)
{
    s_pageBack = back;
    lv_obj_t *body = hb::dialog::open("Dashboard widgets", 820, back);
    hb::dialog::hideButtons();
    lv_obj_t *list = hb::widgets::listCreate(body, hb::dialog::group(), 1);
    lv_obj_set_height(list, 280);
    lv_obj_t *focusRow = nullptr;
    for (int p = 0; p < s_layout.count; ++p) {
        const int w = s_layout.order[p];
        s_pageRows[p] = hb::widgets::listAddRow(list, kSpecs[w].symbol, kSpecs[w].name, kSpecs[w].about,
                                                s_layout.on[w] ? "Shown" : "Hidden",
                                                [](void *ud) { openActions((int)(intptr_t)ud, true); },
                                                (void *)(intptr_t)w);
        if (w == s_pageFocus) focusRow = s_pageRows[p];
    }
    // Last, so the arrows reach it as they reach the widgets.
    hb::widgets::listAddRow(list, LV_SYMBOL_REFRESH, "Back to the default", "the first order; Clock hidden", nullptr,
                            [](void *) {
                                s_layout.reset();
                                saveLayout();
                                s_pageFocus = 0;
                                lv_async_call([](void *) { customise(s_pageBack); }, nullptr);
                            },
                            nullptr);

    hb::dialog::addInfo(body, "", "Space: show / hide.  Ctrl+Up / Ctrl+Down: move.");
    hb::dialog::setKeyHandler(pageKey);
    if (focusRow != nullptr) hb::dialog::focus(focusRow);
}

static void actionsDone(bool) { if (s_actionFromPage) customise(s_pageBack); }

static void openActions(int widget, bool fromPage)
{
    if (widget < 0 || widget >= wCount) return;
    s_actionWidget = s_pageFocus = widget;
    s_actionFromPage = fromPage;
    const bool on = s_layout.on[widget];
    lv_obj_t *body = hb::dialog::open(kSpecs[widget].name, 640, actionsDone);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "", kSpecs[widget].about);
    hb::dialog::addAction(body, "", on ? "Hide from the dashboard" : "Show on the dashboard", [](void *) {
        s_layout.toggle(s_actionWidget);
        saveLayout();
        hb::dialog::close(false);  // actionsDone: back to the page, if it came from there
    }, nullptr);
    hb::dialog::addAction(body, "", "Move earlier", [](void *) {
        s_layout.move(s_actionWidget, -1);
        saveLayout();
        hb::dialog::close(false);  // actionsDone: back to the page, if it came from there
    }, nullptr);
    hb::dialog::addAction(body, "", "Move later", [](void *) {
        s_layout.move(s_actionWidget, 1);
        saveLayout();
        hb::dialog::close(false);  // actionsDone: back to the page, if it came from there
    }, nullptr);
    if (!fromPage) {
        hb::dialog::addAction(body, "", "All widgets...  Ctrl+E", [](void *) { customise(nullptr); }, nullptr);
    }
}

// ---- life --------------------------------------------------------------------------------

void create(lv_obj_t *parent)
{
    void *mem = cJSON_malloc(sizeof(Snap));
    s = mem ? new (mem) Snap() : nullptr;
    mem = cJSON_malloc(sizeof(hb::focus::List));
    s_focus = mem ? new (mem) hb::focus::List(activate) : nullptr;
    mem = cJSON_malloc(sizeof(NoteDraft));
    s_note = mem ? new (mem) NoteDraft() : nullptr;
    s_root = parent;
    loadLayout();
    onScheduleChange([] { s_changed = true; });
    lv_timer_create(
        [](lv_timer_t *) {
            if (!s_visible) return;
            // A sync changes the feeds once per feed: redraw for them at most twice a minute.
            const bool feeds = s_links.feedsRevision && s_links.feedsRevision() != s_feedsRev &&
                               esp_log_timestamp() - s_feedsAt >= 30000;
            if (s_changed || feeds || (int)(::time(nullptr) / 60) != s_minute || hb::theme::generation() != s_themeGen)
                rebuild();
            else updateTimers();
        },
        1000, nullptr);
}

void show()
{
    s_visible = true;
    if (s_page != nullptr) lv_obj_remove_flag(s_page, LV_OBJ_FLAG_HIDDEN);
    rebuild();
}

void hide()
{
    s_visible = false;
    if (s_page != nullptr) lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);
}

}  // namespace dash
}  // namespace hb::app::system
