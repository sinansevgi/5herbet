#pragma once

// The backup archive (docs/apps/web-apps.md §6, R8): a plain .tar. Pure: no
// ESP-IDF, no files; host-tested (tests/test_tar.cpp).

#include <cstddef>
#include <cstdint>

namespace hb::tar {

constexpr size_t kBlock = 512;
constexpr size_t kMaxPath = 256;             // with its NUL
constexpr size_t kMaxHeader = 3 * kBlock;    // a long name takes an entry of its own (GNU 'L')

// The blocks before a file's bytes. 0 when the path is too long.
size_t header(uint8_t *out, const char *path, uint32_t size, int64_t mtime);
// Zeros that fill a file's last block.
inline size_t padding(uint64_t size) { return (size_t)((kBlock - size % kBlock) % kBlock); }
constexpr size_t kEnd = 2 * kBlock;  // zeros after the last file

// Reads an archive as it arrives, in pieces of any size.
class Reader {
public:
    // Any returns false to stop (`why()` is then the sink's to know).
    struct Sink {
        virtual bool file(const char *path, uint64_t size) = 0;
        virtual bool data(const uint8_t *p, size_t n) = 0;
        virtual bool fileEnd() = 0;

    protected:
        ~Sink() = default;
    };
    explicit Reader(Sink &sink) : sink_(sink) {}
    // False once it is damaged or the sink stopped.
    bool feed(const uint8_t *p, size_t n);
    // The end mark was seen: nothing was cut off.
    bool complete() const { return zeros_ >= 2; }

private:
    bool block();
    bool nameDone();
    Sink &sink_;
    uint8_t block_[kBlock];
    size_t have_ = 0;
    uint64_t left_ = 0;   // bytes of the entry still to come
    size_t pad_ = 0;
    enum class In : uint8_t { Header, File, LongName, Pax, Skip } in_ = In::Header;
    char name_[2 * kBlock];  // a long name being read, or a pax header
    size_t nameLen_ = 0;
    char next_[kMaxPath] = {};  // the name the next entry has
    int zeros_ = 0;
    bool bad_ = false;
};

// Where a file of the archive goes on the card, in the folder a restore
// unpacks into; nothing else may be in an archive. "5herbet/…" and "Home/" with
// Documents, Journal, Sheets or Tracks. False: not a name a backup holds.
bool stagePath(const char *name, char *out, size_t len);

// The folders a backup holds and a restore puts in place: the live one, the one
// unpacked, and the name the live one gets.
struct Folder {
    const char *name;    // in the archive
    const char *live;
    const char *staged;
    const char *aside;
};
constexpr Folder kFolders[] = {
    {"5herbet", "/sd/5herbet", "/sd/5herbet.new", "/sd/5herbet before restore"},
    {"Home/Documents", "/sd/Home/Documents", "/sd/Home/.new/Documents", "/sd/Home/Documents before restore"},
    {"Home/Journal", "/sd/Home/Journal", "/sd/Home/.new/Journal", "/sd/Home/Journal before restore"},
    {"Home/Sheets", "/sd/Home/Sheets", "/sd/Home/.new/Sheets", "/sd/Home/Sheets before restore"},
    {"Home/Tracks", "/sd/Home/Tracks", "/sd/Home/.new/Tracks", "/sd/Home/Tracks before restore"},
};

}  // namespace hb::tar
