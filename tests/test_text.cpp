// hb_word text buffer: load/save, edits, cursor, selection, undo.

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_text.h"

using hb::word::Move;
using hb::word::Pos;
using hb::word::Text;

namespace {

std::string all(const Text &t)
{
    const auto s = t.serialize();
    return std::string(s.data(), s.size());
}

void load(Text &t, const char *s) { t.load(s, strlen(s)); }

}  // namespace

namespace hb::word {
std::ostream &operator<<(std::ostream &os, const Pos &p) { return os << p.line << ":" << p.col; }
}  // namespace hb::word

TEST(text_load_round_trip)
{
    Text t;
    CHECK_EQ(t.lineCount(), 1);
    load(t, "a\nb\n");
    CHECK_EQ(t.lineCount(), 3);  // "a", "b", ""
    CHECK_EQ(all(t), std::string("a\nb\n"));
    load(t, "a\r\nb");
    CHECK(t.crlf());
    CHECK_EQ(t.lineCount(), 2);
    CHECK(t.line(0) == "a");
    CHECK_EQ(all(t), std::string("a\r\nb"));
    load(t, "");
    CHECK_EQ(t.lineCount(), 1);
    CHECK_EQ(all(t), std::string(""));
    CHECK(!t.modified());
}

TEST(text_utf8_validity)
{
    CHECK(hb::word::validUtf8("ğüşıöç €"));
    CHECK(!hb::word::validUtf8("\xC3"));          // cut short
    CHECK(!hb::word::validUtf8("\xC0\xAF"));      // overlong
    CHECK(!hb::word::validUtf8("\xED\xA0\x80"));  // surrogate
    CHECK_EQ(hb::word::utf8Count("aç€"), (size_t)3);
    Text t;
    load(t, "ok\xFF");
    CHECK(t.invalidUtf8());
}

TEST(text_typing_and_lines)
{
    Text t;
    t.type("hello");
    t.newline(false);
    t.type("world");
    CHECK_EQ(all(t), std::string("hello\nworld"));
    CHECK_EQ(t.cursor(), (Pos{1, 5}));
    CHECK(t.modified());
    t.moveTo(Pos{0, 5}, false);
    t.del();  // joins the lines
    CHECK_EQ(all(t), std::string("helloworld"));
    t.backspace();
    CHECK_EQ(all(t), std::string("hellworld"));
    t.moveTo(Pos{0, 0}, false);
    t.backspace();  // nothing before the start
    CHECK_EQ(all(t), std::string("hellworld"));
}

TEST(text_multiline_replace)
{
    Text t;
    load(t, "one\ntwo\nthree\nfour");
    Pos end = t.replace(Pos{0, 1}, Pos{2, 2}, "X\nY");
    CHECK_EQ(all(t), std::string("oX\nYree\nfour"));
    CHECK_EQ(end, (Pos{1, 1}));
    end = t.replace(Pos{1, 0}, Pos{1, 0}, "a\nb\nc\n");
    CHECK_EQ(all(t), std::string("oX\na\nb\nc\nYree\nfour"));
    CHECK_EQ(end, (Pos{4, 0}));
    t.replace(Pos{0, 0}, Pos{5, 4}, "");
    CHECK_EQ(all(t), std::string(""));
    CHECK_EQ(t.lineCount(), 1);
}

TEST(text_utf8_cursor)
{
    Text t;
    load(t, "aç€b");
    t.moveTo(Pos{0, 0}, false);
    t.move(Move::Right, false);
    CHECK_EQ(t.cursor().col, 1);
    t.move(Move::Right, false);
    CHECK_EQ(t.cursor().col, 3);  // over ç (2 bytes)
    t.move(Move::Right, false);
    CHECK_EQ(t.cursor().col, 6);  // over € (3 bytes)
    t.backspace();
    CHECK_EQ(all(t), std::string("açb"));
    t.moveTo(Pos{0, 2}, false);  // inside ç: snapped back
    CHECK_EQ(t.cursor().col, 1);
}

TEST(text_moves)
{
    Text t;
    load(t, "  indented line\nab\nlonger line here");
    t.moveTo(Pos{0, 10}, false);
    t.move(Move::Down, false);
    CHECK_EQ(t.cursor(), (Pos{1, 2}));  // clamped
    t.move(Move::Down, false);
    CHECK_EQ(t.cursor(), (Pos{2, 10}));  // goal column kept
    t.move(Move::Up, false);
    t.move(Move::Up, false);
    CHECK_EQ(t.cursor(), (Pos{0, 10}));
    t.move(Move::LineStart, false);
    CHECK_EQ(t.cursor().col, 2);  // first non-blank
    t.move(Move::LineStart, false);
    CHECK_EQ(t.cursor().col, 0);
    t.move(Move::WordRight, false);
    CHECK_EQ(t.cursor().col, 2);
    t.move(Move::WordRight, false);
    CHECK_EQ(t.cursor().col, 11);  // past "indented "
    t.move(Move::WordLeft, false);
    CHECK_EQ(t.cursor().col, 2);
    t.move(Move::DocEnd, false);
    CHECK_EQ(t.cursor(), (Pos{2, 16}));
    t.move(Move::Right, false);  // at the end: stays
    CHECK_EQ(t.cursor(), (Pos{2, 16}));
    t.move(Move::DocStart, false);
    t.move(Move::Left, false);
    CHECK_EQ(t.cursor(), (Pos{0, 0}));
    t.moveTo(Pos{1, 0}, false);
    t.move(Move::Left, false);  // to the end of the line above
    CHECK_EQ(t.cursor(), (Pos{0, 15}));
}

TEST(text_selection)
{
    Text t;
    load(t, "abc\ndef");
    t.moveTo(Pos{0, 1}, false);
    t.move(Move::Right, true);
    t.move(Move::Down, true);
    CHECK(t.hasSelection());
    CHECK(t.selectedText() == "bc\nde");
    t.move(Move::Left, false);  // collapses to the start
    CHECK(!t.hasSelection());
    CHECK_EQ(t.cursor(), (Pos{0, 1}));
    t.moveTo(Pos{1, 2}, true);
    t.type("X");  // replaces the selection
    CHECK_EQ(all(t), std::string("aXf"));
    t.selectAll();
    CHECK(t.selectedText() == "aXf");
    t.backspace();
    CHECK_EQ(all(t), std::string(""));
}

TEST(text_undo_groups_words)
{
    Text t;
    for (char c : std::string("hello world")) t.type(std::string(1, c));
    CHECK_EQ(all(t), std::string("hello world"));
    t.undo();
    CHECK_EQ(all(t), std::string("hello "));
    t.undo();
    CHECK_EQ(all(t), std::string(""));
    CHECK(!t.canUndo());
    t.redo();
    CHECK_EQ(all(t), std::string("hello "));
    t.redo();
    CHECK_EQ(all(t), std::string("hello world"));
    CHECK_EQ(t.cursor(), (Pos{0, 11}));
    CHECK(!t.canRedo());
}

TEST(text_undo_backspace_and_cursor)
{
    Text t;
    load(t, "abcdef");
    t.moveTo(Pos{0, 6}, false);
    t.backspace();
    t.backspace();
    t.backspace();
    CHECK_EQ(all(t), std::string("abc"));
    t.undo();  // one step for the run of backspaces
    CHECK_EQ(all(t), std::string("abcdef"));
    CHECK_EQ(t.cursor(), (Pos{0, 6}));
    t.moveTo(Pos{0, 0}, false);
    t.del();
    t.del();
    CHECK_EQ(all(t), std::string("cdef"));
    t.undo();
    CHECK_EQ(all(t), std::string("abcdef"));
    // A cursor jump breaks a typing run.
    t.moveTo(Pos{0, 6}, false);
    t.type("x");
    t.moveTo(Pos{0, 0}, false);
    t.type("y");
    t.undo();
    CHECK_EQ(all(t), std::string("abcdefx"));
}

TEST(text_undo_newline_and_redo_cut)
{
    Text t;
    t.type("ab");
    t.newline(false);
    t.type("cd");
    t.undo();
    CHECK_EQ(all(t), std::string("ab\n"));
    t.undo();
    CHECK_EQ(all(t), std::string("ab"));
    t.type("Z");  // a new edit drops the redo tail
    CHECK(!t.canRedo());
    CHECK_EQ(all(t), std::string("abZ"));
}

TEST(text_undo_group)
{
    Text t;
    load(t, "a\nb\nc");
    t.beginGroup();
    t.setLine(0, "- a");
    t.setLine(1, "- b");
    t.setLine(2, "- c");
    t.endGroup();
    CHECK_EQ(all(t), std::string("- a\n- b\n- c"));
    t.undo();
    CHECK_EQ(all(t), std::string("a\nb\nc"));
    t.redo();
    CHECK_EQ(all(t), std::string("- a\n- b\n- c"));
}

TEST(text_auto_indent)
{
    Text t;
    load(t, "    if (x) {");
    t.move(Move::DocEnd, false);
    t.newline(true);
    t.type("y;");
    CHECK_EQ(all(t), std::string("    if (x) {\n    y;"));
}

TEST(text_dirty_tracking)
{
    Text t;
    load(t, "a\nb\nc\nd");
    t.takeDirty();
    t.moveTo(Pos{2, 1}, false);
    t.type("x");
    auto d = t.takeDirty();
    CHECK_EQ(d.from, 2);
    CHECK_EQ(d.to, 2);
    CHECK(!d.lines);
    t.newline(false);
    d = t.takeDirty();
    CHECK_EQ(d.from, 2);
    CHECK(d.lines);
    CHECK(!t.takeDirty().any());
}

TEST(text_many_lines)
{
    std::string big;
    for (int i = 0; i < 10000; ++i) big += "line " + std::to_string(i) + "\n";
    Text t;
    t.load(big.data(), big.size());
    CHECK_EQ(t.lineCount(), 10001);
    t.moveTo(Pos{5000, 0}, false);
    t.newline(false);
    CHECK_EQ(t.lineCount(), 10002);
    CHECK(t.line(5001) == "line 5000");
    t.undo();
    CHECK_EQ(all(t), big);
}
