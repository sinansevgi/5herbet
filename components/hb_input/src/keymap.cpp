// Pure: no ESP-IDF, no LVGL (tests/ compiles this file on the host).

#include "hb_keymap.h"

namespace hb::keymap {

uint8_t foldModifiers(uint8_t m)
{
    // Right Ctrl/Shift/Alt/GUI (bits 4–7) behave as the left ones.
    return (uint8_t)((m | (m >> 4)) & 0x0F);
}

// Usages 0x1E–0x38 on a US layout: unshifted, shifted.
struct Pair {
    char plain;
    char shifted;
};
static const Pair kRow[] = {
    {'1', '!'}, {'2', '@'}, {'3', '#'}, {'4', '$'}, {'5', '%'},   // 1E–22
    {'6', '^'}, {'7', '&'}, {'8', '*'}, {'9', '('}, {'0', ')'},   // 23–27
};
static const Pair kPunct[] = {
    {'-', '_'}, {'=', '+'}, {'[', '{'}, {']', '}'}, {'\\', '|'},  // 2D–31
    {'#', '~'},                                                    // 32 (non-US #)
    {';', ':'}, {'\'', '"'}, {'`', '~'}, {',', '<'}, {'.', '>'},  // 33–37
    {'/', '?'},                                                    // 38
};

bool translate(uint8_t usage, uint8_t hidModifier, Key *out)
{
    const uint8_t mods = foldModifiers(hidModifier);
    const bool shift = (mods & kShift) != 0;
    Key k;
    k.mods = mods;

    if (usage >= 0x04 && usage <= 0x1D) {  // a–z
        k.code = (uint32_t)((shift ? 'A' : 'a') + (usage - 0x04));
        k.mods &= (uint8_t)~kShift;
    } else if (usage >= 0x1E && usage <= 0x27) {  // 1–0 row
        const Pair &p = kRow[usage - 0x1E];
        k.code = (uint32_t)(unsigned char)(shift ? p.shifted : p.plain);
        k.mods &= (uint8_t)~kShift;
    } else if (usage >= 0x2D && usage <= 0x38) {
        const Pair &p = kPunct[usage - 0x2D];
        k.code = (uint32_t)(unsigned char)(shift ? p.shifted : p.plain);
        k.mods &= (uint8_t)~kShift;
    } else {
        switch (usage) {
            case 0x28: k.code = kKeyEnter; break;
            case 0x29: k.code = kKeyEsc; break;
            case 0x2A: k.code = kKeyBackspace; break;
            case 0x2B:
                k.code = shift ? kKeyPrev : kKeyNext;
                k.mods &= (uint8_t)~kShift;
                break;
            case 0x2C:
                k.code = ' ';
                k.mods &= (uint8_t)~kShift;
                break;
            case 0x4A: k.code = kKeyHome; break;
            case 0x4B: k.code = kKeyPageUp; break;
            case 0x4C: k.code = kKeyDel; break;
            case 0x4D: k.code = kKeyEnd; break;
            case 0x4E: k.code = kKeyPageDown; break;
            case 0x4F: k.code = kKeyRight; break;
            case 0x50: k.code = kKeyLeft; break;
            case 0x51: k.code = kKeyDown; break;
            case 0x52: k.code = kKeyUp; break;
            default: return false;  // 0 (release/none), 0xE0–0xE7, unmapped
        }
    }
    *out = k;
    return true;
}

}  // namespace hb::keymap
