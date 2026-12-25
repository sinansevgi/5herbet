// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_sheet.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

#include "hb_expr.h"

namespace hb::sheet {

namespace {

constexpr int kCells = kRows * kCols;
// Cells all formulas may read together at one key press: a running total down
// the whole sheet (499,500) still works.
constexpr int kMaxVisits = 600000;
// marks_: whether a cell still has to be worked out. Bytes of their own: asking
// the cells themselves costs a PSRAM cache miss for each one read.
enum : uint8_t { kReady, kWaiting, kOnTheWay };

const Value kNothing;

Cell *newCell()
{
    void *m = cJSON_malloc(sizeof(Cell));
    if (m == nullptr) abort();  // as hb_json.h's Allocator
    return new (m) Cell();
}

Value plainValue(std::string_view s)
{
    Value v;
    if (s.empty()) return v;
    if (parseNumber(s, &v.num)) {
        v.kind = Kind::Number;
        return v;
    }
    auto is = [&](const char *w) {
        if (s.size() != strlen(w)) return false;
        for (size_t i = 0; i < s.size(); ++i)
            if (toupper((unsigned char)s[i]) != w[i]) return false;
        return true;
    };
    if (is("TRUE") || is("FALSE")) {
        v.kind = Kind::Bool;
        v.num = s.size() == 4;
        return v;
    }
    v.kind = Kind::Text;
    v.text.assign(s.data(), s.size());
    return v;
}

Text moved(std::string_view formula, int rows, int cols)
{
    return mapRefs(formula, [&](RefTok r, Text *out) {
        auto one = [&](Pos &p, bool absRow, bool absCol) {
            if (!absRow) p.row += rows;
            if (!absCol) p.col += cols;
            return valid(p.row, p.col);
        };
        const bool a = one(r.a, r.absRowA, r.absColA), b = one(r.b, r.absRowB, r.absColB);
        if (a && b) refText(r, out);
        else *out += "#REF!";
    });
}

// A cell's text when `n` rows (or columns) are put in at `at`, or taken out.
Text shifted(std::string_view formula, bool rows, bool insert, int at, int n)
{
    return mapRefs(formula, [&](RefTok r, Text *out) {
        int &a = rows ? r.a.row : r.a.col, &b = rows ? r.b.row : r.b.col;
        if (insert) {
            if (a >= at) a += n;
            if (b >= at) b += n;
            if (!valid(r.a.row, r.a.col) || !valid(r.b.row, r.b.col)) return void(*out += "#REF!");
            return refText(r, out);
        }
        const int lo = std::min(a, b), hi = std::max(a, b);
        if (lo >= at && hi < at + n) return void(*out += "#REF!");
        auto pull = [&](int &x, bool low) {
            if (x >= at + n) x -= n;
            else if (x >= at) x = low ? at : at - 1;
        };
        const bool aLow = a <= b;
        pull(a, aLow);
        pull(b, !aLow);
        refText(r, out);
    });
}

void grouped(double v, char *buf, size_t n)
{
    char s[64];
    hb::expr::format(v, s, sizeof s);
    if (strchr(s, 'e') != nullptr) {
        snprintf(buf, n, "%s", s);
        return;
    }
    const char *dot = strchr(s, '.');
    const int digitsAt = s[0] == '-' ? 1 : 0;
    const int whole = (int)(dot ? dot - s : (ptrdiff_t)strlen(s)) - digitsAt;
    size_t o = 0;
    for (int i = 0; s[i] != 0 && o + 2 < n; ++i) {
        const int k = i - digitsAt;
        if (k > 0 && k < whole && (whole - k) % 3 == 0) buf[o++] = ' ';
        buf[o++] = s[i];
    }
    buf[o] = 0;
}

void trimZeros(char *s)
{
    if (strchr(s, '.') == nullptr) return;
    size_t n = strlen(s);
    while (s[n - 1] == '0') s[--n] = 0;
    if (s[n - 1] == '.') s[--n] = 0;
}

}  // namespace

const char *errName(Err e)
{
    switch (e) {
        case Err::Div0: return "#DIV/0!";
        case Err::Ref: return "#REF!";
        case Err::Name: return "#NAME?";
        case Err::Value: return "#VALUE!";
        case Err::Cycle: return "#CYCLE";
        default: return "";
    }
}

const char *errSentence(Err e)
{
    switch (e) {
        case Err::Div0: return "It divides by zero";
        case Err::Ref: return "It uses a cell that was deleted";
        case Err::Name: return "It has a name that means nothing here";
        case Err::Value: return "It cannot be worked out: text where a number goes, or a bracket or sign too many";
        case Err::Cycle: return "It depends on itself";
        default: return "";
    }
}

Range between(Pos p, Pos q)
{
    return {{std::min(p.row, q.row), std::min(p.col, q.col)}, {std::max(p.row, q.row), std::max(p.col, q.col)}};
}
bool inside(const Range &r, int row, int col)
{
    return row >= r.a.row && row <= r.b.row && col >= r.a.col && col <= r.b.col;
}
bool valid(int row, int col) { return row >= 0 && row < kRows && col >= 0 && col < kCols; }

void posName(Pos p, char *buf, size_t n) { snprintf(buf, n, "%c%d", 'A' + p.col, p.row + 1); }

bool parseNumber(std::string_view s, double *out)
{
    bool percent = false;
    if (!s.empty() && s.back() == '%') percent = true, s.remove_suffix(1);
    size_t i = !s.empty() && s[0] == '-' ? 1 : 0;
    const size_t first = i;
    int digits = 0, point = 0;
    for (; i < s.size() && (isdigit((unsigned char)s[i]) || s[i] == '.'); ++i) s[i] == '.' ? ++point : ++digits;
    if (digits == 0 || digits > 15 || point > 1) return false;
    if (s[first] == '0' && first + 1 < s.size() && isdigit((unsigned char)s[first + 1])) return false;  // 007
    if (i < s.size()) {
        if (s[i] != 'e' && s[i] != 'E') return false;
        ++i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
        const size_t e = i;
        while (i < s.size() && isdigit((unsigned char)s[i])) ++i;
        if (i == e || i != s.size() || i - e > 3) return false;
    }
    char buf[40];
    if (s.size() >= sizeof buf) return false;
    memcpy(buf, s.data(), s.size());
    buf[s.size()] = 0;
    const double v = strtod(buf, nullptr);
    if (std::isinf(v)) return false;
    *out = percent ? v / 100 : v;
    return true;
}

Text canonical(std::string_view typed, bool comma)
{
    std::string_view t = typed;
    while (!t.empty() && t.front() == ' ') t.remove_prefix(1);
    while (!t.empty() && t.back() == ' ') t.remove_suffix(1);
    auto number = [&](std::string_view s, Text *out) {
        out->assign(s.data(), s.size());
        if (comma)
            for (char &c : *out)
                if (c == ',') c = '.';
        double v;
        return parseNumber(*out, &v);
    };
    Text out;
    if (number(t, &out)) return out;
    if (t.size() > 1 && t[0] == '+' && number(t.substr(1), &out)) return out;
    if (t.size() < 2 || (t[0] != '=' && t[0] != '+')) return Text(typed.data(), typed.size());
    out = "=";
    bool quoted = false;
    for (size_t i = 1; i < t.size(); ++i) {
        char c = t[i];
        if (c == '"') quoted = !quoted;
        if (!quoted) {
            if (c == '.' && i + 1 < t.size() && t[i + 1] == '.') c = ':', ++i;
            else if (c == '\\') c = '/';
            else if (c == ';') c = ',';
            else if (c == ',' && comma) c = '.';
            else c = (char)toupper((unsigned char)c);
        }
        out += c;
    }
    return out;
}

Text shown(std::string_view input, bool comma)
{
    Text out(input.data(), input.size());
    double v;
    if (!comma) return out;
    if (parseNumber(input, &v)) {
        for (char &c : out)
            if (c == '.') c = ',';
        return out;
    }
    if (input.empty() || input[0] != '=') return out;
    bool quoted = false;
    for (char &c : out) {
        if (c == '"') quoted = !quoted;
        if (quoted) continue;
        if (c == ',') c = ';';
        else if (c == '.') c = ',';
    }
    return out;
}

// ---- cells ------------------------------------------------------------------

Sheet::Sheet()
{
    cells_ = static_cast<Cell **>(cJSON_malloc(kCells * sizeof(Cell *)));
    if (cells_ == nullptr) abort();
    memset(cells_, 0, kCells * sizeof(Cell *));
    marks_.resize(kCells);
    for (int16_t &w : widths_) w = kWidth;
}

Sheet::~Sheet()
{
    removeAll();
    cJSON_free(cells_);
}

void Sheet::removeAll()
{
    for (int k = 0; k < kCells; ++k) drop(k);
}

void Sheet::clear()
{
    removeAll();
    for (int16_t &w : widths_) w = kWidth;
    frozenRow = frozenCol = false;
    steps_.clear();
    at_ = 0;
    state_ = saved_ = next_++;
    recalc();
}

void Sheet::drop(int k)
{
    if (cells_[k] == nullptr) return;
    cells_[k]->~Cell();
    cJSON_free(cells_[k]);
    cells_[k] = nullptr;
}

void Sheet::put(int k, std::string_view input, Format f)
{
    if (input.empty() && f == Format::General) return drop(k);
    if (cells_[k] == nullptr) cells_[k] = newCell();
    Cell &c = *cells_[k];
    c.input.assign(input.data(), input.size());
    c.format = f;
    c.formula = input.size() > 1 && input[0] == '=';
    c.uses.clear();
    if (c.formula) usesOf(input, &c.uses);
    else c.value = plainValue(input);
}

const Cell *Sheet::at(int row, int col) const { return valid(row, col) ? cells_[key(row, col)] : nullptr; }
std::string_view Sheet::input(int row, int col) const
{
    const Cell *c = at(row, col);
    return c ? std::string_view(c->input) : std::string_view();
}
const Value &Sheet::value(int row, int col) const
{
    const Cell *c = at(row, col);
    return c ? c->value : kNothing;
}

int Sheet::usedRows() const
{
    for (int k = kCells - 1; k >= 0; --k)
        if (cells_[k] != nullptr && !cells_[k]->input.empty()) return k / kCols + 1;
    return 0;
}
int Sheet::usedCols() const
{
    int n = 0;
    for (int k = 0; k < kCells; ++k)
        if (cells_[k] != nullptr && !cells_[k]->input.empty()) n = std::max(n, k % kCols + 1);
    return n;
}

Text Sheet::display(int row, int col, bool comma) const
{
    const Cell *c = at(row, col);
    if (c == nullptr) return Text();
    const Value &v = c->value;
    switch (v.kind) {
        case Kind::Empty: return Text();
        case Kind::Text: return v.text;
        case Kind::Bool: return Text(v.num != 0 ? "TRUE" : "FALSE");
        case Kind::Error: return Text(errName(v.err));
        case Kind::Number: break;
    }
    char s[96];
    Format f = c->format;
    if (f == Format::General && !c->formula && !c->input.empty() && c->input.back() == '%') f = Format::Percent;
    switch (f) {
        case Format::Two:
            if (std::fabs(v.num) < 1e15) snprintf(s, sizeof s, "%.2f", v.num);
            else hb::expr::format(v.num, s, sizeof s);
            if (strcmp(s, "-0.00") == 0) snprintf(s, sizeof s, "0.00");
            break;
        case Format::Thousands: grouped(v.num, s, sizeof s); break;
        case Format::Percent:
            if (std::fabs(v.num) < 1e12) snprintf(s, sizeof s - 1, "%.2f", v.num * 100), trimZeros(s);
            else hb::expr::format(v.num * 100, s, sizeof s - 1);
            strcat(s, "%");
            break;
        default: hb::expr::format(v.num, s, sizeof s); break;
    }
    if (comma)
        for (char *p = s; *p; ++p)
            if (*p == '.') *p = ',';
    return Text(s);
}

// ---- recalculation (R3) -----------------------------------------------------

void Sheet::evaluateCell(Cell &c) { c.value = evaluateFormula(c.input, *this); }

void Sheet::recalc()
{
    struct Frame {
        int key;
        size_t use;
        int row, col;
        bool cycle;
    };
    hb::json::Vec<Frame> way;
    heavy_ = haveCycle_ = false;
    int visits = 0;
    for (int k = 0; k < kCells; ++k)
        marks_[(size_t)k] = cells_[k] != nullptr && cells_[k]->formula ? kWaiting : kReady;

    auto enter = [&](int k) {
        const Cell &c = *cells_[k];
        marks_[(size_t)k] = kOnTheWay;
        way.push_back({k, 0, c.uses.empty() ? 0 : c.uses[0].a.row, c.uses.empty() ? 0 : c.uses[0].a.col, false});
    };
    for (int start = 0; start < kCells && !heavy_; ++start) {
        if (marks_[(size_t)start] != kWaiting) continue;
        enter(start);
        while (!way.empty() && !heavy_) {
            Frame &f = way.back();
            Cell &c = *cells_[f.key];
            int next = -1;
            while (f.use < c.uses.size() && next < 0) {
                const Range &r = c.uses[f.use];
                const int k = key(f.row, f.col);
                if (++f.col > r.b.col) {
                    f.col = r.a.col;
                    if (++f.row > r.b.row && ++f.use < c.uses.size()) {
                        f.row = c.uses[f.use].a.row;
                        f.col = c.uses[f.use].a.col;
                    }
                }
                if (++visits > kMaxVisits) {
                    heavy_ = true;
                    break;
                }
                const uint8_t mark = marks_[(size_t)k];
                if (mark == kReady) continue;
                if (mark == kWaiting) {
                    next = k;
                    continue;
                }
                // On the way already: everything from it to here is a circle.
                for (size_t i = way.size(); i-- > 0;) {
                    way[i].cycle = true;
                    if (way[i].key == k) break;
                }
                if (!haveCycle_) {
                    haveCycle_ = true;
                    cycle_ = {k / kCols, k % kCols};
                }
            }
            if (heavy_) break;
            if (next >= 0) {
                enter(next);  // f is no longer valid
                continue;
            }
            if (f.cycle) {
                c.value = Value();
                c.value.kind = Kind::Error;
                c.value.err = Err::Cycle;
            } else {
                evaluateCell(c);
            }
            marks_[(size_t)f.key] = kReady;
            way.pop_back();
        }
    }
    if (!heavy_) return;
    for (int k = 0; k < kCells; ++k) {
        if (cells_[k] == nullptr || !cells_[k]->formula) continue;
        cells_[k]->value = Value();
        cells_[k]->value.kind = Kind::Error;
        cells_[k]->value.err = Err::Value;
    }
}

bool Sheet::cycle(Pos *where) const
{
    if (haveCycle_) *where = cycle_;
    return haveCycle_;
}

// ---- changes and undo ---------------------------------------------------------

void Sheet::apply(const Step &s, bool forward)
{
    for (const Item &i : s.items) put(i.key, forward ? i.after : i.before, forward ? i.fAfter : i.fBefore);
    memcpy(widths_, forward ? s.wAfter : s.wBefore, sizeof widths_);
    state_ = forward ? s.after : s.before;
    recalc();
}

void Sheet::change(Step &&s)
{
    if (s.items.empty() && memcmp(s.wBefore, s.wAfter, sizeof widths_) == 0) return;
    steps_.resize(at_);
    if (steps_.size() == kUndo) steps_.erase(steps_.begin());
    s.before = state_;
    s.after = next_++;
    steps_.push_back(std::move(s));
    at_ = steps_.size();
    apply(steps_.back(), true);
}

bool Sheet::undo(Pos *where)
{
    if (at_ == 0) return false;
    const Step &s = steps_[--at_];
    apply(s, false);
    *where = s.where;
    return true;
}

bool Sheet::redo(Pos *where)
{
    if (at_ == steps_.size()) return false;
    const Step &s = steps_[at_++];
    apply(s, true);
    *where = s.where;
    return true;
}

void Sheet::replaceAll(hb::json::Vec<Planned> &next, const int16_t *widths, Pos where)
{
    Step s;
    s.where = where;
    memcpy(s.wBefore, widths_, sizeof widths_);
    memcpy(s.wAfter, widths, sizeof widths_);
    hb::json::Vec<int> of(kCells, -1);
    for (size_t i = 0; i < next.size(); ++i) of[(size_t)next[i].key] = (int)i;
    for (int k = 0; k < kCells; ++k) {
        const Cell *c = cells_[k];
        const Planned *p = of[(size_t)k] >= 0 ? &next[(size_t)of[(size_t)k]] : nullptr;
        if (c == nullptr && p == nullptr) continue;
        Item it{k, c ? c->input : Text(), p ? p->input : Text(), c ? c->format : Format::General,
                p ? p->format : Format::General};
        if (it.before != it.after || it.fBefore != it.fAfter) s.items.push_back(std::move(it));
    }
    change(std::move(s));
}

void Sheet::set(int row, int col, std::string_view input)
{
    if (!valid(row, col)) return;
    if (input.size() > kMaxInput) {  // whole characters only
        size_t n = kMaxInput;
        while (n > 0 && ((unsigned char)input[n] & 0xC0) == 0x80) --n;
        input = input.substr(0, n);
    }
    const Cell *c = at(row, col);
    const Format f = c ? c->format : Format::General;
    if (this->input(row, col) == input) return;
    Step s;
    s.where = {row, col};
    memcpy(s.wBefore, widths_, sizeof widths_);
    memcpy(s.wAfter, widths_, sizeof widths_);
    s.items.push_back({key(row, col), Text(this->input(row, col)), Text(input), f, f});
    change(std::move(s));
}

void Sheet::clearCells(const Range &r)
{
    Step s;
    s.where = r.a;
    memcpy(s.wBefore, widths_, sizeof widths_);
    memcpy(s.wAfter, widths_, sizeof widths_);
    for (int row = r.a.row; row <= r.b.row; ++row)
        for (int col = r.a.col; col <= r.b.col; ++col)
            if (const Cell *c = at(row, col); c != nullptr && !c->input.empty())
                s.items.push_back({key(row, col), c->input, Text(), c->format, c->format});
    change(std::move(s));
}

void Sheet::setFormat(const Range &r, Format f)
{
    Step s;
    s.where = r.a;
    memcpy(s.wBefore, widths_, sizeof widths_);
    memcpy(s.wAfter, widths_, sizeof widths_);
    for (int row = r.a.row; row <= r.b.row; ++row) {
        for (int col = r.a.col; col <= r.b.col; ++col) {
            const Cell *c = at(row, col);
            const Format was = c ? c->format : Format::General;
            const Text in(input(row, col));
            if (was != f) s.items.push_back({key(row, col), in, in, was, f});
        }
    }
    change(std::move(s));
}

Sheet::Block Sheet::copy(const Range &r) const
{
    Block b;
    b.rows = r.b.row - r.a.row + 1;
    b.cols = r.b.col - r.a.col + 1;
    b.from = r.a;
    for (int row = r.a.row; row <= r.b.row; ++row) {
        for (int col = r.a.col; col <= r.b.col; ++col) {
            const Cell *c = at(row, col);
            b.inputs.push_back(c ? c->input : Text());
            b.formats.push_back(c ? c->format : Format::General);
        }
    }
    return b;
}

bool Sheet::paste(const Block &b, const Range &to, bool asIs)
{
    if (b.rows <= 0 || b.cols <= 0) return false;
    // One cell fills all of the selection; a block goes once, at its corner.
    const bool one = b.rows == 1 && b.cols == 1;
    const Range r = one ? to : Range{to.a, {to.a.row + b.rows - 1, to.a.col + b.cols - 1}};
    if (!valid(r.b.row, r.b.col)) return false;
    Step s;
    s.where = r.a;
    memcpy(s.wBefore, widths_, sizeof widths_);
    memcpy(s.wAfter, widths_, sizeof widths_);
    for (int row = r.a.row; row <= r.b.row; ++row) {
        for (int col = r.a.col; col <= r.b.col; ++col) {
            const int br = one ? 0 : row - r.a.row, bc = one ? 0 : col - r.a.col;
            const size_t i = (size_t)(br * b.cols + bc);
            const Cell *c = at(row, col);
            Text in = b.inputs[i];
            if (!asIs && in.size() > 1 && in[0] == '=') in = moved(in, row - b.from.row - br, col - b.from.col - bc);
            if (in.size() > kMaxInput) return false;
            Item it{key(row, col), c ? c->input : Text(), std::move(in), c ? c->format : Format::General, b.formats[i]};
            if (it.before != it.after || it.fBefore != it.fAfter) s.items.push_back(std::move(it));
        }
    }
    change(std::move(s));
    return true;
}

bool Sheet::pasteText(std::string_view text, Pos to, bool comma)
{
    Step s;
    s.where = to;
    memcpy(s.wBefore, widths_, sizeof widths_);
    memcpy(s.wAfter, widths_, sizeof widths_);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.remove_suffix(1);
    for (int row = to.row; !text.empty() || row == to.row; ++row) {
        const size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view() : text.substr(nl + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        for (int col = to.col;; ++col) {
            const size_t tab = line.find('\t');
            const Text in = canonical(line.substr(0, tab), comma);
            if (!valid(row, col) || in.size() > kMaxInput) return false;
            const Cell *c = at(row, col);
            const Format f = c ? c->format : Format::General;
            if (input(row, col) != std::string_view(in)) s.items.push_back({key(row, col), Text(input(row, col)), in, f, f});
            if (tab == std::string_view::npos) break;
            line.remove_prefix(tab + 1);
        }
    }
    change(std::move(s));
    return true;
}

Text Sheet::asText(const Range &r, bool comma) const
{
    Text out;
    for (int row = r.a.row; row <= r.b.row; ++row) {
        if (row > r.a.row) out += '\n';
        for (int col = r.a.col; col <= r.b.col; ++col) {
            if (col > r.a.col) out += '\t';
            out += display(row, col, comma);
        }
    }
    return out;
}

void Sheet::fillDown(const Range &r)
{
    const int from = r.a.row == r.b.row ? r.a.row - 1 : r.a.row;
    if (from < 0) return;
    Step s;
    s.where = r.a;
    memcpy(s.wBefore, widths_, sizeof widths_);
    memcpy(s.wAfter, widths_, sizeof widths_);
    for (int row = from + 1; row <= r.b.row; ++row) {
        for (int col = r.a.col; col <= r.b.col; ++col) {
            const Cell *src = at(from, col), *c = at(row, col);
            Text in = src ? src->input : Text();
            if (src && src->formula) in = moved(in, row - from, 0);
            Item it{key(row, col), c ? c->input : Text(), std::move(in), c ? c->format : Format::General,
                    src ? src->format : Format::General};
            if (it.before != it.after || it.fBefore != it.fAfter) s.items.push_back(std::move(it));
        }
    }
    change(std::move(s));
}

bool Sheet::insertRows(int at, int n)
{
    if (at < 0 || n <= 0 || at >= kRows) return false;
    const int used = usedRows();
    if (used > at && used + n > kRows) return false;
    hb::json::Vec<Planned> next;
    for (int k = 0; k < kCells; ++k) {
        const Cell *c = cells_[k];
        if (c == nullptr) continue;
        const int row = k / kCols >= at ? k / kCols + n : k / kCols;
        if (row >= kRows) continue;  // a format alone
        next.push_back({key(row, k % kCols), c->formula ? shifted(c->input, true, true, at, n) : c->input, c->format});
    }
    replaceAll(next, widths_, {at, 0});
    return true;
}

void Sheet::deleteRows(int at, int n)
{
    if (at < 0 || n <= 0) return;
    hb::json::Vec<Planned> next;
    for (int k = 0; k < kCells; ++k) {
        const Cell *c = cells_[k];
        const int row = k / kCols;
        if (c == nullptr || (row >= at && row < at + n)) continue;
        next.push_back({key(row >= at ? row - n : row, k % kCols),
                        c->formula ? shifted(c->input, true, false, at, n) : c->input, c->format});
    }
    replaceAll(next, widths_, {at, 0});
}

bool Sheet::insertCols(int at, int n)
{
    if (at < 0 || n <= 0 || at >= kCols) return false;
    const int used = usedCols();
    if (used > at && used + n > kCols) return false;
    hb::json::Vec<Planned> next;
    int16_t w[kCols];
    for (int c = 0; c < kCols; ++c) w[c] = c < at ? widths_[c] : c < at + n ? (int16_t)kWidth : widths_[c - n];
    for (int k = 0; k < kCells; ++k) {
        const Cell *c = cells_[k];
        if (c == nullptr) continue;
        const int col = k % kCols >= at ? k % kCols + n : k % kCols;
        if (col >= kCols) continue;
        next.push_back({key(k / kCols, col), c->formula ? shifted(c->input, false, true, at, n) : c->input, c->format});
    }
    replaceAll(next, w, {0, at});
    return true;
}

void Sheet::deleteCols(int at, int n)
{
    if (at < 0 || n <= 0) return;
    hb::json::Vec<Planned> next;
    int16_t w[kCols];
    for (int c = 0; c < kCols; ++c) w[c] = c < at ? widths_[c] : c + n < kCols ? widths_[c + n] : (int16_t)kWidth;
    for (int k = 0; k < kCells; ++k) {
        const Cell *c = cells_[k];
        const int col = k % kCols;
        if (c == nullptr || (col >= at && col < at + n)) continue;
        next.push_back({key(k / kCols, col >= at ? col - n : col),
                        c->formula ? shifted(c->input, false, false, at, n) : c->input, c->format});
    }
    replaceAll(next, w, {0, at});
}

void Sheet::sortRows(int first, int last, int col, bool down)
{
    if (!valid(first, col) || !valid(last, col) || first >= last) return;
    hb::json::Vec<int> order;
    for (int r = first; r <= last; ++r) order.push_back(r);
    auto rank = [](const Value &v) {
        return v.kind == Kind::Number ? 0 : v.kind == Kind::Text ? 1 : v.kind == Kind::Bool ? 2 : v.kind == Kind::Error ? 3 : 4;
    };
    std::stable_sort(order.begin(), order.end(), [&](int x, int y) {
        const Value &a = value(x, col), &b = value(y, col);
        const int ra = rank(a), rb = rank(b);
        if (ra == 4 || rb == 4) return ra < rb;  // empty ones last either way
        if (ra != rb) return down ? ra > rb : ra < rb;
        double d = a.num - b.num;
        if (a.kind == Kind::Text) d = strcasecmp(a.text.c_str(), b.text.c_str());
        return down ? d > 0 : d < 0;
    });
    hb::json::Vec<Planned> next;
    for (int k = 0; k < kCells; ++k) {
        const Cell *c = cells_[k];
        if (c != nullptr && (k / kCols < first || k / kCols > last)) next.push_back({k, c->input, c->format});
    }
    for (int r = first; r <= last; ++r) {
        const int from = order[(size_t)(r - first)];
        for (int x = 0; x < kCols; ++x) {
            const Cell *c = at(from, x);
            if (c == nullptr) continue;
            next.push_back({key(r, x), c->formula ? moved(c->input, r - from, 0) : c->input, c->format});
        }
    }
    replaceAll(next, widths_, {first, col});
}

Text Sheet::sumAbove(int row, int col) const
{
    int top = row;
    while (top > 0 && value(top - 1, col).kind == Kind::Number) --top;
    Text out;
    if (top == row) return out;
    RefTok r{};
    r.a = {top, col};
    r.b = {row - 1, col};
    r.range = true;
    out = "=SUM(";
    refText(r, &out);
    out += ')';
    return out;
}

Sheet::Stats Sheet::stats(const Range &r) const
{
    Stats s;
    for (int row = r.a.row; row <= r.b.row; ++row) {
        for (int col = r.a.col; col <= r.b.col; ++col) {
            const Value &v = value(row, col);
            if (v.kind != Kind::Empty) ++s.filled;
            if (v.kind == Kind::Number) ++s.numbers, s.sum += v.num;
        }
    }
    return s;
}

void Sheet::setWidth(int col, int px)
{
    px = std::clamp(px, kWidthMin, kWidthMax);
    if (col < 0 || col >= kCols || widths_[col] == px) return;
    // The steps keep the widths of their own time: this one goes into all.
    for (Step &s : steps_) s.wBefore[col] = s.wAfter[col] = (int16_t)px;
    widths_[col] = (int16_t)px;
    state_ = next_++;
}

void Sheet::setFrozen(bool row, bool col)
{
    if (row == frozenRow && col == frozenCol) return;
    frozenRow = row;
    frozenCol = col;
    state_ = next_++;
}

}  // namespace hb::sheet
