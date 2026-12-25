// Pure: no ESP-IDF (tests/ compiles this file on the host).
// Operator precedence with two explicit stacks (docs/apps/calc.md R1-R7).

#include "hb_expr.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hb::expr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kE = 2.71828182845904523536;
constexpr int kDepth = 64;  // pending numbers / operators

enum Op : uint8_t { kAdd, kSub, kMul, kDiv, kMod, kNeg, kPow, kParen, kFunc };

constexpr const char *kFuncs[] = {"sqrt", "cbrt", "abs",  "round", "floor", "ceil", "sin", "cos",  "tan", "asin",
                                  "acos", "atan", "sinh", "cosh",  "tanh",  "ln",   "log", "log2", "exp"};
enum Fn : uint8_t { Sqrt, Cbrt, Abs, Round, Floor, Ceil, Sin, Cos, Tan, Asin, Acos, Atan, Sinh, Cosh, Tanh, Ln, Log, Log2, Exp };
constexpr int kFuncCount = sizeof kFuncs / sizeof kFuncs[0];

int prec(Op op)
{
    switch (op) {
        case kAdd:
        case kSub: return 1;
        case kMul:
        case kDiv:
        case kMod: return 2;
        case kNeg: return 3;
        case kPow: return 4;
        default: return 0;  // a bracket: nothing pops it but its closing
    }
}

struct Value {
    double v;
    bool percent;  // exactly "x%": a + x% means a * (1 + x/100)
};
struct Pending {
    Op op;
    uint8_t fn;
    uint16_t rightAt;
};

// What came before the current position.
enum class Prev : uint8_t { Start, Operator, Open, Number, Name, Close, Percent, Bang };

class Eval {
public:
    Eval(std::string_view t, const Options &o) : t_(t), opt_(o) {}

    Result run()
    {
        if (t_.size() > kMaxLen) fail("too long");
        while (!failed_ && next()) {}
        if (!failed_ && expectsOperand()) {
            if (prev_ == Prev::Start) fail("nothing to work out");
            else if (prev_ == Prev::Open) fail("needs a number after (");
            else fail("needs a number at the end");
        }
        while (!failed_ && nOps_ > 0) {
            if (ops_[nOps_ - 1].op == kParen) fail("needs a closing bracket");
            else reduce();
        }
        if (!failed_) {
            r_.value = vals_[0].v == 0 ? 0 : vals_[0].v;  // no -0
            r_.ok = true;
        }
        return r_;
    }

private:
    bool expectsOperand() const { return prev_ == Prev::Start || prev_ == Prev::Operator || prev_ == Prev::Open; }

    void fail(const char *s)
    {
        if (failed_) return;
        failed_ = true;
        r_.lastOp = 0;
        snprintf(r_.error, sizeof r_.error, "%s", s);
    }
    // "not a number (sqrt of -1)"
    void notANumber(const char *what, double v)
    {
        char n[32], s[64];
        format(v, n, sizeof n);
        snprintf(s, sizeof s, "not a number (%s of %s)", what, n);
        fail(s);
    }

    void pushValue(double v, bool percent = false)
    {
        if (std::isnan(v)) return fail("not a number");
        if (std::isinf(v)) return fail("too large");
        if (nVals_ >= kDepth) return fail("too many brackets");
        vals_[nVals_++] = {v, percent};
    }
    void pushOp(Op op, uint8_t fn = 0, size_t rightAt = 0)
    {
        if (nOps_ >= kDepth) return fail("too many brackets");
        ops_[nOps_++] = {op, fn, (uint16_t)rightAt};
    }

    int rank(Op op) const { return op == kNeg && opt_.spreadsheet ? 5 : prec(op); }

    void binary(Op op, size_t rightAt)
    {
        const bool right = op == kPow && !opt_.spreadsheet;
        while (!failed_ && nOps_ > 0 && (rank(ops_[nOps_ - 1].op) > rank(op) || (!right && rank(ops_[nOps_ - 1].op) == rank(op))))
            reduce();
        if (!failed_) pushOp(op, 0, rightAt);
        prev_ = Prev::Operator;
    }

    void reduce()
    {
        const Pending p = ops_[--nOps_];
        r_.lastOp = 0;
        if (p.op == kNeg) {
            vals_[nVals_ - 1].v = -vals_[nVals_ - 1].v;  // -10% is still a percentage
            return;
        }
        const Value b = vals_[--nVals_], a = vals_[--nVals_];
        double v = 0;
        switch (p.op) {
            case kAdd:
            case kSub:
                if (b.percent) {
                    v = p.op == kAdd ? a.v * (1 + b.v) : a.v * (1 - b.v);
                } else {
                    v = p.op == kAdd ? a.v + b.v : a.v - b.v;
                    // 0.1 + 0.2 - 0.3 is 0 to a person: what is left is only
                    // the rounding of the last binary digits.
                    if (std::fabs(v) < 9e-16 * std::fmax(std::fabs(a.v), std::fabs(b.v))) v = 0;
                }
                break;
            case kMul: v = a.v * b.v; break;
            case kDiv:
                if (b.v == 0) return fail("divide by zero");
                v = a.v / b.v;
                break;
            case kMod:
                if (b.v == 0) return fail("divide by zero");
                v = std::fmod(a.v, b.v);
                if (v != 0 && (v < 0) != (b.v < 0)) v += b.v;  // -7 mod 3 = 2
                break;
            case kPow:
                if (a.v == 0 && b.v < 0) return fail("divide by zero");
                if (a.v < 0 && b.v != std::floor(b.v)) return notANumber("a root", a.v);
                v = std::pow(a.v, b.v);
                break;
            default: break;
        }
        pushValue(v);
        if (failed_) return;
        static constexpr char kSign[] = {'+', '-', '*', '/', 'm', 0, '^'};
        r_.lastOp = kSign[p.op];
        r_.rightAt = p.rightAt;
    }

    // Degrees: exact at the quarter turns, where pi's rounding would show.
    void trig(Fn f, double x)
    {
        double s, c;
        if (opt_.degrees) {
            double d = std::fmod(x, 360.0);
            if (d < 0) d += 360.0;
            if (d == 0 || d == 180) s = 0, c = d == 0 ? 1 : -1;
            else if (d == 90 || d == 270) s = d == 90 ? 1 : -1, c = 0;
            else s = std::sin(d * kPi / 180), c = std::cos(d * kPi / 180);
        } else {
            s = std::sin(x);
            c = std::cos(x);
            // sin(pi): pi itself is rounded, by up to 1e-16 of its size.
            const double eps = 2.5e-16 * std::fabs(x);
            if (std::fabs(x) > 1 && std::fabs(s) < eps) s = 0;
            if (std::fabs(x) > 1 && std::fabs(c) < eps) c = 0;
        }
        if (f == Tan && c == 0) return notANumber("tan", x);
        pushValue(f == Sin ? s : f == Cos ? c : s / c);
    }

    void apply(Fn f)
    {
        const double x = vals_[--nVals_].v;
        const double back = opt_.degrees ? 180 / kPi : 1;
        switch (f) {
            case Sqrt:
                if (x < 0) return notANumber("sqrt", x);
                return pushValue(std::sqrt(x));
            case Cbrt: return pushValue(std::cbrt(x));
            case Abs: return pushValue(std::fabs(x));
            case Round: return pushValue(std::round(x));
            case Floor: return pushValue(std::floor(x));
            case Ceil: return pushValue(std::ceil(x));
            case Sin:
            case Cos:
            case Tan: return trig(f, x);
            case Asin:
            case Acos:
                if (x < -1 || x > 1) return notANumber(kFuncs[f], x);
                return pushValue((f == Asin ? std::asin(x) : std::acos(x)) * back);
            case Atan: return pushValue(std::atan(x) * back);
            case Sinh: return pushValue(std::sinh(x));
            case Cosh: return pushValue(std::cosh(x));
            case Tanh: return pushValue(std::tanh(x));
            case Ln:
            case Log:
            case Log2:
                if (x <= 0) return notANumber(kFuncs[f], x);
                return pushValue(f == Ln ? std::log(x) : f == Log ? std::log10(x) : std::log2(x));
            case Exp: return pushValue(std::exp(x));
        }
    }

    // A value starts here: after another one it is multiplied (2pi, 3(4+1)).
    void operandStarts(size_t at)
    {
        if (expectsOperand()) return;
        if (prev_ == Prev::Percent) return fail("% is percent - for a remainder use mod");
        binary(kMul, at);
    }

    bool starts(const char *s) const { return t_.substr(i_).substr(0, strlen(s)) == s; }

    bool number()
    {
        size_t j = i_;
        int digits = 0, dots = 0;
        while (j < t_.size() && (isdigit((unsigned char)t_[j]) || t_[j] == '.')) {
            t_[j] == '.' ? ++dots : ++digits;
            ++j;
        }
        if (dots > 1 || digits == 0) {
            fail(dots > 1 ? "two points in one number" : "a point needs digits");
            return false;
        }
        // 1.5e-12, but 2e and 2exp(1) are 2 times something.
        if (j < t_.size() && (t_[j] == 'e' || t_[j] == 'E')) {
            size_t k = j + 1;
            if (k < t_.size() && (t_[k] == '-' || t_[k] == '+')) ++k;
            if (k < t_.size() && isdigit((unsigned char)t_[k])) {
                while (k < t_.size() && isdigit((unsigned char)t_[k])) ++k;
                j = k;
            }
        }
        if (!expectsOperand() && prev_ == Prev::Number) {
            fail("two numbers with nothing between");
            return false;
        }
        operandStarts(i_);
        if (failed_) return false;
        char buf[64];  // the UI task's stack is small
        const size_t n = j - i_;
        if (n >= sizeof buf) {
            fail("too many digits");
            return false;
        }
        memcpy(buf, t_.data() + i_, n);
        buf[n] = 0;
        pushValue(strtod(buf, nullptr));
        prev_ = Prev::Number;
        i_ = j;
        return !failed_;
    }

    bool name()
    {
        size_t j = i_;
        while (j < t_.size() && isalnum((unsigned char)t_[j])) ++j;
        const std::string_view raw = t_.substr(i_, j - i_);
        char low[24];
        if (raw.size() < sizeof low) {
            for (size_t k = 0; k < raw.size(); ++k) low[k] = (char)tolower((unsigned char)raw[k]);
            low[raw.size()] = 0;
        } else {
            low[0] = 0;
        }
        const size_t at = i_;
        i_ = j;
        if (strcmp(low, "mod") == 0 || strcmp(low, "of") == 0) {  // "15% of 80"
            if (expectsOperand()) {
                fail(low[0] == 'm' ? "needs a number before mod" : "needs a number before of");
                return false;
            }
            binary(low[0] == 'm' ? kMod : kMul, i_);
            return !failed_;
        }
        for (int f = 0; f < kFuncCount; ++f)
            if (strcmp(low, kFuncs[f]) == 0) return function((uint8_t)f, at);
        double v = 0;
        char err[64] = {};
        if (strcmp(low, "pi") == 0) v = kPi;
        else if (strcmp(low, "e") == 0) v = kE;
        else if (opt_.resolve == nullptr || !opt_.resolve(raw, &v, err, sizeof err, opt_.ctx)) {
            if (err[0] == 0) snprintf(err, sizeof err, "unknown name: %.*s", (int)(raw.size() < 24 ? raw.size() : 24), raw.data());
            fail(err);
            return false;
        }
        constant(v, at);
        return !failed_;
    }
    void constant(double v, size_t at)
    {
        operandStarts(at);
        if (!failed_) pushValue(v);
        prev_ = Prev::Name;
    }
    bool function(uint8_t f, size_t at)
    {
        operandStarts(at);
        while (i_ < t_.size() && t_[i_] == ' ') ++i_;
        if (!failed_ && (i_ >= t_.size() || t_[i_] != '(')) {
            char s[64];
            snprintf(s, sizeof s, "%s needs brackets: %s(2)", kFuncs[f], kFuncs[f]);
            fail(s);
        }
        if (failed_) return false;
        ++i_;
        pushOp(kParen, (uint8_t)(f + 1));
        prev_ = Prev::Open;
        return !failed_;
    }

    void close()
    {
        if (expectsOperand()) return fail(prev_ == Prev::Open ? "empty brackets" : "needs a number before )");
        while (!failed_ && nOps_ > 0 && ops_[nOps_ - 1].op != kParen) reduce();
        if (failed_) return;
        if (nOps_ == 0) return fail("a closing bracket too many");
        const uint8_t fn = ops_[--nOps_].fn;
        vals_[nVals_ - 1].percent = false;  // (10%) is a plain 0.1
        if (fn != 0) apply((Fn)(fn - 1));
        r_.lastOp = 0;
        prev_ = Prev::Close;
    }

    void op(Op o, size_t len)
    {
        i_ += len;
        if (expectsOperand()) {
            if (o == kAdd) return;  // +5
            if (o == kSub) return pushOp(kNeg);
            return fail(prev_ == Prev::Start ? "needs a number first" : "two operators in a row");
        }
        binary(o, i_);
    }

    void postfix(bool percent)
    {
        ++i_;
        if (expectsOperand()) return fail(percent ? "needs a number before %" : "needs a number before !");
        Value &x = vals_[nVals_ - 1];
        r_.lastOp = 0;
        if (percent) {
            x = {x.v / 100, !opt_.spreadsheet};
            prev_ = Prev::Percent;
            return;
        }
        if (x.v < 0 || x.v > 170 || x.v != std::floor(x.v)) return fail("! needs a whole number from 0 to 170");
        double f = 1;
        for (int k = 2; k <= (int)x.v; ++k) f *= k;
        x = {f, false};
        prev_ = Prev::Bang;
    }

    // One token. False at the end.
    bool next()
    {
        while (i_ < t_.size() && t_[i_] == ' ') ++i_;
        if (i_ >= t_.size()) return false;
        const char c = t_[i_];
        if (isdigit((unsigned char)c) || c == '.') return number();
        if (isalpha((unsigned char)c)) return name();
        switch (c) {
            case '+': op(kAdd, 1); return true;
            case '-': op(kSub, 1); return true;
            case '*': op(kMul, 1); return true;
            case '/':
            case '\\': op(kDiv, 1); return true;
            case '^': op(kPow, 1); return true;
            case '%': postfix(true); return true;
            case '!': postfix(false); return true;
            case ')':
                ++i_;
                close();
                return true;
            case '(':
                operandStarts(i_);
                ++i_;
                if (!failed_) pushOp(kParen);
                prev_ = Prev::Open;
                return true;
            case ',': fail("use a point, not a comma"); return false;
            default: break;
        }
        // Pasted signs.
        if (starts("\xC3\x97")) return op(kMul, 2), true;      // ×
        if (starts("\xC3\xB7")) return op(kDiv, 2), true;      // ÷
        if (starts("\xE2\x88\x92")) return op(kSub, 3), true;  // −
        if (starts("\xCF\x80")) {                              // π
            const size_t at = i_;
            i_ += 2;
            constant(kPi, at);
            return true;
        }
        if (starts("\xE2\x88\x9A")) {  // √
            const size_t at = i_;
            i_ += 3;
            return function(Sqrt, at);
        }
        char s[64];
        if ((unsigned char)c < 0x80) snprintf(s, sizeof s, "%c means nothing here", c);
        else snprintf(s, sizeof s, "a sign that means nothing here");
        fail(s);
        return false;
    }

    std::string_view t_;
    const Options &opt_;
    size_t i_ = 0;
    Prev prev_ = Prev::Start;
    bool failed_ = false;
    int nVals_ = 0, nOps_ = 0;
    Value vals_[kDepth];
    Pending ops_[kDepth];
    Result r_;
};

void trimZeros(char *s)
{
    if (strchr(s, '.') == nullptr) return;
    size_t n = strlen(s);
    while (n > 0 && s[n - 1] == '0') s[--n] = 0;
    if (n > 0 && s[n - 1] == '.') s[--n] = 0;
}

void scientific(double v, int digits, char *buf, size_t n)
{
    char s[48];
    snprintf(s, sizeof s, "%.*e", digits - 1, v);
    char *e = strchr(s, 'e');
    if (e == nullptr) {
        snprintf(buf, n, "%s", s);
        return;
    }
    const int x = atoi(e + 1);
    *e = 0;
    trimZeros(s);
    snprintf(buf, n, "%se%d", s, x);
}

void formatDigits(double v, int digits, char *buf, size_t n)
{
    const double a = std::fabs(v);
    if (a == 0) {
        snprintf(buf, n, "0");
        return;
    }
    if (!(a >= 1e-9 && a < 1e12)) return scientific(v, digits, buf, n);
    int dec = digits - 1 - (int)std::floor(std::log10(a));
    if (dec < 0) dec = 0;
    char s[48];
    snprintf(s, sizeof s, "%.*f", dec, v);
    trimZeros(s);
    snprintf(buf, n, "%s", strcmp(s, "-0") == 0 ? "0" : s);
}

}  // namespace

Result evaluate(std::string_view text, const Options &opt) { return Eval(text, opt).run(); }

void format(double v, char *buf, size_t n) { formatDigits(v, 10, buf, n); }
void formatFull(double v, char *buf, size_t n) { formatDigits(v, 15, buf, n); }

}  // namespace hb::expr
