// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_tar.h"

#include <cstdio>
#include <cstring>

#include "hb_store_names.h"

namespace hb::tar {

static void one(uint8_t *b, const char *name, uint32_t size, int64_t mtime, char type)
{
    memset(b, 0, kBlock);
    char *c = reinterpret_cast<char *>(b);
    memcpy(c, name, strnlen(name, 100));
    snprintf(c + 100, 8, "%07o", 0644u);
    snprintf(c + 108, 8, "%07o", 0u);
    snprintf(c + 116, 8, "%07o", 0u);
    snprintf(c + 124, 12, "%011lo", (unsigned long)size);
    snprintf(c + 136, 12, "%011llo", mtime > 0 && mtime < 077777777777LL ? (unsigned long long)mtime : 0ULL);
    c[156] = type;
    memcpy(c + 257, "ustar  ", 8);  // GNU's, whose 'L' entries it may hold
    memset(c + 148, ' ', 8);
    unsigned sum = 0;
    for (size_t i = 0; i < kBlock; ++i) sum += b[i];
    snprintf(c + 148, 8, "%06o", sum);
}

size_t header(uint8_t *out, const char *path, uint32_t size, int64_t mtime)
{
    const size_t n = strlen(path);
    if (n == 0 || n >= kMaxPath) return 0;
    if (n <= 100) {
        one(out, path, size, mtime, '0');
        return kBlock;
    }
    one(out, "././@LongLink", (uint32_t)n + 1, 0, 'L');
    memset(out + kBlock, 0, kBlock);
    memcpy(out + kBlock, path, n);
    one(out + 2 * kBlock, path, size, mtime, '0');
    return kMaxHeader;
}

// ---- reading -------------------------------------------------------------------------

static bool octal(const uint8_t *p, size_t n, uint64_t *out)
{
    size_t i = 0;
    uint64_t v = 0;
    while (i < n && p[i] == ' ') ++i;
    const size_t first = i;
    for (; i < n && p[i] >= '0' && p[i] <= '7'; ++i) v = v << 3 | (uint64_t)(p[i] - '0');
    if (i == first || (i < n && p[i] != 0 && p[i] != ' ')) return false;
    *out = v;
    return true;
}

bool Reader::block()
{
    const uint8_t *b = block_;
    bool zero = true;
    for (size_t i = 0; i < kBlock && zero; ++i) zero = b[i] == 0;
    if (zero) {
        ++zeros_;
        return true;
    }
    if (zeros_ != 0) return false;  // something after the end
    uint64_t want = 0, size = 0;
    unsigned sum = 0;
    for (size_t i = 0; i < kBlock; ++i) sum += i >= 148 && i < 156 ? ' ' : b[i];
    if (!octal(b + 148, 8, &want) || want != sum || !octal(b + 124, 12, &size)) return false;
    const char type = (char)b[156];
    left_ = size;
    pad_ = padding(size);
    if (type == 'L' || type == 'x') {
        if (size == 0 || size >= sizeof name_) return false;
        in_ = type == 'L' ? In::LongName : In::Pax;
        nameLen_ = 0;
        return true;
    }
    if (type == 'g' || type == '5') {  // folders are made as files need them
        in_ = In::Skip;
        if (type == '5') next_[0] = 0;
        return true;
    }
    if (type != '0' && type != 0) return false;  // links and devices have no place in a backup
    char path[kMaxPath];
    if (next_[0] != 0) {
        memcpy(path, next_, sizeof path);
        next_[0] = 0;
    } else {
        char name[101] = {}, prefix[156] = {};
        memcpy(name, b, 100);
        if (memcmp(b + 257, "ustar\0", 6) == 0) memcpy(prefix, b + 345, 155);
        if (snprintf(path, sizeof path, "%s%s%s", prefix, prefix[0] ? "/" : "", name) >= (int)sizeof path) return false;
    }
    if (!sink_.file(path, size)) return false;
    in_ = In::File;
    return size > 0 || (in_ = In::Header, sink_.fileEnd());
}

bool Reader::nameDone()
{
    const char *from = name_;
    size_t n = nameLen_;
    if (in_ == In::Pax) {  // "27 path=Home/Documents/a.md\n" among others
        from = nullptr;
        for (size_t at = 0; at < nameLen_;) {
            size_t len = 0, i = at;
            for (; i < nameLen_ && name_[i] >= '0' && name_[i] <= '9' && len < 10000; ++i) len = len * 10 + (size_t)(name_[i] - '0');
            if (len == 0 || at + len > nameLen_ || i >= nameLen_ || name_[i] != ' ' || at + len < i + 2) return false;
            if (at + len - i > 7 && memcmp(name_ + i + 1, "path=", 5) == 0) {
                from = name_ + i + 6;
                n = at + len - 1 - (i + 6);
            }
            at += len;
        }
        if (from == nullptr) return true;
    }
    n = strnlen(from, n);
    if (n == 0 || n >= sizeof next_) return false;
    memcpy(next_, from, n);
    next_[n] = 0;
    return true;
}

bool Reader::feed(const uint8_t *p, size_t n)
{
    while (n > 0 && !bad_) {
        if (in_ == In::Header) {
            const size_t take = n < kBlock - have_ ? n : kBlock - have_;
            memcpy(block_ + have_, p, take);
            have_ += take;
            p += take;
            n -= take;
            if (have_ < kBlock) break;
            have_ = 0;
            bad_ = !block();
            continue;
        }
        if (left_ > 0) {
            const size_t take = left_ < n ? (size_t)left_ : n;
            if (in_ == In::File) bad_ = !sink_.data(p, take);
            else if (in_ != In::Skip) memcpy(name_ + nameLen_, p, take), nameLen_ += take;
            left_ -= take;
            p += take;
            n -= take;
            if (left_ == 0 && !bad_) {
                if (in_ == In::File) bad_ = !sink_.fileEnd();
                else if (in_ != In::Skip) bad_ = !nameDone();
            }
        }
        if (left_ == 0) {
            const size_t take = pad_ < n ? pad_ : n;
            pad_ -= take;
            p += take;
            n -= take;
            if (pad_ == 0) in_ = In::Header;
        }
    }
    return !bad_;
}

// ---- names -----------------------------------------------------------------------------

bool stagePath(const char *name, char *out, size_t len)
{
    for (const Folder &f : kFolders) {
        const size_t n = strlen(f.name);
        if (strncmp(name, f.name, n) != 0 || name[n] != '/') continue;
        for (const char *p = name + n + 1;;) {
            const char *e = strchr(p, '/');
            const size_t part = e != nullptr ? (size_t)(e - p) : strlen(p);
            if (!hb::store::validName({p, part})) return false;  // "", "." and ".." too
            if (e == nullptr) break;
            p = e + 1;
        }
        return snprintf(out, len, "%s%s", f.staged, name + n) < (int)len;
    }
    return false;
}

}  // namespace hb::tar
