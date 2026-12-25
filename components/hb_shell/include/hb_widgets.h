#pragma once

// hb_widgets — the shell's toolkit (PROJECT.md §5.5). Every widget draws with
// theme roles only, is keyboard-focusable, and invalidates only its own area.

#include "hb_theme.h"
#include "lvgl.h"

namespace hb::widgets {

using Activate = void (*)(void *userData);

// ---- Small helpers for app views ------------------------------------------
// A label in a theme font; `muted` draws it InkMuted (and SelectionInk inside
// a focused row).
lv_obj_t *label(lv_obj_t *parent, const char *text, hb::theme::Font font, bool muted = false);
// A plain container: no style, not scrollable.
lv_obj_t *plainBox(lv_obj_t *parent);
// A to-do / habit box, empty or filled with ink.
lv_obj_t *checkbox(lv_obj_t *parent, bool checked, int size = 20);

// ---- ListView: Psion-style rows (icon, bold title, muted detail, meta) ----
// Up/Down (and Left/Right across columns) move the selection; Enter or a tap
// activates. Rows join `group` for keyboard focus.
lv_obj_t *listCreate(lv_obj_t *parent, lv_group_t *group, int columns = 1);
lv_obj_t *listAddRow(lv_obj_t *list, const char *symbol, const char *title, const char *detail,
                     const char *meta, Activate activate, void *userData);
void listSetZoom(lv_obj_t *list, int level);  // 0..3 resizes the text

// ---- IconGrid: the Control-panel grid ------------------------------------
// Arrows move in 2-D; Enter or a tap activates.
lv_obj_t *gridCreate(lv_obj_t *parent, lv_group_t *group, int columns, int cellW, int cellH);
lv_obj_t *gridAdd(lv_obj_t *grid, const char *symbol, const char *label, Activate activate, void *userData);

// ---- AnalogClock ----------------------------------------------------------
// A dial with hour/minute/second hands on local time; redraws its own
// rectangle once a second (PROJECT.md §5.6).
lv_obj_t *clockCreate(lv_obj_t *parent, int size);
// Shows another zone's time (the world clock); null = the home zone again.
void clockSetZone(lv_obj_t *clock, const char *posix);

// ---- DigitalClock ---------------------------------------------------------
// Time (International's 24 h / 12 h) over weekday and date; redraws its labels
// once a minute. Both faces draw faint while the clock is not trusted.
lv_obj_t *digitalClockCreate(lv_obj_t *parent, int width, int height);

// ---- BinderSpread ---------------------------------------------------------
// Two pages with binder rings in the gutter (Agenda, inspiration
// psion-7-agenda-week). Fills `parent`; *left and *right receive the pages,
// plain containers to lay out in.
constexpr int kBinderGutter = 32;
lv_obj_t *binderCreate(lv_obj_t *parent, lv_obj_t **left, lv_obj_t **right);

}  // namespace hb::widgets
