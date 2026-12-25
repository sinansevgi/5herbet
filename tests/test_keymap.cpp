#include "harness.h"
#include "hb_keymap.h"

using namespace hb::keymap;

static Key tr(uint8_t usage, uint8_t mod = 0)
{
    Key k;
    k.code = 0xDEAD;
    CHECK(translate(usage, mod, &k));
    return k;
}

TEST(keymap_letters_and_case)
{
    CHECK_EQ(tr(0x04).code, (uint32_t)'a');
    CHECK_EQ(tr(0x1D).code, (uint32_t)'z');
    CHECK_EQ(tr(0x04, 0x02).code, (uint32_t)'A');  // left shift
    CHECK_EQ(tr(0x04, 0x20).code, (uint32_t)'A');  // right shift folds
    CHECK_EQ((int)tr(0x04, 0x02).mods, 0);          // shift consumed by the case
}

TEST(keymap_digits_and_symbols_us)
{
    CHECK_EQ(tr(0x1E).code, (uint32_t)'1');
    CHECK_EQ(tr(0x27).code, (uint32_t)'0');
    CHECK_EQ(tr(0x1E, 0x02).code, (uint32_t)'!');
    CHECK_EQ(tr(0x26, 0x02).code, (uint32_t)'(');
    CHECK_EQ(tr(0x2D).code, (uint32_t)'-');
    CHECK_EQ(tr(0x2E, 0x02).code, (uint32_t)'+');
    CHECK_EQ(tr(0x33, 0x02).code, (uint32_t)':');
    CHECK_EQ(tr(0x34, 0x02).code, (uint32_t)'"');
    CHECK_EQ(tr(0x38, 0x02).code, (uint32_t)'?');
    CHECK_EQ(tr(0x2C).code, (uint32_t)' ');
}

TEST(keymap_special_keys_are_lvgl_codes)
{
    CHECK_EQ(tr(0x28).code, (uint32_t)10);   // LV_KEY_ENTER
    CHECK_EQ(tr(0x29).code, (uint32_t)27);   // LV_KEY_ESC
    CHECK_EQ(tr(0x2A).code, (uint32_t)8);    // LV_KEY_BACKSPACE
    CHECK_EQ(tr(0x4C).code, (uint32_t)127);  // LV_KEY_DEL
    CHECK_EQ(tr(0x52).code, (uint32_t)17);   // LV_KEY_UP
    CHECK_EQ(tr(0x51).code, (uint32_t)18);   // LV_KEY_DOWN
    CHECK_EQ(tr(0x4F).code, (uint32_t)19);   // LV_KEY_RIGHT
    CHECK_EQ(tr(0x50).code, (uint32_t)20);   // LV_KEY_LEFT
    CHECK_EQ(tr(0x2B).code, (uint32_t)9);    // LV_KEY_NEXT
    CHECK_EQ(tr(0x2B, 0x02).code, (uint32_t)11);  // Shift+Tab = LV_KEY_PREV
}

TEST(keymap_command_chords_keep_ctrl_alt)
{
    const Key ctrlN = tr(0x11, 0x01);  // Ctrl+N
    CHECK_EQ(ctrlN.code, (uint32_t)'n');
    CHECK_EQ((int)ctrlN.mods, (int)kCtrl);
    CHECK(isCommand(ctrlN));

    const Key alt1 = tr(0x1E, 0x40);  // right Alt+1
    CHECK_EQ(alt1.code, (uint32_t)'1');
    CHECK_EQ((int)alt1.mods, (int)kAlt);
    CHECK(isCommand(alt1));

    const Key ctrlSpace = tr(0x2C, 0x10);  // right Ctrl+Space (menu)
    CHECK_EQ(ctrlSpace.code, (uint32_t)' ');
    CHECK(isCommand(ctrlSpace));

    CHECK(!isCommand(tr(0x04, 0x02)));  // Shift+a is text
}

TEST(keymap_rejects_non_keys)
{
    Key k;
    CHECK(!translate(0x00, 0x00, &k));  // HID-mode release: modifier + 0
    CHECK(!translate(0xE0, 0x01, &k));  // a modifier usage alone
    CHECK(!translate(0x39, 0x00, &k));  // Caps Lock: handled inside the keyboard
    CHECK(!translate(0xFF, 0x00, &k));  // empty-queue marker
}
