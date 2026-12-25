#pragma once

// A list that draws only the rows on screen (Books, IRC): a book has hundreds
// of chapters, a server thousands of channels,
// and a row made of LVGL objects costs ~6 ms (DECISIONS "The Feeds screen").
// One object; the owner hands it the arrows. LVGL task only.

#include "hb_theme.h"
#include "lvgl.h"

namespace hb::rows {

struct List {
    lv_obj_t *obj = nullptr;
    int count = 0;
    int selected = 0;
    int rowH = 64;
    int32_t scroll = 0;
    void (*draw)(lv_layer_t *layer, int row, const lv_area_t &area, bool selected) = nullptr;
    void (*activate)(int row) = nullptr;
    int32_t pressY = 0, pressScroll = 0;
    bool dragged = false;
    bool active = true;  // false: no row is marked (the keys are elsewhere)
};

// Fills in `l.obj`. `l` must outlive it.
void create(List &l, lv_obj_t *parent);
void set(List &l, int count, int selected);  // selected brought into view
bool key(List &l, uint32_t code);            // Up, Down, Home, End, PgUp, PgDn, Enter

// Drawing for the rows (and the page): text cut with "..." at `w`, 0 = whole.
void text(lv_layer_t *layer, const char *s, size_t n, const lv_font_t *f, hb::palette::Role role, int32_t x, int32_t y,
          int32_t w = 0);
int32_t textWidth(const char *s, size_t n, const lv_font_t *f);
void fill(lv_layer_t *layer, const lv_area_t &a, hb::palette::Role role);

}  // namespace hb::rows
