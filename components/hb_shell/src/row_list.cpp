#include "hb_row_list.h"

#include <initializer_list>

#include "hb_keymap.h"

namespace hb::rows {

using hb::palette::Role;
namespace km = hb::keymap;

namespace {

// The letter at `i` and its length; U+FFFD for a byte that is not one.
uint32_t charAt(const char *s, size_t n, size_t i, int *len)
{
    const unsigned char c = (unsigned char)s[i];
    *len = 1;
    if (c < 0x80) return c;
    const int l = c >= 0xF0 && c < 0xF8 ? 4 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xC2 && c < 0xE0 ? 2 : 0;
    if (l == 0 || i + (size_t)l > n) return 0xFFFD;
    uint32_t cp = c & (0x7Fu >> l);
    for (int k = 1; k < l; ++k) {
        const unsigned char d = (unsigned char)s[i + (size_t)k];
        if ((d & 0xC0) != 0x80) return 0xFFFD;
        cp = cp << 6 | (d & 0x3F);
    }
    *len = l;
    return cp;
}

int32_t maxScroll(const List &l)
{
    const int32_t over = (int32_t)l.count * l.rowH - lv_obj_get_height(l.obj);
    return over > 0 ? over : 0;
}

void reveal(List &l)
{
    lv_obj_update_layout(l.obj);
    const int32_t top = (int32_t)l.selected * l.rowH, h = lv_obj_get_height(l.obj);
    if (top < l.scroll) l.scroll = top;
    if (top + l.rowH > l.scroll + h) l.scroll = top + l.rowH - h;
    l.scroll = LV_CLAMP(0, l.scroll, maxScroll(l));
    lv_obj_invalidate(l.obj);
}

void onDraw(lv_event_t *e)
{
    const List &l = *(const List *)lv_event_get_user_data(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t box;
    lv_obj_get_coords(l.obj, &box);
    for (int i = l.scroll / l.rowH; i < l.count; ++i) {
        lv_area_t a = box;
        a.y1 = box.y1 + i * l.rowH - l.scroll;
        a.y2 = a.y1 + l.rowH - 1;
        if (a.y1 > box.y2) break;
        if (a.y2 < layer->_clip_area.y1 || a.y1 > layer->_clip_area.y2) continue;
        const bool marked = l.active && i == l.selected;
        if (marked) fill(layer, a, Role::SelectionBg);
        l.draw(layer, i, a, marked);
    }
    const int32_t over = maxScroll(l);
    if (over > 0) {  // a thin bar, as hb::theme::scrollable()'s
        const int32_t h = lv_area_get_height(&box);
        const int32_t len = LV_MAX(24, h * h / (h + over));
        const int32_t y = box.y1 + (h - len) * l.scroll / over;
        fill(layer, {box.x2 - 5, y, box.x2, y + len - 1}, Role::InkMuted);
    }
}

void onTouch(lv_event_t *e)
{
    List &l = *(List *)lv_event_get_user_data(e);
    lv_indev_t *in = lv_indev_active();
    if (in == nullptr || lv_indev_get_type(in) != LV_INDEV_TYPE_POINTER) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED:
            l.pressY = p.y;
            l.pressScroll = l.scroll;
            l.dragged = false;
            break;
        case LV_EVENT_PRESSING:
            if (!l.dragged && LV_ABS(p.y - l.pressY) < 10) break;
            l.dragged = true;
            l.scroll = LV_CLAMP(0, l.pressScroll + l.pressY - p.y, maxScroll(l));
            lv_obj_invalidate(l.obj);
            break;
        case LV_EVENT_SHORT_CLICKED: {
            if (l.dragged) break;
            lv_area_t box;
            lv_obj_get_coords(l.obj, &box);
            const int i = (int)((p.y - box.y1 + l.scroll) / l.rowH);
            if (i < 0 || i >= l.count) break;
            l.selected = i;
            lv_obj_invalidate(l.obj);
            if (l.activate) l.activate(i);
            break;
        }
        default: break;
    }
}

}  // namespace

void create(List &l, lv_obj_t *parent)
{
    l.obj = lv_obj_create(parent);
    lv_obj_remove_style_all(l.obj);
    lv_obj_remove_flag(l.obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(l.obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(l.obj, onDraw, LV_EVENT_DRAW_MAIN, &l);
    for (lv_event_code_t c : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_SHORT_CLICKED})
        lv_obj_add_event_cb(l.obj, onTouch, c, &l);
}

void set(List &l, int count, int selected)
{
    l.count = count;
    l.selected = LV_CLAMP(0, selected, count > 0 ? count - 1 : 0);
    if (l.obj) reveal(l);
}

bool key(List &l, uint32_t code)
{
    if (l.count == 0) return false;
    const int page = LV_MAX(1, (int)(lv_obj_get_height(l.obj) / l.rowH) - 1);
    int to = l.selected;
    switch (code) {
        case km::kKeyUp: --to; break;
        case km::kKeyDown: ++to; break;
        case km::kKeyPageUp: to -= page; break;
        case km::kKeyPageDown: to += page; break;
        case km::kKeyHome: to = 0; break;
        case km::kKeyEnd: to = l.count - 1; break;
        case km::kKeyEnter:
            if (l.activate) l.activate(l.selected);
            return true;
        default: return false;
    }
    set(l, l.count, to);
    return true;
}

int32_t textWidth(const char *s, size_t n, const lv_font_t *f)
{
    int32_t w = 0;
    for (size_t i = 0; i < n;) {
        int len;
        const uint32_t cp = charAt(s, n, i, &len);
        i += (size_t)len;
        int l2;
        w += lv_font_get_glyph_width(f, cp, i < n ? charAt(s, n, i, &l2) : 0);
    }
    return w;
}

void text(lv_layer_t *layer, const char *s, size_t n, const lv_font_t *f, Role role, int32_t x, int32_t y, int32_t w)
{
    if (n == 0) return;
    int32_t width = textWidth(s, n, f);
    bool cut = false;
    if (w > 0 && width > w) {
        cut = true;
        const int32_t room = w - textWidth("...", 3, f);
        width = 0;
        size_t i = 0;
        while (i < n) {
            int len, l2;
            const uint32_t cp = charAt(s, n, i, &len);
            const size_t next = i + (size_t)len;
            const int32_t g = lv_font_get_glyph_width(f, cp, next < n ? charAt(s, n, next, &l2) : 0);
            if (width + g > room) break;
            width += g;
            i = next;
        }
        n = i;
    }
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text_local = 1;
    d.font = f;
    d.color = hb::theme::color(role);
    d.flag = LV_TEXT_FLAG_EXPAND;
    if (n > 0) {
        d.text = s;
        d.text_length = (uint32_t)n;
        const lv_area_t a = {x, y, x + width + 8, y + f->line_height};
        lv_draw_label(layer, &d, &a);
    }
    if (cut) {
        d.text = "...";
        d.text_length = 3;
        const lv_area_t a = {x + width, y, x + w + 8, y + f->line_height};
        lv_draw_label(layer, &d, &a);
    }
}

void fill(lv_layer_t *layer, const lv_area_t &a, Role role)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = hb::theme::color(role);
    d.bg_opa = LV_OPA_COVER;
    lv_draw_rect(layer, &d, &a);
}

}  // namespace hb::rows
