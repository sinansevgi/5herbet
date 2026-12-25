#pragma once

// Markdown tables, edited cell by cell (docs/apps/word.md "Tables",
// DECISIONS 2026-12-19). Pure: the editor asks these rules before every edit
// on a table line, and lays out the columns from cells(). tests/ runs it.
//
// A table row is a line that starts (after blanks) with '|'. Its cells lie
// between unescaped pipes ("\|" is text); text after the last pipe, when the
// row has no closing pipe, is a last cell. Columns are byte offsets.

#include <cstdint>
#include <string_view>

#include "hb_text.h"

namespace hb::word::table {

struct Cell {
    uint32_t start;  // just after the pipe before it
    uint32_t end;    // at the pipe after it (or the line's end)
};

bool isRow(std::string_view line);
// The rule under the header: only '|', '-', ':' and blanks, at least one '-'.
bool isSeparator(std::string_view line);
// The cells of a row (empty for a line that is not one).
void cells(std::string_view line, Vec<Cell> &out);
int cellCount(std::string_view line);
// The cell holding `col` (start <= col <= end), -1 when outside every cell
// (before the first pipe, or after a closing one).
int cellAt(const Vec<Cell> &cs, uint32_t col);
// The cell's text without its outer blanks: [*a, *b).
void trimmed(std::string_view line, const Cell &c, uint32_t *a, uint32_t *b);

// Where the cursor goes on entering cell k: after one blank when the cell
// starts with one, else at its start.
uint32_t entry(std::string_view line, const Cell &c);
// A column moved into the nearest cell (typing before the first pipe or after
// the closing one goes into the first / last cell).
uint32_t intoCell(std::string_view line, uint32_t col);

// May the text from `a` to `b` become `ins`? True when no table row is cut
// (docs/apps/word.md "Tables"): on one row, the row keeps its cells (no pipe
// typed, removed or pasted; nothing outside the pipes; no line break); across
// lines, every table row touched is taken whole or left whole, and none is
// joined to other text. A separator row takes no edit but a whole-line one.
bool editAllowed(const Text &t, Pos a, Pos b, std::string_view ins);

// "|  |  |" for n cells; entry(cell k) is pipe k + 2.
Str emptyRow(int n);
// The row with a cell added after cell `after` (-1: first); a separator row
// gets "---". Rows with fewer cells than `after` + 1 are left alone.
Str withColumnAdded(std::string_view line, int after);
// The row without cell k (unchanged when it has no cell k or only one).
Str withColumnRemoved(std::string_view line, int k);
// A new table: header, separator, one empty row, `cols` columns.
Str newTable(int cols);

}  // namespace hb::word::table
