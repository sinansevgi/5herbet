// hb_shell keys list: menu labels and the Markdown.

#include <string>

#include "harness.h"
#include "hb_keys_list.h"

using namespace hb::keys;

TEST(keys_describe)
{
    CHECK_EQ(describe("Rename..."), std::string("Rename"));
    CHECK_EQ(describe("Play / pause"), std::string("Play / pause"));
    CHECK_EQ(describe("Delete... "), std::string("Delete"));
}

TEST(keys_markdown)
{
    const Line g[] = {{"Alt+P", "pause / resume"}, {"Ctrl+|", "a | pipe"}};
    const Line w[] = {{"Ctrl+S", "Save"}};
    const Section s[] = {{"Everywhere", g, 2}, {"Empty", nullptr, 0}, {"Word", w, 1}};
    const std::string md = markdown(s, 3);
    CHECK(md.rfind("# Keyboard shortcuts\n", 0) == 0);
    CHECK(md.find("## Everywhere\n\n| Keys | Does |\n| :--- | :--- |\n| Alt+P | pause / resume |\n") != std::string::npos);
    CHECK(md.find("| Ctrl+\\| | a \\| pipe |") != std::string::npos);
    CHECK(md.find("## Empty") == std::string::npos);  // a section without lines is left out
    CHECK(md.find("## Word\n\n| Keys | Does |\n| :--- | :--- |\n| Ctrl+S | Save |\n") != std::string::npos);
    CHECK(md.find("## Everywhere") < md.find("## Word"));
}

TEST(keys_listed)
{
    const Line m[] = {{"Ctrl+N", "New document"}, {"Esc", "Documents"}};
    CHECK(listed(m, 2, "Ctrl+N"));
    CHECK(listed(m, 2, "Esc"));
    CHECK(!listed(m, 2, "Ctrl+W/D/M"));  // a toolbar-only command stays
    CHECK(!listed(m, 1, "Esc"));         // only the first n count
}
