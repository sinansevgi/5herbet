// hb_expr: sums as written (docs/apps/calc.md R1-R7).

#include <cmath>
#include <cstring>
#include <string>

#include "harness.h"
#include "hb_expr.h"

using namespace hb::expr;

static bool gives(const char *s, double want, bool deg = true)
{
    Options o;
    o.degrees = deg;
    const Result r = evaluate(s, o);
    const bool ok = r.ok && std::fabs(r.value - want) <= 1e-12 * std::fmax(1.0, std::fabs(want));
    if (!ok) printf("    %s -> %s %.17g (want %.17g)\n", s, r.ok ? "" : r.error, r.value, want);
    return ok;
}
static bool says(const char *s, const char *want)
{
    const Result r = evaluate(s);
    const bool ok = !r.ok && strcmp(r.error, want) == 0;
    if (!ok) printf("    %s -> '%s' %g (want '%s')\n", s, r.error, r.value, want);
    return ok;
}
static std::string shown(double v)
{
    char b[48];
    format(v, b, sizeof b);
    return b;
}

TEST(expr_precedence)
{
    CHECK(gives("12.5*4", 50));
    CHECK(gives("2+3*4", 14));
    CHECK(gives("10-2-3", 5));
    CHECK(gives("100/10/2", 5));
    CHECK(gives("-2^2", -4));
    CHECK(gives("2^3^2", 512));
    CHECK(gives("2^-1", 0.5));
    CHECK(gives("2^-1*3", 1.5));
    CHECK(gives("2*-3+1", -5));
    CHECK(gives("5--3", 8));
    CHECK(gives("--5", 5));
    CHECK(gives("+5", 5));
    CHECK(gives("(2+3)*4", 20));
    CHECK(gives("7\\2", 3.5));
    CHECK(gives("17 mod 5", 2));
    CHECK(gives("-7 mod 3", 2));
    CHECK(gives("7 mod -3", -2));
    CHECK(gives("2+17 mod 5*3", 8));  // mod with * and /, left to right
    CHECK(gives("-3!", -6));
    CHECK(gives("2^3!", 64));
    CHECK(gives("2 \xC3\x97 3 \xC3\xB7 4 \xE2\x88\x92 1", 0.5));
}

TEST(expr_implicit_mult)
{
    CHECK(gives("2pi", 2 * M_PI));
    CHECK(gives("2\xCF\x80", 2 * M_PI));
    CHECK(gives("3(4+1)", 15));
    CHECK(gives("2sqrt(9)", 6));
    CHECK(gives("2\xE2\x88\x9A(9)", 6));
    CHECK(gives("(1+2)(3+4)", 21));
    CHECK(gives("(1+2)3", 9));
    CHECK(gives("2pi^2", 2 * M_PI * M_PI));
    CHECK(gives("6/2(1+2)", 9));  // the same rank as * and /
    CHECK(gives("3!2", 12));
    CHECK(gives("2e", 2 * M_E));
    CHECK(gives("2exp(1)", 2 * M_E));
    CHECK(gives("2e3", 2000));
    CHECK(gives("1.5e-12", 1.5e-12));
    CHECK(says("2 3", "two numbers with nothing between"));
}

TEST(expr_percent)
{
    CHECK(gives("15%", 0.15));
    CHECK(gives("200+10%", 220));
    CHECK(gives("200-10%", 180));
    CHECK(gives("200*10%", 20));
    CHECK(gives("200/10%", 2000));
    CHECK(gives("15% of 80", 12));
    CHECK(gives("100+10%+10%", 121));
    CHECK(gives("100+50*10%", 105));   // 50 * 10% is a number, not a percentage
    CHECK(gives("100+(10%)", 100.1));
    CHECK(gives("100+-10%", 90));
    CHECK(gives("50+50+10%", 110));
    CHECK(says("10%3", "% is percent - for a remainder use mod"));
}

TEST(expr_functions_and_deg_rad)
{
    CHECK(gives("sin(30)", 0.5));
    CHECK(gives("sin(180)", 0));
    CHECK_EQ(evaluate("sin(180)").value, 0.0);
    CHECK_EQ(evaluate("cos(90)").value, 0.0);
    CHECK_EQ(evaluate("cos(-270)").value, 0.0);
    CHECK_EQ(evaluate("sin(450)").value, 1.0);
    CHECK(gives("tan(45)", 1));
    CHECK(gives("asin(0.5)", 30));
    CHECK(gives("acos(0)", 90));
    CHECK(gives("atan(1)", 45));
    CHECK(gives("sin(pi/2)", 1, false));
    CHECK(gives("sin(0.000000000000001)", 1e-15, false));  // small is not zero
    CHECK(gives("atan(1)*4", M_PI, false));
    Options rad;
    rad.degrees = false;
    CHECK_EQ(evaluate("sin(pi)", rad).value, 0.0);
    CHECK_EQ(evaluate("cos(pi/2)", rad).value, 0.0);
    CHECK(!evaluate("tan(pi/2)", rad).ok);
    CHECK(gives("sqrt(2)^2", 2));
    CHECK(gives("cbrt(-27)", -3));
    CHECK(gives("abs(-3)+round(2.5)+floor(-1.5)+ceil(1.2)", 3 + 3 - 2 + 2));
    CHECK(gives("ln(e)", 1));
    CHECK(gives("log(1000)", 3));
    CHECK(gives("log2(8)", 3));
    CHECK(gives("exp(0)+sinh(0)+cosh(0)+tanh(0)", 2));
    CHECK(gives("Sqrt(16)", 4));  // Aa held
    CHECK(gives("5!", 120));
    CHECK(gives("0!", 1));
    CHECK(gives("sqrt(sqrt(16))", 2));
}

TEST(expr_small_leftovers_are_zero)
{
    CHECK_EQ(evaluate("0.1+0.2-0.3").value, 0.0);
    CHECK(gives("1e-20+1e-20", 2e-20));
    CHECK(evaluate("1.000000000001-1").value != 0.0);
}

TEST(expr_names)
{
    Options o;
    o.resolve = [](std::string_view n, double *v, char *err, size_t len, void *) {
        if (n == "ans") return *v = 50, true;
        if (n == "m3") snprintf(err, len, "m3 is empty");
        return false;
    };
    CHECK_EQ(evaluate("ans*1.18", o).value, 59.0);
    CHECK_EQ(evaluate("2ans", o).value, 100.0);
    CHECK(strcmp(evaluate("m3+1", o).error, "m3 is empty") == 0);
    CHECK(strcmp(evaluate("foo+1", o).error, "unknown name: foo") == 0);
}

TEST(expr_format)
{
    CHECK_EQ(shown(50), std::string("50"));
    CHECK_EQ(shown(59.0 / 3), std::string("19.66666667"));
    CHECK_EQ(shown(0.1 + 0.2), std::string("0.3"));
    CHECK_EQ(shown(-0.0), std::string("0"));
    CHECK_EQ(shown(1.5e-12), std::string("1.5e-12"));
    CHECK_EQ(shown(1e-9), std::string("0.000000001"));
    CHECK_EQ(shown(1e12), std::string("1e12"));
    CHECK_EQ(shown(123456789012.0), std::string("123456789012"));  // no digit of a whole number lost
    CHECK_EQ(shown(-2.5), std::string("-2.5"));
    CHECK_EQ(shown(100), std::string("100"));
    CHECK_EQ(shown(1.23456789e300), std::string("1.23456789e300"));
    char b[48];
    formatFull(1.0 / 3, b, sizeof b);
    CHECK_EQ(std::string(b), std::string("0.333333333333333"));
    formatFull(0.1 + 0.2, b, sizeof b);
    CHECK_EQ(std::string(b), std::string("0.3"));
}

TEST(expr_errors)
{
    CHECK(says("1/0", "divide by zero"));
    CHECK(says("5 mod 0", "divide by zero"));
    CHECK(says("0^-1", "divide by zero"));
    CHECK(says("(1+2", "needs a closing bracket"));
    CHECK(says("sqrt(9", "needs a closing bracket"));
    CHECK(says("1+2)", "a closing bracket too many"));
    CHECK(says("()", "empty brackets"));
    CHECK(says("(1+)", "needs a number before )"));
    CHECK(says("foo", "unknown name: foo"));
    CHECK(says("sqrt(-1)", "not a number (sqrt of -1)"));
    CHECK(says("ln(0)", "not a number (ln of 0)"));
    CHECK(says("asin(2)", "not a number (asin of 2)"));
    CHECK(says("tan(90)", "not a number (tan of 90)"));
    CHECK(says("(-8)^0.5", "not a number (a root of -8)"));
    CHECK(says("10^400", "too large"));
    CHECK(says("1e999", "too large"));
    CHECK(says("171!", "! needs a whole number from 0 to 170"));
    CHECK(says("2.5!", "! needs a whole number from 0 to 170"));
    CHECK(says("5*", "needs a number at the end"));
    CHECK(says("5*/2", "two operators in a row"));
    CHECK(says("*2", "needs a number first"));
    CHECK(says("sin 30", "sin needs brackets: sin(2)"));
    CHECK(says("1.2.3", "two points in one number"));
    CHECK(says(".", "a point needs digits"));
    CHECK(says("1,5", "use a point, not a comma"));
    CHECK(says("2 # 3", "# means nothing here"));
    CHECK(says("", "nothing to work out"));
    CHECK(says("%", "needs a number before %"));
    // Depth is bounded, never a crash.
    CHECK(says(std::string(200, '(').c_str(), "too many brackets"));
    CHECK(says(std::string(200, '-').c_str(), "too many brackets"));
    CHECK(says(std::string(600, '1').c_str(), "too long"));
    CHECK(says(std::string(100, '1').c_str(), "too many digits"));
    CHECK(gives((std::string(50, '(') + "1" + std::string(50, ')')).c_str(), 1));
}

TEST(expr_last_operation)
{
    const auto rep = [](const char *s) {
        const Result r = evaluate(s);
        return r.lastOp == 0 ? std::string() : std::string(1, r.lastOp) + "|" + (s + r.rightAt);
    };
    CHECK_EQ(rep("12.5*4"), std::string("*|4"));
    CHECK_EQ(rep("2+3*4"), std::string("+|3*4"));
    CHECK_EQ(rep("10-2-3"), std::string("-|3"));
    CHECK_EQ(rep("200+10%"), std::string("+|10%"));
    CHECK_EQ(rep("2^3^2"), std::string("^|3^2"));
    CHECK_EQ(rep("3(4+1)"), std::string("*|(4+1)"));
    CHECK_EQ(rep("(1+2)"), std::string());
    CHECK_EQ(rep("sqrt(2)"), std::string());
    CHECK_EQ(rep("-2^2"), std::string());
    CHECK_EQ(rep("5"), std::string());
    CHECK_EQ(rep("2+3!"), std::string("+|3!"));
}
