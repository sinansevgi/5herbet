// The editor's text buffer (hb_text.h). Pure.

#include "hb_text.h"

#include <algorithm>

namespace hb::word {

// ---- UTF-8 --------------------------------------------------------------------------

int utf8Len(unsigned char c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;  // a continuation or invalid byte stands alone
}

bool validUtf8(std::string_view s)
{
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        int n;
        uint32_t cp;
        if ((c & 0xE0) == 0xC0) {
            n = 2;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            n = 3;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            n = 4;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + (size_t)n > s.size()) return false;
        for (int k = 1; k < n; ++k) {
            const unsigned char d = (unsigned char)s[i + (size_t)k];
            if ((d & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (d & 0x3F);
        }
        static const uint32_t kMin[5] = {0, 0, 0x80, 0x800, 0x10000};
        if (cp < kMin[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += (size_t)n;
    }
    return true;
}

size_t utf8Count(std::string_view s)
{
    size_t n = 0;
    for (char c : s) n += ((unsigned char)c & 0xC0) != 0x80;
    return n;
}

static bool isCont(char c) { return ((unsigned char)c & 0xC0) == 0x80; }

// Word classes for Ctrl+Left/Right: blanks, word characters (letters, digits,
// '_', and every non-ASCII character), punctuation.
static int charClass(unsigned char c)
{
    if (c == ' ' || c == '\t') return 0;
    if (c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z')) return 1;
    return 2;
}

// ---- Text ---------------------------------------------------------------------------

Text::Text() { m_lines.emplace_back(); }

void Text::load(const char *data, size_t len)
{
    m_lines.clear();
    m_crlf = false;
    bool sawEol = false;
    size_t start = 0;
    for (size_t i = 0; i <= len; ++i) {
        if (i < len && data[i] != '\n') continue;
        size_t end = i;
        if (i < len && end > start && data[end - 1] == '\r') {
            --end;
            if (!sawEol) m_crlf = true;
        }
        if (i < len) sawEol = true;
        m_lines.emplace_back(data + start, end - start);
        start = i + 1;
    }
    m_invalid = !validUtf8(std::string_view(data, len));
    m_cursor = m_anchor = Pos{};
    m_goalCol = -1;
    m_undo.clear();
    m_undoTop = 0;
    m_merge = false;
    m_group = 0;
    m_groupDepth = 0;
    ++m_version;
    m_savedVersion = m_version;
    m_dirty = Dirty{0, lineCount() - 1, true};
}

Str Text::serialize() const
{
    const char *eol = m_crlf ? "\r\n" : "\n";
    Str out;
    out.reserve(bytes() + m_lines.size() * (m_crlf ? 2 : 1));
    for (size_t i = 0; i < m_lines.size(); ++i) {
        if (i > 0) out += eol;
        out += m_lines[i];
    }
    return out;
}

size_t Text::bytes() const
{
    size_t n = 0;
    for (const Str &l : m_lines) n += l.size();
    return n;
}

Pos Text::clamp(Pos p) const
{
    p.line = std::clamp(p.line, 0, lineCount() - 1);
    const Str &l = m_lines[(size_t)p.line];
    p.col = std::clamp(p.col, 0, (int)l.size());
    while (p.col > 0 && p.col < (int)l.size() && isCont(l[(size_t)p.col])) --p.col;
    return p;
}

Str Text::textRange(Pos a, Pos b) const
{
    a = clamp(a);
    b = clamp(b);
    if (b < a) std::swap(a, b);
    Str out;
    if (a.line == b.line) return Str(m_lines[(size_t)a.line], (size_t)a.col, (size_t)(b.col - a.col));
    out.append(m_lines[(size_t)a.line], (size_t)a.col);
    for (int i = a.line + 1; i < b.line; ++i) {
        out += '\n';
        out += m_lines[(size_t)i];
    }
    out += '\n';
    out.append(m_lines[(size_t)b.line], 0, (size_t)b.col);
    return out;
}

Str Text::selectedText() const { return textRange(selStart(), selEnd()); }

int Text::prevChar(int line, int col) const
{
    const Str &l = m_lines[(size_t)line];
    if (col <= 0) return 0;
    --col;
    while (col > 0 && isCont(l[(size_t)col])) --col;
    return col;
}

int Text::nextChar(int line, int col) const
{
    const Str &l = m_lines[(size_t)line];
    if (col >= (int)l.size()) return (int)l.size();
    return std::min((int)l.size(), col + utf8Len((unsigned char)l[(size_t)col]));
}

void Text::move(Move m, bool extend)
{
    Pos p = m_cursor;
    const bool collapse = !extend && hasSelection();
    if (m != Move::Up && m != Move::Down) m_goalCol = -1;
    switch (m) {
        case Move::Left:
            if (collapse) {
                p = selStart();
            } else if (p.col > 0) {
                p.col = prevChar(p.line, p.col);
            } else if (p.line > 0) {
                --p.line;
                p.col = (int)m_lines[(size_t)p.line].size();
            }
            break;
        case Move::Right:
            if (collapse) {
                p = selEnd();
            } else if (p.col < (int)m_lines[(size_t)p.line].size()) {
                p.col = nextChar(p.line, p.col);
            } else if (p.line + 1 < lineCount()) {
                ++p.line;
                p.col = 0;
            }
            break;
        case Move::Up:
        case Move::Down: {
            if (m_goalCol < 0) m_goalCol = p.col;
            const int to = p.line + (m == Move::Up ? -1 : 1);
            if (to < 0) {
                p.col = 0;
            } else if (to >= lineCount()) {
                p.col = (int)m_lines[(size_t)p.line].size();
            } else {
                p = clamp(Pos{to, m_goalCol});
            }
            break;
        }
        case Move::WordLeft: {
            if (p.col == 0) {
                if (p.line > 0) p = Pos{p.line - 1, (int)m_lines[(size_t)p.line - 1].size()};
                break;
            }
            const Str &l = m_lines[(size_t)p.line];
            while (p.col > 0 && charClass((unsigned char)l[(size_t)p.col - 1]) == 0) --p.col;
            if (p.col > 0) {
                const int k = charClass((unsigned char)l[(size_t)p.col - 1]);
                while (p.col > 0 && charClass((unsigned char)l[(size_t)p.col - 1]) == k) --p.col;
            }
            p = clamp(p);
            break;
        }
        case Move::WordRight: {
            const Str &l = m_lines[(size_t)p.line];
            if (p.col >= (int)l.size()) {
                if (p.line + 1 < lineCount()) p = Pos{p.line + 1, 0};
                break;
            }
            const int k = charClass((unsigned char)l[(size_t)p.col]);
            while (p.col < (int)l.size() && charClass((unsigned char)l[(size_t)p.col]) == k) ++p.col;
            while (p.col < (int)l.size() && charClass((unsigned char)l[(size_t)p.col]) == 0) ++p.col;
            p = clamp(p);
            break;
        }
        case Move::LineStart: {
            const Str &l = m_lines[(size_t)p.line];
            int first = 0;
            while (first < (int)l.size() && (l[(size_t)first] == ' ' || l[(size_t)first] == '\t')) ++first;
            p.col = (p.col == first) ? 0 : first;
            break;
        }
        case Move::LineEnd: p.col = (int)m_lines[(size_t)p.line].size(); break;
        case Move::DocStart: p = Pos{}; break;
        case Move::DocEnd: p = Pos{lineCount() - 1, (int)m_lines.back().size()}; break;
    }
    m_cursor = p;
    if (!extend) m_anchor = p;
    m_merge = false;
}

void Text::moveTo(Pos p, bool extend)
{
    m_cursor = clamp(p);
    if (!extend) m_anchor = m_cursor;
    m_goalCol = -1;
    m_merge = false;
}

void Text::selectAll()
{
    m_anchor = Pos{};
    m_cursor = Pos{lineCount() - 1, (int)m_lines.back().size()};
    m_goalCol = -1;
    m_merge = false;
}

void Text::touch(int from, int to, bool lines)
{
    m_dirty.from = std::min(m_dirty.from, from);
    m_dirty.to = std::max(m_dirty.to, to);
    m_dirty.lines = m_dirty.lines || lines;
}

Dirty Text::takeDirty()
{
    Dirty d = m_dirty;
    m_dirty = Dirty{};
    return d;
}

Pos Text::endOf(Pos at, std::string_view s) const
{
    const size_t nl = s.rfind('\n');
    if (nl == std::string_view::npos) return Pos{at.line, at.col + (int)s.size()};
    return Pos{at.line + (int)std::count(s.begin(), s.end(), '\n'), (int)(s.size() - nl - 1)};
}

Pos Text::rawReplace(Pos a, Pos b, std::string_view s, Str *removed)
{
    a = clamp(a);
    b = clamp(b);
    if (b < a) std::swap(a, b);
    if (removed != nullptr) *removed = textRange(a, b);

    const Str suffix(m_lines[(size_t)b.line], (size_t)b.col);
    Str &first = m_lines[(size_t)a.line];
    first.resize((size_t)a.col);

    size_t nl = s.find('\n');
    if (nl == std::string_view::npos) {
        first.append(s.data(), s.size());
        const int endCol = (int)first.size();
        first += suffix;
        if (b.line > a.line) m_lines.erase(m_lines.begin() + a.line + 1, m_lines.begin() + b.line + 1);
        touch(a.line, a.line, b.line != a.line);
        ++m_version;
        return Pos{a.line, endCol};
    }

    first.append(s.data(), nl);
    // The new lines between the first and the last part of `s`.
    Vec<Str> mid;
    size_t start = nl + 1;
    while ((nl = s.find('\n', start)) != std::string_view::npos) {
        mid.emplace_back(s.data() + start, nl - start);
        start = nl + 1;
    }
    Str last(s.data() + start, s.size() - start);
    const int endCol = (int)last.size();
    last += suffix;
    mid.push_back(std::move(last));

    // Lines a+1..b are replaced by `mid`.
    const int removedLines = b.line - a.line;
    const int common = std::min(removedLines, (int)mid.size());
    for (int i = 0; i < common; ++i) m_lines[(size_t)(a.line + 1 + i)] = std::move(mid[(size_t)i]);
    if ((int)mid.size() > removedLines) {
        m_lines.insert(m_lines.begin() + a.line + 1 + common, std::make_move_iterator(mid.begin() + common),
                       std::make_move_iterator(mid.end()));
    } else if (removedLines > common) {
        m_lines.erase(m_lines.begin() + a.line + 1 + common, m_lines.begin() + b.line + 1);
    }
    const int endLine = a.line + (int)mid.size();
    touch(a.line, endLine, removedLines != (int)mid.size());
    ++m_version;
    return Pos{endLine, endCol};
}

Pos Text::edit(Pos a, Pos b, std::string_view s, Kind kind, bool placeAtEnd)
{
    a = clamp(a);
    b = clamp(b);
    if (b < a) std::swap(a, b);
    const Pos cBefore = m_cursor, aBefore = m_anchor;
    Str removed;
    const Pos end = rawReplace(a, b, s, &removed);
    if (placeAtEnd) {
        m_cursor = m_anchor = end;
    } else {
        m_cursor = clamp(m_cursor);
        m_anchor = clamp(m_anchor);
    }
    m_goalCol = -1;

    // Merge into the previous step: typing that continues where it left off,
    // or backspaces / deletes that continue theirs.
    m_undo.resize((size_t)m_undoTop);
    Edit *prev = m_undoTop > 0 ? &m_undo[(size_t)m_undoTop - 1] : nullptr;
    const bool canMerge = m_merge && prev != nullptr && prev->group == 0 && m_group == 0 && prev->kind == kind;
    if (canMerge && kind == kType && prev->removed.empty() && removed.empty() &&
        endOf(prev->at, prev->inserted) == a) {
        prev->inserted.append(s.data(), s.size());
        prev->cursorAfter = m_cursor;
        prev->anchorAfter = m_anchor;
    } else if (canMerge && kind == kBack && prev->inserted.empty() && s.empty() && endOf(a, removed) == prev->at) {
        prev->removed.insert(0, removed);
        prev->at = a;
        prev->cursorAfter = m_cursor;
        prev->anchorAfter = m_anchor;
    } else if (canMerge && kind == kDel && prev->inserted.empty() && s.empty() && prev->at == a) {
        prev->removed += removed;
        prev->cursorAfter = m_cursor;
        prev->anchorAfter = m_anchor;
    } else {
        Edit e;
        e.at = a;
        e.removed = std::move(removed);
        e.inserted.assign(s.data(), s.size());
        e.cursorBefore = cBefore;
        e.anchorBefore = aBefore;
        e.cursorAfter = m_cursor;
        e.anchorAfter = m_anchor;
        e.group = m_group;
        e.kind = kind;
        m_undo.push_back(std::move(e));
        ++m_undoTop;
    }
    // A blank or a line end closes the word being typed: the next one is a new step.
    m_merge = kind != kNone && s.find_first_of(" \t\n") == std::string_view::npos;
    return end;
}

Pos Text::replace(Pos a, Pos b, std::string_view s) { return edit(a, b, s, kNone, false); }

void Text::type(std::string_view s)
{
    if (s.empty()) return;
    if (hasSelection()) {
        m_merge = false;
        edit(selStart(), selEnd(), s, kNone, true);
        return;
    }
    edit(m_cursor, m_cursor, s, kType, true);
}

void Text::newline(bool autoIndent)
{
    Str ins = "\n";
    if (autoIndent) {
        const Str &l = m_lines[(size_t)selStart().line];
        size_t n = 0;
        while (n < l.size() && n < (size_t)selStart().col && (l[n] == ' ' || l[n] == '\t')) ++n;
        ins.append(l, 0, n);
    }
    m_merge = false;
    edit(selStart(), selEnd(), ins, kNone, true);
}

void Text::backspace()
{
    if (hasSelection()) {
        m_merge = false;
        edit(selStart(), selEnd(), "", kNone, true);
        return;
    }
    Pos p = m_cursor;
    if (p.col > 0) {
        edit(Pos{p.line, prevChar(p.line, p.col)}, p, "", kBack, true);
    } else if (p.line > 0) {
        edit(Pos{p.line - 1, (int)m_lines[(size_t)p.line - 1].size()}, p, "", kBack, true);
    }
}

void Text::del()
{
    if (hasSelection()) {
        m_merge = false;
        edit(selStart(), selEnd(), "", kNone, true);
        return;
    }
    Pos p = m_cursor;
    if (p.col < (int)m_lines[(size_t)p.line].size()) {
        edit(p, Pos{p.line, nextChar(p.line, p.col)}, "", kDel, true);
    } else if (p.line + 1 < lineCount()) {
        edit(p, Pos{p.line + 1, 0}, "", kDel, true);
    }
}

void Text::setLine(int i, std::string_view s)
{
    if (i < 0 || i >= lineCount()) return;
    m_merge = false;
    edit(Pos{i, 0}, Pos{i, (int)m_lines[(size_t)i].size()}, s, kNone, false);
    m_merge = false;
}

void Text::beginGroup()
{
    if (m_groupDepth++ == 0) m_group = m_nextGroup++;
    m_merge = false;
}

void Text::endGroup()
{
    if (m_groupDepth > 0 && --m_groupDepth == 0) m_group = 0;
    m_merge = false;
}

void Text::undo()
{
    if (m_undoTop == 0) return;
    const uint32_t g = m_undo[(size_t)m_undoTop - 1].group;
    const Edit *e = nullptr;
    do {
        e = &m_undo[(size_t)--m_undoTop];
        rawReplace(e->at, endOf(e->at, e->inserted), e->removed, nullptr);
    } while (g != 0 && m_undoTop > 0 && m_undo[(size_t)m_undoTop - 1].group == g);
    m_cursor = clamp(e->cursorBefore);
    m_anchor = clamp(e->anchorBefore);
    m_goalCol = -1;
    m_merge = false;
}

void Text::redo()
{
    if (m_undoTop >= (int)m_undo.size()) return;
    const uint32_t g = m_undo[(size_t)m_undoTop].group;
    const Edit *e = nullptr;
    do {
        e = &m_undo[(size_t)m_undoTop++];
        rawReplace(e->at, endOf(e->at, e->removed), e->inserted, nullptr);
    } while (g != 0 && m_undoTop < (int)m_undo.size() && m_undo[(size_t)m_undoTop].group == g);
    m_cursor = clamp(e->cursorAfter);
    m_anchor = clamp(e->anchorAfter);
    m_goalCol = -1;
    m_merge = false;
}

}  // namespace hb::word
