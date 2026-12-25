// Pure: no ESP-IDF (tests/ compiles this file on the host).
// Formulas (docs/apps/sheet.md R1-R4). The innermost brackets are worked out
// first and their value put in their place under a name of its own ("ZZ007"),
// until no bracket is left: no recursion, and errors are values, so
// IF(B1=0,0,A1/B1) gives 0 although A1/B1 is an error.

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "hb_expr.h"
#include "hb_sheet.h"

namespace hb::sheet {

namespace {

bool alnum(char c) { return isalnum((unsigned char)c) != 0; }
bool digit(char c) { return isdigit((unsigned char)c) != 0; }

std::string_view trim(std::string_view s)
{
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
    return s;
}

// One name at f[i]: "$B$12". The length, or 0.
size_t onePos(std::string_view f, size_t i, Pos *p, bool *absRow, bool *absCol)
{
    size_t j = i;
    *absCol = j < f.size() && f[j] == '$';
    if (*absCol) ++j;
    if (j >= f.size() || !isalpha((unsigned char)f[j])) return 0;
    const int col = toupper((unsigned char)f[j++]) - 'A';
    *absRow = j < f.size() && f[j] == '$';
    if (*absRow) ++j;
    int row = 0, n = 0;
    while (j < f.size() && digit(f[j]) && n < 4) row = row * 10 + (f[j++] - '0'), ++n;
    if (n == 0 || n > 3 || row < 1 || row > kRows) return 0;
    if (j < f.size() && (alnum(f[j]) || f[j] == '(' || f[j] == '_' || f[j] == '$')) return 0;
    *p = {row - 1, col};
    return j - i;
}

Value number(double v)
{
    Value r;
    r.kind = Kind::Number;
    r.num = v;
    return r;
}
Value boolean(bool b)
{
    Value r;
    r.kind = Kind::Bool;
    r.num = b;
    return r;
}
Value error(Err e)
{
    Value r;
    r.kind = Kind::Error;
    r.err = e;
    return r;
}
Value textValue(std::string_view s)
{
    Value r;
    r.kind = Kind::Text;
    r.text.assign(s.data(), s.size());
    return r;
}

int compareText(const Text &a, const Text &b)
{
    const size_t n = a.size() < b.size() ? a.size() : b.size();
    for (size_t i = 0; i < n; ++i) {
        const int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[i]);
        if (x != y) return x < y ? -1 : 1;
    }
    return a.size() < b.size() ? -1 : a.size() > b.size();
}

// Numbers before text before TRUE / FALSE, as Excel orders them; an empty cell
// equals both 0 and "".
int compareValues(const Value &a, const Value &b)
{
    if (a.kind == Kind::Empty && b.kind == Kind::Text) return b.text.empty() ? 0 : -1;
    if (b.kind == Kind::Empty && a.kind == Kind::Text) return a.text.empty() ? 0 : 1;
    auto rank = [](Kind k) { return k == Kind::Text ? 1 : k == Kind::Bool ? 2 : 0; };
    const bool num = a.kind != Kind::Text && b.kind != Kind::Text;
    if ((a.kind == Kind::Empty || b.kind == Kind::Empty) && num) return a.num < b.num ? -1 : a.num > b.num;
    if (rank(a.kind) != rank(b.kind)) return rank(a.kind) < rank(b.kind) ? -1 : 1;
    if (a.kind == Kind::Text) return compareText(a.text, b.text);
    return a.num < b.num ? -1 : a.num > b.num;
}

class Work {
public:
    explicit Work(const Sheet &s) : sheet_(s) {}

    Value run(std::string_view f)
    {
        if (!f.empty() && f[0] == '=') f.remove_prefix(1);
        if (!prepare(f)) return error(Err::Value);
        for (;;) {
            const size_t close = buf_.find(')');
            const size_t open = close == Text::npos ? buf_.find('(') : buf_.rfind('(', close);
            if (close == Text::npos && open == Text::npos) break;
            if (close == Text::npos || open == Text::npos) return error(Err::Value);  // an odd bracket
            size_t name = open;
            while (name > 0 && alnum(buf_[name - 1])) --name;
            while (name < open && digit(buf_[name])) ++name;  // 2(3+1)
            const Value v = call(std::string_view(buf_).substr(name, open - name),
                                 std::string_view(buf_).substr(open + 1, close - open - 1));
            if (!replace(name, close + 1, v)) return error(Err::Value);
        }
        Value v = flat(buf_);
        if (v.kind == Kind::Empty) return number(0);  // =A1 of an empty cell
        return v;
    }

private:
    // Quoted text and #REF! become names; '$' has done its work already.
    bool prepare(std::string_view f)
    {
        for (size_t i = 0; i < f.size();) {
            if (f[i] == '"') {
                Text s;
                size_t j = i + 1;
                for (;; ++j) {
                    if (j >= f.size()) return false;  // no closing quote
                    if (f[j] != '"') s += f[j];
                    else if (j + 1 < f.size() && f[j + 1] == '"') s += '"', ++j;
                    else break;
                }
                if (!name(textValue(s))) return false;
                i = j + 1;
            } else if (f.substr(i, 5) == "#REF!") {
                if (!name(error(Err::Ref))) return false;
                i += 5;
            } else {
                if (f[i] != '$') buf_ += f[i];
                ++i;
            }
        }
        return true;
    }

    bool name(const Value &v)
    {
        if (temps_.size() >= 1000) return false;
        char n[24];
        snprintf(n, sizeof n, " ZZ%03u ", (unsigned)temps_.size());
        buf_ += n;
        temps_.push_back(v);
        return true;
    }
    bool replace(size_t from, size_t to, const Value &v)
    {
        const Text tail(buf_, to);
        buf_.resize(from);
        if (!name(v)) return false;
        buf_ += tail;
        return true;
    }

    // "ZZ007", or null.
    const Value *temp(std::string_view s) const
    {
        if (s.size() != 5 || s[0] != 'Z' || s[1] != 'Z' || !digit(s[2]) || !digit(s[3]) || !digit(s[4])) return nullptr;
        const size_t i = (size_t)((s[2] - '0') * 100 + (s[3] - '0') * 10 + (s[4] - '0'));
        return i < temps_.size() ? &temps_[i] : nullptr;
    }

    // ---- without brackets: comparisons, then &, then hb_expr ----------------

    Value flat(std::string_view s)
    {
        Value left;
        char op = 0;  // '=' '<' '>' 'n' (<>) 'l' (<=) 'g' (>=)
        bool have = false;
        size_t from = 0;
        for (size_t i = 0; i <= s.size(); ++i) {
            const bool end = i == s.size();
            if (!end && s[i] != '=' && s[i] != '<' && s[i] != '>') continue;
            const Value right = joined(s.substr(from, i - from));
            if (!have) left = right;
            else if (left.kind == Kind::Error) {}
            else if (right.kind == Kind::Error) left = right;
            else {
                const int c = compareValues(left, right);
                left = boolean(op == '=' ? c == 0 : op == 'n' ? c != 0 : op == '<' ? c < 0 : op == '>' ? c > 0
                               : op == 'l' ? c <= 0 : c >= 0);
            }
            if (end) break;
            have = true;
            op = s[i];
            if (op == '<' && i + 1 < s.size() && s[i + 1] == '>') op = 'n', ++i;
            else if (op != '=' && i + 1 < s.size() && s[i + 1] == '=') op = op == '<' ? 'l' : 'g', ++i;
            from = i + 1;
        }
        return left;
    }

    Value joined(std::string_view s)
    {
        if (s.find('&') == std::string_view::npos) return arithmetic(s);
        Value all = textValue("");
        for (size_t from = 0;;) {
            size_t to = s.find('&', from);
            const Value v = arithmetic(s.substr(from, to == std::string_view::npos ? to : to - from));
            if (v.kind == Kind::Error) return v;
            if (v.kind == Kind::Text) all.text += v.text;
            else if (v.kind == Kind::Bool) all.text += v.num != 0 ? "TRUE" : "FALSE";
            else if (v.kind == Kind::Number) {
                char n[40];
                hb::expr::format(v.num, n, sizeof n);
                all.text += n;
            }
            if (to == std::string_view::npos) return all;
            from = to + 1;
        }
    }

    // One value as it is (text stays text), or a sum for hb_expr.
    Value arithmetic(std::string_view s)
    {
        s = trim(s);
        if (s.empty()) return error(Err::Value);
        if (const Value *t = temp(s)) return *t;
        Pos p;
        if (parsePos(s, &p)) return sheet_.value(p.row, p.col);
        if (equals(s, "TRUE") || equals(s, "FALSE")) return boolean(s.size() == 4);
        fault_ = Err::None;
        hb::expr::Options opt;
        opt.degrees = false;
        opt.spreadsheet = true;
        opt.resolve = resolve;
        opt.ctx = this;
        const hb::expr::Result r = hb::expr::evaluate(s, opt);
        if (r.ok) return number(r.value);
        if (fault_ != Err::None) return error(fault_);
        if (strcmp(r.error, "divide by zero") == 0) return error(Err::Div0);
        if (strncmp(r.error, "unknown name", 12) == 0) return error(Err::Name);
        return error(Err::Value);
    }

    static bool resolve(std::string_view name, double *v, char *err, size_t n, void *ctx)
    {
        Work &w = *static_cast<Work *>(ctx);
        const Value *x = w.temp(name);
        Pos p;
        if (x == nullptr && parsePos(name, &p)) x = &w.sheet_.value(p.row, p.col);
        if (x == nullptr) {
            if (!equals(name, "TRUE") && !equals(name, "FALSE")) return false;
            *v = name.size() == 4;
            return true;
        }
        if (x->kind != Kind::Error && x->kind != Kind::Text) {
            *v = x->kind == Kind::Empty ? 0 : x->num;
            return true;
        }
        w.fault_ = x->kind == Kind::Error ? x->err : Err::Value;
        snprintf(err, n, "not a number");
        return false;
    }

    static bool equals(std::string_view a, const char *b)
    {
        if (a.size() != strlen(b)) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (toupper((unsigned char)a[i]) != b[i]) return false;
        return true;
    }

    // ---- functions ------------------------------------------------------------

    static constexpr int kArgs = 32;

    // The cells an argument names; false when it is a value.
    static bool cellsOf(std::string_view s, Range *r)
    {
        s = trim(s);
        const size_t colon = s.find(':');
        Pos a, b;
        if (colon == std::string_view::npos) {
            if (!parsePos(s, &a)) return false;
            b = a;
        } else if (!parsePos(trim(s.substr(0, colon)), &a) || !parsePos(trim(s.substr(colon + 1)), &b)) {
            return false;
        }
        *r = between(a, b);
        return true;
    }

    struct Totals {
        double sum = 0, min = 0, max = 0;
        int numbers = 0, filled = 0, truths = 0, logical = 0;
        Err err = Err::None;
        void add(double v)
        {
            min = numbers == 0 || v < min ? v : min;
            max = numbers == 0 || v > max ? v : max;
            sum += v;
            ++numbers;
        }
    };

    Totals total(const std::string_view *args, int n)
    {
        Totals t;
        for (int i = 0; i < n; ++i) {
            Range r;
            if (cellsOf(args[i], &r)) {
                for (int row = r.a.row; row <= r.b.row; ++row) {
                    for (int col = r.a.col; col <= r.b.col; ++col) {
                        const Cell *c = sheet_.at(row, col);
                        if (c == nullptr || c->value.kind == Kind::Empty) continue;
                        const Value &v = c->value;
                        ++t.filled;
                        if (v.kind == Kind::Error && t.err == Err::None) t.err = v.err;
                        if (v.kind == Kind::Number) t.add(v.num);
                        if (v.kind == Kind::Number || v.kind == Kind::Bool) ++t.logical, t.truths += v.num != 0;
                    }
                }
                continue;
            }
            const Value v = flat(args[i]);
            if (v.kind == Kind::Empty) continue;
            ++t.filled;
            if (v.kind == Kind::Error || v.kind == Kind::Text) {
                if (t.err == Err::None) t.err = v.kind == Kind::Error ? v.err : Err::Value;
                continue;
            }
            t.add(v.num);
            ++t.logical;
            t.truths += v.num != 0;
        }
        return t;
    }

    // An argument that must be a number.
    bool numeric(std::string_view s, double *out, Value *bad)
    {
        const Value v = flat(s);
        if (v.kind == Kind::Error || v.kind == Kind::Text) {
            *bad = v.kind == Kind::Error ? v : error(Err::Value);
            return false;
        }
        *out = v.num;
        return true;
    }

    Value call(std::string_view fn, std::string_view inner)
    {
        std::string_view args[kArgs];
        int n = 0;
        if (!trim(inner).empty()) {
            for (size_t from = 0;;) {
                const size_t to = inner.find(',', from);
                if (n >= kArgs) return error(Err::Value);
                args[n++] = inner.substr(from, to == std::string_view::npos ? to : to - from);
                if (to == std::string_view::npos) break;
                from = to + 1;
            }
        }
        if (fn.empty()) return n == 1 ? flat(args[0]) : error(Err::Value);
        if (equals(fn, "PI")) return n == 0 ? number(3.14159265358979323846) : error(Err::Value);
        if (n == 0) return known(fn) ? error(Err::Value) : error(Err::Name);

        const bool avg = equals(fn, "AVERAGE"), min = equals(fn, "MIN"), max = equals(fn, "MAX");
        if (equals(fn, "SUM") || avg || min || max) {
            const Totals t = total(args, n);
            if (t.err != Err::None) return error(t.err);
            if (avg && t.numbers == 0) return error(Err::Div0);
            return number(avg ? t.sum / t.numbers : min ? t.min : max ? t.max : t.sum);
        }
        if (equals(fn, "COUNT")) return number(total(args, n).numbers);
        if (equals(fn, "COUNTA")) return number(total(args, n).filled);
        if (equals(fn, "AND") || equals(fn, "OR")) {
            const Totals t = total(args, n);
            if (t.err != Err::None) return error(t.err);
            if (t.logical == 0) return error(Err::Value);
            return boolean(equals(fn, "OR") ? t.truths > 0 : t.truths == t.logical);
        }
        double x = 0, y = 0;
        Value bad;
        if (equals(fn, "NOT")) {
            if (n != 1) return error(Err::Value);
            return numeric(args[0], &x, &bad) ? boolean(x == 0) : bad;
        }
        if (equals(fn, "IF")) {
            if (n < 2 || n > 3) return error(Err::Value);
            if (!numeric(args[0], &x, &bad)) return bad;
            if (x == 0 && n == 2) return boolean(false);
            return flat(args[x != 0 ? 1 : 2]);
        }
        if (equals(fn, "ROUND")) {
            if (n > 2) return error(Err::Value);
            if (!numeric(args[0], &x, &bad) || (n == 2 && !numeric(args[1], &y, &bad))) return bad;
            if (y < -15 || y > 15) return number(x);
            const double scale = std::pow(10.0, std::trunc(y));
            const double z = x * scale;
            if (std::fabs(z) >= 1e15) return number(x);  // no digits there to round
            // 1.005 is stored a hair under itself; a person means the half.
            return number(std::round(z + std::copysign(std::fabs(z) * 1e-15, z)) / scale);
        }
        if (equals(fn, "INT")) {
            if (n != 1) return error(Err::Value);
            return numeric(args[0], &x, &bad) ? number(std::floor(x)) : bad;
        }
        if (equals(fn, "MOD")) {
            if (n != 2) return error(Err::Value);
            if (!numeric(args[0], &x, &bad) || !numeric(args[1], &y, &bad)) return bad;
            if (y == 0) return error(Err::Div0);
            const double m = std::fmod(x, y);
            return number(m != 0 && (m < 0) != (y < 0) ? m + y : m);
        }
        // The functions of one number are hb_expr's.
        if (!known(fn)) return error(Err::Name);
        if (n != 1) return error(Err::Value);
        if (!numeric(args[0], &x, &bad)) return bad;
        temps_.push_back(number(x));
        char s[48];
        snprintf(s, sizeof s, "%.*s(ZZ%03u)", (int)fn.size(), fn.data(), (unsigned)temps_.size() - 1);
        return arithmetic(s);
    }

    static bool known(std::string_view fn)
    {
        static constexpr const char *kNames[] = {"SQRT", "CBRT", "ABS",  "FLOOR", "CEIL", "SIN", "COS", "TAN",  "ASIN",
                                                 "ACOS", "ATAN", "SINH", "COSH",  "TANH", "LN",  "LOG", "LOG2", "EXP",
                                                 "SUM",  "AVERAGE", "MIN", "MAX", "COUNT", "COUNTA", "AND", "OR",
                                                 "NOT",  "IF", "ROUND", "INT", "MOD"};
        for (const char *k : kNames)
            if (equals(fn, k)) return true;
        return false;
    }

    const Sheet &sheet_;
    Text buf_;
    hb::json::Vec<Value> temps_;
    Err fault_ = Err::None;
};

}  // namespace

bool parsePos(std::string_view s, Pos *out)
{
    bool r, c;
    return !s.empty() && onePos(s, 0, out, &r, &c) == s.size();
}

bool nextRef(std::string_view f, size_t *at, size_t *end, RefTok *out)
{
    for (size_t i = *at; i < f.size();) {
        const char c = f[i];
        if (c == '"') {  // "" inside is two texts end to end: the same to skip
            i = f.find('"', i + 1);
            if (i == std::string_view::npos) return false;
            ++i;
            continue;
        }
        if (digit(c) || c == '.') {  // 1E5 is a number, not column E
            while (i < f.size() && (digit(f[i]) || f[i] == '.')) ++i;
            if (i < f.size() && (f[i] == 'E' || f[i] == 'e')) {
                size_t j = i + 1;
                if (j < f.size() && (f[j] == '+' || f[j] == '-')) ++j;
                if (j < f.size() && digit(f[j])) {
                    while (j < f.size() && digit(f[j])) ++j;
                    i = j;
                }
            }
            continue;
        }
        if (c != '$' && !isalpha((unsigned char)c)) {
            ++i;
            continue;
        }
        RefTok r{};
        if (const size_t n = onePos(f, i, &r.a, &r.absRowA, &r.absColA)) {
            size_t e = i + n;
            if (e < f.size() && f[e] == ':') {
                if (const size_t m = onePos(f, e + 1, &r.b, &r.absRowB, &r.absColB)) {
                    r.range = true;
                    e += 1 + m;
                }
            }
            if (!r.range) r.b = r.a;
            *at = i;
            *end = e;
            *out = r;
            return true;
        }
        ++i;  // a name: skip all of it
        while (i < f.size() && alnum(f[i])) ++i;
    }
    return false;
}

void refText(const RefTok &r, Text *out)
{
    char s[32];
    auto one = [&](Pos p, bool absRow, bool absCol) {
        snprintf(s, sizeof s, "%s%c%s%d", absCol ? "$" : "", 'A' + p.col, absRow ? "$" : "", p.row + 1);
        *out += s;
    };
    one(r.a, r.absRowA, r.absColA);
    if (!r.range) return;
    *out += ':';
    one(r.b, r.absRowB, r.absColB);
}

void usesOf(std::string_view f, hb::json::Vec<Range> *out)
{
    out->clear();
    size_t i = 0, end = 0;
    RefTok r;
    while (nextRef(f, &i, &end, &r)) {
        out->push_back(between(r.a, r.b));
        i = end;
    }
}

Value evaluateFormula(std::string_view f, const Sheet &sheet) { return Work(sheet).run(f); }

}  // namespace hb::sheet
