#pragma once

// hb_focus — keyboard focus for views whose arrows mean more than "next"
// (Agenda's week, a list beside its items, the dashboard's tiles). An app
// keeps one List, rebuilt with its view: each focus stop is an object with a
// kind and an index the app understands. The focused stop is drawn with the
// theme's selection (LV_STATE_CHECKED + selected()); muted text inside it
// follows (LV_STATE_USER_2 on its descendants, as hb_widgets' rows do).
// A tap focuses the stop and activates it. LVGL task only.

#include <cstddef>
#include <cstdint>

#include "hb_json.h"
#include "lvgl.h"

namespace hb::focus {

struct Item {
    lv_obj_t *obj;
    uint8_t kind;   // the app's own kinds
    int16_t index;  // e.g. into the app's rows
    int32_t data;   // e.g. a date as days since 1970
};

class List {
public:
    using Activate = void (*)(const Item &it);
    using Moved = void (*)(const Item &it);

    explicit List(Activate onActivate, Moved onMoved = nullptr) : activate_(onActivate), moved_(onMoved) {}

    void clear();  // the objects are the view's; only forgets them
    int add(lv_obj_t *obj, uint8_t kind, int index = 0, int32_t data = 0);
    void focus(int i);  // clamped; scrolls it into view
    void blur();        // no stop is focused (an entry line has the keys)
    int current() const { return cur_; }
    const Item *focused() const;
    size_t size() const { return items_.size(); }
    const Item &operator[](size_t i) const { return items_[i]; }
    // The next stop from the current one in `dir` (+1/-1) whose kind is in
    // `kinds` (a bit per kind; ~0u = any). False if none.
    bool step(int dir, uint32_t kinds = ~0u);
    // The first stop matching kind (and index / data when not -1 / INT32_MIN).
    int find(uint8_t kind, int index = -1, int32_t data = INT32_MIN) const;
    void activateCurrent();

private:
    static void clicked(lv_event_t *e);
    Activate activate_;
    Moved moved_;
    hb::json::Vec<Item> items_;
    int cur_ = -1;
};

constexpr uint32_t bit(uint8_t kind) { return 1u << kind; }

}  // namespace hb::focus
