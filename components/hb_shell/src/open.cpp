// The file-type registry (hb_open.h). Pure.

#include "hb_open.h"

#include <cstdio>
#include <cstring>

namespace hb::open {

namespace {

Handler s_handlers[kMaxHandlers];
int s_count = 0;

std::string_view extOf(std::string_view name)
{
    const size_t slash = name.find_last_of('/');
    if (slash != std::string_view::npos) name = name.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot == std::string_view::npos || dot == 0) return std::string_view();
    return name.substr(dot + 1);
}

bool eqLower(std::string_view ext, const char *e)
{
    if (ext.size() != strlen(e)) return false;
    for (size_t i = 0; i < ext.size(); ++i) {
        char c = ext[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c | 0x20);
        if (c != e[i]) return false;
    }
    return true;
}

struct KindExts {
    Kind kind;
    const char *exts[24];
};
const KindExts kKinds[] = {
    {Kind::Document, {"md", "markdown", "txt", "text", "rtf", "doc", "docx", "odt", "pdf"}},
    {Kind::Text, {"c", "h", "cpp", "hpp", "cc", "ino", "py", "js", "ts", "json", "sh", "bash", "ini", "toml", "conf",
                  "cfg", "yml", "yaml", "csv", "xml", "html", "css", "log"}},
    {Kind::Image, {"png", "jpg", "jpeg", "bmp", "gif", "webp", "svg"}},
    {Kind::Audio, {"mp3", "m4a", "aac", "wav", "flac", "ogg", "opus"}},
    {Kind::Video, {"mp4", "mkv", "avi", "mov", "mjpeg"}},
    {Kind::Book, {"epub", "fb2", "mobi", "azw3"}},
    {Kind::Archive, {"zip", "tar", "gz", "7z", "bin"}},
};

}  // namespace

Kind kindOf(std::string_view name, bool dir)
{
    if (dir) return Kind::Folder;
    const std::string_view ext = extOf(name);
    if (ext.empty()) return Kind::Other;
    for (const KindExts &k : kKinds)
        for (const char *e : k.exts)
            if (e != nullptr && eqLower(ext, e)) return k.kind;
    return Kind::Other;
}

const char *kindName(Kind k)
{
    switch (k) {
        case Kind::Folder: return "Folder";
        case Kind::Text: return "Text";
        case Kind::Document: return "Document";
        case Kind::Image: return "Picture";
        case Kind::Audio: return "Music";
        case Kind::Video: return "Video";
        case Kind::Book: return "Book";
        case Kind::Archive: return "Archive";
        case Kind::Other: break;
    }
    return "File";
}

uint64_t maxBytes(Kind k)
{
    constexpr uint64_t MB = 1024 * 1024;
    switch (k) {
        case Kind::Text:
        case Kind::Document: return 4 * MB;
        case Kind::Image: return 32 * MB;
        case Kind::Book: return 64 * MB;
        case Kind::Archive: return 64 * MB;
        case Kind::Audio:
        case Kind::Video: return 0;
        default: return 4 * MB;  // unknown kinds open as text, if at all
    }
}

static const char *plural(Kind k)
{
    switch (k) {
        case Kind::Text: return "text files";
        case Kind::Document: return "documents";
        case Kind::Image: return "pictures";
        case Kind::Book: return "books";
        case Kind::Archive: return "archives";
        default: return "files of this kind";
    }
}

bool admit(std::string_view name, uint64_t bytes, char *why, size_t whyLen)
{
    const Kind k = kindOf(name);
    const uint64_t max = maxBytes(k);
    if (max == 0 || bytes <= max) return true;
    if (why != nullptr && whyLen > 0) {
        const unsigned mb = (unsigned)((bytes + 1024 * 1024 - 1) / (1024 * 1024));
        snprintf(why, whyLen, "Too large to open: %u MB - %s up to %u MB", mb, plural(k),
                 (unsigned)(max / (1024 * 1024)));
    }
    return false;
}

bool registerHandler(const Handler &h)
{
    if (s_count >= kMaxHandlers) return false;
    s_handlers[s_count++] = h;
    return true;
}

void clearHandlers() { s_count = 0; }

int handlersFor(std::string_view name, const Handler **out, int max)
{
    const std::string_view ext = extOf(name);
    if (ext.empty()) return 0;
    int n = 0;
    for (int i = 0; i < s_count && n < max; ++i) {
        const Handler &h = s_handlers[i];
        for (int k = 0; k < h.extCount; ++k) {
            if (eqLower(ext, h.exts[k])) {
                out[n++] = &h;
                break;
            }
        }
    }
    return n;
}

const Handler *handlerFor(std::string_view name)
{
    const Handler *h = nullptr;
    return handlersFor(name, &h, 1) == 1 ? h : nullptr;
}

void releaseAll(const char *path)
{
    for (int i = 0; i < s_count; ++i)
        if (s_handlers[i].release != nullptr) s_handlers[i].release(path);
}

}  // namespace hb::open
