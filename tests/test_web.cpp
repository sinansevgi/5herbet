// Web access's pure rules (hb_web_rules.h; docs/apps/web.md §7, §10).

#include <string>

#include "harness.h"
#include "hb_web_rules.h"

using namespace hb::web;

namespace {

std::string home(const char *rel)
{
    char out[kMaxPath];
    return homePath(rel, out, sizeof out) ? std::string(out) : std::string("<refused>");
}

std::string dec(const char *s, bool plus = false)
{
    char out[64];
    return percentDecode(s, out, sizeof out, plus) ? std::string(out) : std::string("<refused>");
}

std::string query(const char *q, const char *key)
{
    char out[64];
    return queryValue(q, key, out, sizeof out) ? std::string(out) : std::string("<absent>");
}

std::string cookie(const char *h, const char *name)
{
    char out[40];
    return cookieValue(h, name, out, sizeof out) ? std::string(out) : std::string("<absent>");
}

}  // namespace

TEST(web_path_under_home)
{
    CHECK_EQ(home(""), std::string("/sd/Home"));
    CHECK_EQ(home("/"), std::string("/sd/Home"));
    CHECK_EQ(home("Maps/gmapsupp.img"), std::string("/sd/Home/Maps/gmapsupp.img"));
    CHECK_EQ(home("/Maps//sub/"), std::string("/sd/Home/Maps/sub"));
    CHECK_EQ(home("Pictures/çay bahçesi.jpg"), std::string("/sd/Home/Pictures/çay bahçesi.jpg"));
}

TEST(web_path_refuses_escapes)
{
    CHECK_EQ(home(".."), std::string("<refused>"));
    CHECK_EQ(home("../5herbet/time/alarms.json"), std::string("<refused>"));
    CHECK_EQ(home("Maps/../../5herbet"), std::string("<refused>"));
    CHECK_EQ(home("Maps/.."), std::string("<refused>"));
    CHECK_EQ(home("."), std::string("<refused>"));
    CHECK_EQ(home("Maps\\..\\x"), std::string("<refused>"));
    CHECK_EQ(home("C:/x"), std::string("<refused>"));
    CHECK_EQ(home("a\x01" "b"), std::string("<refused>"));
    CHECK_EQ(home(".hidden"), std::string("<refused>"));
    CHECK_EQ(home("Maps/.git/config"), std::string("<refused>"));
    CHECK_EQ(home("Maps/x.img.tmp"), std::string("<refused>"));
    CHECK_EQ(home("Maps/x.TMP"), std::string("<refused>"));
    CHECK_EQ(home("what?"), std::string("<refused>"));
    CHECK_EQ(home("trailing."), std::string("<refused>"));
}

TEST(web_path_decoded_escapes_still_refused)
{
    // The handler decodes first, then checks: %2e%2e and %2f become the real
    // characters and meet the same rules.
    char d[kMaxPath], out[kMaxPath];
    CHECK(percentDecode("%2e%2e%2f5herbet", d, sizeof d, true));
    CHECK(!homePath(d, out, sizeof out));
    CHECK(percentDecode("Maps%2F..%2F..", d, sizeof d, true));
    CHECK(!homePath(d, out, sizeof out));
}

TEST(web_path_length)
{
    std::string longName(200, 'a');
    CHECK_EQ(home(longName.c_str()), "/sd/Home/" + longName);
    std::string tooLong = longName + "/" + std::string(60, 'b');  // 9 + 200 + 1 + 60 = 270 > 255
    CHECK_EQ(home(tooLong.c_str()), std::string("<refused>"));
    char small[12];
    CHECK(!homePath("Maps", small, sizeof small));  // "/sd/Home/Maps" needs 14
    char exact[14];
    CHECK(homePath("Maps", exact, sizeof exact));
}

TEST(web_percent_decode)
{
    CHECK_EQ(dec("a%20b"), std::string("a b"));
    CHECK_EQ(dec("a+b"), std::string("a+b"));
    CHECK_EQ(dec("a+b", true), std::string("a b"));
    CHECK_EQ(dec("%C3%A7ay"), std::string("çay"));
    CHECK_EQ(dec("%c3%a7"), std::string("ç"));
    CHECK_EQ(dec("100%"), std::string("<refused>"));
    CHECK_EQ(dec("x%4"), std::string("<refused>"));
    CHECK_EQ(dec("x%zz"), std::string("<refused>"));
    CHECK_EQ(dec("x%00y"), std::string("<refused>"));
    CHECK_EQ(dec(""), std::string(""));
    char out[4];
    CHECK(percentDecode("abc", out, sizeof out, false));
    CHECK(!percentDecode("abcd", out, sizeof out, false));
}

TEST(web_query_values)
{
    CHECK_EQ(query("path=Maps%2Fa.img&replace=1", "path"), std::string("Maps/a.img"));
    CHECK_EQ(query("path=Maps%2Fa.img&replace=1", "replace"), std::string("1"));
    CHECK_EQ(query("path=a+b", "path"), std::string("a b"));
    CHECK_EQ(query("flag&path=x", "flag"), std::string(""));
    CHECK_EQ(query("path=", "path"), std::string(""));
    CHECK_EQ(query("xpath=1", "path"), std::string("<absent>"));
    CHECK_EQ(query("", "path"), std::string("<absent>"));
    CHECK_EQ(query("path=%zz", "path"), std::string("<absent>"));
}

TEST(web_cookie)
{
    CHECK_EQ(cookie("hb=0123abcd", "hb"), std::string("0123abcd"));
    CHECK_EQ(cookie("theme=dark; hb=xyz; other=1", "hb"), std::string("xyz"));
    CHECK_EQ(cookie("xhb=1; hbx=2", "hb"), std::string("<absent>"));
    CHECK_EQ(cookie("", "hb"), std::string("<absent>"));
    std::string big = "hb=" + std::string(60, 'f');
    CHECK_EQ(cookie(big.c_str(), "hb"), std::string("<absent>"));  // does not fit: not a token of ours
}

TEST(web_code)
{
    char c[kCodeLen + 1];
    makeCode(4211, c);
    CHECK_EQ(std::string(c), std::string("004211"));
    makeCode(4294967295u, c);
    CHECK_EQ(std::string(c), std::string("967295"));
    CHECK(validCode(c));
    CHECK(validCode("000000"));
    CHECK(!validCode("12345"));
    CHECK(!validCode("1234567"));
    CHECK(!validCode("12a456"));
    CHECK(sameSecret("482913", "482913"));
    CHECK(!sameSecret("482913", "482914"));
    CHECK(!sameSecret("48291", "482913"));
}

TEST(web_json_escape)
{
    char out[32];
    size_t at = 0;
    CHECK(jsonEscape("a\"b\\c", out, sizeof out, &at));
    CHECK_EQ(std::string(out), std::string("a\\\"b\\\\c"));
    CHECK(jsonEscape("\n", out, sizeof out, &at));
    CHECK_EQ(std::string(out), std::string("a\\\"b\\\\c\\u000a"));
    const size_t before = at;
    CHECK(!jsonEscape("this will not fit in the space left", out, sizeof out, &at));
    CHECK_EQ(at, before);
    CHECK_EQ(std::string(out), std::string("a\\\"b\\\\c\\u000a"));
    at = 0;
    CHECK(jsonEscape("çay", out, sizeof out, &at));  // UTF-8 passes through
    CHECK_EQ(std::string(out), std::string("çay"));
}
