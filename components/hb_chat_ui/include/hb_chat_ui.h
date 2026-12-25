#pragma once

// Shared by Mesh and IRC (docs/apps/mesh.md, irc.md). LVGL task only.

#include <cstdint>
#include <string>
#include <string_view>

#include "hb_input.h"
#include "lvgl.h"

namespace hb::chat::ui {

// Text without the pictures no font here has; "(picture)" when nothing is left.
std::string showable(std::string_view t);
// The local time, and the date when `day` is given, as International has them.
void clockText(int64_t utc, char *out, size_t n, char *day = nullptr, size_t dayLen = 0);

// A line to type in, with the on-screen keyboard under it when no keyboard is
// attached. Both are added to `parent`, a column.
struct Entry {
    lv_obj_t *line = nullptr, *osk = nullptr;
    void (*typed)() = nullptr;  // its text changed
    void (*enter)() = nullptr;
    void (*moved)() = nullptr;  // the on-screen keyboard came or went

    void create(lv_obj_t *parent);
    const char *text() const { return lv_textarea_get_text(line); }
    bool empty() const { return text()[0] == 0; }
    void clear() { lv_textarea_set_text(line, ""); }
    void hint(const char *t) { lv_textarea_set_placeholder_text(line, t); }
    void paste();
    // Letters, Left, Right, Backspace, Del.
    bool key(const hb::input::KeyEvent &ev);
    void keyboard(bool on);
};

}  // namespace hb::chat::ui
