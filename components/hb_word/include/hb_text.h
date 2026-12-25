#pragma once

// The editor's text buffer (docs/apps/word.md "Pieces"). Pure: no ESP-IDF,
// no LVGL; memory from hb_json's allocator (PSRAM on the device, LESSONS E27).
//
// A document is a list of lines without their line ends: "a\nb\n" is the
// lines "a", "b", "" (so a final line end round-trips). The line-end style
// (LF or CRLF, from the first line end) is written back as found.
// Positions are (line, byte offset); a column always sits on a UTF-8 boundary.
// Every edit goes through replace(), which records it for undo.

#include <climits>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "hb_json.h"

namespace hb::word {

template <typename T>
using Vec = hb::json::Vec<T>;
using Str = std::basic_string<char, std::char_traits<char>, hb::json::Allocator<char>>;

struct Pos {
    int line = 0;
    int col = 0;  // bytes
    bool operator==(const Pos &) const = default;
    bool operator<(const Pos &o) const { return line < o.line || (line == o.line && col < o.col); }
    bool operator<=(const Pos &o) const { return !(o < *this); }
};

enum class Move : uint8_t {
    Left, Right, Up, Down,
    WordLeft, WordRight,
    LineStart,   // Home: to the first non-blank, then to column 0
    LineEnd,
    DocStart, DocEnd,
};

// Lines touched since the last takeDirty(), in the current numbering.
struct Dirty {
    int from = INT_MAX;
    int to = -1;          // inclusive
    bool lines = false;   // lines were added or removed: everything from `from` moved
    bool any() const { return to >= from || lines; }
};

class Text {
public:
    Text();

    // Replaces the whole text (no undo). `len` need not include a terminator.
    void load(const char *data, size_t len);
    // The text with its original line ends.
    Str serialize() const;
    // True when the bytes were not valid UTF-8 (the caller opens read-only).
    bool invalidUtf8() const { return m_invalid; }
    bool crlf() const { return m_crlf; }

    int lineCount() const { return (int)m_lines.size(); }
    const Str &line(int i) const { return m_lines[(size_t)i]; }
    size_t bytes() const;  // without line ends

    // ---- cursor and selection ----
    Pos cursor() const { return m_cursor; }
    Pos anchor() const { return m_anchor; }
    bool hasSelection() const { return !(m_cursor == m_anchor); }
    Pos selStart() const { return m_cursor < m_anchor ? m_cursor : m_anchor; }
    Pos selEnd() const { return m_cursor < m_anchor ? m_anchor : m_cursor; }
    Str selectedText() const;
    Str textRange(Pos a, Pos b) const;

    // Moves the cursor; `extend` keeps the anchor (selecting). Up/Down keep
    // a goal column across short lines.
    void move(Move m, bool extend);
    // Places the cursor (clamped, snapped to a character boundary).
    void moveTo(Pos p, bool extend);
    void selectAll();
    Pos clamp(Pos p) const;

    // ---- edits (all undoable) ----
    // Replaces [a, b) with `s` (which may hold '\n'); returns the end of the
    // inserted text. The cursor is not moved: callers place it.
    Pos replace(Pos a, Pos b, std::string_view s);
    // Typing: replaces the selection, or inserts at the cursor.
    void type(std::string_view s);
    // Enter; with `autoIndent` the new line copies the old one's leading blanks.
    void newline(bool autoIndent);
    void backspace();  // the selection, or the character before the cursor
    void del();        // the selection, or the character after the cursor
    // Replaces line `i` whole, as one undo step (styles, tick toggles).
    void setLine(int i, std::string_view s);

    // Successive typing merges into one undo step until a blank, a line end,
    // a cursor jump or an explicit break.
    void breakUndo() { m_merge = false; }
    bool canUndo() const { return m_undoTop > 0; }
    bool canRedo() const { return m_undoTop < (int)m_undo.size(); }
    void undo();
    void redo();
    // Starts / ends one undo step that covers several replace() calls.
    void beginGroup();
    void endGroup();

    // ---- bookkeeping ----
    uint32_t version() const { return m_version; }  // bumped by every edit
    bool modified() const { return m_version != m_savedVersion; }
    void markSaved() { m_savedVersion = m_version; }
    Dirty takeDirty();

private:
    struct Edit {
        Pos at;
        Str removed;
        Str inserted;
        Pos cursorBefore, anchorBefore;
        Pos cursorAfter, anchorAfter;
        uint32_t group = 0;
        uint8_t kind = 0;  // Kind: what later typing may merge into
    };
    enum Kind : uint8_t { kNone, kType, kBack, kDel };

    Pos rawReplace(Pos a, Pos b, std::string_view s, Str *removed);
    // Replaces and records. `placeAtEnd`: the cursor goes to the end of the
    // inserted text; otherwise cursor and anchor stay (clamped).
    Pos edit(Pos a, Pos b, std::string_view s, Kind kind, bool placeAtEnd);
    Pos endOf(Pos at, std::string_view s) const;
    void touch(int from, int to, bool lines);
    int prevChar(int line, int col) const;
    int nextChar(int line, int col) const;

    Vec<Str> m_lines;
    bool m_crlf = false;
    bool m_invalid = false;

    Pos m_cursor, m_anchor;
    int m_goalCol = -1;  // for Up/Down; -1 = the cursor's own column

    Vec<Edit> m_undo;
    int m_undoTop = 0;  // edits [0, top) are done; [top, size) can be redone
    bool m_merge = false;
    uint32_t m_group = 0;      // non-zero while a group is open
    uint32_t m_nextGroup = 1;
    int m_groupDepth = 0;

    uint32_t m_version = 0;
    uint32_t m_savedVersion = 0;
    Dirty m_dirty;
};

// UTF-8 helpers (pure).
bool validUtf8(std::string_view s);
// Bytes in the sequence that starts with `lead` (1 for a stray byte).
int utf8Len(unsigned char lead);
// Code points in s.
size_t utf8Count(std::string_view s);

}  // namespace hb::word
