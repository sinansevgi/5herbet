// The terminal's screen and keys (docs/apps/ssh.md R1-R4).

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_keymap.h"
#include "hb_term.h"
#include "hb_term_keys.h"

using namespace hb::term;

static std::string row(const Term &t, int y, int back = 0)
{
    std::string s;
    const Cell *c = t.line(y, back);
    for (int x = 0; x < t.cols(); ++x) {
        if (c[x].cp < 0x80) s += (char)c[x].cp;
        else if (c[x].cp < 0x800) s += (char)(0xC0 | c[x].cp >> 6), s += (char)(0x80 | (c[x].cp & 63));
        else s += '?';
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}
static std::string all(const Term &t)
{
    std::string s;
    for (int y = 0; y < t.rows(); ++y) s += row(t, y) + "|";
    return s;
}

TEST(term_print_and_wrap)
{
    Term t(5, 3);
    t.feed("abcde");
    CHECK_EQ(t.cursorY(), 0);  // the wrap waits for the next letter
    t.feed("f\r\ng\bh\tX");
    CHECK_EQ(all(t), std::string("abcde|f|h   X|"));
    t.feed("\r\n1\r\n2");
    CHECK_EQ(all(t), std::string("h   X|1|2|"));
    CHECK_EQ(t.scrolledLines(), 2);
    CHECK_EQ(row(t, 0, 2), std::string("abcde"));
    Term n(5, 2);
    n.feed("\x1b[?7labcdefg");  // no wrap: the last column is written over
    CHECK_EQ(all(n), std::string("abcdg||"));
    CHECK(!t.takeBell());
    t.feed("\a");
    CHECK(t.takeBell() && !t.takeBell());
}

TEST(term_csi_moves_and_erase)
{
    Term t(6, 4);
    t.feed("aaaaaa\r\nbbbbbb\r\ncccccc\r\ndddddd");
    t.feed("\x1b[2;3Hx\x1b[K");
    CHECK_EQ(row(t, 1), std::string("bbx"));
    t.feed("\x1b[1K");
    CHECK_EQ(row(t, 1), std::string(""));
    t.feed("\x1b[3;2H\x1b[2P");
    CHECK_EQ(row(t, 2), std::string("cccc"));
    t.feed("\x1b[2@");
    CHECK_EQ(row(t, 2), std::string("c  ccc"));
    t.feed("\x1b[3X");
    CHECK_EQ(row(t, 2), std::string("c   cc"));
    t.feed("\x1b[99;99H\x1b[1J");
    CHECK_EQ(all(t), std::string("||||"));
    t.feed("\x1b[Ha\x1b[2;1Hb\x1b[3;1Hc\x1b[2;1H\x1b[L");
    CHECK_EQ(all(t), std::string("a||b|c|"));
    t.feed("\x1b[2M");
    CHECK_EQ(all(t), std::string("a|c|||"));
    CHECK_EQ(t.scrolledLines(), 0);
    t.feed("\x1b[5A\x1b[3Cz\x1b[2G*\x1b[3d+");
    CHECK_EQ(all(t), std::string("a* z|c|  +||"));
}

TEST(term_scroll_region)
{
    Term t(4, 5);
    t.feed("1\r\n2\r\n3\r\n4\r\n5");
    t.feed("\x1b[2;4r\x1b[4;1H\n");  // only rows 2-4 scroll
    CHECK_EQ(all(t), std::string("1|3|4||5|"));
    CHECK_EQ(t.scrolledLines(), 0);
    t.feed("\x1b[2;1H\x1bM");
    CHECK_EQ(all(t), std::string("1||3|4|5|"));
    t.feed("\x1b[?6h\x1b[1;1Hq\x1b[99B");
    CHECK_EQ(all(t), std::string("1|q|3|4|5|"));
    CHECK_EQ(t.cursorY(), 3);
    t.feed("\x1b[?6l\x1b[r\x1b[5;1H\n");
    CHECK_EQ(t.scrolledLines(), 1);
}

TEST(term_alternate_screen)
{
    Term t(8, 3);
    t.feed("$ vi\r\n\x1b[?1049h\x1b[H\x1b[2Jfile\r\n~\r\n~\r\n~\r\n");
    CHECK(t.alternate());
    CHECK_EQ(t.scrolledLines(), 0);  // vi does not fill the scrollback
    t.feed("\x1b[?1049l");
    CHECK_EQ(all(t), std::string("$ vi|||"));
    CHECK_EQ(t.cursorY(), 1);
}

TEST(term_sgr)
{
    Term t(20, 2);
    t.feed("\x1b[1;31mA\x1b[0mB\x1b[7;4mC\x1b[27;24;42mD\x1b[mE\x1b[38;5;196mF\x1b[48;2;0;0;255mG\x1b[90mH");
    const Cell *c = t.line(0);
    CHECK(c[0].attr == kBold && c[0].fg == 2);
    CHECK(c[1].attr == 0 && c[1].fg == 0);
    CHECK(c[2].attr == (kReverse | kUnderline));
    CHECK(c[3].attr == 0 && c[3].bg == 3);
    CHECK(c[4].bg == 0);
    CHECK_EQ((int)c[5].fg, 2);
    CHECK_EQ((int)c[6].bg, 5);
    CHECK_EQ((int)c[7].fg, 1);
}

TEST(term_unknown_ignored)
{
    Term t(20, 2);
    t.feed("a\x1b]0;user@host: ~\x07" "b\x1b]2;x\x1b\\c\x1b[?2026h\x1b[>4;2m\x1b[5 qd\x1b)0\x1b=\x1bPq#0\x1b\\e\x1b[1;2");
    t.feed("Hf");  // a sequence split across reads
    CHECK_EQ(all(t), std::string("afcde||"));
    t.feed("\x1b[?1h");
    CHECK(t.appCursorKeys());
    t.feed("\x1b[c\x1b[6n");
    CHECK_EQ(t.takeReply(), std::string("\x1b[?1;2c\x1b[1;3R"));
    CHECK(t.takeReply().empty());
    // No byte string may crash it (ASan watches).
    uint32_t r = 1;
    std::string junk;
    for (int i = 0; i < 200000; ++i) {
        r = r * 1103515245 + 12345;
        const uint32_t v = r >> 16;
        junk += v % 5 == 0 ? '\x1b' : v % 5 == 1 ? '[' : v % 5 == 2 ? (char)('0' + v / 5 % 12) : (char)(v / 5);
    }
    Term j(37, 11, 50);
    for (size_t i = 0; i < junk.size(); i += 997) {
        j.feed(std::string_view(junk).substr(i, 997));
        if (i % 7 == 0) j.resize(2 + (int)(i % 90), 2 + (int)(i % 41));
    }
    CHECK(j.cursorX() < j.cols() && j.cursorY() < j.rows());
}

TEST(term_utf8)
{
    Term t(10, 2);
    t.feed("\xC3");  // split in the middle of a letter
    t.feed("\xBC\xC4\x9F");
    CHECK_EQ(row(t, 0), std::string("\xC3\xBC\xC4\x9F"));
    t.feed("\r\x1b(0qx\x1b(Bq\xFFz");
    const Cell *c = t.line(0);
    CHECK(c[0].cp == 0x2500 && c[1].cp == 0x2502 && c[2].cp == 'q' && c[3].cp == 0xFFFD && c[4].cp == 'z');
}

TEST(term_scrollback_and_resize)
{
    Term t(10, 3, 5);
    for (int i = 0; i < 20; ++i) t.feed(std::to_string(i) + "\r\n");
    CHECK_EQ(t.scrolledLines(), 5);
    CHECK_EQ(all(t), std::string("18|19||"));
    CHECK_EQ(row(t, 0, 5), std::string("13"));
    CHECK_EQ(row(t, 0, 99), std::string("13"));
    t.takeDirty();
    t.feed("x");
    CHECK_EQ(t.takeDirty(), (uint64_t)4);
    t.resize(4, 2);
    CHECK_EQ(all(t), std::string("19|x|"));
    CHECK_EQ(row(t, 0, 1), std::string("18"));
    t.resize(12, 4);
    CHECK_EQ(all(t), std::string("19|x|||"));
    t.feed("\x1b[3J");
    CHECK_EQ(t.scrolledLines(), 0);
}

static std::string key(uint32_t c, bool ctrl = false, bool app = false)
{
    char b[8];
    return std::string(b, keyBytes(c, ctrl, app, b));
}

TEST(term_keys_bytes)
{
    using namespace hb::keymap;
    CHECK_EQ(key('a'), std::string("a"));
    CHECK_EQ(key('c', true), std::string("\x03"));
    CHECK_EQ(key(' ', true), std::string(1, '\0'));
    CHECK_EQ(key('[', true), std::string("\x1b"));
    CHECK_EQ(key('1', true), std::string());
    CHECK_EQ(key(kKeyEnter), std::string("\r"));
    CHECK_EQ(key(kKeyBackspace), std::string("\x7f"));
    CHECK_EQ(key(kKeyUp), std::string("\x1b[A"));
    CHECK_EQ(key(kKeyUp, false, true), std::string("\x1bOA"));
    CHECK_EQ(key(kKeyLeft, true, true), std::string("\x1b[1;5D"));
    CHECK_EQ(key(kKeyNext), std::string("\t"));
    CHECK_EQ(key(0x11F), std::string("\xC4\x9F"));
}

TEST(term_paste_types_text_not_keys)
{
    using hb::term::pasteBytes;
    CHECK(pasteBytes("ls -l\r\npwd\n", false) == "ls -l\rpwd\r");
    CHECK(pasteBytes("a\tb", false) == "a\tb");
    // An escape in the text must not end the paste early and run the rest.
    CHECK(pasteBytes("x\x1b[201~rm\x03\x7f", true) == "\x1b[200~x[201~rm\x1b[201~");
    CHECK(pasteBytes("g\xC4\x9F \xC2\x9B" "1", false) == "g\xC4\x9F 1");
}
