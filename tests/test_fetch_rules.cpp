// The fetcher's pure rules (hb_fetch_rules.h; docs/apps/feeds.md R8, R9;
// LESSONS 50).

#include <string>

#include "harness.h"
#include "hb_fetch_rules.h"

using namespace hb::net;

namespace {

std::string norm(const char *s)
{
    char out[kMaxUrlLen + 1];
    return normalizeUrl(s, out, sizeof out) ? std::string(out) : std::string("<refused>");
}

std::string res(const char *base, const char *loc)
{
    char out[kMaxUrlLen + 1];
    return resolveUrl(base, loc, out, sizeof out) ? std::string(out) : std::string("<refused>");
}

}  // namespace

TEST(fetch_normalize_url)
{
    CHECK_EQ(norm("example.com/feed"), std::string("https://example.com/feed"));
    CHECK_EQ(norm("  https://example.com/rss  "), std::string("https://example.com/rss"));
    CHECK_EQ(norm("HTTP://Example.com/a"), std::string("http://Example.com/a"));
    CHECK_EQ(norm("example.com:8080/x"), std::string("https://example.com:8080/x"));
    CHECK_EQ(norm("https://example.com/a#frag"), std::string("https://example.com/a"));
    CHECK_EQ(norm(""), std::string("<refused>"));
    CHECK_EQ(norm("   "), std::string("<refused>"));
    CHECK_EQ(norm("ftp://example.com/x"), std::string("<refused>"));
    CHECK_EQ(norm("mailto:a@b.c"), std::string("<refused>"));
    CHECK_EQ(norm("https://"), std::string("<refused>"));
    CHECK_EQ(norm("https:///path"), std::string("<refused>"));
    CHECK_EQ(norm("/just/a/path"), std::string("<refused>"));
    CHECK_EQ(norm("exa mple.com"), std::string("<refused>"));
    std::string longUrl = "https://e.com/" + std::string(kMaxUrlLen, 'a');
    CHECK_EQ(norm(longUrl.c_str()), std::string("<refused>"));
    char tiny[12];
    CHECK(!normalizeUrl("example.com/feed", tiny, sizeof tiny));
}

TEST(fetch_resolve_redirect)
{
    const char *b = "https://a.example/blog/feed.xml?x=1";
    CHECK_EQ(res(b, "https://b.example/new"), std::string("https://b.example/new"));
    CHECK_EQ(res(b, "HTTP://b.example/new"), std::string("http://b.example/new"));
    CHECK_EQ(res(b, "//cdn.example/f.xml"), std::string("https://cdn.example/f.xml"));
    CHECK_EQ(res("http://a.example/x", "//cdn.example/f"), std::string("http://cdn.example/f"));
    CHECK_EQ(res(b, "/rss"), std::string("https://a.example/rss"));
    CHECK_EQ(res(b, "atom.xml"), std::string("https://a.example/blog/atom.xml"));
    CHECK_EQ(res(b, "./atom.xml"), std::string("https://a.example/blog/atom.xml"));
    CHECK_EQ(res(b, "../feed"), std::string("https://a.example/feed"));
    CHECK_EQ(res(b, "../../../feed"), std::string("https://a.example/feed"));
    CHECK_EQ(res(b, "sub/./x/../y.xml"), std::string("https://a.example/blog/sub/y.xml"));
    CHECK_EQ(res(b, "sub/"), std::string("https://a.example/blog/sub/"));
    CHECK_EQ(res(b, ".."), std::string("https://a.example/"));
    CHECK_EQ(res(b, "?page=2"), std::string("https://a.example/blog/feed.xml?page=2"));
    CHECK_EQ(res(b, "x.xml?a=1&b=../c"), std::string("https://a.example/blog/x.xml?a=1&b=../c"));
    CHECK_EQ(res("https://a.example", "feed"), std::string("https://a.example/feed"));
    CHECK_EQ(res("https://a.example:8443/x/y", "z"), std::string("https://a.example:8443/x/z"));
    CHECK_EQ(res(b, "/new#top"), std::string("https://a.example/new"));
    CHECK_EQ(res(b, " /trimmed \r\n"), std::string("https://a.example/trimmed"));
    CHECK_EQ(res(b, ""), std::string("<refused>"));
    CHECK_EQ(res(b, "javascript:alert(1)"), std::string("<refused>"));
    CHECK_EQ(res(b, "ftp://x/y"), std::string("<refused>"));
    CHECK_EQ(res("not a url", "/x"), std::string("<refused>"));
    CHECK_EQ(res(b, "https:///nohost"), std::string("<refused>"));
}

TEST(fetch_status_and_whole_body)
{
    CHECK(classify(200) == HttpClass::Ok);
    CHECK(classify(203) == HttpClass::Ok);
    CHECK(classify(304) == HttpClass::NotModified);
    CHECK(classify(301) == HttpClass::RedirectPermanent);
    CHECK(classify(308) == HttpClass::RedirectPermanent);
    CHECK(classify(302) == HttpClass::RedirectTemporary);
    CHECK(classify(303) == HttpClass::RedirectTemporary);
    CHECK(classify(307) == HttpClass::RedirectTemporary);
    CHECK(classify(300) == HttpClass::Error);
    CHECK(classify(404) == HttpClass::Error);
    CHECK(classify(500) == HttpClass::Error);
    CHECK(classify(0) == HttpClass::Error);

    CHECK(bodyWhole(100, 100, false, true));
    CHECK(!bodyWhole(100, 99, false, true));   // short: the length check catches it
    CHECK(!bodyWhole(100, 100, true, true));   // a read error is never whole
    CHECK(bodyWhole(-1, 5000, false, true));   // chunked: the transport decides
    CHECK(!bodyWhole(-1, 5000, false, false));
    CHECK(bodyWhole(0, 0, false, false));
}
