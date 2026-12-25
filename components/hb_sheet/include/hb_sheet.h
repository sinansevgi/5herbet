#pragma once

// hb_sheet — a sheet of cells: what was typed, what it works out to, and its
// CSV file (docs/apps/sheet.md §7). Pure: no ESP-IDF, no LVGL, no files.
// Memory is cJSON's (PSRAM on the device). Not thread-safe.
//
// What a cell holds ("input") is always in the file's form, whatever the
// screen shows: a point for decimals, commas between arguments, '=' before a
// formula. canonical() and shown() turn typing into it and back.
//
// Arithmetic is hb_expr's; this library adds what a sheet has beyond it:
// cells, ranges, text, comparisons, functions of several values. Nothing here
// recurses: it runs on the UI task, and a column can depend on itself 999 deep.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "hb_json.h"

namespace hb::sheet {

using Text = std::basic_string<char, std::char_traits<char>, hb::json::Allocator<char>>;

constexpr int kCols = 26, kRows = 999;  // docs/apps/sheet.md D5
constexpr size_t kMaxInput = 500;       // bytes in one cell; hb_expr takes 512
constexpr int kUndo = 50;
constexpr int kSchema = 1;
constexpr int kWidth = 130, kWidthMin = 60, kWidthMax = 600;  // px

enum class Kind : uint8_t { Empty, Number, Text, Bool, Error };
enum class Err : uint8_t { None, Div0, Ref, Name, Value, Cycle };
const char *errName(Err e);      // "#DIV/0!"
const char *errSentence(Err e);  // "It divides by zero"

struct Value {
    Kind kind = Kind::Empty;
    Err err = Err::None;
    double num = 0;  // Number, and 0 / 1 of a Bool
    Text text;
};

enum class Format : uint8_t { General, Two, Thousands, Percent, Date, Count };

struct Pos {
    int row = 0, col = 0;
    bool operator==(const Pos &) const = default;
};
// Inclusive, a is the top left corner.
struct Range {
    Pos a, b;
};
Range between(Pos p, Pos q);
bool inside(const Range &r, int row, int col);
bool valid(int row, int col);

// "B12", "$b$12"; false when it is not one cell's name.
bool parsePos(std::string_view s, Pos *out);
void posName(Pos p, char *buf, size_t n);

struct Cell {
    Text input;
    Value value;
    Format format = Format::General;
    bool formula = false;
    hb::json::Vec<Range> uses;  // of a formula
};

// A number as a person writes one; not "007", not more than 15 digits (a phone
// or card number stays text). "12%" is 0.12.
bool parseNumber(std::string_view s, double *out);

// What was typed, in the file's form. `comma`: decimals are typed with a comma
// (and arguments then with ';').
Text canonical(std::string_view typed, bool comma);
// The file's form as the entry shows it.
Text shown(std::string_view input, bool comma);

struct LoadInfo {
    bool cut = false;      // more rows, columns or text than a sheet holds (R8)
    bool badUtf8 = false;
    char separator = ',';
};

class Sheet {
public:
    Sheet();
    ~Sheet();
    Sheet(const Sheet &) = delete;
    Sheet &operator=(const Sheet &) = delete;

    void clear();  // an empty sheet, nothing to undo

    // Null for an empty cell.
    const Cell *at(int row, int col) const;
    std::string_view input(int row, int col) const;
    const Value &value(int row, int col) const;
    // The last used row and column + 1; 0 when empty.
    int usedRows() const;
    int usedCols() const;

    // As the cell shows it (a Date cell's text is the caller's to format).
    Text display(int row, int col, bool comma) const;

    // ---- changes; each is one step of undo, and works everything out again --
    void set(int row, int col, std::string_view input);
    void clearCells(const Range &r);
    void setFormat(const Range &r, Format f);
    // Puts `cells` (from copy()) at `to`; relative references move along
    // unless `asIs` (a cut). A block of one fills all of `to`.
    struct Block {
        int rows = 0, cols = 0;
        Pos from;
        hb::json::Vec<Text> inputs;  // row by row
        hb::json::Vec<Format> formats;
    };
    Block copy(const Range &r) const;
    bool paste(const Block &b, const Range &to, bool asIs);  // false: does not fit
    // Tab-separated lines, as other apps copy a table.
    bool pasteText(std::string_view text, Pos to, bool comma);
    Text asText(const Range &r, bool comma) const;
    // The first row of `r` into the rest; of one row: the row above into it.
    void fillDown(const Range &r);
    // False when the last row / column is in use: nothing may fall off.
    bool insertRows(int at, int n);
    void deleteRows(int at, int n);
    bool insertCols(int at, int n);
    void deleteCols(int at, int n);
    // Whole rows by the values in `col`: numbers, then text, empty ones last.
    void sortRows(int first, int last, int col, bool down);

    bool undo(Pos *where);
    bool redo(Pos *where);

    // "=SUM(B1:B3)" of the numbers right above; empty when there are none.
    Text sumAbove(int row, int col) const;
    struct Stats {
        double sum = 0;
        int numbers = 0, filled = 0;
    };
    Stats stats(const Range &r) const;

    // The first cell of a circle of formulas, if there is one.
    bool cycle(Pos *where) const;
    // Set when the formulas together read more cells than a key press may
    // wait for: they show #VALUE! until there are fewer.
    bool tooHeavy() const { return heavy_; }

    // Differs from what was last loaded or marked saved.
    uint32_t state() const { return state_; }
    bool modified() const { return state_ != saved_; }
    void markSaved(uint32_t state) { saved_ = state; }

    int width(int col) const { return widths_[col]; }
    void setWidth(int col, int px);  // not an undo step; marks the sheet modified
    bool frozenRow = false, frozenCol = false;
    void setFrozen(bool row, bool col);

    // ---- files (docs/apps/sheet.md §6) --------------------------------------
    // CSV: ',' ';' or tab (seen from the first line), quotes, CRLF, a BOM.
    LoadInfo loadCsv(std::string_view csv);
    Text toCsv() const;
    // The side file: widths, formats, frozen panes. False: damaged, ignored.
    bool loadSide(std::string_view json);
    hb::json::Text toSide() const;
    bool sideNeeded() const;

private:
    struct Item {
        int key;
        Text before, after;
        Format fBefore, fAfter;
    };
    struct Step {
        hb::json::Vec<Item> items;
        int16_t wBefore[kCols], wAfter[kCols];
        uint32_t before, after;
        Pos where;
    };
    struct Planned {
        int key;
        Text input;
        Format format;
    };
    static int key(int row, int col) { return row * kCols + col; }
    void put(int key, std::string_view input, Format f);
    void drop(int key);
    void change(Step &&s);
    void apply(const Step &s, bool forward);
    // One step that turns the whole sheet into `next` (rows and columns moved).
    void replaceAll(hb::json::Vec<Planned> &next, const int16_t *widths, Pos where);
    void recalc();
    void evaluateCell(Cell &c);
    void removeAll();

    Cell **cells_ = nullptr;  // kRows * kCols
    hb::json::Vec<uint8_t> marks_;  // recalc()'s
    int16_t widths_[kCols];
    hb::json::Vec<Step> steps_;
    size_t at_ = 0;  // steps_ before this one are done, from it on undone
    uint32_t state_ = 0, saved_ = 0, next_ = 1;
    bool heavy_ = false, haveCycle_ = false;
    Pos cycle_;
};

// ---- formulas (formula.cpp) -------------------------------------------------

// A cell or range written in a formula. Calls `fn` for each, in order, and
// puts what it returns in its place.
struct RefTok {
    Pos a, b;
    bool absRowA, absColA, absRowB, absColB, range;
};
void refText(const RefTok &r, Text *out);
template <typename F>
Text mapRefs(std::string_view formula, F fn);

void usesOf(std::string_view formula, hb::json::Vec<Range> *out);
Value evaluateFormula(std::string_view formula, const Sheet &sheet);

// The next cell or range at or after *i, outside quotes and names; *i is left
// at its first byte and *end after it.
bool nextRef(std::string_view f, size_t *i, size_t *end, RefTok *out);

template <typename F>
Text mapRefs(std::string_view f, F fn)
{
    Text out;
    size_t done = 0, i = 0, end = 0;
    RefTok r;
    while (nextRef(f, &i, &end, &r)) {
        out.append(f.data() + done, i - done);
        fn(r, &out);
        done = i = end;
    }
    out.append(f.data() + done, f.size() - done);
    return out;
}

}  // namespace hb::sheet
