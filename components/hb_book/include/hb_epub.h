// hb_epub — an EPUB 2 or 3's structure (docs/apps/books.md §2): title, author,
// the reading order, the contents, copy protection. Pure.
#pragma once

#include "hb_zip.h"

namespace hb::book {

struct Spine {
    int entry = -1;     // in the zip
    uint32_t size = 0;  // unpacked bytes: its share of the book
};

struct TocItem {
    Str title;
    Str anchor;        // the id in the chapter; "" its start
    int chapter = -1;  // in `spine`
    uint8_t depth = 0;
};

struct Epub {
    static constexpr size_t kMaxChapters = 5000, kMaxToc = 5000;
    static constexpr size_t kMaxPart = 8 * 1024 * 1024;  // one chapter or structure file

    Zip zip;
    Str title, author, language, id;
    hb::json::Vec<Spine> spine;
    hb::json::Vec<TocItem> toc;

    // Everything but the chapters' text. A missing or broken contents list is
    // not an error (toc stays empty).
    Error open(const Source &src, uint64_t fileSize);
    // Where in the book, 0–1000: chapter `c`, `part` of `whole` through it.
    int permille(int c, uint32_t part, uint32_t whole) const;
    // The other way: the chapter, and how far through it (0–1000).
    int atPermille(int pm, int *within) const;
    // The chapter an entry is, -1 when it is not in the reading order.
    int chapterOf(int entry) const;
};

// `href` (percent-decoded, "." and ".." resolved, the fragment split off)
// seen from the file `from`; "" when it leaves the archive or has a scheme.
Str resolve(std::string_view from, std::string_view href, Str *fragment);

}  // namespace hb::book
