#pragma once

// hb_expr — sums as they are written, to a number (docs/apps/calc.md §7).
// Pure: no ESP-IDF, no LVGL, no files, no allocation. Shared by Calc and,
// later, Sheet, which gives its cells through the same name callback.
//
// The evaluator keeps its own small stacks (no recursion): it runs on the UI
// task for every key typed, and a line of 500 brackets must not cost its stack.

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace hb::expr {

constexpr size_t kMaxLen = 512;  // bytes of one expression

// A name the evaluator does not know itself (`ans`, `m3`, a cell). True with
// *value set; or false, with a sentence in `err` when there is one to say
// ("m3 is empty"), else the name is reported as unknown.
using Resolve = bool (*)(std::string_view name, double *value, char *err, size_t errLen, void *ctx);

struct Options {
    bool degrees = true;  // sin(30) = 0.5, asin(0.5) = 30
    // As Excel and LibreOffice read it, so a sheet's file totals the same on a
    // PC: 10% is 0.1 everywhere (200+10% = 200.1), -2^2 = 4, 2^3^2 = 64.
    bool spreadsheet = false;
    Resolve resolve = nullptr;
    void *ctx = nullptr;
};

struct Result {
    bool ok = false;
    double value = 0;
    char error[64] = {};  // a sentence, when !ok
    // The operation done last, when it is one with two sides ("* 1.18" of
    // "50 * 1.18"): what a repeat applies to the new answer. op is '+', '-',
    // '*', '/', '^', 'm' (mod), or 0; its right side is the text from
    // `rightAt` to the end.
    char lastOp = 0;
    uint16_t rightAt = 0;
};

Result evaluate(std::string_view text, const Options &opt = {});

// As shown: at most 10 significant digits (a whole number below 1e12 keeps
// all of its own), trailing zeros dropped, "1.5e-12" outside 1e-9 ... 1e12.
void format(double v, char *buf, size_t n);
// As put back into a sum: 15 significant digits.
void formatFull(double v, char *buf, size_t n);

}  // namespace hb::expr
