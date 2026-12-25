// hb_book_text — a chapter's XHTML as text with marks (docs/apps/books.md R7).
// Pure. Read leniently: a broken chapter is still text. Styles sheets are not
// read: bold, italic and headings come from the elements only.
#pragma once

#include "hb_zip.h"

namespace hb::book {

enum class ParaKind : uint8_t { Body, H1, H2, H3, Quote, Item, Pre, Rule, Picture };

struct Para {
    uint32_t start = 0, end = 0;  // in `text`; a rule and a picture are empty but for one blank
    ParaKind kind = ParaKind::Body;
    uint8_t indent = 0;   // levels
    bool tight = false;   // follows the one before without a gap (<br>, list items, rows)
    bool centred = false;
    int32_t picture = -1; // in `pictures`
};

enum : uint8_t { kBoldMark = 1, kItalicMark = 2 };
struct Span {
    uint32_t start, end;
    uint8_t marks;
};

struct Anchor {
    Str id;
    uint32_t at;
};
struct Link {
    uint32_t start, end;
    Str href;  // entities decoded; relative to the chapter's file
};
struct Picture {
    Str href;
    Str alt;
    int32_t w = 0, h = 0;  // filled in by whoever reads the picture's header; 0: not shown
};

struct Chapter {
    static constexpr size_t kMaxText = 4 * 1024 * 1024;
    static constexpr size_t kMaxParas = 100000, kMaxSpans = 100000;
    static constexpr size_t kMaxPictures = 2000, kMaxAnchors = 20000, kMaxLinks = 5000;

    Str text;  // UTF-8, paragraphs one after another with '\n' between
    hb::json::Vec<Para> paras;
    hb::json::Vec<Span> spans;  // in order, not overlapping
    hb::json::Vec<Anchor> anchors;
    hb::json::Vec<Link> links;
    hb::json::Vec<Picture> pictures;
    bool cut = false;  // longer than the limits above: the rest is left out

    // Unsupported for UTF-16; otherwise always gives something, if only "".
    Error parse(const uint8_t *xhtml, size_t n);
    size_t paraAt(uint32_t offset) const;  // the paragraph holding it (the last one at the end)
    uint8_t marksAt(uint32_t offset, uint32_t *until) const;  // and where they change next
    // Where the id is; 0 when the chapter has none such.
    uint32_t anchorAt(std::string_view id) const;
};

// Case-blind search: `needle` (as typed) from byte `from`; npos when absent.
// Turkish: I, İ, ı and i are one letter here, so either way of typing finds
// it. `len` gets the match's bytes in the text.
size_t findText(const Str &text, std::string_view needle, size_t from, size_t *len);

// One character at s[i] (UTF-8, U+FFFD when damaged); *len its bytes (≥ 1).
uint32_t charAt(const char *s, size_t n, size_t i, int *len);

}  // namespace hb::book
