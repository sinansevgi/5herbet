#pragma once

// hb_open — which app opens which file (DECISIONS 2026-10-18 "Home folder and
// opening files"). Apps register handlers through main's wiring; Files (and
// anyone else) asks for the handler of a name and calls it — so an image
// viewer, the music player or an e-reader plug in later with no change to
// Files. Pure: no LVGL, no ESP-IDF (tests/ compiles it).

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace hb::open {

// What a file is, by extension — for its icon and Kind column, and to say
// "no app opens pictures yet" before any viewer exists.
enum class Kind : uint8_t { Folder, Text, Document, Image, Audio, Video, Book, Archive, Other };
Kind kindOf(std::string_view name, bool dir = false);
const char *kindName(Kind k);  // "Text", "Picture", "Music", …

// The largest file of a kind any app is asked to open (DECISIONS 2026-10-18
// "guardrails"); 0 = no limit (streamed: music, video). Apps still check
// their own content limits (pixels, memory) after reading the header.
uint64_t maxBytes(Kind k);
// True when a file of `bytes` may be handed to an app; otherwise `why`
// receives a sentence for the user ("Too large to open: 41 MB — pictures up
// to 32 MB").
bool admit(std::string_view name, uint64_t bytes, char *why, size_t whyLen);

struct Handler {
    const char *appId;           // "word"
    const char *verb;            // "Open in Word" (Open with… lists these)
    const char *const *exts;     // lower case, no dot: {"md", "txt", …}
    int extCount;
    // Opens `path` (absolute) in the app; `readOnly` for files that belong to
    // the stores. The handler switches to its app.
    void (*open)(const char *path, bool readOnly);
    // Before a file or folder at `path` is renamed, moved or deleted: let go
    // of anything open at or below it (save and close). May be nullptr.
    void (*release)(const char *path);
};

constexpr int kMaxHandlers = 16;
// Registered at boot by main (before the shell starts). False when full.
bool registerHandler(const Handler &h);
void clearHandlers();  // tests

// The handlers that open `name`, in registration order (the first is the
// default). Returns the count, at most `max`.
int handlersFor(std::string_view name, const Handler **out, int max);
const Handler *handlerFor(std::string_view name);  // the default, or nullptr
// Every handler's release(path).
void releaseAll(const char *path);

}  // namespace hb::open
