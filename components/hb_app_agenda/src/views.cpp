// Agenda: the Week spread, Day and Month views (docs/apps/agenda.md "Views").

#include <cstdio>
#include <cstring>
#include <new>

#include "agenda_ui.h"
#include "hb_cities.h"
#include "hb_clock.h"
#include "hb_geo.h"
#include "hb_keymap.h"

namespace hb::app::agenda {

using namespace hb::keymap;
using hb::time::addDays;

// ---- rows ---------------------------------------------------------------------------------

// The text of a row as one line: "09:30 Standup", "Holiday (2/3)",
// "Pay rent (by 17:00)".
void rowText(const AgendaRow &r, char *buf, size_t len, bool withTime)
{
    char t[24] = {};
    if (r.kind == AgendaRow::Kind::Todo && r.todoTime != hb::time::TodoTime::None) {
        char hm[16];
        fmtTime(hm, sizeof hm, r.startLocal);
        if (r.todoTime == hb::time::TodoTime::At && withTime) snprintf(buf, len, "%s %s", hm, r.title[0] ? r.title : "(no title)");
        else snprintf(buf, len, "%s (%s %s)", r.title[0] ? r.title : "(no title)",
                      r.todoTime == hb::time::TodoTime::By ? "by" : "at", hm);
        return;
    }
    if (r.kind == AgendaRow::Kind::Entry && !r.allDay && withTime) {
        if (r.continued) {
            char e[16];
            fmtTime(e, sizeof e, r.endLocal >= 24 * 60 ? 0 : r.endLocal);
            snprintf(t, sizeof t, "until %s ", e);
        } else {
            fmtTime(t, sizeof t, r.startLocal);
            strcat(t, " ");
        }
    }
    char span[16] = {};
    if (r.spanDays > 1) snprintf(span, sizeof span, " (%d/%d)", (int)r.dayOfSpan, (int)r.spanDays);
    snprintf(buf, len, "%s%s%s%s", t, r.title[0] ? r.title : "(no title)", span, r.custom ? " (custom repeat)" : "");
}

// One focusable row: [box] text [!] [repeat] [bell].
static lv_obj_t *rowObj(lv_obj_t *parent, int index, const AgendaRow &r, int width, bool withTime)
{
    lv_obj_t *o = plainBox(parent);
    lv_obj_set_size(o, width, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(o, 6, 0);
    lv_obj_set_style_pad_ver(o, 3, 0);
    lv_obj_set_style_pad_column(o, 8, 0);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (r.kind == AgendaRow::Kind::Todo) hb::widgets::checkbox(o, r.done, 18);
    char buf[160];
    rowText(r, buf, sizeof buf, withTime);
    lv_obj_t *l = lv_label_create(o);
    lv_label_set_text(l, buf);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_style_text_font(l, rowFont(), 0);
    if (r.done || (r.kind == AgendaRow::Kind::Entry && r.allDay && r.continued)) {
        lv_obj_add_style(l, hb::theme::muted(), 0);
        lv_obj_add_style(l, hb::theme::selectedInk(), LV_STATE_USER_2);
    }
    if (r.done) lv_obj_set_style_text_decor(l, LV_TEXT_DECOR_STRIKETHROUGH, 0);
    if (r.kind == AgendaRow::Kind::Todo && r.priority < 2) label(o, "!!", Font::BodyBold);
    if (r.repeating) label(o, LV_SYMBOL_REFRESH, Font::Fine, true);
    if (r.remind) label(o, LV_SYMBOL_BELL, Font::Fine, true);
    addStop(o, kRow, index, r.day);
    return o;
}

static int lineHeight() { return lv_font_get_line_height(rowFont()) + 6; }

// The focused day's sunrise and sunset into g.sun: at the GPS fix when one
// is under 24 h old, else at the home zone's city (DECISIONS 2026-12-21).
static void readSun(const hb::time::Books &b)
{
    g.sun[0] = 0;
    hb::time::SavedGpsFix fix{};
    const bool haveFix = g_here != nullptr && g_here(&fix);
    const hb::time::City *c = hb::time::cityForZone(hb::time::homeZone().iana);
    double lat, lon;
    if (!hb::time::resolveHomeSunPlace(haveFix, fix, b.now, c != nullptr, c ? c->lat() : 0, c ? c->lon() : 0, &lat,
                                       &lon))
        return;
    const int64_t noon = g.focus.days() * 86400 + 43200;
    const hb::time::SunTimes s = hb::time::sunTimes(g.focus, lat, lon, hb::time::tzOffset(b.home, noon));
    if (s.kind == hb::time::SunTimes::Kind::PolarDay) {
        snprintf(g.sun, sizeof g.sun, "No sunset");
    } else if (s.kind == hb::time::SunTimes::Kind::PolarNight) {
        snprintf(g.sun, sizeof g.sun, "No sunrise");
    } else {
        char r[16], st[16];
        fmtTime(r, sizeof r, hb::time::homeWall(s.riseUtc, b.home));
        fmtTime(st, sizeof st, hb::time::homeWall(s.setUtc, b.home));
        snprintf(g.sun, sizeof g.sun, "Sunrise %s   Sunset %s", r, st);
    }
}

void readView(const hb::time::Books &b)
{
    switch (g.view) {
        case View::Week: {
            const LocalDate s = weekStartOf(g.focus);
            hb::time::queryDays(b.entries, b.todos, s, addDays(s, 6), b.home, b.homeZone, g_rows);
            break;
        }
        case View::Day: {
            readSun(b);
            hb::time::queryDays(b.entries, b.todos, g.focus, g.focus, b.home, b.homeZone, g_rows);
            if (g.focus != b.today) break;
            // Today's page also lists overdue to-dos.
            hb::time::Rows due;
            hb::time::dueRows(b.todos, b.today, g.nowWall, &due);
            for (const AgendaRow &r : due)
                if (r.day < b.today) g_rows->push_back(r);
            break;
        }
        case View::Month:
            // The focused day's items, beside the grid; the dots are counted in build.
            hb::time::queryDays(b.entries, b.todos, g.focus, g.focus, b.home, b.homeZone, g_rows);
            break;
        case View::Lists: readLists(b); break;
    }
}

// ---- Week spread ------------------------------------------------------------------------------

// One day on a page: its name and number on the outer edge, rows inside.
static void weekDay(lv_obj_t *page, int x, int y, int w, int h, const LocalDate &d, bool right, bool ruleTop)
{
    lv_obj_t *blk = plainBox(page);
    lv_obj_set_pos(blk, x, y);
    lv_obj_set_size(blk, w, h);
    if (ruleTop) {
        lv_obj_add_style(blk, hb::theme::rule(), 0);
        lv_obj_set_style_border_side(blk, LV_BORDER_SIDE_TOP, 0);
    }
    constexpr int kLabelW = 86;
    // Sized to its text, so the focus is a small inverted label (a tall
    // filled column looked like an open window on the page).
    lv_obj_t *head = plainBox(blk);
    lv_obj_set_size(head, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(head, right ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, right ? -4 : 4, 4);
    lv_obj_set_style_pad_all(head, 4, 0);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, right ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
                          right ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
    label(head, dayName(hb::time::weekday(d)), Font::BodyBold);
    char num[8];
    snprintf(num, sizeof num, "%d", d.day);
    label(head, num, Font::Title);
    if (d == g.today) {
        // The Psion's "Today" tab: the screen's one point of colour (PROJECT.md §5.2).
        lv_obj_t *tag = label(head, "Today", Font::Fine);
        lv_obj_add_style(tag, hb::theme::accent(), 0);
        lv_obj_set_style_pad_hor(tag, 6, 0);
        if (!g.trusted) lv_obj_set_style_opa(tag, LV_OPA_50, 0);
    }
    const int stop = addStop(head, kDay, 0, d);
    // A tap on the day's empty space opens it too (touch complete).
    lv_obj_add_flag(blk, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        blk,
        [](lv_event_t *e) {
            if (lv_event_get_target_obj(e) != lv_event_get_current_target_obj(e)) return;  // a row was tapped
            g_focus->focus((int)(intptr_t)lv_event_get_user_data(e));
            g_focus->activateCurrent();
        },
        LV_EVENT_CLICKED, (void *)(intptr_t)stop);

    lv_obj_t *rows = plainBox(blk);
    const int rw = w - kLabelW - 16;
    lv_obj_set_pos(rows, right ? 6 : kLabelW + 10, 4);
    lv_obj_set_size(rows, rw, h - 8);
    lv_obj_set_flex_flow(rows, LV_FLEX_FLOW_COLUMN);
    int count = 0;
    for (const AgendaRow &r : *g_rows) count += r.day == d;
    const int fit = (h - 8) / lineHeight();
    const int shown = count <= fit ? count : (fit > 1 ? fit - 1 : 0);
    int k = 0;
    for (size_t i = 0; i < g_rows->size() && k < shown; ++i) {
        if ((*g_rows)[i].day != d) continue;
        rowObj(rows, (int)i, (*g_rows)[i], rw, true);
        ++k;
    }
    if (count > shown) {
        lv_obj_t *more = plainBox(rows);
        lv_obj_set_size(more, rw, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(more, 6, 0);
        char buf[24];
        snprintf(buf, sizeof buf, "+%d more", count - shown);
        lv_obj_t *l = label(more, buf, Font::BodyBold, true);
        lv_obj_set_style_text_font(l, rowFont(), 0);
        addStop(more, kMore, 0, d);
    }
}

void buildWeek(lv_obj_t *parent)
{
    lv_obj_t *left, *right;
    hb::widgets::binderCreate(parent, &left, &right);
    const int lw = lv_obj_get_width(left), lh = lv_obj_get_height(left);
    const int rw = lv_obj_get_width(right), rh = lv_obj_get_height(right);
    const LocalDate s = weekStartOf(g.focus), e = addDays(s, 6);

    // Header block: the month(s) and the ISO week number.
    constexpr int kHead = 104;
    char title[48];
    if (s.month == e.month) snprintf(title, sizeof title, "%s %d", monthName(s.month), s.year);
    else if (s.year == e.year)
        snprintf(title, sizeof title, "%.3s-%.3s %d", monthName(s.month), monthName(e.month), e.year);
    else snprintf(title, sizeof title, "%.3s %d-%.3s %d", monthName(s.month), s.year, monthName(e.month), e.year);
    lv_obj_t *t = label(left, title, Font::Heading);
    lv_obj_set_pos(t, 16, 12);
    char wk[16];
    snprintf(wk, sizeof wk, "Week %d", hb::time::isoWeek(addDays(s, 3)));
    lv_obj_t *w = label(left, wk, Font::Body, true);
    lv_obj_align(w, LV_ALIGN_TOP_RIGHT, -12, kHead - 34);

    const int lBlock = (lh - kHead) / 3, rBlock = rh / 4;
    for (int i = 0; i < 3; ++i) weekDay(left, 0, kHead + i * lBlock, lw, lBlock, addDays(s, i), false, true);
    for (int i = 0; i < 4; ++i) weekDay(right, 0, i * rBlock, rw, rBlock, addDays(s, 3 + i), true, i > 0);
}

// ---- Day --------------------------------------------------------------------------------------

// On the hour grid: timed entries and "do at" items of the page's day.
static bool onGrid(const AgendaRow &r)
{
    if (r.kind == AgendaRow::Kind::Entry) return !r.allDay;
    return r.todoTime == hb::time::TodoTime::At && r.day == g.focus;
}

void buildDay(lv_obj_t *parent)
{
    lv_obj_t *left, *right;
    hb::widgets::binderCreate(parent, &left, &right);
    const int lw = lv_obj_get_width(left), lh = lv_obj_get_height(left);
    const int rw = lv_obj_get_width(right), rh = lv_obj_get_height(right);

    // Left page: the date (Enter = new entry), all-day rows, the hour grid.
    lv_obj_t *head = plainBox(left);
    lv_obj_set_pos(head, 8, 8);
    lv_obj_set_size(head, lw - 16, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(head, 6, 0);
    char title[64], date[24];
    fmtDate(date, sizeof date, g.focus);
    snprintf(title, sizeof title, "%s %s%s", dayName(hb::time::weekday(g.focus)), date,
             g.focus == g.today ? "  - today" : "");
    label(head, title, Font::Title);
    addStop(head, kDay, 0, g.focus);

    lv_obj_t *allDay = plainBox(left);
    lv_obj_set_pos(allDay, 8, 56);
    lv_obj_set_size(allDay, lw - 16, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(allDay, LV_FLEX_FLOW_COLUMN);
    int allDayCount = 0;
    for (size_t i = 0; i < g_rows->size(); ++i) {
        const AgendaRow &r = (*g_rows)[i];
        if (r.kind == AgendaRow::Kind::Entry && r.allDay && r.day == g.focus) {
            rowObj(allDay, (int)i, r, lw - 16, false);
            ++allDayCount;
        }
    }
    lv_obj_update_layout(allDay);
    const int gridY = 56 + (allDayCount ? lv_obj_get_height(allDay) + 6 : 0);

    // The hour grid: 24 rows, scrolled to 07:00 or the first entry.
    constexpr int kHour = 52, kGutter = 70;
    lv_obj_t *grid = lv_obj_create(left);
    lv_obj_remove_style_all(grid);
    lv_obj_set_pos(grid, 0, gridY);
    lv_obj_set_size(grid, lw, lh - gridY - 4);
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);
    hb::theme::scrollable(grid);
    lv_obj_add_style(grid, hb::theme::rule(), 0);
    lv_obj_set_style_border_side(grid, LV_BORDER_SIDE_TOP, 0);
    for (int h = 0; h < 24; ++h) {
        lv_obj_t *line = plainBox(grid);
        lv_obj_set_pos(line, 0, h * kHour);
        lv_obj_set_size(line, lw - 8, kHour);
        lv_obj_add_style(line, hb::theme::rule(), 0);
        lv_obj_set_style_border_width(line, 1, 0);
        lv_obj_set_style_border_side(line, LV_BORDER_SIDE_BOTTOM, 0);
        char hh[16];
        fmtTime(hh, sizeof hh, (WallMinutes)(h * 60));
        lv_obj_t *l = label(line, hh, Font::Fine, true);
        lv_obj_set_pos(l, 8, 4);
    }
    // Timed entries by start and length; overlapping ones share the width.
    int first = 7 * 60;
    bool any = false;
    const int areaW = lw - kGutter - 12;
    for (size_t i = 0; i < g_rows->size(); ++i) {
        const AgendaRow &r = (*g_rows)[i];
        if (!onGrid(r)) continue;
        int col = 0, cols = 1;  // its column within its overlap cluster
        for (size_t j = 0; j < g_rows->size(); ++j) {
            const AgendaRow &o = (*g_rows)[j];
            if (j == i || !onGrid(o)) continue;
            if (!(o.startLocal < r.endLocal && r.startLocal < o.endLocal)) continue;
            ++cols;
            if (j < i) ++col;
        }
        if (cols > 3) cols = 3;
        if (col > 2) col = 2;
        int h = (r.endLocal - r.startLocal) * kHour / 60;
        if (h < lineHeight()) h = lineHeight();
        const int w = areaW / cols;
        lv_obj_t *o = rowObj(grid, (int)i, r, w - 4, true);
        lv_obj_set_pos(o, kGutter + col * w, r.startLocal * kHour / 60 + 1);
        lv_obj_set_height(o, h - 2);
        lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_add_style(o, hb::theme::recessed(), 0);
        lv_obj_add_style(o, hb::theme::rule(), 0);
        lv_obj_set_style_border_width(o, 1, 0);
        if (!any || r.startLocal < first) first = r.startLocal;
        any = true;
    }
    lv_obj_update_layout(grid);
    lv_obj_scroll_to_y(grid, (first / 60) * kHour, LV_ANIM_OFF);

    // Right page: to-dos due that day (and overdue ones today).
    lv_obj_t *col = plainBox(right);
    lv_obj_set_pos(col, 12, 8);
    lv_obj_set_size(col, rw - 24, rh - 16);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(col, LV_DIR_VER);
    hb::theme::scrollable(col);
    if (g.sun[0]) {
        lv_obj_t *sun = label(col, g.sun, Font::Body, true);
        lv_obj_set_style_pad_bottom(sun, 6, 0);
    }
    label(col, "To-do", Font::Title);
    int todos = 0;
    for (size_t i = 0; i < g_rows->size(); ++i)
        if ((*g_rows)[i].kind == AgendaRow::Kind::Todo && (*g_rows)[i].day == g.focus && !onGrid((*g_rows)[i])) {
            rowObj(col, (int)i, (*g_rows)[i], rw - 24, false);
            ++todos;
        }
    if (todos == 0) label(col, "Nothing due", Font::Body, true);
    bool overdueHead = false;
    for (size_t i = 0; i < g_rows->size(); ++i) {
        const AgendaRow &r = (*g_rows)[i];
        if (r.kind != AgendaRow::Kind::Todo || r.day >= g.focus) continue;
        if (!overdueHead) {
            lv_obj_t *l = label(col, "Overdue", Font::BodyBold, true);
            lv_obj_set_style_pad_top(l, 10, 0);
        }
        overdueHead = true;
        rowObj(col, (int)i, r, rw - 24, false);
    }

    // The day's journal: its entries, then "Write in journal".
    if (g_journal.read == nullptr) return;
    lv_obj_t *jh = label(col, "Journal", Font::Title);
    lv_obj_set_style_pad_top(jh, 14, 0);
    static JournalLine lines[12];
    const int n = g_journal.read(g.focus, lines, 12);
    for (int i = 0; i < n; ++i) {
        lv_obj_t *o = plainBox(col);
        lv_obj_set_size(o, rw - 24, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(o, 6, 0);
        lv_obj_set_style_pad_ver(o, 3, 0);
        lv_obj_set_style_pad_column(o, 10, 0);
        lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
        if (lines[i].time[0] != '\0') {
            lv_obj_t *t = label(o, lines[i].time, Font::Body, true);
            lv_obj_set_style_text_font(t, rowFont(), 0);
        }
        lv_obj_t *l = label(o, lines[i].text[0] != '\0' ? lines[i].text : "(empty)", Font::Body,
                            lines[i].text[0] == '\0');
        lv_obj_set_style_text_font(l, rowFont(), 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_flex_grow(l, 1);
        addStop(o, kJournal, i, g.focus);
    }
    lv_obj_t *w = plainBox(col);
    lv_obj_set_size(w, rw - 24, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(w, 6, 0);
    lv_obj_set_style_pad_ver(w, 3, 0);
    lv_obj_t *wl = label(w, g.focus == g.today ? LV_SYMBOL_EDIT "  Write in journal   Ctrl+Q"
                         : n > 0 ? LV_SYMBOL_EDIT "  Open this day's journal"
                                 : LV_SYMBOL_EDIT "  Write in this day's journal",
                         Font::Body, true);
    lv_obj_set_style_text_font(wl, rowFont(), 0);
    addStop(w, kJournal, -1, g.focus);
}

// ---- Month --------------------------------------------------------------------------------------

static LocalDate gridStart() { return weekStartOf(LocalDate{g.focus.year, g.focus.month, 1}); }

static hb::json::Vec<int> *s_counts = nullptr;

static void readCounts(const hb::time::Books &b, void *)
{
    const LocalDate s = gridStart();
    hb::time::countDays(b.entries, b.todos, s, addDays(s, 41), b.home, s_counts);
}

void buildMonth(lv_obj_t *parent)
{
    if (s_counts == nullptr) {
        void *mem = cJSON_malloc(sizeof(hb::json::Vec<int>));
        if (mem == nullptr) return;
        s_counts = new (mem) hb::json::Vec<int>();
    }
    hb::time::scheduleRead(readCounts, nullptr);
    constexpr int kGridW = 742, kSideX = 760;
    const int cw0 = lv_obj_get_content_width(g.root), ch = lv_obj_get_content_height(g.root);
    char title[32];
    snprintf(title, sizeof title, "%s %d", monthName(g.focus.month), g.focus.year);
    lv_obj_t *t = label(parent, title, Font::Heading);
    lv_obj_set_pos(t, 16, 8);

    const LocalDate s = gridStart();
    const int cw = kGridW / 7, top = 60 + 30, rh = (ch - top - 8) / 6;
    for (int c = 0; c < 7; ++c) {
        lv_obj_t *l = label(parent, dayName(hb::time::weekday(addDays(s, c))), Font::BodyBold, true);
        lv_obj_set_pos(l, 12 + c * cw + 8, 60);
    }
    for (int k = 0; k < 42; ++k) {
        const LocalDate d = addDays(s, k);
        lv_obj_t *cell = plainBox(parent);
        lv_obj_set_pos(cell, 12 + (k % 7) * cw, top + (k / 7) * rh);
        lv_obj_set_size(cell, cw - 4, rh - 4);
        lv_obj_add_style(cell, hb::theme::rule(), 0);
        lv_obj_set_style_border_width(cell, 1, 0);
        lv_obj_set_style_pad_all(cell, 6, 0);
        char num[8];
        snprintf(num, sizeof num, "%d", d.day);
        lv_obj_t *n = label(cell, num, Font::Title, d.month != g.focus.month);
        if (d == g.today) {
            lv_obj_add_style(n, hb::theme::accent(), 0);
            lv_obj_set_style_pad_hor(n, 4, 0);
        }
        // Density: 1–3 dots for 1, 2–3, 4+ items.
        const int count = k < (int)s_counts->size() ? (*s_counts)[(size_t)k] : 0;
        const int dots = count == 0 ? 0 : count == 1 ? 1 : count <= 3 ? 2 : 3;
        for (int i = 0; i < dots; ++i) {
            lv_obj_t *dot = plainBox(cell);
            lv_obj_set_size(dot, 10, 10);
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_add_style(dot, hb::theme::inkFill(), 0);
            lv_obj_align(dot, LV_ALIGN_BOTTOM_LEFT, i * 16, 0);
        }
        addStop(cell, kDay, 0, d);
        // Focus is a thick frame, not the selection fill: a filled cell hid
        // its own dots (and read as a window, as the week's header did).
        lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_STATE_CHECKED);
        lv_obj_set_style_border_width(cell, 5, LV_STATE_CHECKED);
        lv_obj_set_style_text_color(cell, hb::theme::color(hb::theme::Role::Ink), LV_STATE_CHECKED);
    }

    // The focused day's items, beside the grid (tap to edit; Enter opens the day).
    lv_obj_t *side = plainBox(parent);
    lv_obj_set_pos(side, kSideX, 8);
    lv_obj_set_size(side, cw0 - kSideX - 8, ch - 16);
    lv_obj_add_style(side, hb::theme::rule(), 0);
    lv_obj_set_style_border_side(side, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_pad_left(side, 12, 0);
    lv_obj_set_flex_flow(side, LV_FLEX_FLOW_COLUMN);
    char head[48], date[24];
    fmtDate(date, sizeof date, g.focus);
    snprintf(head, sizeof head, "%s %s", dayName(hb::time::weekday(g.focus)), date);
    label(side, head, Font::BodyBold);
    if (g_rows->empty()) label(side, "Nothing planned", Font::Body, true);
    const int w = cw0 - kSideX - 28;
    for (size_t i = 0; i < g_rows->size(); ++i) {
        // Not focus stops (the arrows move the day); a tap still edits.
        lv_obj_t *o = plainBox(side);
        lv_obj_set_size(o, w, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_ver(o, 3, 0);
        char buf[160];
        rowText((*g_rows)[i], buf, sizeof buf, true);
        lv_obj_t *l = label(o, buf, Font::Body);
        lv_obj_set_width(l, w);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(
            o,
            [](lv_event_t *e) {
                const size_t k = (size_t)(intptr_t)lv_event_get_user_data(e);
                if (k < g_rows->size()) editRow((*g_rows)[k]);
            },
            LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}

// ---- keys -----------------------------------------------------------------------------------------

bool viewKey(uint32_t code)
{
    switch (g.view) {
        case View::Week:
            // Up/Down through the rows in reading order, Left/Right day by day.
            if (code == kKeyDown) return g_focus->step(1), true;
            if (code == kKeyUp) return g_focus->step(-1), true;
            if (code == kKeyRight) return g_focus->step(1, hb::focus::bit(kDay)), true;
            if (code == kKeyLeft) return g_focus->step(-1, hb::focus::bit(kDay)), true;
            return false;
        case View::Day:
            if (code == kKeyLeft || code == kKeyRight) {
                moveFocusDate(code == kKeyRight ? 1 : -1);
                return true;
            }
            if (code == kKeyDown) return g_focus->step(1), true;
            if (code == kKeyUp) return g_focus->step(-1), true;
            return false;
        case View::Month: {
            const int d = code == kKeyLeft ? -1 : code == kKeyRight ? 1 : code == kKeyUp ? -7 : code == kKeyDown ? 7 : 0;
            if (d == 0) return false;
            moveFocusDate(d);
            return true;
        }
        case View::Lists: return listsKey(code);
    }
    return false;
}

}  // namespace hb::app::agenda
