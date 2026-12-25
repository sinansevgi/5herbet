// The keyboard shortcut list as Markdown (hb_keys_list.h). Pure.

#include "hb_keys_list.h"

#include <cstring>

namespace hb::keys {

namespace {

void cell(std::string &out, const char *s)
{
    for (const char *p = s; *p; ++p) {
        if (*p == '|') out += '\\';
        out += *p;
    }
}

}  // namespace

std::string describe(const char *menuLabel)
{
    std::string s(menuLabel);
    while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
    return s;
}

bool listed(const Line *lines, int n, const char *keys)
{
    for (int i = 0; i < n; ++i)
        if (strcmp(lines[i].keys, keys) == 0) return true;
    return false;
}

std::string markdown(const Section *sections, int count)
{
    std::string out =
        "# Keyboard shortcuts\n\n"
        "Written by the device from its own menus; it is replaced when the firmware changes, so edits here do "
        "not last. On the device: Alt+H.\n";
    for (int i = 0; i < count; ++i) {
        const Section &s = sections[i];
        if (s.count <= 0) continue;
        out += "\n## ";
        out += s.title;
        out += "\n\n| Keys | Does |\n| :--- | :--- |\n";
        for (int k = 0; k < s.count; ++k) {
            out += "| ";
            cell(out, s.lines[k].keys);
            out += " | ";
            cell(out, s.lines[k].does);
            out += " |\n";
        }
    }
    return out;
}

}  // namespace hb::keys
