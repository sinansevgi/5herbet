#pragma once

// hb_theme — colours and type for every widget (PROJECT.md §5.2, §5.4).
// Widgets take colours from roles only; a screen calling lv_color_hex() is a
// bug. A theme change restyles the shared styles in place and asks LVGL to
// refresh — one full redraw, user-initiated.

#include "hb_palette.h"
#include "lvgl.h"

namespace hb::theme {

using palette::Role;
using palette::Theme;

// Type scale (PROJECT.md §5.4). Atkinson Hyperlegible Next, 4 bpp.
// Order matters: it indexes the font table in theme.cpp.
enum class Font : uint8_t {
    Fine,     // 18 regular — fine print, status line
    Body,     // 22 regular
    BodyBold, // 22 bold — labels on the app bar and toolbar
    Large,    // 28 regular — zoomed body
    Title,    // 28 bold — list titles
    Heading,  // 36 bold
    Hero,     // 48 bold
};

void init(Theme t);  // call once with the LVGL lock held
void set(Theme t);   // restyle everything (lock held)
Theme current();

// The panel correction (hb_palette.h correct()), applied to every colour.
// Call before init() or at any time after (restyles everything).
void setCorrection(const palette::Correction &c);
const palette::Correction &correction();
// Bumped by every restyle (theme or correction); widgets that cache a colour
// compare it.
uint32_t generation();

lv_color_t color(Role r);
const lv_font_t *font(Font f);
// 28 px icons: app bar, toolbar, list rows, grid cells (hb_icons.h + LV_SYMBOL_*).
const lv_font_t *icons();

// Faces inside running text (Word, Books): 18, 22, 28 or 36 px, mono 18, 22 or 28.
// A letter they lack comes from the regular text font of that size.
const lv_font_t *bold(int px);
const lv_font_t *italic(int px);
const lv_font_t *mono(int px);

// Body text at zoom level 0–3 (PROJECT.md §5.1: four zoom levels).
const lv_font_t *bodyAtZoom(int zoom);
constexpr int kZoomLevels = 4;

// Shared styles, rebuilt on set(). Add them with lv_obj_add_style().
lv_style_t *field();      // Bg fill, Ink text, no border
lv_style_t *raised();     // BgRaised fill, Rule 2 px frame
lv_style_t *recessed();   // BgRecessed fill
lv_style_t *selected();   // SelectionBg fill, SelectionInk text (use with LV_STATE_FOCUSED/CHECKED)
lv_style_t *accent();     // Accent fill, AccentInk text
lv_style_t *muted();      // InkMuted text
lv_style_t *selectedInk(); // SelectionInk text only (muted text inside a selected row)
lv_style_t *rule();       // a 2 px Rule line / border
lv_style_t *inkFill();    // Ink fill (slider indicator and knob)
lv_style_t *focusRing();  // SelectionBg outline for focused controls
// Gives a container that scrolls its scrollbar (styles are removed from our
// objects, so LVGL's own is gone): a thin InkMuted bar shown whenever there
// is more than fits, so content below or above is never hidden unseen.
void scrollable(lv_obj_t *o);

}  // namespace hb::theme
