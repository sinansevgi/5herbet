// Files attached to Agenda items (hb_attach.h; DECISIONS 2026-12-20).

#include <string>

#include "harness.h"
#include "hb_attach.h"

using namespace hb::time;

static cJSON *item(const char *json) { return cJSON_Parse(json); }

TEST(attach_add_once_and_list)
{
    cJSON *n = item(R"({"id":"e1","title":"Dentist"})");
    CHECK_EQ(fileCount(n), 0);
    CHECK(fileAt(n, 0) == nullptr);
    CHECK(attachFile(n, "/sd/Home/Recordings/a.wav"));
    CHECK(attachFile(n, "/sd/Home/Recordings/b.wav"));
    CHECK(attachFile(n, "/sd/Home/Recordings/a.wav"));  // already there: still true, not twice
    CHECK_EQ(fileCount(n), 2);
    CHECK(std::string(fileAt(n, 0)) == "/sd/Home/Recordings/a.wav");
    CHECK(std::string(fileAt(n, 1)) == "/sd/Home/Recordings/b.wav");
    CHECK(fileAt(n, 2) == nullptr);
    cJSON_Delete(n);
}

TEST(attach_refuses)
{
    cJSON *n = item(R"({"id":"e1"})");
    CHECK(!attachFile(n, ""));
    CHECK(!attachFile(n, nullptr));
    CHECK(!attachFile(nullptr, "/x.wav"));
    std::string longPath(kMaxFilePath + 1, 'x');
    CHECK(!attachFile(n, longPath.c_str()));
    for (int i = 0; i < kMaxFiles; ++i) CHECK(attachFile(n, ("/m" + std::to_string(i) + ".wav").c_str()));
    CHECK(!attachFile(n, "/one-more.wav"));  // full
    CHECK(attachFile(n, "/m3.wav"));         // but one it has is still "there"
    cJSON_Delete(n);
    cJSON *odd = item(R"({"files":"not an array"})");
    CHECK(!attachFile(odd, "/a.wav"));  // someone else's field is left alone
    CHECK_EQ(fileCount(odd), 0);
    cJSON_Delete(odd);
}

TEST(attach_detach_and_unknown_fields)
{
    cJSON *n = item(R"({"id":"t1","x-other":5,"files":["/a.wav",7,"/b.wav","/a.wav"]})");
    CHECK_EQ(fileCount(n), 3);  // the number is skipped
    CHECK(std::string(fileAt(n, 1)) == "/b.wav");
    CHECK(detachFile(n, "/a.wav"));  // both copies
    CHECK_EQ(fileCount(n), 1);
    CHECK(!detachFile(n, "/a.wav"));
    CHECK(detachFile(n, "/b.wav"));
    // Only the non-string is left, so the array stays (it is not empty).
    CHECK(cJSON_GetObjectItemCaseSensitive(n, "files") != nullptr);
    cJSON_Delete(n);
    cJSON *m = item(R"({"id":"t2","files":["/c.wav"]})");
    CHECK(detachFile(m, "/c.wav"));
    CHECK(cJSON_GetObjectItemCaseSensitive(m, "files") == nullptr);  // an empty list leaves no trace
    CHECK(cJSON_GetObjectItemCaseSensitive(m, "id") != nullptr);
    cJSON_Delete(m);
}
