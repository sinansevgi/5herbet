#include "hb_widgets.h"

#include <cmath>
#include <ctime>

#include "hb_clock.h"
#include "hb_tz.h"
#include "hb_theme.h"

namespace hb::widgets {

using theme::Font;
using theme::Role;

struct Target {
    Activate activate;
    void *userData;
};

// Per container (list or grid): how many columns, which focus group.
struct BoxInfo {
    int columns;
    lv_group_t *group;
};

static BoxInfo *info(lv_obj_t *box) { return static_cast<BoxInfo *>(lv_obj_get_user_data(box)); }

static void freeTarget(lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }

static void onClick(lv_event_t *e)
{
    auto *t = static_cast<Target *>(lv_event_get_user_data(e));
    if (t->activate != nullptr) t->activate(t->userData);
}

// Arrow keys between siblings laid out in a grid of `columns`.
static void onArrow(lv_event_t *e)
{
    lv_obj_t *item = lv_event_get_target_obj(e);
    lv_obj_t *box = lv_obj_get_parent(item);
    const int columns = info(box)->columns;
    const uint32_t key = lv_event_get_key(e);
    const int idx = (int)lv_obj_get_index(item);
    const int n = (int)lv_obj_get_child_count(box);
    int to = idx;
    if (key == LV_KEY_DOWN) to = idx + columns;
    else if (key == LV_KEY_UP) to = idx - columns;
    else if (key == LV_KEY_RIGHT && columns > 1) to = idx + 1;
    else if (key == LV_KEY_LEFT && columns > 1) to = idx - 1;
    else if (key == LV_KEY_ENTER) {
        lv_obj_send_event(item, LV_EVENT_CLICKED, nullptr);
        return;
    } else return;
    if (to < 0 || to >= n) return;
    lv_obj_t *next = lv_obj_get_child(box, to);
    lv_group_focus_obj(next);
    lv_obj_scroll_to_view(next, LV_ANIM_OFF);
}

static lv_obj_t *makeBox(lv_obj_t *parent, int columns, lv_group_t *group)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_all(box, 12, 0);
    lv_obj_set_style_pad_gap(box, 8, 0);
    auto *bi = static_cast<BoxInfo *>(lv_malloc(sizeof(BoxInfo)));
    *bi = {columns, group};
    lv_obj_set_user_data(box, bi);
    lv_obj_add_event_cb(box, freeTarget, LV_EVENT_DELETE, bi);
    return box;
}

static void markTree(lv_obj_t *o, bool on)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
        lv_obj_t *c = lv_obj_get_child(o, (int32_t)i);
        if (on) lv_obj_add_state(c, LV_STATE_USER_2);
        else lv_obj_remove_state(c, LV_STATE_USER_2);
        markTree(c, on);
    }
}

static void markFocus(lv_event_t *e)
{
    markTree(lv_event_get_target_obj(e), lv_event_get_code(e) == LV_EVENT_FOCUSED);
}

static lv_obj_t *makeItem(lv_obj_t *box, lv_group_t *group, Activate activate, void *userData)
{
    lv_obj_t *item = lv_obj_create(box);
    lv_obj_remove_style_all(item);
    lv_obj_add_style(item, theme::selected(), LV_STATE_FOCUSED);
    lv_obj_add_flag(item, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(item, LV_OBJ_FLAG_USER_1);  // hb::dialog::kActivatable
    lv_obj_remove_flag(item, LV_OBJ_FLAG_SCROLLABLE);
    auto *t = static_cast<Target *>(lv_malloc(sizeof(Target)));
    t->activate = activate;
    t->userData = userData;
    lv_obj_add_event_cb(item, onClick, LV_EVENT_CLICKED, t);
    lv_obj_add_event_cb(item, freeTarget, LV_EVENT_DELETE, t);
    lv_obj_add_event_cb(item, onArrow, LV_EVENT_KEY, nullptr);
    // Muted text inside the row follows the selection (USER_2 on descendants).
    lv_obj_add_event_cb(item, markFocus, LV_EVENT_FOCUSED, nullptr);
    lv_obj_add_event_cb(item, markFocus, LV_EVENT_DEFOCUSED, nullptr);
    if (group != nullptr) lv_group_add_obj(group, item);
    return item;
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text != nullptr ? text : "");
    lv_obj_set_style_text_font(l, font, 0);
    return l;
}

// ---- ListView ---------------------------------------------------------------

lv_obj_t *listCreate(lv_obj_t *parent, lv_group_t *group, int columns)
{
    lv_obj_t *box = makeBox(parent, columns, group);
    lv_obj_set_scroll_dir(box, LV_DIR_VER);
    hb::theme::scrollable(box);
    return box;
}

lv_obj_t *listAddRow(lv_obj_t *list, const char *symbol, const char *title, const char *detail, const char *meta,
                     Activate activate, void *userData)
{
    const int columns = info(list)->columns;
    // Rows are sized from the list's width, which is 0 until the first layout
    // (a list just created in a dialog showed no rows at all).
    if (lv_obj_get_content_width(list) <= 0) lv_obj_update_layout(list);
    lv_obj_t *row = makeItem(list, info(list)->group, activate, userData);
    const int w = (lv_obj_get_content_width(list) - (columns - 1) * 8) / columns;
    lv_obj_set_size(row, w, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(row, 10, 0);
    lv_obj_set_style_pad_column(row, 16, 0);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *icon = label(row, symbol, theme::icons());
    lv_obj_set_width(icon, 40);

    lv_obj_t *text = lv_obj_create(row);
    lv_obj_remove_style_all(text);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_height(text, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(text, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(text, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *t = label(text, title, theme::font(Font::Title));
    lv_obj_set_width(t, LV_PCT(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);  // a long name ends in "..." inside its cell
    if (detail != nullptr) {
        lv_obj_t *d = label(text, detail, theme::font(Font::Body));
        lv_obj_add_style(d, theme::muted(), 0);
        lv_obj_add_style(d, theme::selectedInk(), LV_STATE_USER_2);
    }
    if (meta != nullptr) {
        lv_obj_t *m = label(row, meta, theme::font(Font::Body));
        lv_obj_add_style(m, theme::muted(), 0);
        lv_obj_add_style(m, theme::selectedInk(), LV_STATE_USER_2);
    }
    // The first row is focused as it joins the group — before its labels existed.
    if (lv_obj_has_state(row, LV_STATE_FOCUSED)) markTree(row, true);
    return row;
}

void listSetZoom(lv_obj_t *list, int level)
{
    const lv_font_t *body = theme::bodyAtZoom(level);
    const lv_font_t *title = level >= 2 ? theme::font(Font::Heading) : theme::font(Font::Title);
    const uint32_t rows = lv_obj_get_child_count(list);
    for (uint32_t i = 0; i < rows; ++i) {
        lv_obj_t *row = lv_obj_get_child(list, (int32_t)i);
        lv_obj_t *text = lv_obj_get_child(row, 1);
        if (text == nullptr) continue;
        for (uint32_t j = 0; j < lv_obj_get_child_count(text); ++j) {
            lv_obj_set_style_text_font(lv_obj_get_child(text, (int32_t)j), j == 0 ? title : body, 0);
        }
    }
}

// ---- IconGrid ---------------------------------------------------------------

lv_obj_t *gridCreate(lv_obj_t *parent, lv_group_t *group, int columns, int cellW, int cellH)
{
    lv_obj_t *box = makeBox(parent, columns, group);
    lv_obj_set_style_pad_gap(box, 12, 0);
    lv_obj_set_size(box, columns * cellW + (columns - 1) * 12 + 24, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(box, cellH + 24, 0);
    return box;
}

lv_obj_t *gridAdd(lv_obj_t *grid, const char *symbol, const char *labelText, Activate activate, void *userData)
{
    lv_obj_t *cell = makeItem(grid, info(grid)->group, activate, userData);
    const int columns = info(grid)->columns;
    const int w = (lv_obj_get_style_width(grid, 0) - 24 - (columns - 1) * 12) / columns;
    lv_obj_set_size(cell, w, w * 3 / 4);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(cell, 8, 0);
    label(cell, symbol, theme::icons());
    label(cell, labelText, theme::font(Font::BodyBold));
    return cell;
}

// ---- AnalogClock --------------------------------------------------------------

static void drawClock(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const float cx = (a.x1 + a.x2) / 2.0f, cy = (a.y1 + a.y2) / 2.0f;
    const float r = (lv_area_get_width(&a) - 4) / 2.0f;
    // Faint until the clock has a trusted source (LESSONS H42): a time that
    // may be wrong should not look as certain as one that is right.
    const lv_color_t ink = theme::color(hb::time::trusted(hb::time::clockSource()) ? Role::Ink : Role::InkFaint);

    lv_draw_arc_dsc_t ring;
    lv_draw_arc_dsc_init(&ring);
    ring.color = ink;
    ring.width = 3;
    ring.center.x = (int32_t)cx;
    ring.center.y = (int32_t)cy;
    ring.radius = (uint16_t)r;
    ring.start_angle = 0;
    ring.end_angle = 360;
    lv_draw_arc(layer, &ring);

    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = ink;
    line.round_start = 1;
    line.round_end = 1;
    auto hand = [&](float turns, float len, int width) {
        const float ang = turns * 2.0f * (float)M_PI;
        line.width = width;
        line.p1.x = cx;
        line.p1.y = cy;
        line.p2.x = cx + std::sin(ang) * len;
        line.p2.y = cy - std::cos(ang) * len;
        lv_draw_line(layer, &line);
    };
    for (int i = 0; i < 12; ++i) {  // hour ticks
        const float ang = i / 12.0f * 2.0f * (float)M_PI;
        line.width = (i % 3 == 0) ? 4 : 2;
        line.p1.x = cx + std::sin(ang) * (r - 4);
        line.p1.y = cy - std::cos(ang) * (r - 4);
        line.p2.x = cx + std::sin(ang) * (r - (i % 3 == 0 ? 18 : 12));
        line.p2.y = cy - std::cos(ang) * (r - (i % 3 == 0 ? 18 : 12));
        lv_draw_line(layer, &line);
    }

    time_t now = ::time(nullptr);
    struct tm t;
    if (const auto *tz = static_cast<const hb::time::Tz *>(lv_obj_get_user_data(obj))) {
        const time_t local = now + hb::time::tzOffset(*tz, now);  // another zone (the world clock)
        gmtime_r(&local, &t);
    } else {
        localtime_r(&now, &t);
    }
    const float sec = t.tm_sec / 60.0f;
    const float min = (t.tm_min + sec) / 60.0f;
    const float hour = ((t.tm_hour % 12) + min) / 12.0f;
    hand(hour, r * 0.5f, 6);
    hand(min, r * 0.75f, 4);
    hand(sec, r * 0.82f, 2);
}

lv_obj_t *clockCreate(lv_obj_t *parent, int size)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, size, size);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c, drawClock, LV_EVENT_DRAW_MAIN, nullptr);
    // Once a second, only this rectangle (PROJECT.md §5.6). The timer dies
    // with the widget (a face change deletes it).
    lv_timer_t *t = lv_timer_create(
        [](lv_timer_t *t) { lv_obj_invalidate(static_cast<lv_obj_t *>(lv_timer_get_user_data(t))); }, 1000, c);
    lv_obj_add_event_cb(
        c,
        [](lv_event_t *e) {
            lv_timer_delete(static_cast<lv_timer_t *>(lv_event_get_user_data(e)));
            lv_free(lv_obj_get_user_data(lv_event_get_target_obj(e)));  // its zone, if any
        },
        LV_EVENT_DELETE, t);
    return c;
}

void clockSetZone(lv_obj_t *clock, const char *posix)
{
    auto *tz = static_cast<hb::time::Tz *>(lv_obj_get_user_data(clock));
    if (posix == nullptr) {
        lv_free(tz);
        lv_obj_set_user_data(clock, nullptr);
    } else {
        if (tz == nullptr) tz = static_cast<hb::time::Tz *>(lv_malloc(sizeof(hb::time::Tz)));
        if (tz != nullptr && !hb::time::parseTz(posix, tz)) *tz = hb::time::Tz{};
        lv_obj_set_user_data(clock, tz);
    }
    lv_obj_invalidate(clock);
}

// ---- DigitalClock ---------------------------------------------------------------

struct Digital {
    lv_obj_t *time;
    lv_obj_t *date;
    lv_timer_t *timer;
    int lastMinute;
    int lastSure;  // -1 unknown
    uint32_t lastGeneration;
};

static void digitalTick(lv_timer_t *t)
{
    auto *d = static_cast<Digital *>(lv_timer_get_user_data(t));
    const time_t now = ::time(nullptr);
    struct tm l;
    localtime_r(&now, &l);
    const int sure = hb::time::trusted(hb::time::clockSource()) ? 1 : 0;
    const uint32_t gen = theme::generation();
    if (sure != d->lastSure || gen != d->lastGeneration) {  // restyle only on a change: no redraw every second
        d->lastSure = sure;
        d->lastGeneration = gen;
        const lv_color_t ink = theme::color(sure ? Role::Ink : Role::InkFaint);
        lv_obj_set_style_text_color(d->time, ink, 0);
        lv_obj_set_style_text_color(d->date, ink, 0);
    }
    const int minute = l.tm_hour * 60 + l.tm_min;
    if (minute == d->lastMinute) return;  // redraw once a minute, not once a second
    d->lastMinute = minute;
    char buf[24];
    hb::time::formatTime(buf, sizeof(buf), l.tm_hour, l.tm_min, hb::time::clock24h());
    lv_label_set_text(d->time, buf);
    static const char *const kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    char date[16];
    hb::time::formatDate(date, sizeof(date), l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, hb::time::dateOrder());
    snprintf(buf, sizeof(buf), "%s %s", kDays[l.tm_wday], date);
    lv_label_set_text(d->date, buf);
}

lv_obj_t *digitalClockCreate(lv_obj_t *parent, int width, int height)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, width, height);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(c, 6, 0);
    auto *d = static_cast<Digital *>(lv_malloc(sizeof(Digital)));
    d->time = label(c, "", theme::font(hb::time::clock24h() ? Font::Hero : Font::Heading));
    d->date = label(c, "", theme::font(Font::BodyBold));
    d->lastMinute = -1;
    d->lastSure = -1;
    d->lastGeneration = UINT32_MAX;
    d->timer = lv_timer_create(digitalTick, 1000, d);
    digitalTick(d->timer);
    lv_obj_add_event_cb(
        c,
        [](lv_event_t *e) {
            auto *d = static_cast<Digital *>(lv_event_get_user_data(e));
            lv_timer_delete(d->timer);
            lv_free(d);
        },
        LV_EVENT_DELETE, d);
    return c;
}

// ---- BinderSpread ---------------------------------------------------------------

static lv_obj_t *page(lv_obj_t *spread)
{
    lv_obj_t *p = lv_obj_create(spread);
    lv_obj_remove_style_all(p);
    lv_obj_add_style(p, theme::field(), 0);
    lv_obj_add_style(p, theme::rule(), 0);
    lv_obj_set_style_radius(p, 6, 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

lv_obj_t *binderCreate(lv_obj_t *parent, lv_obj_t **left, lv_obj_t **right)
{
    lv_obj_t *spread = lv_obj_create(parent);
    lv_obj_remove_style_all(spread);
    lv_obj_set_size(spread, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_all(spread, 8, 0);
    lv_obj_remove_flag(spread, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_update_layout(parent);
    const int w = lv_obj_get_content_width(parent) - 16, h = lv_obj_get_content_height(parent) - 16;
    const int pw = (w - kBinderGutter) / 2;
    *left = page(spread);
    lv_obj_set_pos(*left, 0, 0);
    lv_obj_set_size(*left, pw, h);
    *right = page(spread);
    lv_obj_set_pos(*right, pw + kBinderGutter, 0);
    lv_obj_set_size(*right, w - pw - kBinderGutter, h);
    // Two groups of three rings, a quarter from the top and the bottom.
    for (int g = 0; g < 2; ++g) {
        const int y0 = g == 0 ? h / 6 : h * 5 / 6 - 3 * 22;
        for (int k = 0; k < 3; ++k) {
            lv_obj_t *ring = lv_obj_create(spread);
            lv_obj_remove_style_all(ring);
            lv_obj_add_style(ring, theme::rule(), 0);
            lv_obj_set_style_border_width(ring, 3, 0);
            lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_size(ring, kBinderGutter + 16, 16);
            lv_obj_set_pos(ring, pw - 8, y0 + k * 22);
        }
    }
    lv_obj_update_layout(spread);  // callers read the pages' sizes next
    return spread;
}

// ---- Small helpers ------------------------------------------------------------------

lv_obj_t *label(lv_obj_t *parent, const char *text, Font font, bool muted)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text != nullptr ? text : "");
    lv_obj_set_style_text_font(l, theme::font(font), 0);
    if (muted) {
        lv_obj_add_style(l, theme::muted(), 0);
        lv_obj_add_style(l, theme::selectedInk(), LV_STATE_USER_2);
    }
    return l;
}

lv_obj_t *plainBox(lv_obj_t *parent)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    return b;
}

lv_obj_t *checkbox(lv_obj_t *parent, bool checked, int size)
{
    lv_obj_t *b = plainBox(parent);
    lv_obj_set_size(b, size, size);
    lv_obj_add_style(b, theme::rule(), 0);
    if (checked) lv_obj_add_style(b, theme::inkFill(), 0);
    // Inside a focused row (the selection fill; USER_2 on descendants) ink
    // would vanish: frame and fill switch to the selection's ink.
    const lv_color_t sel = theme::color(Role::SelectionInk);
    lv_obj_set_style_border_color(b, sel, LV_STATE_USER_2);
    if (checked) lv_obj_set_style_bg_color(b, sel, LV_STATE_USER_2);
    return b;
}

}  // namespace hb::widgets
