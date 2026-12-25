#pragma once

// Files' decisions, pure (docs/apps/files.md "Tests"): name rules, which paths
// belong to the stores, which files Word opens, the sort order. No ESP-IDF.

#include <cstdint>
#include <string_view>

namespace hb::app::files {

// hb::store::validName (hb_store_names.h), the one rule for names.
bool validName(std::string_view name);

// App data: /sd/5herbet and everything below it. Shown and opened
// read-only; never renamed, moved or deleted, and nothing is put there.
bool protectedPath(std::string_view absPath);
// hb::store::homeFolder: /sd, /sd/Home and its standard subfolders.
bool systemFolder(std::string_view absPath);

struct Item {
    const char *name;
    bool dir;
    uint32_t size;
    int64_t mtime;
};
enum class Sort : uint8_t { Name, Date, Size };
// Folders first, then by `sort` (Date and Size: newest / largest first),
// names case-insensitively as the tie-break.
bool before(const Item &a, const Item &b, Sort sort);

}  // namespace hb::app::files
