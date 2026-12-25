// hb_word tables: cells and the edit rules (docs/apps/word.md "Tables").

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_table.h"

using namespace hb::word;
using namespace hb::word::table;

namespace {

std::string str(const Str &s) { return std::string(s.data(), s.size()); }

Text doc(const char *s)
{
    Text t;
    t.load(s, strlen(s));
    return t;
}

}  // namespace

TEST(table_rows_and_cells)
{
    CHECK(isRow("| a | b |"));
    CHECK(isRow("  | a"));
    CHECK(!isRow("a | b"));
    CHECK(isSeparator("| --- | :-: |"));
    CHECK(!isSeparator("| a | b |"));
    CHECK(!isSeparator("| | |"));  // no dash

    Vec<Cell> cs;
    cells("| a | b |", cs);
    CHECK_EQ((int)cs.size(), 2);
    CHECK_EQ((int)cs[0].start, 1);
    CHECK_EQ((int)cs[0].end, 4);
    CHECK_EQ((int)cs[1].start, 5);
    CHECK_EQ((int)cs[1].end, 8);
    CHECK_EQ(cellCount("| a | b"), 2);       // open last cell
    CHECK_EQ(cellCount("| a | b |   "), 2);  // blanks after the closing pipe are no cell
    CHECK_EQ(cellCount("| a \\| b |"), 1);   // an escaped pipe is text
    CHECK_EQ(cellCount("| a \\\\| b |"), 2); // an escaped backslash is not

    cells("| a | b |", cs);
    CHECK_EQ(cellAt(cs, 0), -1);
    CHECK_EQ(cellAt(cs, 1), 0);
    CHECK_EQ(cellAt(cs, 4), 0);  // at the pipe: the end of the cell before it
    CHECK_EQ(cellAt(cs, 5), 1);
    CHECK_EQ(cellAt(cs, 9), -1);

    uint32_t a, b;
    trimmed("|  ab  |", Cell{1, 7}, &a, &b);
    CHECK_EQ((int)a, 3);
    CHECK_EQ((int)b, 5);
    CHECK_EQ((int)entry("| a |", Cell{1, 4}), 2);
    CHECK_EQ((int)entry("|a|", Cell{1, 2}), 1);
    CHECK_EQ((int)intoCell("| a | b |", 0), 2);
    CHECK_EQ((int)intoCell("| a | b |", 9), 8);
    CHECK_EQ((int)intoCell("| a | b |", 6), 6);
}

TEST(table_edits_inside_a_row)
{
    Text t = doc("x\n| a | b |\n| --- | --- |\n| c | d |\ny");
    // Typing in a cell, deleting inside it.
    CHECK(editAllowed(t, Pos{1, 3}, Pos{1, 3}, "z"));
    CHECK(editAllowed(t, Pos{1, 2}, Pos{1, 3}, ""));
    // Backspace at a cell's start would take the pipe; Delete at its end too.
    CHECK(!editAllowed(t, Pos{1, 4}, Pos{1, 5}, ""));
    CHECK(!editAllowed(t, Pos{1, 0}, Pos{1, 1}, ""));
    // A typed or pasted pipe or line break.
    CHECK(!editAllowed(t, Pos{1, 3}, Pos{1, 3}, "|"));
    CHECK(!editAllowed(t, Pos{1, 3}, Pos{1, 3}, "p\nq"));
    // Across cells, even when the pipes would come back.
    CHECK(!editAllowed(t, Pos{1, 2}, Pos{1, 6}, "c | d"));
    // After the closing pipe: a new cell would appear.
    CHECK(!editAllowed(t, Pos{1, 9}, Pos{1, 9}, "q"));
    // A backslash typed before a pipe would hide it.
    CHECK(!editAllowed(t, Pos{1, 4}, Pos{1, 4}, "\\"));
    // The separator takes nothing but a whole-line edit.
    CHECK(!editAllowed(t, Pos{2, 3}, Pos{2, 3}, "-"));
    CHECK(editAllowed(t, Pos{2, 0}, Pos{2, 13}, ""));
    // The whole row may be replaced.
    CHECK(editAllowed(t, Pos{1, 0}, Pos{1, 9}, "text"));
    // Lines that are no rows are free.
    CHECK(editAllowed(t, Pos{0, 0}, Pos{0, 1}, "|"));
}

TEST(table_edits_across_lines)
{
    Text t = doc("x\n| a | b |\n| --- | --- |\n| c | d |\ny\n");
    // Whole rows deleted (from a row's start to the next line's start, or to its end).
    CHECK(editAllowed(t, Pos{1, 0}, Pos{2, 0}, ""));
    CHECK(editAllowed(t, Pos{1, 0}, Pos{3, 9}, ""));
    // Backspace at a row's start would join it to the line above.
    CHECK(!editAllowed(t, Pos{0, 1}, Pos{1, 0}, ""));
    // Backspace at the start of the line below a row would join it to the row.
    CHECK(!editAllowed(t, Pos{3, 9}, Pos{4, 0}, ""));
    // Delete at a row's end with an empty line below keeps the row.
    CHECK(editAllowed(t, Pos{3, 9}, Pos{5, 0}, ""));  // y\n + empty: from row end over "y" line
    // Two rows joined.
    CHECK(!editAllowed(t, Pos{1, 9}, Pos{2, 0}, ""));
    // From inside a paragraph over a whole table into the next paragraph.
    CHECK(editAllowed(t, Pos{0, 1}, Pos{4, 0}, ""));
    // Half a row.
    CHECK(!editAllowed(t, Pos{0, 1}, Pos{1, 4}, ""));
    CHECK(!editAllowed(t, Pos{1, 4}, Pos{4, 0}, ""));
    // Rows pasted whole after a kept row, starting with a line break.
    CHECK(editAllowed(t, Pos{3, 9}, Pos{4, 1}, "\n| e | f |\n"));
    CHECK(!editAllowed(t, Pos{3, 9}, Pos{4, 1}, "tail\n"));
}

TEST(table_build_rows_and_columns)
{
    CHECK_EQ(str(emptyRow(2)), "|  |  |");
    CHECK_EQ(str(withColumnAdded("| a | b |", 0)), "| a |  | b |");
    CHECK_EQ(str(withColumnAdded("| a | b |", -1)), "|  | a | b |");
    CHECK_EQ(str(withColumnAdded("| a | b |", 1)), "| a | b |  |");
    CHECK_EQ(str(withColumnAdded("| --- | --- |", 1)), "| --- | --- | --- |");
    CHECK_EQ(str(withColumnAdded("| a | b", 1)), "| a | b |  |");
    CHECK_EQ(str(withColumnAdded("| a |", 3)), "| a |");  // short row left alone
    CHECK_EQ(str(withColumnRemoved("| a | b | c |", 1)), "| a | c |");
    CHECK_EQ(str(withColumnRemoved("| a | b | c |", 2)), "| a | b |");
    CHECK_EQ(str(withColumnRemoved("| a | b", 1)), "| a |");
    CHECK_EQ(str(withColumnRemoved("| a |", 0)), "| a |");  // the last column stays
    CHECK_EQ(str(newTable(2)), "| Column 1 | Column 2 |\n| --- | --- |\n|  |  |");
    const std::string t3 = str(newTable(3));
    CHECK_EQ(cellCount(std::string_view(t3).substr(0, t3.find('\n'))), 3);
}
