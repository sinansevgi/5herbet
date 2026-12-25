// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_term_keys.h"

#include <cstring>

#include "hb_keymap.h"

namespace hb::term {

using namespace hb::keymap;

static size_t put(char *out, const char *s)
{
    const size_t n = strlen(s);
    memcpy(out, s, n);
    return n;
}

size_t keyBytes(uint32_t c, bool ctrl, bool app, char *out)
{
    char arrow = 0;
    switch (c) {
        case kKeyUp: arrow = 'A'; break;
        case kKeyDown: arrow = 'B'; break;
        case kKeyRight: arrow = 'C'; break;
        case kKeyLeft: arrow = 'D'; break;
        case kKeyHome: arrow = 'H'; break;
        case kKeyEnd: arrow = 'F'; break;
        case kKeyEnter: return put(out, "\r");
        case kKeyEsc: return put(out, "\x1b");
        case kKeyBackspace: return put(out, "\x7f");
        case kKeyDel: return put(out, "\x1b[3~");
        case kKeyPageUp: return put(out, "\x1b[5~");
        case kKeyPageDown: return put(out, "\x1b[6~");
        case kKeyNext: return put(out, "\t");
        case kKeyPrev: return put(out, "\x1b[Z");
        default: break;
    }
    if (arrow != 0) {
        size_t n = put(out, ctrl ? "\x1b[1;5" : app ? "\x1bO" : "\x1b[");
        out[n++] = arrow;
        return n;
    }
    if (c < ' ' || c == 127) return 0;
    if (ctrl) {
        if (c == ' ') c = '@';
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c < '@' || c > '_') return 0;  // no control code for it
        out[0] = (char)(c & 0x1F);
        return 1;
    }
    if (c < 0x80) {
        out[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        out[0] = (char)(0xC0 | c >> 6);
        out[1] = (char)(0x80 | (c & 63));
        return 2;
    }
    if (c < 0x10000) {
        out[0] = (char)(0xE0 | c >> 12);
        out[1] = (char)(0x80 | (c >> 6 & 63));
        out[2] = (char)(0x80 | (c & 63));
        return 3;
    }
    return 0;
}

std::string pasteBytes(std::string_view text, bool bracketed)
{
    std::string out;
    out.reserve(text.size() + 12);
    if (bracketed) out += "\x1b[200~";
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = (unsigned char)text[i];
        if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue;
        if (c == '\n' || c == '\r') out += '\r';
        else if (c == 0xC2 && i + 1 < text.size() && (unsigned char)text[i + 1] < 0xA0) ++i;  // U+0080-009F: controls too
        else if (c == '\t' || (c >= ' ' && c != 127)) out += (char)c;
    }
    if (bracketed) out += "\x1b[201~";
    return out;
}

}  // namespace hb::term
