// The contrast check (PROJECT.md §9): every rule, every theme.

#include <sstream>

#include "harness.h"
#include "hb_palette.h"

using namespace hb::palette;

TEST(palette_contrast_math)
{
    CHECK(contrast(0x000000, 0xFFFFFF) > 20.99 && contrast(0x000000, 0xFFFFFF) < 21.01);
    CHECK(contrast(0x777777, 0x777777) == 1.0);
    CHECK(contrast(0x123456, 0xABCDEF) == contrast(0xABCDEF, 0x123456));
    // The spec's starting Backlit pair, kept here as the reason it changed.
    CHECK(contrast(0x3CC39A, 0x0E3B2E) < 7.0);
}

TEST(palette_every_theme_meets_every_rule)
{
    int n = 0;
    const Rule *r = rules(&n);
    CHECK(n >= 8);
    for (int t = 0; t < static_cast<int>(Theme::Count); ++t) {
        const Palette &p = get(static_cast<Theme>(t));
        for (int i = 0; i < n; ++i) {
            const double c = contrast(p[r[i].fg], p[r[i].bg]);
            if (c < r[i].min) {
                std::ostringstream os;
                os << p.name << ": role " << (int)r[i].fg << " on " << (int)r[i].bg << " is " << c << ":1, needs "
                   << r[i].min;
                ::hbtest::fail(__FILE__, __LINE__, os.str());
            }
        }
    }
}

TEST(palette_names)
{
    CHECK_EQ(std::string(name(Theme::Backlit)), std::string("Backlit"));
    CHECK_EQ(std::string(name(Theme::Paper)), std::string("Paper"));
    CHECK_EQ(std::string(name(Theme::Contrast)), std::string("Contrast"));
}

TEST(palette_panel_correction)
{
    using hb::palette::correct;
    using hb::palette::Correction;
    Correction off;
    off.on = false;
    CHECK_EQ(correct(0x3CC39A, off), 0x3CC39Au);  // raw: identity
    Correction neutral;
    neutral.r = neutral.g = neutral.b = 100;
    neutral.gamma = 100;
    neutral.sat = 100;
    neutral.lift = 0;
    CHECK_EQ(correct(0x3CC39A, neutral), 0x3CC39Au);  // all neutral: identity
    const Correction m = hb::palette::kMeasured;
    // White: the gains (75 % G, 63 % B) then the lift; black: only the lift.
    CHECK_EQ(correct(0xFFFFFF, m), 0xFFC0A2u);
    CHECK_EQ(correct(0x000000, m), 0x040404u);
    // Mid-grey warms (R > G > B; gamma 1.0 leaves R alone), as measured.
    const uint32_t g = correct(0x808080, m);
    const int r8 = (int)(g >> 16), g8 = (int)((g >> 8) & 0xFF), b8 = (int)(g & 0xFF);
    CHECK(r8 > g8 && g8 > b8);
    CHECK(r8 >= 128 && r8 <= 132);  // R keeps its value (+ the lift)
    // Saturation pulls a colour away from its grey; a grey stays grey.
    Correction sat = neutral;
    sat.sat = 150;
    const uint32_t s1 = correct(0x60A080, sat);
    CHECK(((s1 >> 8) & 0xFF) > 0xA0 && (s1 >> 16) < 0x60);
    CHECK_EQ(correct(0x777777, sat), 0x777777u);
    // Out-of-range values are clamped, never wrap.
    Correction wild = m;
    wild.gamma = 900;
    wild.lift = -50;
    wild.b = 300;
    Correction tame = m;
    tame.gamma = 200;
    tame.lift = 0;
    tame.b = 100;
    CHECK_EQ(correct(0x808080, wild), correct(0x808080, tame));
}
