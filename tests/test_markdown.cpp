// hb_word Markdown classes: blocks, inline spans, outline, words, styles.

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_markdown.h"

using namespace hb::word;

namespace {

LineInfo cls(const char *s)
{
    MdState st;
    return classify(s, st);
}

// The line with each run's style shown: "**b**" -> "[M+B:**][B:b][M+B:**]".
std::string show(const char *line)
{
    MdState st;
    const LineInfo info = classify(line, st);
    Vec<Span> out;
    spans(line, info, out);
    std::string r;
    for (const Span &s : out) {
        std::string tag;
        if (s.style & kMarkup) tag += "M";
        if (s.style & kHidden) tag += "H";
        if (s.style & kBold) tag += "B";
        if (s.style & kItalic) tag += "I";
        if (s.style & kStrike) tag += "S";
        if (s.style & kCode) tag += "C";
        if (s.style & kLink) tag += "L";
        if (s.style & kWiki) tag += "W";
        r += "[" + tag + ":" + std::string(line + s.start, s.end - s.start) + "]";
    }
    return r;
}

}  // namespace

TEST(md_blocks)
{
    CHECK(cls("").block == Block::Blank);
    CHECK(cls("   ").block == Block::Blank);
    CHECK(cls("plain").block == Block::Body);
    CHECK(cls("# Title").block == Block::H1);
    CHECK_EQ((int)cls("# Title").prefix, 2);
    CHECK(cls("### Three").block == Block::H3);
    CHECK(cls("#nospace").block == Block::Body);
    CHECK(cls("####### seven").block == Block::Body);
    CHECK(cls("- item").block == Block::Bullet);
    CHECK(cls("* item").block == Block::Bullet);
    CHECK(cls("-item").block == Block::Body);
    CHECK(cls("- [ ] task").block == Block::Check);
    CHECK_EQ((int)cls("- [ ] task").prefix, 6);
    CHECK(cls("- [x] done").block == Block::Checked);
    CHECK(cls("  - [X] done").block == Block::Checked);
    CHECK_EQ((int)cls("  - [X] done").indent, 2);
    CHECK(cls("12. twelve").block == Block::Numbered);
    CHECK_EQ(cls("12. twelve").number, 12);
    CHECK(cls("3) three").block == Block::Numbered);
    CHECK(cls("> quoted").block == Block::Quote);
    CHECK(cls("---").block == Block::Rule);
    CHECK(cls("* * *").block == Block::Rule);
    CHECK(cls("| a | b |").block == Block::Table);
    CHECK(cls("1.5 litres").block == Block::Body);
}

TEST(md_fences_carry)
{
    MdState st;
    CHECK(classify("```cpp", st).block == Block::Fence);
    CHECK(classify("# not a heading", st).block == Block::Code);
    CHECK(classify("``", st).block == Block::Code);
    CHECK(classify("```", st).block == Block::Fence);
    CHECK(classify("# heading", st).block == Block::H1);
    CHECK(classify("~~~~", st).block == Block::Fence);
    CHECK(classify("```", st).block == Block::Code);  // a ``` does not close ~~~~
    CHECK(classify("~~~~~", st).block == Block::Fence);
    CHECK(st == MdState{});
}

TEST(md_inline_emphasis)
{
    CHECK_EQ(show("a **b** c"), std::string("[:a ][MB:**][B:b][MB:**][: c]"));
    CHECK_EQ(show("*i*"), std::string("[MI:*][I:i][MI:*]"));
    CHECK_EQ(show("~~s~~"), std::string("[MS:~~][S:s][MS:~~]"));
    CHECK_EQ(show("2 * 3 * 4"), std::string("[:2 * 3 * 4]"));  // blanks around: not emphasis
    CHECK_EQ(show("snake_case_name"), std::string("[:snake_case_name]"));
    CHECK_EQ(show("**open only"), std::string("[:**open only]"));
    CHECK_EQ(show("\\*not\\*"), std::string("[M:\\][:*not][M:\\][:*]"));
}

TEST(md_inline_bold_italic_nested)
{
    // ***x*** is bold and italic: every inner byte carries both.
    MdState st;
    const char *line = "***x***";
    const LineInfo info = classify(line, st);
    Vec<Span> out;
    spans(line, info, out);
    bool found = false;
    for (const Span &s : out)
        if (line[s.start] == 'x') found = (s.style & kBold) && (s.style & kItalic) && !(s.style & kMarkup);
    CHECK(found);
}

TEST(md_inline_code_links_comments)
{
    CHECK_EQ(show("use `a*b*c` here"), std::string("[:use ][MC:`][C:a*b*c][MC:`][: here]"));
    CHECK_EQ(show("[site](http://x.y/a_b_c)"), std::string("[M:[][L:site][M:](http://x.y/a_b_c)]"));
    CHECK_EQ(show("see [[Plans]]"), std::string("[:see ][M:[[][W:Plans][M:]]]"));
    CHECK_EQ(show("- [ ] call Ali <!-- todo:t12 -->"),
             std::string("[M:- [ ] ][:call Ali][H: <!-- todo:t12 -->]"));
    CHECK_EQ(show("## Plan ##"), std::string("[M:## ][:Plan][M: ##]"));
    CHECK_EQ(show("[**bold link**](u)"), std::string("[M:[][MBL:**][BL:bold link][MBL:**][M:](u)]"));
}

TEST(md_code_lines_are_one_run)
{
    MdState st;
    classify("```", st);
    const LineInfo info = classify("int *p = **q;", st);
    Vec<Span> out;
    spans("int *p = **q;", info, out);
    CHECK_EQ(out.size(), (size_t)1);
    CHECK(out[0].style == kCode);
}

TEST(md_outline_and_heading_text)
{
    Text t;
    const char *doc = "# A\ntext\n```\n# not\n```\n## B ##\n### C";
    t.load(doc, strlen(doc));
    Vec<Heading> h;
    outline(t, h);
    CHECK_EQ(h.size(), (size_t)3);
    CHECK_EQ(h[0].line, 0);
    CHECK_EQ(h[1].line, 5);
    CHECK_EQ(h[1].level, 2);
    CHECK_EQ(h[2].level, 3);
    CHECK(headingText("## B ##") == "B");
    CHECK(headingText("# C#") == "C#");
    CHECK(headingText("#") == "");
}

TEST(md_word_count)
{
    Text t;
    const char *doc = "# Title here\n- [ ] call **Ali** <!-- todo:x -->\n---\n```\ncode words\n```\n| a | b |";
    t.load(doc, strlen(doc));
    // Title here (2) + call Ali (2) + code words (2) + a b (2)
    CHECK_EQ(wordCount(t), (size_t)8);
}

TEST(md_restyle)
{
    CHECK(restyle("plain", Block::H2) == "## plain");
    CHECK(restyle("## head", Block::Body) == "head");
    CHECK(restyle("- item", Block::Check) == "- [ ] item");
    CHECK(restyle("  - item", Block::Numbered) == "  1. item");  // indent kept in lists
    CHECK(restyle("> q", Block::Bullet) == "- q");
    CHECK(restyle("", Block::H1) == "# ");
    CHECK(restyle("- [x] done", Block::Body) == "done");
}

TEST(md_continuation)
{
    CHECK(continuation("- a") == "- ");
    CHECK(continuation("* a") == "* ");
    CHECK(continuation("  - [x] a") == "  - [ ] ");
    CHECK(continuation("9. a") == "10. ");
    CHECK(continuation("3) a") == "4) ");
    CHECK(continuation("> a") == "> ");
    CHECK(continuation("- ") == "");  // empty item ends the list
    CHECK(continuation("text") == "");
}

TEST(md_outline_folding)
{
    // # A / ## A1 / ### A1a / ## A2 / # B / ### B1 (a skipped level)
    Vec<Heading> h;
    const int lv[] = {1, 2, 3, 2, 1, 3};
    for (int i = 0; i < 6; ++i) h.push_back(Heading{i * 2, lv[i]});
    CHECK(outlineHasChildren(h, 0));
    CHECK(outlineHasChildren(h, 1));
    CHECK(!outlineHasChildren(h, 2));
    CHECK(!outlineHasChildren(h, 3));
    CHECK(outlineHasChildren(h, 4));
    CHECK(!outlineHasChildren(h, 5));
    CHECK_EQ(outlineParent(h, 0), -1);
    CHECK_EQ(outlineParent(h, 2), 1);
    CHECK_EQ(outlineParent(h, 3), 0);
    CHECK_EQ(outlineParent(h, 5), 4);

    Vec<uint8_t> f;
    for (int i = 0; i < 6; ++i) f.push_back(0);
    Vec<int> rows;
    outlineRows(h, f, rows);
    CHECK_EQ((int)rows.size(), 6);

    f[1] = 1;  // fold A1: A1a hidden, A2 stays
    outlineRows(h, f, rows);
    CHECK_EQ((int)rows.size(), 5);
    CHECK_EQ(rows[2], 3);

    f[0] = 1;  // fold A too: A, B, B1
    outlineRows(h, f, rows);
    CHECK_EQ((int)rows.size(), 3);
    CHECK_EQ(rows[0], 0);
    CHECK_EQ(rows[1], 4);
    CHECK_EQ(rows[2], 5);

    f[2] = 1;  // a fold on a heading without children changes nothing
    f[0] = 0;
    outlineRows(h, f, rows);
    CHECK_EQ((int)rows.size(), 5);
}
