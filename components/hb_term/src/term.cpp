// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_term.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace hb::term {

Term::Term(int cols, int rows, int scrollback)
    : cols_(std::clamp(cols, 2, kMaxCols)), rows_(std::clamp(rows, 2, kMaxRows)), scrollback_(std::max(0, scrollback)),
      total_(rows_ + scrollback_), cells_((size_t)(total_ * cols_)), altCells_((size_t)(rows_ * cols_)), last_(rows_ - 1)
{
}

void Term::reset() { *this = Term(cols_, rows_, scrollback_); }

const Cell *Term::line(int y, int back) const
{
    if (alt_) return &altCells_[(size_t)(y * cols_)];
    back = std::clamp(back, 0, kept_);
    return &cells_[(size_t)(((top_ + y - back + total_) % total_) * cols_)];
}

void Term::resize(int cols, int rows)
{
    cols = std::clamp(cols, 2, kMaxCols);
    rows = std::clamp(rows, 2, kMaxRows);
    if (cols == cols_ && rows == rows_) return;
    const bool alt = alt_;
    alt_ = false;
    const int cursor = alt ? saved_[0].y : y_;
    // The cursor's row stays on the screen: rows above it go to the scrollback.
    const int up = std::max(0, cursor - rows + 1);
    Term next(cols, rows, scrollback_);
    const int keep = std::min(kept_ + up, scrollback_);
    next.kept_ = keep;
    const int copy = std::min(cols, cols_);
    for (int y = -keep; y < rows; ++y) {
        const int from = y + up;
        if (from >= rows_) break;
        const Cell *src = &cells_[(size_t)(((top_ + from + total_) % total_) * cols_)];
        std::copy(src, src + copy, &next.cells_[(size_t)(((y + next.total_) % next.total_) * cols)]);
    }
    if (alt)
        for (int y = 0; y < std::min(rows, rows_); ++y)
            std::copy(&altCells_[(size_t)(y * cols_)], &altCells_[(size_t)(y * cols_)] + copy, &next.altCells_[(size_t)(y * cols)]);
    cells_ = std::move(next.cells_);
    altCells_ = std::move(next.altCells_);
    cols_ = cols;
    rows_ = rows;
    total_ = next.total_;
    top_ = 0;
    kept_ = keep;
    first_ = 0;
    last_ = rows - 1;
    saved_[0].y = std::clamp(saved_[0].y - up, 0, rows - 1);
    saved_[0].x = std::min(saved_[0].x, cols - 1);
    y_ = std::clamp(alt ? y_ : y_ - up, 0, rows - 1);
    x_ = std::min(x_, cols - 1);
    alt_ = alt;
    dirtyAll();
}

uint64_t Term::takeDirty()
{
    const uint64_t d = dirty_;
    dirty_ = 0;
    return d;
}
bool Term::takeBell()
{
    const bool b = bell_;
    bell_ = false;
    return b;
}
std::string Term::takeReply()
{
    std::string r;
    r.swap(reply_);
    return r;
}

// ---- the grid -------------------------------------------------------------------

void Term::eraseCells(int y, int from, int to)
{
    from = std::clamp(from, 0, cols_);
    to = std::clamp(to, from, cols_);
    Cell blank;
    blank.bg = pen_.bg;
    std::fill(at(y) + from, at(y) + to, blank);
    dirty(y);
}

void Term::scrollUp(int n)
{
    n = std::min(n, last_ - first_ + 1);
    for (int i = 0; i < n; ++i) {
        if (!alt_ && first_ == 0 && last_ == rows_ - 1) {
            top_ = (top_ + 1) % total_;  // the first row becomes scrollback
            kept_ = std::min(kept_ + 1, scrollback_);
        } else {
            for (int y = first_; y < last_; ++y) std::copy(at(y + 1), at(y + 1) + cols_, at(y));
        }
        eraseCells(last_, 0, cols_);
    }
    dirtyAll();
}

void Term::scrollDown(int n)
{
    n = std::min(n, last_ - first_ + 1);
    for (int i = 0; i < n; ++i) {
        for (int y = last_; y > first_; --y) std::copy(at(y - 1), at(y - 1) + cols_, at(y));
        eraseCells(first_, 0, cols_);
    }
    dirtyAll();
}

void Term::newline()
{
    if (y_ == last_) scrollUp(1);
    else if (y_ < rows_ - 1) dirty(y_), ++y_, dirty(y_);
}

void Term::moveTo(int x, int y)
{
    dirty(y_);
    const int lo = origin_ ? first_ : 0, hi = origin_ ? last_ : rows_ - 1;
    x_ = std::clamp(x, 0, cols_ - 1);
    y_ = std::clamp(y, lo, hi);
    dirty(y_);
}

void Term::put(uint32_t cp)
{
    // Marks that sit on the letter before: not drawn, and no column of their own.
    if ((cp >= 0x300 && cp <= 0x36F) || (cp >= 0x200B && cp <= 0x200F) || (cp >= 0xFE00 && cp <= 0xFE0F)) return;
    if (graphics_ && cp >= 0x60 && cp <= 0x7E) {
        static constexpr uint16_t kLines[] = {0x25C6, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0xB0,   0xB1,
                                              0x2424, 0x240B, 0x2518, 0x2510, 0x250C, 0x2514, 0x253C, 0x23BA,
                                              0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524, 0x2534, 0x252C,
                                              0x2502, 0x2264, 0x2265, 0x3C0,  0x2260, 0xA3,   0xB7};
        cp = kLines[cp - 0x60];
    }
    if (x_ >= cols_) {
        if (wrap_) {
            newline();
            x_ = 0;
        } else {
            x_ = cols_ - 1;
        }
    }
    Cell *row = at(y_);
    if (insert_) std::copy_backward(row + x_, row + cols_ - 1, row + cols_);
    row[x_] = pen_;
    row[x_].cp = cp;
    last_cp_ = cp;
    ++x_;
    dirty(y_);
}

void Term::setAlt(bool on)
{
    if (on == alt_) return;
    if (on) save();
    alt_ = on;
    first_ = 0;
    last_ = rows_ - 1;
    if (on) std::fill(altCells_.begin(), altCells_.end(), Cell());
    else restore();
    dirtyAll();
}

void Term::restore()
{
    const Saved &s = saved_[alt_];
    pen_ = s.pen;
    origin_ = s.origin;
    graphics_ = s.graphics;
    dirty(y_);
    x_ = std::clamp(s.x, 0, cols_ - 1);
    y_ = std::clamp(s.y, 0, rows_ - 1);
    dirty(y_);
}

// ---- the bytes --------------------------------------------------------------------

void Term::control(uint8_t c)
{
    switch (c) {
        case 7: bell_ = true; break;
        case 8:
            if (x_ >= cols_) x_ = cols_ - 1;
            if (x_ > 0) --x_;
            dirty(y_);
            break;
        case 9:
            x_ = std::min(cols_ - 1, (x_ / 8 + 1) * 8);
            dirty(y_);
            break;
        case 10:
        case 11:
        case 12: newline(); break;
        case 13:
            x_ = 0;
            dirty(y_);
            break;
        default: break;
    }
}

void Term::escape(uint8_t c)
{
    state_ = State::Ground;
    switch (c) {
        case '[':
            state_ = State::Csi;
            args_ = 0;
            memset(arg_, 0, sizeof arg_);
            mark_ = 0;
            odd_ = false;
            break;
        case ']':  // a title and the like: skipped to its end
        case 'P':
        case 'X':
        case '^':
        case '_': state_ = State::Str; break;
        case '(': state_ = State::Charset; break;
        case ')':
        case '*':
        case '+':
        case '#':
        case '%':
        case ' ': state_ = State::EscapeSkip; break;
        case '7': save(); break;
        case '8': restore(); break;
        case 'D': newline(); break;
        case 'E':
            x_ = 0;
            newline();
            break;
        case 'M':
            if (y_ == first_) scrollDown(1);
            else if (y_ > 0) dirty(y_), --y_, dirty(y_);
            break;
        case 'c': reset(); break;
        default: break;  // '=' and '>' (the keypad's mode) among them
    }
}

void Term::sgr()
{
    if (args_ == 0) args_ = 1;
    for (int i = 0; i < args_; ++i) {
        const int a = arg_[i];
        if (a == 0) pen_ = Cell();
        else if (a == 1) pen_.attr |= kBold;
        else if (a == 2) pen_.attr |= kFaint;
        else if (a == 4) pen_.attr |= kUnderline;
        else if (a == 7) pen_.attr |= kReverse;
        else if (a == 22) pen_.attr &= (uint8_t)~(kBold | kFaint);
        else if (a == 24) pen_.attr &= (uint8_t)~kUnderline;
        else if (a == 27) pen_.attr &= (uint8_t)~kReverse;
        else if (a >= 30 && a <= 37) pen_.fg = (uint8_t)(a - 29);
        else if (a == 39) pen_.fg = 0;
        else if (a >= 40 && a <= 47) pen_.bg = (uint8_t)(a - 39);
        else if (a == 49) pen_.bg = 0;
        else if (a >= 90 && a <= 97) pen_.fg = (uint8_t)(a - 89);
        else if (a >= 100 && a <= 107) pen_.bg = (uint8_t)(a - 99);
        else if (a == 38 || a == 48) {  // 256 colours or RGB: the nearest of the eight
            uint8_t to = 0;
            if (i + 2 < args_ && arg_[i + 1] == 5) {
                const int n = arg_[i + 2];
                if (n < 16) to = (uint8_t)(n % 8 + 1);
                else if (n >= 232) to = n < 244 ? 1 : 8;
                else {
                    const int r = (n - 16) / 36, g = (n - 16) / 6 % 6, b = (n - 16) % 6;
                    to = (uint8_t)(1 + (r > 2) + 2 * (g > 2) + 4 * (b > 2));
                }
                i += 2;
            } else if (i + 4 < args_ && arg_[i + 1] == 2) {
                to = (uint8_t)(1 + (arg_[i + 2] > 127) + 2 * (arg_[i + 3] > 127) + 4 * (arg_[i + 4] > 127));
                i += 4;
            } else {
                return;
            }
            (a == 38 ? pen_.fg : pen_.bg) = to;
        }
    }
}

void Term::mode(bool on)
{
    for (int i = 0; i < args_; ++i) {
        const int a = arg_[i];
        if (mark_ == 0) {
            if (a == 4) insert_ = on;
            continue;
        }
        if (mark_ != '?') continue;
        switch (a) {
            case 1: appKeys_ = on; break;
            case 6:
                origin_ = on;
                moveTo(0, on ? first_ : 0);
                break;
            case 7: wrap_ = on; break;
            case 25:
                cursor_ = on;
                dirty(y_);
                break;
            case 47:
            case 1047:
            case 1049: setAlt(on); break;
            case 1048: on ? save() : restore(); break;
            case 2004: bracketed_ = on; break;
            default: break;
        }
    }
}

void Term::csi(uint8_t c)
{
    const int n = arg(0, 1);
    if (c == 'h' || c == 'l') return mode(c == 'h');
    if (mark_ == '>' && c == 'c') {
        reply_ += "\x1b[>0;0;0c";
        return;
    }
    if (mark_ != 0 || odd_) return;  // private forms we do not know
    if (x_ >= cols_ && c != 'm' && c != 'n') x_ = cols_ - 1;
    Cell *row = at(y_);
    switch (c) {
        case 'A': moveTo(x_, std::max(y_ - n, y_ >= first_ ? first_ : 0)); break;
        case 'B':
        case 'e': moveTo(x_, std::min(y_ + n, y_ <= last_ ? last_ : rows_ - 1)); break;
        case 'C':
        case 'a': moveTo(x_ + n, y_); break;
        case 'D': moveTo(x_ - n, y_); break;
        case 'E': moveTo(0, std::min(y_ + n, y_ <= last_ ? last_ : rows_ - 1)); break;
        case 'F': moveTo(0, std::max(y_ - n, y_ >= first_ ? first_ : 0)); break;
        case 'G':
        case '`': moveTo(n - 1, y_); break;
        case 'd': moveTo(x_, n - 1 + (origin_ ? first_ : 0)); break;
        case 'H':
        case 'f': moveTo(arg(1, 1) - 1, n - 1 + (origin_ ? first_ : 0)); break;
        case 'J': {
            const int how = arg(0, 0);
            if (how == 0) eraseCells(y_, x_, cols_);
            if (how == 1) eraseCells(y_, 0, x_ + 1);
            for (int y = 0; y < rows_; ++y)
                if ((how == 0 && y > y_) || (how == 1 && y < y_) || how == 2) eraseCells(y, 0, cols_);
            if (how == 3) kept_ = 0;
            break;
        }
        case 'K': {
            const int how = arg(0, 0);
            eraseCells(y_, how == 0 ? x_ : 0, how == 1 ? x_ + 1 : cols_);
            break;
        }
        case 'L':
        case 'M':
            if (y_ >= first_ && y_ <= last_) {
                const int top = first_;
                first_ = y_;
                // Lines deleted in the middle are not scrollback.
                if (c == 'L') scrollDown(n);
                else {
                    const int count = std::min(n, last_ - y_ + 1);
                    for (int y = y_; y + count <= last_; ++y) std::copy(at(y + count), at(y + count) + cols_, at(y));
                    for (int y = last_ - count + 1; y <= last_; ++y) eraseCells(y, 0, cols_);
                    dirtyAll();
                }
                first_ = top;
                x_ = 0;
            }
            break;
        case 'P': {
            const int k = std::min(n, cols_ - x_);
            std::copy(row + x_ + k, row + cols_, row + x_);
            eraseCells(y_, cols_ - k, cols_);
            break;
        }
        case '@': {
            const int k = std::min(n, cols_ - x_);
            std::copy_backward(row + x_, row + cols_ - k, row + cols_);
            eraseCells(y_, x_, x_ + k);
            break;
        }
        case 'X': eraseCells(y_, x_, x_ + std::min(n, cols_)); break;
        case 'S': scrollUp(n); break;
        case 'T': scrollDown(n); break;
        case 'b':
            for (int i = 0; i < std::min(n, cols_ * rows_); ++i) put(last_cp_);
            break;
        case 'm': sgr(); break;
        case 'r': {
            const int top = arg(0, 1) - 1, bottom = std::min(arg(1, rows_), rows_) - 1;
            if (top < bottom) {
                first_ = top;
                last_ = bottom;
                moveTo(0, origin_ ? first_ : 0);
            }
            break;
        }
        case 's': save(); break;
        case 'u': restore(); break;
        case 'n': {
            char r[24];
            if (arg(0, 0) == 6) {
                snprintf(r, sizeof r, "\x1b[%d;%dR", y_ + 1 - (origin_ ? first_ : 0), cursorX() + 1);
                reply_ += r;
            } else if (arg(0, 0) == 5) {
                reply_ += "\x1b[0n";
            }
            break;
        }
        case 'c': reply_ += "\x1b[?1;2c"; break;
        default: break;
    }
}

void Term::feed(std::string_view bytes)
{
    for (const char ch : bytes) {
        const uint8_t c = (uint8_t)ch;
        // A string (a title) ends with BEL or ESC \, and nothing in it counts.
        if (state_ == State::Str) {
            if (c == 7 || c == 0x18 || c == 0x1A) state_ = State::Ground;
            else if (c == 0x1B) state_ = State::StrEsc;
            continue;
        }
        if (state_ == State::StrEsc) {
            state_ = State::Ground;
            if (c == '\\') continue;
            escape(c);
            continue;
        }
        if (c == 0x1B) {
            state_ = State::Escape;
            utfLeft_ = 0;
            continue;
        }
        if (c == 0x18 || c == 0x1A) {
            state_ = State::Ground;
            continue;
        }
        if (c < 0x20) {
            utfLeft_ = 0;
            if (c == 14 || c == 15) continue;  // G1: only G0 is ours
            control(c);
            continue;
        }
        switch (state_) {
            case State::Ground:
                if (c < 0x80) {
                    utfLeft_ = 0;
                    if (c != 0x7F) put(c);
                } else if (utfLeft_ > 0 && (c & 0xC0) == 0x80) {
                    utf_ = utf_ << 6 | (c & 0x3F);
                    if (--utfLeft_ == 0) put(utf_);
                } else if (c >= 0xC2 && c < 0xF5) {
                    utfLeft_ = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
                    utf_ = c & (0x3Fu >> utfLeft_);
                } else {
                    utfLeft_ = 0;
                    put(0xFFFD);
                }
                break;
            case State::Escape: escape(c); break;
            case State::EscapeSkip: state_ = State::Ground; break;
            case State::Charset:
                graphics_ = c == '0';
                state_ = State::Ground;
                break;
            case State::Csi:
                if (c >= '0' && c <= '9') {
                    if (args_ == 0) args_ = 1;
                    int &a = arg_[args_ - 1];
                    if (a < 10000) a = a * 10 + (c - '0');
                } else if (c == ';' || c == ':') {
                    if (args_ == 0) args_ = 1;
                    if (args_ < 16) ++args_;
                } else if (c >= 0x3C && c <= 0x3F) {
                    mark_ = (char)c;
                } else if (c < 0x30) {
                    odd_ = true;
                } else {
                    state_ = State::Ground;
                    if (c < 0x7F) csi(c);
                }
                break;
            default: state_ = State::Ground; break;
        }
    }
}

}  // namespace hb::term
