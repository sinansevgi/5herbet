#include <cstring>
#include <string>

#include "harness.h"
#include "settings_table.h"

using namespace hb::settings;

TEST(settings_defaults_in_range_and_keys_valid)
{
    for (int i = 0; i < static_cast<int>(Key::Count); ++i) {
        const Spec &s = spec(static_cast<Key>(i));
        CHECK(s.min <= s.def && s.def <= s.max);
        CHECK(std::strlen(s.nvsKey) > 0 && std::strlen(s.nvsKey) <= 15);  // NVS key limit
        for (int j = 0; j < i; ++j) CHECK(std::string(s.nvsKey) != spec(static_cast<Key>(j)).nvsKey);
    }
}

TEST(settings_clamp)
{
    CHECK_EQ(clamp(Key::Brightness, 0), 5);  // never fully dark by setting
    CHECK_EQ(clamp(Key::Brightness, 250), 100);
    CHECK_EQ(clamp(Key::Brightness, 42), 42);
    CHECK_EQ(clamp(Key::Theme, 99), 7);
    CHECK_EQ(clamp(Key::PinEnabled, -1), 0);
}

TEST(settings_decided_defaults)
{
    CHECK_EQ(spec(Key::Theme).def, 0);       // Backlit
    CHECK_EQ(spec(Key::PinEnabled).def, 0);  // PIN off by default
    CHECK_EQ(spec(Key::Clock24h).def, 1);    // International: 24 h, D.M.Y, Monday
    CHECK_EQ(spec(Key::DateOrder).def, 0);
    CHECK_EQ(spec(Key::WeekStart).def, 0);
    CHECK_EQ(spec(Key::WifiOn).def, 1);
    CHECK_EQ(spec(Key::AntennaExt).def, 0);  // internal antenna
}

TEST(settings_brightness_step)
{
    CHECK_EQ(brightnessStep(50, 1), 60);
    CHECK_EQ(brightnessStep(50, -1), 40);
    CHECK_EQ(brightnessStep(55, 1), 60);   // off the grid: to the next step that way
    CHECK_EQ(brightnessStep(55, -1), 50);
    CHECK_EQ(brightnessStep(10, -1), 5);   // the floor is the setting's minimum
    CHECK_EQ(brightnessStep(5, -1), 5);
    CHECK_EQ(brightnessStep(5, 1), 10);
    CHECK_EQ(brightnessStep(95, 1), 100);
    CHECK_EQ(brightnessStep(100, 1), 100);
    CHECK_EQ(brightnessStep(100, -1), 90);
}
