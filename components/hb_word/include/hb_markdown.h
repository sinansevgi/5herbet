#pragma once

// Markdown, as Word's document mode draws it (docs/apps/word.md "Document
// mode"): GitHub/Obsidian-flavoured, only what Markdown can store. Pure.
//
// classify() gives a line's block style and the length of its leading markup
// ("## ", "- [ ] ", "> "); a fenced code block is carried from line to line in
// MdState. spans() splits a line into runs with style bits; runs with kMarkup
// or kHidden are the syntax the document mode hides off the cursor's line.

#include <cstdint>
#include <string_view>

#include "hb_text.h"

namespace hb::word {

enum class Block : uint8_t {
    Blank,
    Body,
    H1, H2, H3, H4, H5, H6,
    Bullet,     // "- ", "* ", "+ "
    Numbered,   // "1. ", "1) "
    Check,      // "- [ ] "
    Checked,    // "- [x] "
    Quote,      // "> "
    Fence,      // a ``` or ~~~ line (opening or closing)
    Code,       // inside a fence
    Rule,       // ---, ***, ___
    Table,      // | a | b |
};

struct MdState {
    char fence = 0;        // '`' or '~' while inside a fenced block
    uint8_t fenceLen = 0;
    bool operator==(const MdState &) const = default;
};

struct LineInfo {
    Block block = Block::Body;
    uint8_t indent = 0;     // leading blanks (spaces; a tab counts 4) before the marker
    uint16_t prefix = 0;    // bytes of leading markup, indent included
    int number = 0;         // Numbered: the number written
    bool heading() const { return block >= Block::H1 && block <= Block::H6; }
    bool listItem() const
    {
        return block == Block::Bullet || block == Block::Numbered || block == Block::Check ||
               block == Block::Checked;
    }
};

// Classifies `line` and advances `st` past it.
LineInfo classify(std::string_view line, MdState &st);

enum Style : uint8_t {
    kBold = 1 << 0,
    kItalic = 1 << 1,
    kStrike = 1 << 2,
    kCode = 1 << 3,     // `inline code`
    kLink = 1 << 4,     // [text](url) — the text
    kWiki = 1 << 5,     // [[name]]
    kMarkup = 1 << 6,   // syntax: hidden in document mode off the cursor's line
    kHidden = 1 << 7,   // never drawn in document mode (the to-do anchor)
};

struct Span {
    uint16_t start = 0;
    uint16_t end = 0;  // exclusive, bytes
    uint8_t style = 0;
};

// Inline runs covering the whole line (prefix included, as kMarkup).
// Lines inside a fence come back as one run. Lines longer than 65535 bytes
// are one plain run.
void spans(std::string_view line, const LineInfo &info, Vec<Span> &out);

// Headings, for the outline view.
struct Heading {
    int line = 0;
    int level = 1;  // 1..6
};
void outline(const Text &t, Vec<Heading> &out);

// Folding in the outline list (docs/apps/word.md "Outline"). `folded[i]` is
// set for each heading whose sub-headings are hidden.
// True when heading i has sub-headings (the next heading is deeper).
bool outlineHasChildren(const Vec<Heading> &heads, int i);
// The nearest heading above i that is shallower, or -1.
int outlineParent(const Vec<Heading> &heads, int i);
// The indices of the headings to list: every heading not under a folded one.
void outlineRows(const Vec<Heading> &heads, const Vec<uint8_t> &folded, Vec<int> &out);

// The heading's text without its markup ("## Plan #" -> "Plan").
std::string_view headingText(std::string_view line);

// Words in the text, skipping markup and to-do anchors.
size_t wordCount(const Text &t);

// The prefix a style puts on a line, for the Styles menu: Body strips any
// prefix; lists keep the indent. Returns the new line.
Str restyle(std::string_view line, Block to);

// Continues a list on Enter: "- [x] a" -> "- [ ] ", "3. a" -> "4. ", "> a" -> "> ".
// Empty when the line is not a list item or quote (or the item is empty,
// which ends the list: the caller then clears the line instead).
Str continuation(std::string_view line);

}  // namespace hb::word
