// hb_book_pages — a chapter's text as lines and pages (docs/apps/books.md
// R4–R6). Pure: letter widths, line heights and picture sizes are the caller's.
#pragma once

#include "hb_book_text.h"

namespace hb::book {

enum class Face : uint8_t { Regular, Bold, Italic, H1, H2, H3, Mono, Count };

struct Metrics {
    void *ctx = nullptr;
    int (*advance)(void *ctx, Face f, uint32_t cp) = nullptr;
    int lineHeight[(int)Face::Count] = {};
    int width = 0, height = 0;  // the page
    int indent = 0;             // one level
    int gap = 0;                // between paragraphs
};

// The face of a letter: its paragraph's, or its marks' in running text.
Face faceOf(ParaKind k, uint8_t marks);

struct Line {
    uint32_t start = 0, end = 0;  // a trailing blank is left out
    uint32_t para = 0;
    int x = 0, y = 0, w = 0, h = 0;
};

using PageStarts = hb::json::Vec<uint32_t>;  // each page's first offset; never empty

// Splits the chapter. `stop` (may be null) is asked now and then: true gives up
// and returns false.
bool paginate(const Chapter &c, const Metrics &m, PageStarts &out, bool (*stop)(void *) = nullptr, void *ctx = nullptr);

// The lines of the page starting at `start` (one of paginate()'s). Returns
// where the next page starts, the text's end after the last.
uint32_t layoutPage(const Chapter &c, const Metrics &m, uint32_t start, hb::json::Vec<Line> &out);

// The page holding `offset`.
size_t pageOf(const PageStarts &p, uint32_t offset);

// A picture's size on a page: whole, never above its own size.
void fitPicture(int w, int h, int maxW, int maxH, int *outW, int *outH);

}  // namespace hb::book
