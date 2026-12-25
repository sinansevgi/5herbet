#include "hb_chat_ui.h"

#include <ctime>

#include "hb_clipboard.h"
#include "hb_clock.h"
#include "hb_format.h"
#include "hb_keymap.h"
#include "hb_shell.h"
#include "hb_theme.h"

namespace hb::chat::ui {

using namespace hb::keymap;
using hb::theme::Font;

std::string showable(std::string_view t)
{
    std::string out;
    for (size_t i = 0; i < t.size();) {
        const unsigned char c = (unsigned char)t[i];
        const size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        uint32_t cp = c;
        if (n == 3 && i + 2 < t.size()) cp = (uint32_t)(c & 15) << 12 | (uint32_t)(t[i + 1] & 63) << 6 | (uint32_t)(t[i + 2] & 63);
        const bool picture = n == 4 || (n == 3 && ((cp >= 0x2300 && cp < 0x3000) || (cp >= 0xE000 && cp < 0x10000) || cp == 0x200D));
        if (!picture) out.append(t.substr(i, n));
        i += n;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    const size_t from = out.find_first_not_of(' ');
    if (from == std::string::npos) return t.empty() ? "" : "(picture)";
    return out.substr(from);
}

void clockText(int64_t utc, char *out, size_t n, char *day, size_t dayLen)
{
    const time_t t = (time_t)utc;
    struct tm l = {};
    localtime_r(&t, &l);
    hb::time::formatTime(out, n, l.tm_hour, l.tm_min, hb::time::clock24h());
    if (day) hb::time::formatDate(day, dayLen, l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, hb::time::dateOrder());
}

void Entry::keyboard(bool on)
{
    if (on == !lv_obj_has_flag(osk, LV_OBJ_FLAG_HIDDEN)) return;
    on ? lv_obj_remove_flag(osk, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(osk, LV_OBJ_FLAG_HIDDEN);
    if (moved) moved();
}

void Entry::create(lv_obj_t *parent)
{
    line = lv_textarea_create(parent);
    lv_obj_remove_style_all(line);
    lv_obj_add_style(line, hb::theme::raised(), 0);
    lv_obj_set_width(line, LV_PCT(100));
    lv_obj_set_style_pad_all(line, 8, 0);
    lv_obj_set_style_margin_bottom(line, 8, 0);
    lv_textarea_set_one_line(line, true);
    lv_obj_add_style(line, hb::theme::muted(), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_text_font(line, hb::theme::font(Font::Body), 0);
    lv_obj_set_style_border_width(line, 2, LV_PART_CURSOR);
    lv_obj_set_style_border_side(line, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
    lv_obj_add_state(line, LV_STATE_FOCUSED);
    const auto self = [](lv_event_t *e) { return static_cast<Entry *>(lv_event_get_user_data(e)); };
    static constexpr auto kSelf = self;
    lv_obj_add_event_cb(line, [](lv_event_t *e) { kSelf(e)->keyboard(!hb::input::tab5KeyboardConnected()); }, LV_EVENT_CLICKED, this);
    osk = lv_keyboard_create(parent);
    lv_group_remove_obj(osk);
    lv_obj_remove_flag(osk, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_set_size(osk, LV_PCT(100), 250);
    lv_obj_add_style(osk, hb::theme::recessed(), 0);
    lv_obj_add_style(osk, hb::theme::raised(), LV_PART_ITEMS);
    lv_obj_set_style_text_font(osk, hb::theme::font(Font::BodyBold), LV_PART_ITEMS);
    lv_keyboard_set_textarea(osk, line);
    lv_obj_add_event_cb(osk, [](lv_event_t *e) { kSelf(e)->typed(); }, LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(osk, [](lv_event_t *e) { kSelf(e)->enter(); }, LV_EVENT_READY, this);
    lv_obj_add_event_cb(osk, [](lv_event_t *e) { kSelf(e)->keyboard(false); }, LV_EVENT_CANCEL, this);
    lv_obj_add_flag(osk, LV_OBJ_FLAG_HIDDEN);
}

void Entry::paste()
{
    const std::string t(hb::clipboard::get());
    if (t.empty()) {
        hb::shell::toast("Nothing copied yet");
        return;
    }
    lv_textarea_add_text(line, t.c_str());
    typed();
}

bool Entry::key(const hb::input::KeyEvent &ev)
{
    const uint32_t c = ev.key.code;
    if ((ev.key.mods & (kCtrl | kAlt)) != 0) return false;
    switch (c) {
        case kKeyLeft: lv_textarea_cursor_left(line); return true;
        case kKeyRight: lv_textarea_cursor_right(line); return true;
        case kKeyBackspace: lv_textarea_delete_char(line); typed(); return true;
        case kKeyDel: lv_textarea_delete_char_forward(line); typed(); return true;
        default: break;
    }
    if (c < ' ' || c == 127 || c >= 0x800) return false;
    char t[3] = {(char)c, 0, 0};
    if (c >= 0x80) {
        t[0] = (char)(0xC0 | c >> 6);
        t[1] = (char)(0x80 | (c & 63));
    }
    lv_textarea_add_text(line, t);
    typed();
    return true;
}

}  // namespace hb::chat::ui
