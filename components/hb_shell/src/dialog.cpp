#include "hb_dialog.h"

#include <cstdio>

#include "hb_clock.h"

#include "hb_input.h"
#include "hb_keymap.h"
#include "hb_shell.h"
#include "hb_theme.h"

namespace hb::dialog {

using theme::Font;
using theme::Role;

static lv_obj_t *s_scrim = nullptr;
static lv_group_t *s_group = nullptr;
static lv_group_t *s_prevGroup = nullptr;
static Done s_done = nullptr;
static bool s_escapable = true;
static lv_obj_t *s_buttons = nullptr;
static lv_obj_t *s_cancel = nullptr;  // its label is relabelled by hideButtons()
static lv_obj_t *s_ok = nullptr;
static lv_obj_t *s_box = nullptr;
static lv_obj_t *s_osk = nullptr;  // on-screen keyboard, at most one per dialog
static lv_obj_t *s_body = nullptr;
static KeyFn s_keyFn = nullptr;
constexpr int kOskH = 300;

constexpr int kLabelW = 300;
constexpr int kShadow = 6;  // the Psion dialog's solid offset shadow (PROJECT.md §5.3)

bool isOpen() { return s_scrim != nullptr; }

void close(bool ok)
{
    if (s_scrim == nullptr) return;
    lv_obj_delete(s_scrim);  // children leave the group as they are deleted
    s_scrim = nullptr;
    lv_group_delete(s_group);
    s_group = nullptr;
    lv_indev_set_group(hb::input::keypad(), s_prevGroup);
    s_escapable = true;
    s_buttons = nullptr;
    s_cancel = nullptr;
    s_ok = nullptr;
    s_box = nullptr;
    s_osk = nullptr;
    s_body = nullptr;
    s_keyFn = nullptr;
    const Done done = s_done;
    s_done = nullptr;
    if (done != nullptr) done(ok);
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, bool ok)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, theme::raised(), 0);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(b, 18, 0);
    lv_obj_set_style_pad_ver(b, 10, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, theme::font(Font::BodyBold), 0);
    lv_obj_add_event_cb(
        b, [](lv_event_t *e) { close(lv_event_get_user_data(e) != nullptr); }, LV_EVENT_CLICKED,
        ok ? (void *)1 : nullptr);
    return b;
}

// Keeps the dialog inside the space it may use — above the app bar, or above
// the on-screen keyboard — centred in the content area. A body taller than
// that gets a fixed height and scrolls (a long network list ran off-screen).
static bool s_fitting = false;
static void fit()
{
    if (s_fitting || s_box == nullptr || s_body == nullptr) return;
    s_fitting = true;
    constexpr int top = 12;
    const int avail = (s_osk ? hb::shell::kScreenH - kOskH : hb::shell::kContentH) - 2 * top;
    const int h = lv_obj_get_height(s_box);
    if (h > avail) {
        lv_obj_set_height(s_body, lv_obj_get_height(s_body) - (h - avail));
        lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
        hb::theme::scrollable(s_body);
        lv_obj_update_layout(s_box);
    }
    const int fitted = lv_obj_get_height(s_box);
    const int y = s_osk ? top : (hb::shell::kContentH - fitted) / 2;
    lv_obj_align(s_box, LV_ALIGN_TOP_MID, -hb::shell::kToolbarW / 2, y < top ? top : y);
    s_fitting = false;
}

void refit()
{
    if (s_box == nullptr || s_body == nullptr) return;
    s_fitting = true;  // a passing size inside the layout is not the real one
    lv_obj_set_height(s_body, LV_SIZE_CONTENT);
    lv_obj_update_layout(s_box);
    s_fitting = false;
    fit();
}

lv_obj_t *open(const char *title, int width, Done done)
{
    if (s_scrim != nullptr) {
        // Being replaced: close WITHOUT its callback. A callback that opens a
        // dialog itself (e.g. "back to the Control panel") would otherwise run
        // inside this open(), and the dialog it opened would be orphaned on
        // screen — blocking every touch until a reboot (found on hardware).
        s_done = nullptr;
        close(false);
    }
    s_done = done;

    // A scrim over everything: taps outside the dialog reach nothing behind
    // it — they close the dialog, as Esc does (not the lock: not escapable).
    s_scrim = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_scrim);
    lv_obj_set_size(s_scrim, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(s_scrim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        s_scrim,
        [](lv_event_t *e) {
            if (lv_event_get_target_obj(e) == s_scrim && s_escapable) close(false);
        },
        LV_EVENT_CLICKED, nullptr);

    lv_obj_t *box = lv_obj_create(s_scrim);
    lv_obj_remove_style_all(box);
    lv_obj_add_style(box, theme::raised(), 0);
    lv_obj_set_style_border_width(box, 3, 0);
    lv_obj_set_width(box, width);
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(box, 0, 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    s_box = box;
    lv_obj_add_event_cb(box, [](lv_event_t *) { fit(); }, LV_EVENT_SIZE_CHANGED, nullptr);
    // The hard shadow, drawn by the box itself just before its own fill, so
    // it follows every move and resize (a separate object lagged behind a
    // dialog whose content settled after fit()).
    lv_obj_add_event_cb(box, [](lv_event_t *e) { lv_event_set_ext_draw_size(e, kShadow); },
                        LV_EVENT_REFR_EXT_DRAW_SIZE, nullptr);
    lv_obj_add_event_cb(
        box,
        [](lv_event_t *e) {
            lv_area_t a;
            lv_obj_get_coords(lv_event_get_target_obj(e), &a);
            lv_area_move(&a, kShadow, kShadow);
            lv_draw_rect_dsc_t d;
            lv_draw_rect_dsc_init(&d);
            d.bg_color = theme::color(Role::Rule);
            d.bg_opa = LV_OPA_COVER;
            lv_draw_rect(lv_event_get_layer(e), &d, &a);
        },
        LV_EVENT_DRAW_MAIN_BEGIN, nullptr);

    // Title bar: inverted, full width, as the Psion's (inspiration: "Create new event").
    lv_obj_t *bar = lv_obj_create(box);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_add_style(bar, theme::selected(), 0);  // the shared style: follows a theme chosen in this dialog
    lv_obj_set_style_pad_hor(bar, 20, 0);
    lv_obj_set_style_pad_ver(bar, 8, 0);
    lv_obj_t *t = lv_label_create(bar);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, theme::font(Font::Title), 0);

    lv_obj_t *inner = lv_obj_create(box);
    lv_obj_remove_style_all(inner);
    lv_obj_set_size(inner, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(inner, 20, 0);
    lv_obj_set_style_pad_row(inner, 14, 0);
    lv_obj_set_flex_flow(inner, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *body = lv_obj_create(inner);
    lv_obj_remove_style_all(body);
    lv_obj_set_size(body, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(body, 10, 0);
    s_body = body;

    lv_obj_t *buttons = lv_obj_create(inner);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_size(buttons, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(buttons, 16, 0);
    lv_obj_set_style_pad_top(buttons, 8, 0);
    s_cancel = button(buttons, "[Esc] Cancel", false);
    s_ok = button(buttons, "[Enter] OK", true);
    lv_obj_set_style_border_width(s_ok, 4, 0);  // the default button: a heavier frame
    s_buttons = buttons;

    s_group = lv_group_create();
    lv_group_set_wrap(s_group, true);
    // The keyboard moves focus: what it lands on is scrolled into view.
    lv_group_set_focus_cb(s_group, [](lv_group_t *g) {
        if (lv_obj_t *o = lv_group_get_focused(g)) lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
    });
    s_prevGroup = lv_indev_get_group(hb::input::keypad());
    lv_indev_set_group(hb::input::keypad(), s_group);
    return body;
}

lv_group_t *group() { return s_group; }

void setKeyHandler(KeyFn fn) { s_keyFn = fn; }

void focus(lv_obj_t *field)
{
    if (s_group != nullptr && field != nullptr) lv_group_focus_obj(field);
}

bool handleKey(uint32_t code, uint8_t mods)
{
    if (s_scrim == nullptr) return false;
    if (s_keyFn != nullptr && s_keyFn(code, mods)) return true;
    if (mods != 0) return false;
    lv_obj_t *focused = lv_group_get_focused(s_group);
    const bool itemFocused = focused != nullptr && lv_obj_has_flag(focused, kActivatable);
    if (itemFocused && code != hb::keymap::kKeyEsc && code != hb::keymap::kKeyNext &&
        code != hb::keymap::kKeyPrev) {
        return false;  // the grid cell / list row moves and activates itself
    }
    switch (code) {
        case hb::keymap::kKeyEsc:
            if (s_escapable) close(false);
            return true;
        case hb::keymap::kKeyEnter: close(true); return true;
        case hb::keymap::kKeyDown:
        case hb::keymap::kKeyNext: lv_group_focus_next(s_group); return true;
        case hb::keymap::kKeyUp:
        case hb::keymap::kKeyPrev: lv_group_focus_prev(s_group); return true;
        default: return false;  // Left/Right go to the focused field
    }
}

static lv_obj_t *row(lv_obj_t *body, const char *label)
{
    lv_obj_t *r = lv_obj_create(body);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (label != nullptr && label[0] != '\0') {  // an empty label takes no column
        lv_obj_t *l = lv_label_create(r);
        lv_label_set_text(l, label);
        lv_obj_set_width(l, kLabelW);
        lv_obj_set_style_text_font(l, theme::font(Font::Body), 0);
    }
    return r;
}

// ---- Slider ------------------------------------------------------------------

struct SliderCtx {
    IntChanged changed;
    lv_obj_t *value;
    int32_t step;
};

lv_obj_t *addSlider(lv_obj_t *body, const char *label, int32_t min, int32_t max, int32_t value,
                    IntChanged changed, int32_t step)
{
    lv_obj_t *r = row(body, label);
    lv_obj_t *s = lv_slider_create(r);
    lv_obj_set_flex_grow(s, 1);
    lv_obj_set_height(s, 16);
    lv_slider_set_range(s, min, max);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    // Shared theme styles only, so a theme change restyles it (no local colours).
    lv_obj_add_style(s, theme::recessed(), LV_PART_MAIN);
    lv_obj_add_style(s, theme::inkFill(), LV_PART_INDICATOR);
    lv_obj_add_style(s, theme::inkFill(), LV_PART_KNOB);
    lv_obj_add_style(s, theme::focusRing(), (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_FOCUSED);

    lv_obj_t *v = lv_label_create(r);
    lv_label_set_text_fmt(v, "%ld", (long)value);
    lv_obj_set_width(v, 80);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(v, theme::font(Font::BodyBold), 0);

    auto *ctx = static_cast<SliderCtx *>(lv_malloc(sizeof(SliderCtx)));
    *ctx = {changed, v, step};
    lv_obj_add_event_cb(
        s,
        [](lv_event_t *e) {
            auto *c = static_cast<SliderCtx *>(lv_event_get_user_data(e));
            lv_obj_t *sl = lv_event_get_target_obj(e);
            const int32_t val = lv_slider_get_value(sl);
            lv_label_set_text_fmt(c->value, "%ld", (long)val);
            if (c->changed != nullptr) c->changed(val);
        },
        LV_EVENT_VALUE_CHANGED, ctx);
    // Left/Right step by `step` rather than LVGL's 1.
    lv_obj_add_event_cb(
        s,
        [](lv_event_t *e) {
            const uint32_t k = lv_event_get_key(e);
            if (k != LV_KEY_LEFT && k != LV_KEY_RIGHT) return;
            auto *c = static_cast<SliderCtx *>(lv_event_get_user_data(e));
            lv_obj_t *sl = lv_event_get_target_obj(e);
            // LVGL already moved it by 1; finish the step.
            const int32_t extra = (c->step - 1) * (k == LV_KEY_RIGHT ? 1 : -1);
            lv_slider_set_value(sl, lv_slider_get_value(sl) + extra, LV_ANIM_OFF);
            lv_obj_send_event(sl, LV_EVENT_VALUE_CHANGED, nullptr);
        },
        LV_EVENT_KEY, ctx);
    lv_obj_add_event_cb(s, [](lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, ctx);
    lv_group_add_obj(s_group, s);
    return s;
}

// ---- Choice ------------------------------------------------------------------

struct ChoiceCtx {
    const char *const *options;
    int count;
    int selected;
    IntChanged changed;
    lv_obj_t *value;
};

static void choiceShow(ChoiceCtx *c) { lv_label_set_text_fmt(c->value, "<  %s  >", c->options[c->selected]); }

static void choiceStep(ChoiceCtx *c, int dir)
{
    c->selected = (c->selected + dir + c->count) % c->count;
    choiceShow(c);
    if (c->changed != nullptr) c->changed(c->selected);
}

lv_obj_t *addChoice(lv_obj_t *body, const char *label, const char *const *options, int count, int selected,
                    IntChanged changed)
{
    lv_obj_t *r = row(body, label);
    lv_obj_t *box = lv_obj_create(r);
    lv_obj_remove_style_all(box);
    lv_obj_add_style(box, theme::recessed(), 0);
    lv_obj_add_style(box, theme::selected(), LV_STATE_FOCUSED);
    lv_obj_set_flex_grow(box, 1);
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(box, 8, 0);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *v = lv_label_create(box);
    lv_obj_set_style_text_font(v, theme::font(Font::BodyBold), 0);

    auto *ctx = static_cast<ChoiceCtx *>(lv_malloc(sizeof(ChoiceCtx)));
    *ctx = {options, count, selected < 0 || selected >= count ? 0 : selected, changed, v};
    choiceShow(ctx);
    lv_obj_add_event_cb(
        box,
        [](lv_event_t *e) {
            auto *c = static_cast<ChoiceCtx *>(lv_event_get_user_data(e));
            const uint32_t k = lv_event_get_key(e);
            if (k == LV_KEY_RIGHT) choiceStep(c, 1);
            else if (k == LV_KEY_LEFT) choiceStep(c, -1);
        },
        LV_EVENT_KEY, ctx);
    lv_obj_add_event_cb(
        box, [](lv_event_t *e) { choiceStep(static_cast<ChoiceCtx *>(lv_event_get_user_data(e)), 1); },
        LV_EVENT_CLICKED, ctx);
    lv_obj_add_event_cb(box, [](lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, ctx);
    lv_group_add_obj(s_group, box);
    return v;
}

void setEscapable(bool escapable) { s_escapable = escapable; }

void setOpaque()
{
    if (s_scrim != nullptr) lv_obj_add_style(s_scrim, theme::field(), 0);
}

void hideButtons()
{
    if (s_buttons == nullptr) return;
    if (!s_escapable) {  // the lock: no way out but the PIN
        lv_obj_add_flag(s_buttons, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    // Touch complete (PROJECT.md §1.4): what Esc can close, a tap can close.
    lv_obj_add_flag(s_ok, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(lv_obj_get_child(s_cancel, 0), "[Esc] Close");
}

struct PinCtx {
    char *buf;
    size_t size;
};

lv_obj_t *addPin(lv_obj_t *body, char *buf, size_t size)
{
    buf[0] = '\0';
    lv_obj_t *ta = lv_textarea_create(body);
    lv_obj_remove_style_all(ta);
    lv_obj_add_style(ta, theme::recessed(), 0);
    lv_obj_add_style(ta, theme::focusRing(), LV_STATE_FOCUSED);
    lv_obj_set_width(ta, LV_PCT(100));
    lv_obj_set_style_pad_all(ta, 10, 0);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_password_mode(ta, true);
    lv_textarea_set_password_show_time(ta, 0);
    lv_textarea_set_accepted_chars(ta, "0123456789");
    lv_textarea_set_max_length(ta, (uint32_t)(size - 1));
    lv_obj_set_style_text_font(ta, theme::font(Font::Heading), 0);
    lv_obj_set_style_text_align(ta, LV_TEXT_ALIGN_CENTER, 0);
    auto *ctx = static_cast<PinCtx *>(lv_malloc(sizeof(PinCtx)));
    *ctx = {buf, size};
    lv_obj_add_event_cb(
        ta,
        [](lv_event_t *e) {
            auto *c = static_cast<PinCtx *>(lv_event_get_user_data(e));
            lv_strlcpy(c->buf, lv_textarea_get_text(lv_event_get_target_obj(e)), c->size);
        },
        LV_EVENT_VALUE_CHANGED, ctx);
    lv_obj_add_event_cb(ta, [](lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, ctx);

    // Touch-complete (PROJECT.md §1): a number pad; its ✓ is OK.
    static const char *const kPadMap[] = {"1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n",
                                          LV_SYMBOL_BACKSPACE, "0", LV_SYMBOL_OK, ""};
    constexpr lv_buttonmatrix_ctrl_t w1 = LV_BUTTONMATRIX_CTRL_WIDTH_1;
    static const lv_buttonmatrix_ctrl_t kPadCtrl[] = {w1, w1, w1, w1, w1, w1, w1, w1, w1, w1, w1, w1};
    lv_obj_t *kb = lv_keyboard_create(body);
    lv_keyboard_set_map(kb, LV_KEYBOARD_MODE_USER_1, kPadMap, kPadCtrl);
    lv_keyboard_set_mode(kb, LV_KEYBOARD_MODE_USER_1);
    lv_keyboard_set_textarea(kb, ta);
    lv_obj_set_size(kb, LV_PCT(100), 260);
    lv_obj_add_style(kb, theme::recessed(), 0);
    lv_obj_add_style(kb, theme::raised(), LV_PART_ITEMS);
    lv_obj_set_style_text_font(kb, theme::font(Font::Title), LV_PART_ITEMS);
    lv_obj_add_event_cb(kb, [](lv_event_t *) { close(true); }, LV_EVENT_READY, nullptr);
    lv_obj_remove_flag(kb, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_group_add_obj(s_group, ta);
    lv_group_focus_obj(ta);
    return ta;
}

lv_obj_t *addInfo(lv_obj_t *body, const char *label, const char *value)
{
    lv_obj_t *r = row(body, label);
    lv_obj_t *v = lv_label_create(r);
    lv_label_set_text(v, value);
    lv_obj_set_style_text_font(v, theme::font(Font::BodyBold), 0);
    return v;
}

// ---- Action ------------------------------------------------------------------

struct ActionCtx {
    Action action;
    void *userData;
};

static void runAction(void *p)
{
    auto *c = static_cast<ActionCtx *>(p);
    const ActionCtx copy = *c;
    lv_free(c);
    copy.action(copy.userData);
}

static void queueAction(lv_event_t *e)
{
    // Deferred: the action may close this dialog (deleting the button whose
    // event is running) and open another.
    auto *c = static_cast<ActionCtx *>(lv_event_get_user_data(e));
    auto *copy = static_cast<ActionCtx *>(lv_malloc(sizeof(ActionCtx)));
    *copy = *c;
    lv_async_call(runAction, copy);
}

lv_obj_t *addAction(lv_obj_t *body, const char *label, const char *text, Action action, void *userData)
{
    lv_obj_t *r = row(body, label);
    lv_obj_t *b = lv_obj_create(r);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, theme::raised(), 0);
    lv_obj_add_style(b, theme::selected(), LV_STATE_FOCUSED);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(b, 18, 0);
    lv_obj_set_style_pad_ver(b, 10, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(b, kActivatable);  // Enter reaches it instead of OK
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, theme::font(Font::BodyBold), 0);
    auto *ctx = static_cast<ActionCtx *>(lv_malloc(sizeof(ActionCtx)));
    *ctx = {action, userData};
    // A tap clicks; the keyboard's Enter arrives as KEY *and*, on release, as
    // CLICKED — which ran an action twice when press and release came in one
    // input read (a quick tap, or injected keys). Clicks count from touch only.
    lv_obj_add_event_cb(
        b,
        [](lv_event_t *e) {
            lv_indev_t *in = lv_indev_active();
            if (in != nullptr && lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) queueAction(e);
        },
        LV_EVENT_CLICKED, ctx);
    lv_obj_add_event_cb(
        b,
        [](lv_event_t *e) {
            const uint32_t k = lv_event_get_key(e);
            if (k == LV_KEY_ENTER) queueAction(e);
            else if (k == LV_KEY_DOWN) lv_group_focus_next(s_group);  // a column of actions is a list
            else if (k == LV_KEY_UP) lv_group_focus_prev(s_group);
        },
        LV_EVENT_KEY, ctx);
    lv_obj_add_event_cb(b, [](lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, ctx);
    lv_group_add_obj(s_group, b);
    return b;
}

// ---- Text ----------------------------------------------------------------------

struct TextCtx {
    char *buf;
    size_t size;
    Changed changed;
};

lv_obj_t *addText(lv_obj_t *body, const char *label, char *buf, size_t size, bool password, Changed changed)
{
    lv_obj_t *r = row(body, label);
    lv_obj_t *ta = lv_textarea_create(r);
    lv_obj_remove_style_all(ta);
    lv_obj_add_style(ta, theme::recessed(), 0);
    lv_obj_add_style(ta, theme::focusRing(), LV_STATE_FOCUSED);
    lv_obj_set_flex_grow(ta, 1);
    lv_obj_set_style_pad_all(ta, 10, 0);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_password_mode(ta, password);
    lv_textarea_set_password_show_time(ta, 0);
    lv_textarea_set_max_length(ta, (uint32_t)(size - 1));
    lv_textarea_set_text(ta, buf);
    lv_obj_set_style_text_font(ta, theme::font(Font::BodyBold), 0);
    auto *ctx = static_cast<TextCtx *>(lv_malloc(sizeof(TextCtx)));
    *ctx = {buf, size, changed};
    lv_obj_add_event_cb(
        ta,
        [](lv_event_t *e) {
            auto *c = static_cast<TextCtx *>(lv_event_get_user_data(e));
            lv_strlcpy(c->buf, lv_textarea_get_text(lv_event_get_target_obj(e)), c->size);
            if (c->changed != nullptr) c->changed();
        },
        LV_EVENT_VALUE_CHANGED, ctx);
    lv_obj_add_event_cb(ta, [](lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, ctx);
    lv_group_add_obj(s_group, ta);
    lv_group_focus_obj(ta);

    if (!hb::input::tab5KeyboardConnected()) {
        if (s_osk == nullptr) {
            // On the scrim, along the bottom; the dialog moves up above it.
            s_osk = lv_keyboard_create(s_scrim);
            lv_obj_set_size(s_osk, LV_PCT(100), kOskH);
            lv_obj_align(s_osk, LV_ALIGN_BOTTOM_MID, 0, 0);
            lv_obj_add_style(s_osk, theme::recessed(), 0);
            lv_obj_add_style(s_osk, theme::raised(), LV_PART_ITEMS);
            lv_obj_set_style_text_font(s_osk, theme::font(Font::BodyBold), LV_PART_ITEMS);
            lv_obj_add_event_cb(s_osk, [](lv_event_t *) { close(true); }, LV_EVENT_READY, nullptr);
            lv_obj_add_event_cb(s_osk, [](lv_event_t *) { close(false); }, LV_EVENT_CANCEL, nullptr);
            lv_obj_remove_flag(s_osk, LV_OBJ_FLAG_CLICK_FOCUSABLE);
            fit();
        }
        lv_keyboard_set_textarea(s_osk, ta);
        // A tap on another field moves the keyboard to it.
        lv_obj_add_event_cb(
            ta,
            [](lv_event_t *e) {
                if (s_osk) lv_keyboard_set_textarea(s_osk, lv_event_get_target_obj(e));
            },
            LV_EVENT_FOCUSED, nullptr);
    }
    return ta;
}

// ---- Spinners: date, time, number ---------------------------------------------------

namespace {

enum class Part : uint8_t { Day, Month, Year, Hour, Minute, Number };

struct Field {
    void *target;
    Changed changed;
    lv_obj_t *weekday;  // dates only
    lv_obj_t *parts[3];
    int count;
};

struct Seg {
    Part part;
    Field *field;
    int32_t min, max, step;
    const char *unit;
    lv_obj_t *label;
    uint32_t typedAt;
    int32_t typed;
};

}  // namespace

static int32_t segGet(const Seg *s)
{
    switch (s->part) {
        case Part::Day: return static_cast<hb::time::LocalDate *>(s->field->target)->day;
        case Part::Month: return static_cast<hb::time::LocalDate *>(s->field->target)->month;
        case Part::Year: return static_cast<hb::time::LocalDate *>(s->field->target)->year;
        case Part::Hour: return *static_cast<hb::time::WallMinutes *>(s->field->target) / 60;
        case Part::Minute: return *static_cast<hb::time::WallMinutes *>(s->field->target) % 60;
        default: return *static_cast<int32_t *>(s->field->target);
    }
}

static int32_t segMax(const Seg *s)
{
    if (s->part != Part::Day) return s->max;
    const auto *d = static_cast<hb::time::LocalDate *>(s->field->target);
    return hb::time::daysInMonth(d->year, d->month);
}

static void segShow(Seg *s)
{
    static const char *const kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const int32_t v = segGet(s);
    char buf[32];
    switch (s->part) {
        case Part::Month: snprintf(buf, sizeof buf, "%s", kMonths[(v + 11) % 12]); break;
        case Part::Hour:
            if (hb::time::clock24h()) snprintf(buf, sizeof buf, "%02ld", (long)v);
            else snprintf(buf, sizeof buf, "%ld %s", (long)(v % 12 == 0 ? 12 : v % 12), v < 12 ? "am" : "pm");
            break;
        case Part::Minute: snprintf(buf, sizeof buf, "%02ld", (long)v); break;
        case Part::Number: snprintf(buf, sizeof buf, "%ld%s%s", (long)v, s->unit ? " " : "", s->unit ? s->unit : ""); break;
        default: snprintf(buf, sizeof buf, "%ld", (long)v); break;
    }
    lv_label_set_text(s->label, buf);
}

static void fieldShow(Field *f)
{
    for (int i = 0; i < f->count; ++i) segShow(static_cast<Seg *>(lv_obj_get_user_data(f->parts[i])));
    if (f->weekday != nullptr) {
        static const char *const kDays[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
        const auto *d = static_cast<hb::time::LocalDate *>(f->target);
        lv_label_set_text(f->weekday, d->valid() ? kDays[hb::time::weekday(*d)] : "");
    }
}

static void segSet(Seg *s, int32_t v)
{
    const int32_t hi = segMax(s);
    if (v > hi) v = s->min + (v - s->min) % (hi - s->min + 1);  // wrap
    if (v < s->min) v = hi - (s->min - v - 1) % (hi - s->min + 1);
    switch (s->part) {
        case Part::Day:
        case Part::Month:
        case Part::Year: {
            auto *d = static_cast<hb::time::LocalDate *>(s->field->target);
            if (s->part == Part::Day) d->day = (int8_t)v;
            else if (s->part == Part::Month) d->month = (int8_t)v;
            else d->year = (int16_t)v;
            const int last = hb::time::daysInMonth(d->year, d->month);
            if (d->day > last) d->day = (int8_t)last;  // 31 Jan → Feb: the 28th
            break;
        }
        case Part::Hour: {
            auto *m = static_cast<hb::time::WallMinutes *>(s->field->target);
            *m = (hb::time::WallMinutes)(v * 60 + *m % 60);
            break;
        }
        case Part::Minute: {
            auto *m = static_cast<hb::time::WallMinutes *>(s->field->target);
            *m = (hb::time::WallMinutes)(*m / 60 * 60 + v);
            break;
        }
        default: *static_cast<int32_t *>(s->field->target) = v; break;
    }
    fieldShow(s->field);
    if (s->field->changed != nullptr) s->field->changed();
}

static void segStep(Seg *s, int dir)
{
    const int32_t v = segGet(s);
    // Minutes snap to the step grid first (09:07 + 5 → 09:10).
    const int32_t snapped = dir > 0 ? (v / s->step + 1) * s->step : ((v + s->step - 1) / s->step - 1) * s->step;
    segSet(s, s->step > 1 ? snapped : v + dir);
}

static void segKey(lv_event_t *e)
{
    auto *s = static_cast<Seg *>(lv_event_get_user_data(e));
    const uint32_t k = lv_event_get_key(e);
    if (k == LV_KEY_RIGHT) segStep(s, 1);
    else if (k == LV_KEY_LEFT) segStep(s, -1);
    else if (k >= '0' && k <= '9') {
        const uint32_t now = lv_tick_get();
        s->typed = (lv_tick_elaps(s->typedAt) < 1500 ? s->typed * 10 : 0) + (int32_t)(k - '0');
        s->typedAt = now;
        if (s->typed > 9999 && s->typed > segMax(s)) s->typed = (int32_t)(k - '0');
        if (s->typed >= s->min && s->typed <= segMax(s)) segSet(s, s->typed);
    }
}

static void segClick(lv_event_t *e)
{
    auto *s = static_cast<Seg *>(lv_event_get_user_data(e));
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    segStep(s, p.x < (a.x1 + a.x2) / 2 ? -1 : 1);
}

static lv_obj_t *addSeg(lv_obj_t *r, Field *f, Part part, int32_t min, int32_t max, int32_t step, const char *unit,
                        int width)
{
    lv_obj_t *box = lv_obj_create(r);
    lv_obj_remove_style_all(box);
    lv_obj_add_style(box, theme::recessed(), 0);
    lv_obj_add_style(box, theme::selected(), LV_STATE_FOCUSED);
    lv_obj_set_size(box, width, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(box, 8, 0);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = lv_label_create(box);
    lv_obj_set_style_text_font(l, theme::font(Font::BodyBold), 0);
    lv_obj_center(l);
    auto *s = static_cast<Seg *>(lv_malloc(sizeof(Seg)));
    *s = {part, f, min, max, step, unit, l, 0, 0};
    lv_obj_set_user_data(box, s);
    lv_obj_add_event_cb(box, segKey, LV_EVENT_KEY, s);
    lv_obj_add_event_cb(box, segClick, LV_EVENT_CLICKED, s);
    lv_obj_add_event_cb(box, [](lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, s);
    lv_group_add_obj(s_group, box);
    f->parts[f->count++] = box;
    return box;
}

static Field *newField(lv_obj_t *owner, void *target, Changed changed)
{
    auto *f = static_cast<Field *>(lv_malloc(sizeof(Field)));
    *f = {target, changed, nullptr, {}, 0};
    lv_obj_add_event_cb(owner, [](lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, f);
    return f;
}

static lv_obj_t *gap(lv_obj_t *r, const char *text)
{
    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, theme::font(Font::BodyBold), 0);
    return l;
}

lv_obj_t *addDate(lv_obj_t *body, const char *label, hb::time::LocalDate *date, Changed changed)
{
    if (!date->valid()) *date = hb::time::LocalDate{2026, 1, 1};
    lv_obj_t *r = row(body, label);
    lv_obj_set_style_pad_column(r, 8, 0);
    Field *f = newField(r, date, changed);
    auto day = [&] { addSeg(r, f, Part::Day, 1, 31, 1, nullptr, 72); };
    auto month = [&] { addSeg(r, f, Part::Month, 1, 12, 1, nullptr, 90); };
    auto year = [&] { addSeg(r, f, Part::Year, 1970, 2100, 1, nullptr, 100); };
    switch (hb::time::dateOrder()) {
        case hb::time::DateOrder::MDY: month(); day(); year(); break;
        case hb::time::DateOrder::YMD: year(); month(); day(); break;
        default: day(); month(); year(); break;
    }
    f->weekday = gap(r, "");
    lv_obj_add_style(f->weekday, theme::muted(), 0);
    fieldShow(f);
    return f->parts[0];
}

lv_obj_t *addTime(lv_obj_t *body, const char *label, hb::time::WallMinutes *minutes, int step, Changed changed)
{
    if (*minutes < 0 || *minutes >= 24 * 60) *minutes = 9 * 60;
    lv_obj_t *r = row(body, label);
    lv_obj_set_style_pad_column(r, 8, 0);
    Field *f = newField(r, minutes, changed);
    addSeg(r, f, Part::Hour, 0, 23, 1, nullptr, hb::time::clock24h() ? 72 : 110);
    gap(r, ":");
    addSeg(r, f, Part::Minute, 0, 59, step < 1 ? 1 : step, nullptr, 72);
    fieldShow(f);
    return f->parts[0];
}

lv_obj_t *addNumber(lv_obj_t *body, const char *label, int32_t *value, int32_t min, int32_t max, const char *unit,
                    Changed changed)
{
    if (*value < min) *value = min;
    if (*value > max) *value = max;
    lv_obj_t *r = row(body, label);
    Field *f = newField(r, value, changed);
    addSeg(r, f, Part::Number, min, max, 1, unit, 180);
    fieldShow(f);
    return f->parts[0];
}

void addButton(const char *text, Action action, void *userData)
{
    if (s_buttons == nullptr) return;
    lv_obj_t *b = lv_obj_create(s_buttons);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, theme::raised(), 0);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(b, 18, 0);
    lv_obj_set_style_pad_ver(b, 10, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, theme::font(Font::BodyBold), 0);
    lv_obj_move_to_index(b, 0);  // leftmost: away from OK
    auto *ctx = static_cast<ActionCtx *>(lv_malloc(sizeof(ActionCtx)));
    *ctx = {action, userData};
    lv_obj_add_event_cb(b, queueAction, LV_EVENT_CLICKED, ctx);
    lv_obj_add_event_cb(b, [](lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, ctx);
}

// ---- Weekday toggles ------------------------------------------------------------------

namespace {
struct Days {
    uint8_t *mask;
    Changed changed;
    lv_obj_t *cells[7];
    int cursor;  // column 0–6
};
}  // namespace

static int wdayOfColumn(int column)
{
    // Columns follow International's week start: Monday, Sunday or Saturday first.
    static const int kFirst[3] = {1, 0, 6};
    return (kFirst[(int)hb::time::weekStart()] + column) % 7;
}

static void daysShow(Days *d, bool focused)
{
    for (int c = 0; c < 7; ++c) {
        lv_obj_t *cell = d->cells[c];
        const bool on = (*d->mask >> wdayOfColumn(c)) & 1u;
        if (on) lv_obj_add_state(cell, LV_STATE_CHECKED);
        else lv_obj_remove_state(cell, LV_STATE_CHECKED);
        lv_obj_set_style_outline_width(cell, focused && c == d->cursor ? 3 : 0, 0);
    }
}

static void daysToggle(Days *d, int column)
{
    *d->mask ^= (uint8_t)(1u << wdayOfColumn(column));
    if (d->changed != nullptr) d->changed();
}

lv_obj_t *addWeekdays(lv_obj_t *body, const char *label, uint8_t *mask, Changed changed)
{
    static const char *const kNames[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
    lv_obj_t *r = row(body, label);
    lv_obj_t *box = lv_obj_create(r);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(box, 6, 0);
    lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_style(box, theme::focusRing(), LV_STATE_FOCUSED);
    auto *d = static_cast<Days *>(lv_malloc(sizeof(Days)));
    *d = {mask, changed, {}, 0};
    for (int c = 0; c < 7; ++c) {
        lv_obj_t *cell = lv_obj_create(box);
        lv_obj_remove_style_all(cell);
        lv_obj_add_style(cell, theme::recessed(), 0);
        lv_obj_add_style(cell, theme::selected(), LV_STATE_CHECKED);
        lv_obj_set_style_outline_color(cell, theme::color(Role::Ink), 0);
        lv_obj_set_size(cell, 56, 48);
        lv_obj_add_flag(cell, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_t *l = lv_label_create(cell);
        lv_label_set_text(l, kNames[wdayOfColumn(c)]);
        lv_obj_set_style_text_font(l, theme::font(Font::BodyBold), 0);
        lv_obj_center(l);
        d->cells[c] = cell;
    }
    lv_obj_add_event_cb(
        box,
        [](lv_event_t *e) {
            auto *d = static_cast<Days *>(lv_event_get_user_data(e));
            const uint32_t k = lv_event_get_key(e);
            if (k == LV_KEY_RIGHT) d->cursor = (d->cursor + 1) % 7;
            else if (k == LV_KEY_LEFT) d->cursor = (d->cursor + 6) % 7;
            else if (k == ' ') daysToggle(d, d->cursor);
            else return;
            daysShow(d, true);
        },
        LV_EVENT_KEY, d);
    lv_obj_add_event_cb(
        box,
        [](lv_event_t *e) {
            auto *d = static_cast<Days *>(lv_event_get_user_data(e));
            lv_obj_t *hit = lv_event_get_target_obj(e);
            for (int c = 0; c < 7; ++c) {
                if (hit != d->cells[c]) continue;
                d->cursor = c;
                daysToggle(d, c);
            }
            daysShow(d, lv_obj_has_state(lv_event_get_current_target_obj(e), LV_STATE_FOCUSED));
        },
        LV_EVENT_CLICKED, d);
    lv_obj_add_event_cb(
        box, [](lv_event_t *e) { daysShow(static_cast<Days *>(lv_event_get_user_data(e)), true); }, LV_EVENT_FOCUSED,
        d);
    lv_obj_add_event_cb(
        box, [](lv_event_t *e) { daysShow(static_cast<Days *>(lv_event_get_user_data(e)), false); },
        LV_EVENT_DEFOCUSED, d);
    lv_obj_add_event_cb(box, [](lv_event_t *e) { lv_free(lv_event_get_user_data(e)); }, LV_EVENT_DELETE, d);
    lv_group_add_obj(s_group, box);
    daysShow(d, false);
    return box;
}

}  // namespace hb::dialog
