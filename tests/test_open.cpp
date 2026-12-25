// The file-type registry: kinds by extension, handlers, defaults.

#include "harness.h"
#include "hb_open.h"

using namespace hb::open;

namespace {
int s_opened = 0, s_released = 0;
const char *const kWordExts[] = {"md", "txt"};
const char *const kViewExts[] = {"png", "jpg"};
const char *const kOtherExts[] = {"md"};
}  // namespace

TEST(open_kinds)
{
    CHECK(kindOf("notes.md") == Kind::Document);
    CHECK(kindOf("a/b/MAIN.CPP") == Kind::Text);
    CHECK(kindOf("photo.JPG") == Kind::Image);
    CHECK(kindOf("song.flac") == Kind::Audio);
    CHECK(kindOf("novel.epub") == Kind::Book);
    CHECK(kindOf("README") == Kind::Other);
    CHECK(kindOf(".hidden") == Kind::Other);
    CHECK(kindOf("Music", true) == Kind::Folder);
    CHECK_EQ(std::string(kindName(Kind::Image)), std::string("Picture"));
}

TEST(open_registry)
{
    clearHandlers();
    CHECK(handlerFor("a.md") == nullptr);
    registerHandler({"word", "Open in Word", kWordExts, 2, [](const char *, bool) { ++s_opened; },
                     [](const char *) { ++s_released; }});
    registerHandler({"viewer", "Open in Viewer", kViewExts, 2, [](const char *, bool) {}, nullptr});
    registerHandler({"other", "Open in Other", kOtherExts, 1, [](const char *, bool) {}, nullptr});
    const Handler *h = handlerFor("Notes.MD");
    CHECK(h != nullptr && std::string(h->appId) == "word");  // the first registered is the default
    const Handler *all[4];
    CHECK_EQ(handlersFor("x.md", all, 4), 2);
    CHECK_EQ(std::string(all[1]->appId), std::string("other"));
    CHECK_EQ(handlersFor("x.png", all, 4), 1);
    CHECK_EQ(handlersFor("x.epub", all, 4), 0);
    CHECK_EQ(handlersFor("noext", all, 4), 0);
    h->open("/sd/Home/a.md", false);
    CHECK_EQ(s_opened, 1);
    releaseAll("/sd/Home");
    CHECK_EQ(s_released, 1);  // handlers without release are skipped
    clearHandlers();
}

TEST(open_size_limits)
{
    char why[96] = {};
    CHECK(admit("a.jpg", 32ull * 1024 * 1024, why, sizeof why));
    CHECK(!admit("a.jpg", 41ull * 1024 * 1024, why, sizeof why));
    CHECK_EQ(std::string(why), std::string("Too large to open: 41 MB - pictures up to 32 MB"));
    CHECK(!admit("notes.md", 5ull * 1024 * 1024, why, sizeof why));
    CHECK(admit("song.mp3", 900ull * 1024 * 1024, why, sizeof why));  // streamed: no limit
    CHECK(admit("big.epub", 60ull * 1024 * 1024, nullptr, 0));
    CHECK(!admit("README", 5ull * 1024 * 1024, nullptr, 0));
}
