// Pure: no LVGL, no ESP-IDF (tests/ compiles this file on the host).

#include "hb_palette.h"

#include <cmath>

namespace hb::palette {

// Order of each row: Bg, BgRecessed, BgRaised, Ink, InkMuted, InkFaint, Rule,
// SelectionBg, SelectionInk, Accent, AccentInk, Danger, Code1, Code2.
static const Palette kPalettes[] = {
    {"Backlit",
     {0x3CC39A, 0x3ABD95, 0x55CFA8, 0x021C15, 0x084534, 0x156048, 0x0E5A45, 0x03211A, 0x5ED6AE, 0xF07A2A,
      0x1A0A00, 0x7A0D0D, 0x0B2470, 0x5C1800}},
    {"Daylight",
     {0xA3A58E, 0x9FA189, 0xB2B49E, 0x121309, 0x353727, 0x4C4E3B, 0x4A4C3A, 0x16170F, 0xBFC1AA, 0xA9440F,
      0xFFF6EC, 0x6E0A0A, 0x14215E, 0x561800}},
    {"Night",
     {0x06130F, 0x030B08, 0x09180F, 0x4FC898, 0x3A9C78, 0x2D7D60, 0x2D7D60, 0x4FC898, 0x010A07, 0xC8762A,
      0x02100B, 0xE26A6A, 0x8DB6F0, 0xE0A458}},
    {"Paper",
     {0xF4EFE4, 0xE8E1D2, 0xFBF8F1, 0x1A1814, 0x4E4A42, 0x857F72, 0x857E70, 0x1A1814, 0xF4EFE4, 0xB24A12,
      0xFFFFFF, 0x9E1B1B, 0x1C3C8C, 0x8A3200}},
    {"Reyhan",
     {0xE8D2E4, 0xF4B0BE, 0xF8E8EE, 0x34122C, 0x5F3452, 0x875A7B, 0x86507A, 0x8A1238, 0xFFF0F3, 0xE6B45C,
      0x2A1600, 0xA01A0C, 0x2C5720, 0x743600}},
    {"Pastel",
     {0xBDE3FF, 0xFFC0DB, 0xFFF0A0, 0x221A4A, 0x473A78, 0x6A5CA6, 0x7A45CC, 0x5526B4, 0xFFFFFF, 0x5CE0AE,
      0x06281C, 0xB00F38, 0x12409C, 0x7E3000}},
    {"Slate",
     {0x1B2127, 0x141A1F, 0x262E36, 0xE3E6E8, 0xA9B2BA, 0x7A858F, 0x75808A, 0xE3E6E8, 0x14191E, 0xE08A3C,
      0x1A0D00, 0xFF8F85, 0x9CC7FF, 0xF0BD7C}},
    {"Contrast",
     {0xFFFFFF, 0xF1F1F1, 0xFFFFFF, 0x000000, 0x333333, 0x6B6B6B, 0x000000, 0x000000, 0xFFFFFF, 0xFFD400,
      0x000000, 0xB00000, 0x0000B0, 0x7A2E00}},
};
static_assert(sizeof(kPalettes) / sizeof(kPalettes[0]) == static_cast<int>(Theme::Count),
              "one palette per theme");

static const Rule kRules[] = {
    {Role::Ink, Role::Bg, 7.0},
    {Role::Ink, Role::BgRaised, 7.0},
    {Role::Ink, Role::BgRecessed, 7.0},
    {Role::InkMuted, Role::Bg, 4.5},
    {Role::InkMuted, Role::BgRaised, 4.5},
    {Role::InkMuted, Role::BgRecessed, 4.5},
    {Role::SelectionInk, Role::SelectionBg, 7.0},
    {Role::AccentInk, Role::Accent, 4.5},
    {Role::Danger, Role::Bg, 4.5},
    {Role::Danger, Role::BgRaised, 4.5},
    {Role::Rule, Role::Bg, 3.0},      // non-text UI (WCAG 1.4.11)
    {Role::InkFaint, Role::Bg, 3.0},
    {Role::Code1, Role::Bg, 4.5},
    {Role::Code2, Role::Bg, 4.5},
    {Role::Code1, Role::BgRecessed, 4.5},
    {Role::Code2, Role::BgRecessed, 4.5},
};

static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static int clampInt(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

uint32_t correct(uint32_t rgb, const Correction &c)
{
    if (!c.on) return rgb;
    const double gamma = clampInt(c.gamma, 100, 200) / 100.0;
    const double sat = clampInt(c.sat, 50, 150) / 100.0;
    const double gain[3] = {clampInt(c.r, 0, 100) / 100.0, clampInt(c.g, 0, 100) / 100.0,
                            clampInt(c.b, 0, 100) / 100.0};
    const double lift = clampInt(c.lift, 0, 32) / 255.0;
    double ch[3] = {((rgb >> 16) & 0xFF) / 255.0, ((rgb >> 8) & 0xFF) / 255.0, (rgb & 0xFF) / 255.0};
    const double luma = 0.299 * ch[0] + 0.587 * ch[1] + 0.114 * ch[2];
    uint32_t out = 0;
    for (int i = 0; i < 3; ++i) {
        double v = clamp01(luma + (ch[i] - luma) * sat);
        v = std::pow(v, gamma) * gain[i];
        v = lift + v * (1.0 - lift);
        out |= (uint32_t)clampInt((int)(v * 255.0 + 0.5), 0, 255) << (16 - 8 * i);
    }
    return out;
}

const Palette &get(Theme t) { return kPalettes[static_cast<int>(t)]; }
const char *name(Theme t) { return kPalettes[static_cast<int>(t)].name; }

static double luminance(uint32_t rgb)
{
    auto lin = [](uint32_t v) {
        const double c = v / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin((rgb >> 16) & 0xFF) + 0.7152 * lin((rgb >> 8) & 0xFF) + 0.0722 * lin(rgb & 0xFF);
}

double contrast(uint32_t a, uint32_t b)
{
    double la = luminance(a), lb = luminance(b);
    if (la < lb) {
        const double t = la;
        la = lb;
        lb = t;
    }
    return (la + 0.05) / (lb + 0.05);
}

const Rule *rules(int *count)
{
    *count = static_cast<int>(sizeof(kRules) / sizeof(kRules[0]));
    return kRules;
}

}  // namespace hb::palette
