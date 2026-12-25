// hb_word syntax colouring: languages by path, tokens, carried state.

#include <string>

#include "harness.h"
#include "hb_syntax.h"

using namespace hb::word;

namespace {

char code(Tok t)
{
    switch (t) {
        case Tok::Text: return 't';
        case Tok::Keyword: return 'k';
        case Tok::Type: return 'y';
        case Tok::String: return 's';
        case Tok::Comment: return 'c';
        case Tok::Number: return 'n';
        case Tok::Preproc: return 'p';
        case Tok::Key: return 'K';
        case Tok::Section: return 'S';
        case Tok::Punct: return '.';
        case Tok::Column: return 'C';
    }
    return '?';
}

// One letter per byte: "int x = 1;" in C -> "yyyttt.tn."
std::string paint(Lang l, const std::string &line, SynState &st)
{
    Vec<Run> runs;
    tokenize(l, line, st, runs);
    std::string r(line.size(), '?');
    size_t covered = 0;
    for (const Run &x : runs) {
        for (size_t k = x.start; k < x.end; ++k) r[k] = code(x.tok);
        covered += x.end - x.start;
    }
    if (covered != line.size()) r += "!gap";
    return r;
}

std::string paint(Lang l, const std::string &line)
{
    SynState st;
    return paint(l, line, st);
}

}  // namespace

TEST(syntax_lang_for_path)
{
    CHECK(langForPath("/sd/a/main.CPP") == Lang::C);
    CHECK(langForPath("notes.md") == Lang::Markdown);
    CHECK(langForPath("x.py") == Lang::Python);
    CHECK(langForPath("data.json") == Lang::Js);
    CHECK(langForPath("conf.yaml") == Lang::Yaml);
    CHECK(langForPath("README") == Lang::Plain);
    CHECK(langForPath(".bashrc") == Lang::Plain);
    CHECK(langForPath("dir.v2/file") == Lang::Plain);
    CHECK(documentByDefault("word/journal/2026-10-18.md"));
    CHECK(!documentByDefault("a.txt"));
}

TEST(syntax_c)
{
    CHECK_EQ(paint(Lang::C, "int x = 10;"), std::string("yyyttt.tnn."));
    CHECK_EQ(paint(Lang::C, "return \"a\\\"b\"; // c"), std::string("kkkkkktssssss.tcccc"));
    CHECK_EQ(paint(Lang::C, "#include <x>"), std::string("ppppppppp.t."));
    CHECK_EQ(paint(Lang::C, "x2 = 0x1F;"), std::string("ttt.tnnnn."));
    CHECK_EQ(paint(Lang::C, "a2 0x1F"), std::string("tttnnnn"));
}

TEST(syntax_c_block_comment_carries)
{
    SynState st;
    CHECK_EQ(paint(Lang::C, "a /* b", st), std::string("ttcccc"));
    CHECK_EQ((int)st.v, 1);
    CHECK_EQ(paint(Lang::C, "still", st), std::string("ccccc"));
    CHECK_EQ(paint(Lang::C, "x */ if", st), std::string("cccctkk"));
    CHECK_EQ((int)st.v, 0);
}

TEST(syntax_python)
{
    CHECK_EQ(paint(Lang::Python, "def f(): # hi"), std::string("kkktt...tcccc"));
    CHECK_EQ(paint(Lang::Python, "@app.route"), std::string("pppppppppp"));
    SynState st;
    CHECK_EQ(paint(Lang::Python, "s = \"\"\"doc", st), std::string("tt.tssssss"));
    CHECK_EQ(paint(Lang::Python, "more\"\"\" + None", st), std::string("ssssssst.tyyyy"));
    CHECK_EQ((int)st.v, 0);
}

TEST(syntax_json_keys)
{
    CHECK_EQ(paint(Lang::Js, "{\"a\": true, \"b\": \"c\"}"), std::string(".KKK.tyyyy.tKKK.tsss."));
}

TEST(syntax_shell)
{
    CHECK_EQ(paint(Lang::Shell, "echo $HOME # c"), std::string("kkkktyyyyytccc"));
    CHECK_EQ(paint(Lang::Shell, "a#b"), std::string("ttt"));  // '#' inside a word is not a comment
    CHECK_EQ(paint(Lang::Shell, "x='$NO'"), std::string("t.sssss"));
}

TEST(syntax_ini_yaml_csv)
{
    CHECK_EQ(paint(Lang::Ini, "[core]"), std::string("SSSSSS"));
    CHECK_EQ(paint(Lang::Ini, "; note"), std::string("cccccc"));
    CHECK_EQ(paint(Lang::Ini, "port = 80"), std::string("KKKKK.tnn"));
    CHECK_EQ(paint(Lang::Yaml, "key: yes # c"), std::string("KKK.tyyytccc"));
    CHECK_EQ(paint(Lang::Yaml, "- name: \"x\""), std::string("SSKKKK.tsss"));
    CHECK_EQ(paint(Lang::Csv, "a,\"b,c\",d"), std::string("t.CCCCC.t"));
}

TEST(syntax_markdown)
{
    SynState st;
    CHECK_EQ(paint(Lang::Markdown, "# Head", st), std::string("KKKKKK"));
    CHECK_EQ(paint(Lang::Markdown, "- **b**", st), std::string("SS..k.."));
    CHECK_EQ(paint(Lang::Markdown, "```", st), std::string("sss"));
    CHECK(st.v != 0);
    CHECK_EQ(paint(Lang::Markdown, "# no", st), std::string("ssss"));
    CHECK_EQ(paint(Lang::Markdown, "```", st), std::string("sss"));
    CHECK_EQ((int)st.v, 0);
}
