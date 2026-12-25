// hb_feed — RSS 2.0 / RSS 1.0 (RDF) / Atom / OPML parsing, our own (no XML
// library in ESP-IDF: DECISIONS 2026-10-17; docs/apps/feeds.md; LESSONS 51).
//
// Pure: no allocation, no I/O. The caller gives the whole document and one
// scratch buffer (kScratchBytes, PSRAM on the device). parse() first checks
// the whole document and only then hands out what it holds, so a broken feed
// delivers nothing at all (all-or-nothing, R1).
//
// Strings handed to a sink point into the scratch buffer and are valid only
// during that call. They are UTF-8 (ISO-8859-1 / windows-1252 documents are
// converted), never null (empty when absent).
#pragma once

#include <cstddef>
#include <cstdint>

namespace hb::feed {

enum class Kind : uint8_t { Rss, Atom, Opml };

enum class Result : uint8_t {
    Ok,
    NotXml,    // not text we can read (empty, UTF-16, binary)
    NotFeed,   // well-formed, but the root is not rss / RDF / feed / opml (an HTML page)
    Broken,    // not well-formed: an unclosed or mismatched tag, a cut document
    TooDeep,   // nesting deeper than kMaxDepth
    BadArgs,   // null document or scratch smaller than kScratchBytes
};

// Field caps (bytes, UTF-8, before the terminator). Longer values are cut at
// a character boundary; text is cut at a paragraph with "…" (feeds.md §6).
constexpr size_t kMaxTitle = 512;
constexpr size_t kMaxUrl = 1024;
constexpr size_t kMaxAuthor = 256;
constexpr size_t kMaxText = 64 * 1024;
constexpr size_t kMaxRaw = 192 * 1024;  // an item's HTML before it becomes text
constexpr int kMaxDepth = 64;
constexpr size_t kScratchBytes = 320 * 1024;

struct Channel {
    Kind kind;
    const char *title;
    const char *link;  // the site, not the feed
};

struct Item {
    const char *id;     // guid / Atom id; else the link; else "h" + a hash of title and date
    const char *title;  // one line, HTML reduced to text
    const char *link;
    const char *author;
    const char *text;   // the content (or the summary), HTML reduced to text
    int64_t dateUtc;    // seconds since the epoch, UTC
    bool hasDate;
    const char *enclosureUrl;  // podcasts; empty when none
    const char *enclosureType;
    int64_t enclosureLength;   // bytes; 0 when not given
};

struct Outline {  // OPML: one subscription
    const char *title;
    const char *xmlUrl;
};

struct Sink {
    void *ctx = nullptr;
    void (*channel)(void *ctx, const Channel &) = nullptr;  // once, before any item
    void (*item)(void *ctx, const Item &) = nullptr;
    void (*outline)(void *ctx, const Outline &) = nullptr;
};

Result parse(const char *doc, size_t len, char *scratch, size_t scratchLen, const Sink &sink);

const char *resultText(Result r);  // a sentence for the user

// --- parts, exposed for tests and for other callers -------------------------

// HTML → plain text: blocks become paragraph breaks, <br> a line break,
// <li> "• ", <script>/<style> dropped with their text, entities decoded,
// whitespace collapsed. oneLine: every break becomes a space. Returns the
// length written (out is always terminated when outLen > 0); a cut text ends
// at a paragraph (when one is in the last half) with "…".
size_t htmlToText(const char *html, size_t len, char *out, size_t outLen, bool oneLine);

// One entity at s ('&' first). Writes its UTF-8 to out (≥ 4 bytes) and
// returns the bytes consumed, or 0 when it is not an entity we know (kept as
// written, R3).
size_t decodeEntity(const char *s, size_t len, char *out, size_t *outBytes);

// RFC 822 (RSS: "Sun, 20 Dec 2026 14:05:00 +0300", two-digit years, zone
// names) and RFC 3339 (Atom: "2026-12-20T14:05:00.5+03:00").
bool parseRfc822(const char *s, int64_t *utc);
bool parseRfc3339(const char *s, int64_t *utc);
bool parseDate(const char *s, int64_t *utc);  // either

}  // namespace hb::feed
