#pragma once

// hb_term — what a terminal shows: a grid of cells fed with a host's bytes
// (an xterm subset: docs/apps/ssh.md R1-R3), with scrollback. Pure: no
// ESP-IDF, no LVGL (tests/test_term.cpp). The view draws the cells and sends
// takeReply() back to the host.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "hb_json.h"

namespace hb::term {

enum Attr : uint8_t { kBold = 1, kUnderline = 2, kReverse = 4, kFaint = 8 };

struct Cell {
    uint32_t cp = ' ';
    uint8_t fg = 0, bg = 0;  // 0: the default; 1-8: black, red, green, yellow, blue, magenta, cyan, white
    uint8_t attr = 0;
    uint8_t pad = 0;
    bool operator==(const Cell &) const = default;
};

constexpr int kMaxCols = 160, kMaxRows = 60;
constexpr int kScrollback = 2000;

class Term {
public:
    Term(int cols, int rows, int scrollback = kScrollback);

    void feed(std::string_view bytes);
    void resize(int cols, int rows);  // kept: what is there, cut at the right edge
    void reset();

    int cols() const { return cols_; }
    int rows() const { return rows_; }
    // Row `y` of the screen, `back` lines scrolled back (0 = live). cols() cells.
    const Cell *line(int y, int back = 0) const;
    int scrolledLines() const { return kept_; }  // how far back there is

    int cursorX() const { return x_ < cols_ ? x_ : cols_ - 1; }
    int cursorY() const { return y_; }
    bool cursorVisible() const { return cursor_; }
    bool appCursorKeys() const { return appKeys_; }
    bool bracketedPaste() const { return bracketed_; }
    bool alternate() const { return alt_; }

    // Rows changed since the last call: a bit per row. Everything after a scroll.
    uint64_t takeDirty();
    bool takeBell();
    // What the host asked and expects back (cursor position, terminal type).
    std::string takeReply();

private:
    struct Saved {
        int x = 0, y = 0;
        Cell pen;
        bool origin = false, graphics = false;
    };
    using Cells = hb::json::Vec<Cell>;

    Cell *at(int y) { return &(alt_ ? altCells_ : cells_)[(size_t)(rowIndex(y) * cols_)]; }
    int rowIndex(int y) const { return alt_ ? y : (top_ + y) % total_; }
    void put(uint32_t cp);
    void newline();
    void scrollUp(int n);
    void scrollDown(int n);
    void eraseCells(int y, int from, int to);
    void control(uint8_t c);
    void escape(uint8_t c);
    void csi(uint8_t c);
    void sgr();
    void mode(bool on);
    void setAlt(bool on);
    void save() { saved_[alt_] = {x_, y_, pen_, origin_, graphics_}; }
    void restore();
    void moveTo(int x, int y);
    int arg(int i, int def) const { return i < args_ && arg_[i] > 0 ? arg_[i] : def; }
    void dirty(int y) { dirty_ |= 1ull << y; }
    void dirtyAll() { dirty_ = ~0ull; }

    int cols_, rows_, scrollback_;
    int total_;          // rows of cells_: the screen and the scrollback, a ring
    int top_ = 0;        // the ring row of screen row 0
    int kept_ = 0;       // scrollback rows filled
    Cells cells_, altCells_;
    bool alt_ = false;
    int x_ = 0, y_ = 0;  // x_ == cols_: the next letter wraps
    int first_ = 0, last_;  // the scrolling region
    Cell pen_;
    Saved saved_[2];
    bool wrap_ = true, origin_ = false, cursor_ = true, appKeys_ = false, bracketed_ = false, insert_ = false;
    bool graphics_ = false;  // G0 is the line drawing set
    bool bell_ = false;
    uint64_t dirty_ = ~0ull;
    std::string reply_;
    uint32_t last_cp_ = ' ';

    enum class State : uint8_t { Ground, Escape, EscapeSkip, Charset, Csi, Str, StrEsc } state_ = State::Ground;
    int arg_[16] = {};
    int args_ = 0;
    char mark_ = 0;      // '?', '>', '=' or '!' after CSI
    bool odd_ = false;   // an intermediate byte: not one of ours
    uint32_t utf_ = 0;
    int utfLeft_ = 0;
};

}  // namespace hb::term
