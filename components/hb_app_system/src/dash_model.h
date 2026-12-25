#pragma once

// The dashboard's widget layout (docs/apps/dashboard.md "Widgets"). Pure: no
// ESP-IDF, no LVGL; host-tested.
//
// The page is a kCols × kRows grid of cells. Each widget asks for w × h
// cells; the enabled ones are packed in the user's order and then grow into
// cells nobody took, so the page has no holes and nothing scrolls.
//
// The user's choice (order and on/off) is saved as the widget ids, comma
// separated, in order, with "-" before the ones switched off:
// "day,month,due,habits,alarm,timers,world,notes,-clock".

#include <cstddef>

namespace hb::app::system::dash {

constexpr int kCols = 4, kRows = 3;
constexpr int kMaxWidgets = 16;

struct Want {
    int w = 1, h = 1;  // cells; 0 = not drawn now (its source is not there)
};

struct Place {
    int col = 0, row = 0, w = 0, h = 0;  // w == 0: not placed
    bool placed() const { return w > 0; }
};

// Packs `n` widgets in order: each goes to the first cell (row by row) where
// it fits; one that fits nowhere is not placed. Then every placed widget grows
// right over free cells, and after that down, in the same order. Returns the number
// placed.
int pack(const Want *in, int n, Place *out);

// The registered widgets and the user's order and on/off.
struct Layout {
    const char *ids[kMaxWidgets] = {};  // registration order
    bool defaultOn[kMaxWidgets] = {};
    int count = 0;
    int order[kMaxWidgets] = {};  // indexes into ids[], the user's order (all widgets)
    bool on[kMaxWidgets] = {};    // by index into ids[]

    int add(const char *id, bool defaultOn);  // registration; returns its index
    int indexOf(const char *id) const;        // -1 if unknown
    int position(int widget) const;           // in order[], -1 if unknown

    // Registration order and defaults.
    void reset();
    // From the saved form. Unknown ids and duplicates are dropped; widgets
    // the text does not name (new in this firmware) follow in registration
    // order with their default.
    void load(const char *saved);
    bool save(char *buf, size_t size) const;  // false if it does not fit

    void toggle(int widget);
    bool move(int widget, int delta);  // along the order; false at an end
};

}  // namespace hb::app::system::dash
