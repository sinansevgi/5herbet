#include "hb_theme.h"

LV_FONT_DECLARE(hb_icons_18);
LV_FONT_DECLARE(hb_icons_22);
LV_FONT_DECLARE(hb_icons_28);
LV_FONT_DECLARE(hb_text_18);
LV_FONT_DECLARE(hb_text_22);
LV_FONT_DECLARE(hb_text_28);
LV_FONT_DECLARE(hb_text_36);
LV_FONT_DECLARE(hb_text_48);
LV_FONT_DECLARE(hb_bold_18);
LV_FONT_DECLARE(hb_bold_22);
LV_FONT_DECLARE(hb_bold_28);
LV_FONT_DECLARE(hb_bold_36);
LV_FONT_DECLARE(hb_italic_18);
LV_FONT_DECLARE(hb_italic_22);
LV_FONT_DECLARE(hb_italic_28);
LV_FONT_DECLARE(hb_italic_36);
LV_FONT_DECLARE(hb_symbols_18);
LV_FONT_DECLARE(hb_symbols_22);
LV_FONT_DECLARE(hb_symbols_28);
LV_FONT_DECLARE(hb_symbols_36);
LV_FONT_DECLARE(hb_mono_18);
LV_FONT_DECLARE(hb_mono_22);
LV_FONT_DECLARE(hb_mono_28);

namespace hb::theme {

static Theme s_theme = Theme::Backlit;

// LVGL's built-in Montserrat (DECISIONS 2026-10-17): ASCII and LVGL's own
// symbols; the UI is English only. Each size falls back to the hb_icons font
// of its size for the app icons (hb_icons.h), so an icon inside text is that
// text's size. Copies, because the built-in fonts are const. Montserrat has
// one weight: the Bold roles differ only by size.
static lv_font_t s_fonts[7];
static lv_font_t s_icons;  // 28 px Montserrat with the 28 px icons behind it
// Montserrat → the same face beyond ASCII (quotes, dashes, Latin-1 / Ext-A;
// DECISIONS 2026-12-21) → Greek, arrows, mathematics → our icons. Copies: the generated fonts are const.
static lv_font_t s_text[5], s_symbols[5];
static lv_font_t s_bold[4], s_italic[4], s_mono[3];
static bool s_fontsReady = false;

static void prepareFonts()
{
    const lv_font_t *src[7] = {&lv_font_montserrat_18, &lv_font_montserrat_22, &lv_font_montserrat_22,
                               &lv_font_montserrat_28, &lv_font_montserrat_28, &lv_font_montserrat_36,
                               &lv_font_montserrat_48};
    const lv_font_t *text[5] = {&hb_text_18, &hb_text_22, &hb_text_28, &hb_text_36, &hb_text_48};
    const lv_font_t *icons[5] = {&hb_icons_18, &hb_icons_22, &hb_icons_28, &hb_icons_28, &hb_icons_28};
    const lv_font_t *symbols[5] = {&hb_symbols_18, &hb_symbols_22, &hb_symbols_28, &hb_symbols_36, &hb_symbols_36};
    for (int i = 0; i < 5; ++i) {
        s_text[i] = *text[i];
        s_text[i].fallback = &s_symbols[i];
        s_symbols[i] = *symbols[i];
        s_symbols[i].fallback = icons[i];
    }
    const int size[7] = {0, 1, 1, 2, 2, 3, 4};  // each role's px: 18 22 22 28 28 36 48
    for (int i = 0; i < 7; ++i) {
        s_fonts[i] = *src[i];
        s_fonts[i].fallback = &s_text[size[i]];
    }
    s_icons = lv_font_montserrat_28;
    s_icons.fallback = &s_text[2];
    const lv_font_t *bolds[4] = {&hb_bold_18, &hb_bold_22, &hb_bold_28, &hb_bold_36};
    const lv_font_t *italics[4] = {&hb_italic_18, &hb_italic_22, &hb_italic_28, &hb_italic_36};
    const lv_font_t *monos[3] = {&hb_mono_18, &hb_mono_22, &hb_mono_28};
    const int body[4] = {0, 1, 3, 5};  // the regular font of each size, in s_fonts
    for (int i = 0; i < 4; ++i) {
        s_bold[i] = *bolds[i];
        s_bold[i].fallback = &s_fonts[body[i]];
        s_italic[i] = *italics[i];
        s_italic[i].fallback = &s_fonts[body[i]];
    }
    for (int i = 0; i < 3; ++i) {
        s_mono[i] = *monos[i];
        s_mono[i].fallback = &s_fonts[body[i]];
    }
    s_fontsReady = true;
}
static bool s_inited = false;
static lv_style_t s_field, s_raised, s_recessed, s_selected, s_accent, s_muted, s_rule, s_selectedInk, s_inkFill, s_focusRing, s_scrollbar;

static palette::Correction s_correction{};  // panel correction (hb_palette.h); set from settings at start
static uint32_t s_generation = 0;

lv_color_t color(Role r) { return lv_color_hex(palette::correct(palette::get(s_theme)[r], s_correction)); }

uint32_t generation() { return s_generation; }

const lv_font_t *font(Font f)
{
    if (!s_fontsReady) prepareFonts();
    return &s_fonts[static_cast<int>(f)];
}

const lv_font_t *icons()
{
    if (!s_fontsReady) prepareFonts();
    return &s_icons;
}

const lv_font_t *bold(int px)
{
    if (!s_fontsReady) prepareFonts();
    return &s_bold[px >= 36 ? 3 : px >= 28 ? 2 : px >= 22 ? 1 : 0];
}

const lv_font_t *italic(int px)
{
    if (!s_fontsReady) prepareFonts();
    return &s_italic[px >= 36 ? 3 : px >= 28 ? 2 : px >= 22 ? 1 : 0];
}

const lv_font_t *mono(int px)
{
    if (!s_fontsReady) prepareFonts();
    return &s_mono[px >= 28 ? 2 : px >= 22 ? 1 : 0];
}

const lv_font_t *bodyAtZoom(int zoom)
{
    static const Font kZoom[kZoomLevels] = {Font::Fine, Font::Body, Font::Large, Font::Heading};
    if (zoom < 0) zoom = 0;
    if (zoom >= kZoomLevels) zoom = kZoomLevels - 1;
    return font(kZoom[zoom]);
}

static void build()
{
    lv_style_t *all[] = {&s_field, &s_raised, &s_recessed, &s_selected, &s_accent, &s_muted, &s_rule, &s_selectedInk, &s_inkFill, &s_focusRing, &s_scrollbar};
    for (lv_style_t *s : all) {
        if (s_inited) lv_style_reset(s);
        lv_style_init(s);
    }

    lv_style_set_bg_color(&s_field, color(Role::Bg));
    lv_style_set_bg_opa(&s_field, LV_OPA_COVER);
    lv_style_set_text_color(&s_field, color(Role::Ink));
    lv_style_set_text_font(&s_field, font(Font::Body));
    lv_style_set_border_width(&s_field, 0);
    lv_style_set_radius(&s_field, 0);
    lv_style_set_pad_all(&s_field, 0);

    lv_style_set_bg_color(&s_raised, color(Role::BgRaised));
    lv_style_set_bg_opa(&s_raised, LV_OPA_COVER);
    lv_style_set_text_color(&s_raised, color(Role::Ink));
    lv_style_set_border_color(&s_raised, color(Role::Rule));
    lv_style_set_border_width(&s_raised, 2);
    lv_style_set_radius(&s_raised, 0);

    lv_style_set_bg_color(&s_recessed, color(Role::BgRecessed));
    lv_style_set_bg_opa(&s_recessed, LV_OPA_COVER);
    lv_style_set_text_color(&s_recessed, color(Role::Ink));
    lv_style_set_radius(&s_recessed, 0);

    lv_style_set_bg_color(&s_selected, color(Role::SelectionBg));
    lv_style_set_bg_opa(&s_selected, LV_OPA_COVER);
    lv_style_set_text_color(&s_selected, color(Role::SelectionInk));

    lv_style_set_bg_color(&s_accent, color(Role::Accent));
    lv_style_set_bg_opa(&s_accent, LV_OPA_COVER);
    lv_style_set_text_color(&s_accent, color(Role::AccentInk));

    lv_style_set_text_color(&s_muted, color(Role::InkMuted));
    lv_style_set_text_color(&s_selectedInk, color(Role::SelectionInk));

    lv_style_set_line_color(&s_rule, color(Role::Rule));
    lv_style_set_line_width(&s_rule, 2);
    lv_style_set_border_color(&s_rule, color(Role::Rule));
    lv_style_set_border_width(&s_rule, 2);

    lv_style_set_bg_color(&s_inkFill, color(Role::Ink));
    lv_style_set_bg_opa(&s_inkFill, LV_OPA_COVER);

    lv_style_set_outline_color(&s_focusRing, color(Role::SelectionBg));
    lv_style_set_outline_width(&s_focusRing, 3);
    lv_style_set_outline_pad(&s_focusRing, 6);
    // A thin bar at the right edge while there is more to scroll to.
    lv_style_set_width(&s_scrollbar, 6);
    lv_style_set_radius(&s_scrollbar, 3);
    lv_style_set_bg_color(&s_scrollbar, color(Role::InkMuted));
    lv_style_set_bg_opa(&s_scrollbar, LV_OPA_70);
    lv_style_set_pad_right(&s_scrollbar, 3);
    lv_style_set_pad_top(&s_scrollbar, 3);
    lv_style_set_pad_bottom(&s_scrollbar, 3);
    s_inited = true;
}

void init(Theme t)
{
    s_theme = t;
    build();
}

void set(Theme t)
{
    if (s_inited && t == s_theme) return;
    s_theme = t;
    build();
    ++s_generation;
    lv_obj_report_style_change(nullptr);  // every object using these styles
}

void setCorrection(const palette::Correction &c)
{
    s_correction = c;
    if (!s_inited) return;  // init() builds with it
    build();
    ++s_generation;
    lv_obj_report_style_change(nullptr);
}

const palette::Correction &correction() { return s_correction; }

Theme current() { return s_theme; }

lv_style_t *field() { return &s_field; }
lv_style_t *raised() { return &s_raised; }
lv_style_t *recessed() { return &s_recessed; }
lv_style_t *selected() { return &s_selected; }
lv_style_t *accent() { return &s_accent; }
lv_style_t *muted() { return &s_muted; }
lv_style_t *rule() { return &s_rule; }
lv_style_t *selectedInk() { return &s_selectedInk; }
lv_style_t *inkFill() { return &s_inkFill; }
lv_style_t *focusRing() { return &s_focusRing; }

void scrollable(lv_obj_t *o)
{
    lv_obj_add_style(o, &s_scrollbar, LV_PART_SCROLLBAR);
    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_AUTO);
}

}  // namespace hb::theme
