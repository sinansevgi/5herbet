// Files' pure decisions: names, protected paths, text files, sorting.

#include "files_model.h"
#include "harness.h"

using namespace hb::app::files;

TEST(files_valid_names)
{
    CHECK(validName("notes.md"));
    CHECK(validName("My plans 2026"));
    CHECK(validName("çay.txt"));
    CHECK(!validName(""));
    CHECK(!validName("."));
    CHECK(!validName(".."));
    CHECK(!validName("a/b"));
    CHECK(!validName("what?"));
    CHECK(!validName(" lead"));
    CHECK(!validName("trail "));
    CHECK(!validName("dot."));
    CHECK(!validName("tab\there"));
    CHECK(!validName(std::string(256, 'a')));
    CHECK(validName(std::string(255, 'a')));
}

TEST(files_protected_paths)
{
    CHECK(protectedPath("/sd/5herbet"));  // the app data folder itself too
    CHECK(protectedPath("/sd/5herbet/"));
    CHECK(protectedPath("/sd/5herbet/agenda/todos.json"));
    CHECK(protectedPath("/sd/5herbet/word/old.md"));
    CHECK(!protectedPath("/sd/5herbetx"));
    CHECK(!protectedPath("/sd/Home/Documents/a.md"));
    CHECK(!protectedPath("/sd/music/a.mp3"));
    CHECK(!protectedPath("/sd"));
}

TEST(files_system_folders)
{
    CHECK(systemFolder("/sd/Home"));
    CHECK(systemFolder("/sd/Home/Documents/"));
    CHECK(systemFolder("/sd"));
    CHECK(!systemFolder("/sd/Home/Documents/Plans"));
    CHECK(!systemFolder("/sd/Home/Docs"));
    CHECK(systemFolder("/sd/Home/Maps"));  // every folder prepareHome makes (hb_store_names.h)
    CHECK(systemFolder("/sd/Home/Tracks"));
    CHECK(!systemFolder("/sd/Home/Maps/old"));
}

TEST(files_sort_order)
{
    const Item dir{"zeta", true, 0, 0}, a{"alpha.md", false, 10, 100}, b{"Beta.md", false, 50, 200};
    CHECK(before(dir, a, Sort::Name));  // folders first
    CHECK(before(a, b, Sort::Name));    // case-insensitive
    CHECK(before(b, a, Sort::Date));    // newest first
    CHECK(before(b, a, Sort::Size));    // largest first
    CHECK(!before(a, a, Sort::Name));
}
