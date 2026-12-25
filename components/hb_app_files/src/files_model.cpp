// Files' pure decisions (files_model.h).

#include "files_model.h"

#include "hb_store_names.h"

#include <cstring>
#include <strings.h>

namespace hb::app::files {

bool validName(std::string_view n) { return hb::store::validName(n); }

static bool under(std::string_view path, std::string_view dir)
{
    return path.size() >= dir.size() && path.substr(0, dir.size()) == dir &&
           (path.size() == dir.size() || path[dir.size()] == '/');
}

static std::string_view trimSlash(std::string_view p)
{
    while (p.size() > 1 && p.back() == '/') p.remove_suffix(1);
    return p;
}

bool protectedPath(std::string_view p) { return under(trimSlash(p), "/sd/5herbet"); }

bool systemFolder(std::string_view p) { return hb::store::homeFolder(p); }

bool before(const Item &a, const Item &b, Sort sort)
{
    if (a.dir != b.dir) return a.dir;
    if (sort == Sort::Date && a.mtime != b.mtime) return a.mtime > b.mtime;
    if (sort == Sort::Size && !a.dir && a.size != b.size) return a.size > b.size;
    return strcasecmp(a.name, b.name) < 0;
}

}  // namespace hb::app::files
