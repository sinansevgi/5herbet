#include "hb_zip.h"

#include <cstring>

namespace hb::book {

const char *errorText(Error e)
{
    switch (e) {
        case Error::None: return "";
        case Error::Read: return "The book could not be read from the card.";
        case Error::NotZip:
        case Error::NotEpub: return "This file is not an EPUB book.";
        case Error::Damaged: return "This book is damaged.";
        case Error::Unsupported: return "This book is packed in a way Books cannot open.";
        case Error::TooBig: return "A part of this book is too large to open.";
        case Error::NoMemory: return "Not enough memory to open this book.";
        case Error::NoEntry: return "A part of this book is missing.";
        case Error::Protected: return "This book is copy-protected.";
    }
    return "";
}

uint32_t crc32(const uint8_t *p, size_t n)
{
    static uint32_t table[256];
    static bool made = false;
    if (!made) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        made = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}

static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t u32(const uint8_t *p) { return (uint32_t)u16(p) | (uint32_t)u16(p + 2) << 16; }

static bool fits(const Source &s, size_t n) { return s.largestFree == nullptr || n + 64 * 1024 <= s.largestFree(s.ctx); }

Error Zip::open(const Source &src, uint64_t fileSize)
{
    m_src = src;
    m_size = fileSize;
    m_entries.clear();
    m_dir.clear();
    constexpr size_t kEnd = 22;
    if (fileSize < kEnd) return Error::NotZip;
    // The end record: the last 22 bytes, or before a comment of up to 64 KB.
    const size_t tailLen = (size_t)(fileSize < kEnd + 65535 ? fileSize : kEnd + 65535);
    size_t len = tailLen < 1024 ? tailLen : 1024;
    Bytes tail;
    const uint8_t *e = nullptr;
    for (;;) {
        if (!fits(src, len)) return Error::NoMemory;
        tail.resize(len);
        if (!src.read(src.ctx, fileSize - len, tail.data(), len)) return Error::Read;
        for (size_t i = len - kEnd + 1; i-- > 0;) {
            const uint8_t *p = tail.data() + i;
            if (u32(p) == 0x06054B50 && i + kEnd + u16(p + 20) <= len) {
                e = p;
                break;
            }
        }
        if (e || len == tailLen) break;
        len = tailLen;
    }
    if (!e) return Error::NotZip;
    const uint32_t count = u16(e + 10), dirSize = u32(e + 12), dirAt = u32(e + 16);
    if (count == 0xFFFF || dirSize == 0xFFFFFFFF || dirAt == 0xFFFFFFFF || u16(e + 4) != 0) return Error::Unsupported;
    if (count > kMaxEntries || dirSize > kMaxDirectory) return Error::TooBig;
    if ((uint64_t)dirAt + dirSize > fileSize) return Error::Damaged;
    if (!fits(src, dirSize + count * sizeof(Entry))) return Error::NoMemory;
    m_dir.resize(dirSize);
    if (dirSize && !src.read(src.ctx, dirAt, m_dir.data(), dirSize)) return Error::Read;
    m_entries.reserve(count);
    size_t at = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (at + 46 > dirSize) return Error::Damaged;
        const uint8_t *p = m_dir.data() + at;
        if (u32(p) != 0x02014B50) return Error::Damaged;
        Entry x;
        x.nameAt = (uint32_t)(at + 46);
        x.nameLen = u16(p + 28);
        // An encrypted entry keeps its place with a method nobody reads.
        x.method = u16(p + 8) & 1 ? 0xFFFF : u16(p + 10);
        x.crc = u32(p + 16);
        x.packed = u32(p + 20);
        x.size = u32(p + 24);
        x.headerAt = u32(p + 42);
        const size_t whole = 46u + x.nameLen + u16(p + 30) + u16(p + 32);
        if (at + whole > dirSize) return Error::Damaged;
        at += whole;
        m_entries.push_back(x);
    }
    return Error::None;
}

int Zip::find(std::string_view path) const
{
    for (size_t i = 0; i < m_entries.size(); ++i)
        if (name(i) == path) return (int)i;
    auto low = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
    for (size_t i = 0; i < m_entries.size(); ++i) {
        const std::string_view n = name(i);
        if (n.size() != path.size()) continue;
        size_t k = 0;
        while (k < n.size() && low(n[k]) == low(path[k])) ++k;
        if (k == n.size()) return (int)i;
    }
    return -1;
}

Error Zip::get(int i, size_t want, Bytes &out) const
{
    out.clear();
    if (i < 0 || (size_t)i >= m_entries.size()) return Error::NoEntry;
    const Entry &x = m_entries[(size_t)i];
    if (x.method != 0 && x.method != 8) return Error::Unsupported;
    uint8_t h[30];
    if ((uint64_t)x.headerAt + sizeof h > m_size) return Error::Damaged;
    if (!m_src.read(m_src.ctx, x.headerAt, h, sizeof h)) return Error::Read;
    if (u32(h) != 0x04034B50) return Error::Damaged;
    const uint64_t at = (uint64_t)x.headerAt + sizeof h + u16(h + 26) + u16(h + 28);
    if (at + x.packed > m_size) return Error::Damaged;
    if (x.method == 0 && x.packed != x.size) return Error::Damaged;
    const size_t n = want < x.size ? want : x.size;
    if (n == 0) return Error::None;
    if (x.method == 0) {
        if (!fits(m_src, n)) return Error::NoMemory;
        out.resize(n);
        return m_src.read(m_src.ctx, at, out.data(), n) ? Error::None : Error::Read;
    }
    // Only as much of the packed data as the wanted start can need: deflate
    // never grows by more than a few bytes a block.
    size_t packed = x.packed;
    if (n < x.size && packed > n + n / 8 + 4096) packed = n + n / 8 + 4096;
    if (!fits(m_src, n + packed)) return Error::NoMemory;
    Bytes in(packed);
    if (!m_src.read(m_src.ctx, at, in.data(), packed)) return Error::Read;
    out.resize(n);
    size_t got = 0;
    if (!m_src.inflate(m_src.ctx, in.data(), packed, out.data(), n, &got) || got != n) {
        out.clear();
        return Error::Damaged;
    }
    return Error::None;
}

Error Zip::read(int i, size_t maxSize, Bytes &out) const
{
    if (i < 0 || (size_t)i >= m_entries.size()) return Error::NoEntry;
    const Entry &x = m_entries[(size_t)i];
    if (x.size > maxSize || x.packed > maxSize + maxSize / 8 + 4096) return Error::TooBig;
    const Error e = get(i, x.size, out);
    if (e != Error::None) return e;
    if (crc32(out.data(), out.size()) != x.crc) {
        out.clear();
        return Error::Damaged;
    }
    return Error::None;
}

Error Zip::readStart(int i, size_t want, Bytes &out) const { return get(i, want, out); }

}  // namespace hb::book
