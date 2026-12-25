// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_copy_plan.h"

#include <cctype>
#include <cstdio>
#include <cstring>

#include "hb_store_names.h"

namespace hb::copyplan {

std::string_view nameOf(std::string_view path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

bool under(std::string_view path, std::string_view dir)
{
    return path.substr(0, dir.size()) == dir && (path.size() == dir.size() || path[dir.size()] == '/');
}

bool onDrive(std::string_view path) { return under(path, kDrive); }

bool allowedTarget(std::string_view path)
{
    for (size_t i = 0; i < path.size();) {  // no "." or ".." step
        size_t e = path.find('/', i);
        if (e == std::string_view::npos) e = path.size();
        const std::string_view part = path.substr(i, e - i);
        if (part == ".." || part == ".") return false;
        i = e + 1;
    }
    return onDrive(path) || under(path, hb::store::kHome);
}

bool add(Plan *p, std::string_view from, std::string_view toDir, bool dir, uint64_t size)
{
    if (p->items.size() >= kMaxItems) {
        p->tooMany = true;
        return false;
    }
    const std::string_view name = nameOf(from);
    if (from.size() >= kMaxPath || toDir.size() + 1 + name.size() >= kMaxPath) {
        p->tooLong = true;
        return false;
    }
    Item it;
    it.from.assign(from.data(), from.size());
    it.to.assign(toDir.data(), toDir.size());
    it.to += '/';
    it.to.append(name.data(), name.size());
    it.dir = dir;
    it.size = dir ? 0 : size;
    p->bytes += it.size;
    ++(dir ? p->folders : p->files);
    p->items.push_back(std::move(it));
    return true;
}

uint64_t needs(const Plan &p)
{
    constexpr uint64_t kCluster = 32 * 1024;
    uint64_t n = 0;
    for (const Item &i : p.items) n += i.dir ? kCluster : (i.size + kCluster - 1) / kCluster * kCluster;
    return n;
}

Text otherName(std::string_view name, int n)
{
    size_t dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0) dot = name.size();
    char num[16];
    snprintf(num, sizeof num, " (%d)", n);
    Text out(name.data(), dot);
    out += num;
    out.append(name.data() + dot, name.size() - dot);
    return out;
}

const char *folderFor(std::string_view name, bool dir)
{
    static constexpr struct {
        const char *ext, *folder;
    } kTypes[] = {
        {"img", hb::store::kMaps},      {"bin", hb::store::kMaps},      {"gpx", hb::store::kTracks},
        {"jpg", hb::store::kPictures},  {"jpeg", hb::store::kPictures}, {"png", hb::store::kPictures},
        {"bmp", hb::store::kPictures},  {"mp3", hb::store::kMusic},     {"m4a", hb::store::kMusic},
        {"flac", hb::store::kMusic},    {"wav", hb::store::kMusic},
        {"md", hb::store::kDocuments},  {"txt", hb::store::kDocuments}, {"csv", hb::store::kSheets},
        {"epub", hb::store::kBooks},    {"pdf", hb::store::kBooks},
    };
    const size_t dot = name.rfind('.');
    if (dir || dot == std::string_view::npos) return hb::store::kDownloads;
    const std::string_view ext = name.substr(dot + 1);
    for (const auto &t : kTypes) {
        if (ext.size() != strlen(t.ext)) continue;
        size_t i = 0;
        while (i < ext.size() && tolower((unsigned char)ext[i]) == t.ext[i]) ++i;
        if (i == ext.size()) return t.folder;
    }
    return hb::store::kDownloads;
}

void sizeText(uint64_t b, char *buf, size_t n)
{
    if (b < 1024 * 1024) snprintf(buf, n, "%u KB", (unsigned)((b + 1023) / 1024));
    else if (b < 1024ull * 1024 * 1024) snprintf(buf, n, "%u MB", (unsigned)((b + 512 * 1024) >> 20));
    else snprintf(buf, n, "%u.%u GB", (unsigned)(b >> 30), (unsigned)(((b >> 20) & 1023) * 10 / 1024));
}

void progressText(char *buf, size_t n, std::string_view name, bool toCard, uint64_t done, uint64_t bytes,
                  uint32_t elapsedMs)
{
    char a[16], b[16], left[24] = "";
    sizeText(done, a, sizeof a);
    sizeText(bytes, b, sizeof b);
    // An estimate only once it means something.
    if (elapsedMs >= 3000 && done > 0 && done < bytes) {
        const uint64_t s = (bytes - done) * elapsedMs / done / 1000;
        if (s < 60) snprintf(left, sizeof left, ", %u s left", (unsigned)s + 1);
        else snprintf(left, sizeof left, ", %u min left", (unsigned)((s + 30) / 60));
    }
    snprintf(buf, n, "Copying %.*s to the %s - %s of %s%s", (int)(name.size() > 60 ? 60 : name.size()), name.data(),
             toCard ? "card" : "USB drive", a, b, left);
}

}  // namespace hb::copyplan
