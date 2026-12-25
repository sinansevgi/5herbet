#pragma once

// What a copy between the USB drive and the card does (docs/apps/usb-drives.md
// §7). Pure: no ESP-IDF, no files (tests/test_copy_plan.cpp).

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "hb_json.h"

namespace hb::copyplan {

using Text = std::basic_string<char, std::char_traits<char>, hb::json::Allocator<char>>;

constexpr const char *kDrive = "/usb";  // where the drive is mounted
constexpr size_t kMaxItems = 5000;      // one copy; more is refused, not cut
constexpr size_t kMaxPath = 300;

struct Item {
    Text from, to;  // absolute
    bool dir = false;
    uint64_t size = 0;
};
struct Plan {
    hb::json::Vec<Item> items;  // a folder before what is in it
    uint64_t bytes = 0;
    int files = 0, folders = 0;
    bool tooMany = false, tooLong = false;
};
// `toDir`/<name of `from`>. False (and the plan's flag set) past the limits.
bool add(Plan *p, std::string_view from, std::string_view toDir, bool dir, uint64_t size);

std::string_view nameOf(std::string_view path);
bool under(std::string_view path, std::string_view dir);
bool onDrive(std::string_view path);

// Where a copy may write: the drive, or the user's Home (R7: never app data).
bool allowedTarget(std::string_view path);
// Bytes `p` needs at most: whole clusters of 32 KB, folders too.
uint64_t needs(const Plan &p);

// "notes (2).txt", "Maps (2)", ".profile (2)".
Text otherName(std::string_view name, int n);

// The Home folder a file most likely belongs in: .img -> Maps, .jpg -> Pictures.
const char *folderFor(std::string_view name, bool dir);

// "496 MB", "1.9 GB", "12 KB", "0 KB".
void sizeText(uint64_t bytes, char *buf, size_t n);
// "Copying a.img to the card - 214 of 496 MB, 2 min left"
void progressText(char *buf, size_t n, std::string_view name, bool toCard, uint64_t done, uint64_t bytes,
                  uint32_t elapsedMs);

}  // namespace hb::copyplan
