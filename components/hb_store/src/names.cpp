// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_store_names.h"

#include <cstring>

namespace hb::store {

bool validName(std::string_view n)
{
    if (n.empty() || n.size() > 255 || n == "." || n == "..") return false;
    if (n.front() == ' ' || n.back() == ' ' || n.back() == '.') return false;
    for (char c : n) {
        if ((unsigned char)c < 0x20 || c == 0x7F) return false;
        if (strchr("/\\:*?\"<>|", c) != nullptr) return false;
    }
    return true;
}

bool homeFolder(std::string_view p)
{
    while (p.size() > 1 && p.back() == '/') p.remove_suffix(1);
    if (p == "/sd" || p == kHome) return true;
    for (const char *d : kHomeFolders)
        if (p == d) return true;
    return false;
}

}  // namespace hb::store
