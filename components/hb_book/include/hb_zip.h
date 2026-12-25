// hb_zip — reading a zip archive (docs/apps/books.md R1, R2). Pure: the bytes
// come through the caller's function and so does the inflating (the chip's ROM
// on the device, zlib in the tests). Nothing the file says is trusted: every
// offset, size and count is checked against the file and a limit.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "hb_json.h"

namespace hb::book {

using Bytes = hb::json::Vec<uint8_t>;  // PSRAM on the device
using Str = std::basic_string<char, std::char_traits<char>, hb::json::Allocator<char>>;

struct Source {
    void *ctx = nullptr;
    // Exactly n bytes from `off`; false on any failure.
    bool (*read)(void *ctx, uint64_t off, void *buf, size_t n) = nullptr;
    // Raw deflate, whole in memory. Fills at most outLen bytes: a longer
    // stream stops there and still succeeds. False on damaged data.
    bool (*inflate)(void *ctx, const uint8_t *in, size_t inLen, uint8_t *out, size_t outLen, size_t *written) = nullptr;
    // The largest piece of memory there is now; a read that needs more fails
    // with NoMemory. Null: no limit.
    size_t (*largestFree)(void *ctx) = nullptr;
};

enum class Error : uint8_t {
    None,
    Read,         // the card did not give the bytes
    NotZip,
    Damaged,
    Unsupported,  // zip64, encrypted, a method other than stored / deflated
    TooBig,
    NoMemory,
    NoEntry,
    NotEpub,
    Protected,    // copy protection
};
const char *errorText(Error e);  // a sentence for the user

struct Entry {
    uint32_t nameAt = 0;
    uint16_t nameLen = 0;
    uint16_t method = 0;  // 0 stored, 8 deflated
    uint32_t packed = 0, size = 0, crc = 0, headerAt = 0;
};

class Zip {
public:
    static constexpr size_t kMaxEntries = 20000;
    static constexpr size_t kMaxDirectory = 4 * 1024 * 1024;

    // Reads the index. `src` and its ctx stay the caller's and must live on.
    Error open(const Source &src, uint64_t fileSize);
    size_t count() const { return m_entries.size(); }
    std::string_view name(size_t i) const { return {(const char *)m_dir.data() + m_entries[i].nameAt, m_entries[i].nameLen}; }
    const Entry &entry(size_t i) const { return m_entries[i]; }
    // By exact path, else ignoring ASCII case; -1 when absent.
    int find(std::string_view path) const;
    // The whole entry, checked against its CRC. TooBig above `maxSize`.
    Error read(int i, size_t maxSize, Bytes &out) const;
    // The first `want` bytes (fewer when it is shorter), not checked.
    Error readStart(int i, size_t want, Bytes &out) const;

private:
    Error get(int i, size_t want, Bytes &out) const;
    Source m_src;
    uint64_t m_size = 0;
    Bytes m_dir;
    hb::json::Vec<Entry> m_entries;
};

uint32_t crc32(const uint8_t *p, size_t n);

}  // namespace hb::book
