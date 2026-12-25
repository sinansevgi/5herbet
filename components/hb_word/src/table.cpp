// Markdown tables edited cell by cell (hb_table.h). Pure.

#include "hb_table.h"

#include <cstdio>

namespace hb::word::table {

namespace {

bool blank(char c) { return c == ' ' || c == '\t'; }

// A pipe not escaped by an odd run of backslashes.
bool pipeAt(std::string_view s, size_t i)
{
    if (s[i] != '|') return false;
    size_t k = i, n = 0;
    while (k > 0 && s[k - 1] == '\\') --k, ++n;
    return (n & 1) == 0;
}

int pipes(std::string_view s)
{
    int n = 0;
    for (size_t i = 0; i < s.size(); ++i) n += pipeAt(s, i);
    return n;
}

bool anyPipe(std::string_view s, size_t a, size_t b)
{
    for (size_t i = a; i < b && i < s.size(); ++i)
        if (pipeAt(s, i)) return true;
    return false;
}

}  // namespace

bool isRow(std::string_view line)
{
    size_t i = 0;
    while (i < line.size() && blank(line[i])) ++i;
    return i < line.size() && line[i] == '|';
}

bool isSeparator(std::string_view line)
{
    if (!isRow(line)) return false;
    bool dash = false;
    for (char c : line) {
        if (c == '-') dash = true;
        else if (c != '|' && c != ':' && !blank(c)) return false;
    }
    return dash;
}

void cells(std::string_view line, Vec<Cell> &out)
{
    out.clear();
    if (!isRow(line)) return;
    uint32_t prev = UINT32_MAX;
    for (size_t i = 0; i < line.size(); ++i) {
        if (!pipeAt(line, i)) continue;
        if (prev != UINT32_MAX) out.push_back(Cell{prev + 1, (uint32_t)i});
        prev = (uint32_t)i;
    }
    // Text after the last pipe is a last cell when the row has no closing pipe.
    for (size_t i = prev + 1; i < line.size(); ++i) {
        if (!blank(line[i])) {
            out.push_back(Cell{prev + 1, (uint32_t)line.size()});
            break;
        }
    }
}

int cellCount(std::string_view line)
{
    Vec<Cell> cs;
    cells(line, cs);
    return (int)cs.size();
}

int cellAt(const Vec<Cell> &cs, uint32_t col)
{
    for (size_t i = 0; i < cs.size(); ++i)
        if (cs[i].start <= col && col <= cs[i].end) return (int)i;
    return -1;
}

void trimmed(std::string_view line, const Cell &c, uint32_t *a, uint32_t *b)
{
    uint32_t s = c.start, e = c.end;
    while (s < e && blank(line[s])) ++s;
    while (e > s && blank(line[e - 1])) --e;
    *a = s;
    *b = e;
}

uint32_t entry(std::string_view line, const Cell &c)
{
    return c.start < c.end && blank(line[c.start]) ? c.start + 1 : c.start;
}

uint32_t intoCell(std::string_view line, uint32_t col)
{
    Vec<Cell> cs;
    cells(line, cs);
    if (cs.empty()) return col;
    if (col < cs.front().start) return entry(line, cs.front());
    if (col > cs.back().end) return cs.back().end;
    return col;
}

bool editAllowed(const Text &t, Pos a, Pos b, std::string_view ins)
{
    if (b < a) std::swap(a, b);
    if (a == b && ins.empty()) return true;
    bool touches = false;
    for (int i = a.line; i <= b.line && !touches; ++i) touches = isRow(t.line(i));
    if (!touches) return true;

    const std::string_view La(t.line(a.line).data(), t.line(a.line).size());
    if (a.line == b.line) {
        if (a.col == 0 && (size_t)b.col == La.size() && !(a == b)) return true;  // the whole row
        if (ins.find('\n') != std::string_view::npos || ins.find('|') != std::string_view::npos) return false;
        if (isSeparator(La)) return false;
        if (anyPipe(La, (size_t)a.col, (size_t)b.col)) return false;
        Str r(La.substr(0, (size_t)a.col));
        r.append(ins.data(), ins.size());
        r.append(La.substr((size_t)b.col));
        const std::string_view R(r.data(), r.size());
        return isRow(R) && pipes(R) == pipes(La) && cellCount(R) == cellCount(La);
    }

    const std::string_view Lb(t.line(b.line).data(), t.line(b.line).size());
    const size_t pa = (size_t)a.col, sb = Lb.size() - (size_t)b.col;
    const size_t first = ins.find('\n'), last = ins.rfind('\n');
    const bool nl = first != std::string_view::npos;
    // A row the edit starts on is either taken whole (pa == 0) or kept whole
    // with nothing joined to its end.
    if (isRow(La) && pa > 0) {
        if (pa != La.size()) return false;
        if (nl ? first != 0 : (!ins.empty() || sb > 0)) return false;
    }
    // The same for the row it ends on, at its start.
    if (isRow(Lb) && sb > 0) {
        if (sb != Lb.size()) return false;
        if (nl ? last + 1 != ins.size() : (!ins.empty() || pa > 0)) return false;
    }
    return true;
}

Str emptyRow(int n)
{
    Str s("|");
    for (int i = 0; i < n; ++i) s += "  |";
    return s;
}

Str withColumnAdded(std::string_view line, int after)
{
    Vec<Cell> cs;
    cells(line, cs);
    if (cs.empty() || after >= (int)cs.size() || after < -1) return Str(line);
    const char *cell = isSeparator(line) ? " --- |" : "  |";
    // After the pipe that ends cell `after` (or the first pipe).
    const uint32_t pipe = after < 0 ? cs.front().start - 1 : cs[(size_t)after].end;
    if (pipe >= line.size()) {  // an open last cell: close it, then add one
        Str s(line);
        s += " |";
        s += cell;
        return s;
    }
    Str s(line.substr(0, pipe + 1));
    s += cell;
    s.append(line.substr(pipe + 1));
    return s;
}

Str withColumnRemoved(std::string_view line, int k)
{
    Vec<Cell> cs;
    cells(line, cs);
    if (cs.size() <= 1 || k < 0 || k >= (int)cs.size()) return Str(line);
    const Cell &c = cs[(size_t)k];
    Str s;
    if (c.end >= line.size()) {  // an open last cell: drop it, the pipe before it now closes the row
        s.assign(line.substr(0, c.start));
        return s;
    }
    s.assign(line.substr(0, c.start));
    s.append(line.substr(c.end + 1));
    return s;
}

Str newTable(int cols)
{
    Str s("|");
    for (int i = 0; i < cols; ++i) {
        char h[24];
        snprintf(h, sizeof h, " Column %d |", i + 1);
        s += h;
    }
    s += "\n|";
    for (int i = 0; i < cols; ++i) s += " --- |";
    s += "\n";
    s += emptyRow(cols);
    return s;
}

}  // namespace hb::word::table
