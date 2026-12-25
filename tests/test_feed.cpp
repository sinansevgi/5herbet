// hb_feed: RSS / Atom / OPML, entities, HTML → text, dates (docs/apps/feeds.md
// §7, LESSONS 51).

#include <cstring>
#include <string>
#include <vector>

#include "harness.h"
#include "hb_feed.h"

using namespace hb::feed;

namespace {

struct Got {
    bool channel = false;
    Kind kind = Kind::Rss;
    std::string chanTitle, chanLink;
    struct It {
        std::string id, title, link, author, text, enclUrl, enclType;
        int64_t date;
        bool hasDate;
        int64_t enclLen;
    };
    std::vector<It> items;
    std::vector<std::pair<std::string, std::string>> outlines;
};

Result run(const std::string &doc, Got &g)
{
    static std::vector<char> scratch(kScratchBytes);
    Sink s;
    s.ctx = &g;
    s.channel = [](void *c, const Channel &ch) {
        Got &x = *(Got *)c;
        x.channel = true;
        x.kind = ch.kind;
        x.chanTitle = ch.title;
        x.chanLink = ch.link;
    };
    s.item = [](void *c, const Item &it) {
        ((Got *)c)
            ->items.push_back({it.id, it.title, it.link, it.author, it.text, it.enclosureUrl, it.enclosureType,
                               it.dateUtc, it.hasDate, it.enclosureLength});
    };
    s.outline = [](void *c, const Outline &o) { ((Got *)c)->outlines.push_back({o.title, o.xmlUrl}); };
    return parse(doc.data(), doc.size(), scratch.data(), scratch.size(), s);
}

const char *kRss = R"(<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0" xmlns:content="http://purl.org/rss/1.0/modules/content/"
     xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:atom="http://www.w3.org/2005/Atom">
<channel>
  <title>Example &amp; Co</title>
  <link>https://example.com/</link>
  <atom:link href="https://example.com/feed" rel="self" type="application/rss+xml"/>
  <description>A blog</description>
  <item>
    <title>First &lt;b&gt;post&lt;/b&gt;</title>
    <link>https://example.com/1</link>
    <guid isPermaLink="false">id-1</guid>
    <pubDate>Sun, 20 Dec 2026 14:05:00 +0300</pubDate>
    <dc:creator>Ada</dc:creator>
    <description>Short summary</description>
    <content:encoded><![CDATA[<p>Hello <b>world</b>.</p><p>Second &amp; last.</p>]]></content:encoded>
  </item>
  <item>
    <title>Episode 2</title>
    <link>https://example.com/2</link>
    <pubDate>Sat, 19 Dec 26 09:00 GMT</pubDate>
    <description>&lt;ul&gt;&lt;li&gt;one&lt;/li&gt;&lt;li&gt;two&lt;/li&gt;&lt;/ul&gt;</description>
    <enclosure url="https://cdn.example.com/ep2.mp3?a=1&amp;b=2" length="12345678" type="audio/mpeg"/>
  </item>
</channel>
</rss>
)";

}  // namespace

TEST(feed_rss_items_and_channel)
{
    Got g;
    CHECK(run(kRss, g) == Result::Ok);
    CHECK(g.channel);
    CHECK(g.kind == Kind::Rss);
    CHECK_EQ(g.chanTitle, std::string("Example & Co"));
    CHECK_EQ(g.chanLink, std::string("https://example.com/"));
    CHECK_EQ(g.items.size(), (size_t)2);
    const auto &a = g.items[0];
    CHECK_EQ(a.id, std::string("id-1"));
    CHECK_EQ(a.title, std::string("First post"));  // escaped HTML in a title becomes text
    CHECK_EQ(a.link, std::string("https://example.com/1"));
    CHECK_EQ(a.author, std::string("Ada"));
    CHECK_EQ(a.text, std::string("Hello world.\n\nSecond & last."));  // content:encoded beats description
    CHECK(a.hasDate);
    CHECK_EQ(a.date, (int64_t)1797764700);  // 2026-12-20 11:05:00 UTC
    const auto &b = g.items[1];
    CHECK_EQ(b.id, std::string("https://example.com/2"));  // no guid: the link
    CHECK_EQ(b.text, std::string("\xE2\x80\xA2 one\n\xE2\x80\xA2 two"));
    CHECK_EQ(b.enclUrl, std::string("https://cdn.example.com/ep2.mp3?a=1&b=2"));
    CHECK_EQ(b.enclType, std::string("audio/mpeg"));
    CHECK_EQ(b.enclLen, (int64_t)12345678);
    CHECK(b.hasDate);
    CHECK_EQ(b.date, (int64_t)1797670800);  // 2026-12-19 09:00 UTC, two-digit year
}

TEST(feed_atom_entries)
{
    const char *doc = R"(<?xml version="1.0" encoding="utf-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <title type="text">Atom &lt;Site&gt;</title>
  <link href="https://atom.example/feed" rel="self"/>
  <link href="https://atom.example/"/>
  <updated>2026-12-20T10:00:00Z</updated>
  <entry>
    <title type="html">A &amp;amp; B</title>
    <link rel="alternate" href="https://atom.example/a"/>
    <link rel="enclosure" href="https://atom.example/a.mp3" length="99" type="audio/mpeg"/>
    <id>urn:uuid:1</id>
    <updated>2026-12-20T10:00:00Z</updated>
    <published>2026-12-19T23:30:00.250+02:00</published>
    <author><name>Grace</name><email>g@example.com</email></author>
    <summary>Summary only</summary>
    <content type="xhtml"><div xmlns="http://www.w3.org/1999/xhtml"><p>Para one &lt;tag&gt;</p><p>Para <em>two</em></p></div></content>
  </entry>
  <entry>
    <title>Plain &lt;not a tag&gt;</title>
    <id>urn:uuid:2</id>
    <updated>2026-12-18</updated>
    <summary type="html">&lt;p&gt;Only a summary&lt;/p&gt;</summary>
  </entry>
</feed>)";
    Got g;
    CHECK(run(doc, g) == Result::Ok);
    CHECK(g.kind == Kind::Atom);
    CHECK_EQ(g.chanTitle, std::string("Atom <Site>"));  // type="text": never read as HTML
    CHECK_EQ(g.chanLink, std::string("https://atom.example/"));
    CHECK_EQ(g.items.size(), (size_t)2);
    const auto &a = g.items[0];
    CHECK_EQ(a.title, std::string("A & B"));
    CHECK_EQ(a.link, std::string("https://atom.example/a"));
    CHECK_EQ(a.enclUrl, std::string("https://atom.example/a.mp3"));
    CHECK_EQ(a.enclLen, (int64_t)99);
    CHECK_EQ(a.id, std::string("urn:uuid:1"));
    CHECK_EQ(a.author, std::string("Grace"));
    CHECK_EQ(a.text, std::string("Para one <tag>\n\nPara two"));  // xhtml text stays text
    CHECK(a.hasDate);
    CHECK_EQ(a.date, (int64_t)1797715800);  // published wins: 2026-12-19 21:30 UTC
    const auto &b = g.items[1];
    CHECK_EQ(b.title, std::string("Plain <not a tag>"));
    CHECK_EQ(b.text, std::string("Only a summary"));
    CHECK(b.hasDate);
    CHECK_EQ(b.date, (int64_t)1797552000);  // a date alone: midnight UTC
}

TEST(feed_rdf_and_opml)
{
    const char *rdf = R"(<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns="http://purl.org/rss/1.0/" xmlns:dc="http://purl.org/dc/elements/1.1/">
<channel><title>Old style</title><link>https://old.example/</link></channel>
<item><title>One</title><link>https://old.example/1</link><dc:date>2026-12-01T08:00:00Z</dc:date></item>
</rdf:RDF>)";
    Got g;
    CHECK(run(rdf, g) == Result::Ok);
    CHECK_EQ(g.chanTitle, std::string("Old style"));
    CHECK_EQ(g.items.size(), (size_t)1);
    CHECK_EQ(g.items[0].title, std::string("One"));
    CHECK(g.items[0].hasDate);

    const char *opml = R"(<?xml version="1.0"?>
<opml version="2.0"><head><title>My feeds</title></head><body>
  <outline text="Tech">
    <outline type="rss" text="Blog A" xmlUrl="https://a.example/feed?x=1&amp;y=2"/>
    <outline type="rss" text="ignored" title="Blog B" xmlUrl="https://b.example/rss"/>
  </outline>
  <outline text="Not a feed" htmlUrl="https://c.example/"/>
</body></opml>)";
    Got o;
    CHECK(run(opml, o) == Result::Ok);
    CHECK(o.kind == Kind::Opml);
    CHECK_EQ(o.chanTitle, std::string("My feeds"));
    CHECK_EQ(o.outlines.size(), (size_t)2);
    CHECK_EQ(o.outlines[0].first, std::string("Blog A"));
    CHECK_EQ(o.outlines[0].second, std::string("https://a.example/feed?x=1&y=2"));
    CHECK_EQ(o.outlines[1].first, std::string("Blog B"));
}

TEST(feed_inline_tags_keep_text)
{
    // LESSONS 51: unknown inline tags are dropped, their text kept
    const char *doc = "<rss><channel><item><title>Plain <b>bold</b> tail</title><guid>x</guid></item></channel></rss>";
    Got g;
    CHECK(run(doc, g) == Result::Ok);
    CHECK_EQ(g.items.size(), (size_t)1);
    CHECK_EQ(g.items[0].title, std::string("Plain bold tail"));
}

TEST(feed_all_or_nothing)
{
    // Cut kRss at every byte: never a partial delivery.
    const std::string full = kRss;
    int ok = 0;
    for (size_t n = 0; n < full.size(); ++n) {
        Got g;
        const Result r = run(full.substr(0, n), g);
        if (r == Result::Ok) {
            ++ok;
            continue;
        }
        CHECK(!g.channel);
        CHECK(g.items.empty());
    }
    // only cuts inside the trailing whitespace after </rss> parse
    CHECK(ok <= 2);
    Got whole;
    CHECK(run(full, whole) == Result::Ok);

    Got g;
    CHECK(run("<rss><channel><item><title>x</item></channel></rss>", g) == Result::Broken);  // mismatched
    CHECK(g.items.empty());
    CHECK(run("<rss></rss><rss></rss>", g) == Result::Broken);  // two roots
    CHECK(run("<rss a=b></rss>", g) == Result::Broken);         // unquoted attribute
    CHECK(run("<rss>text</rss> trailing", g) == Result::Broken);
}

TEST(feed_not_a_feed)
{
    Got g;
    CHECK(run("", g) == Result::NotXml);
    CHECK(run("   ", g) == Result::NotXml);
    CHECK(run("hello", g) == Result::NotXml);
    CHECK(run(std::string("<rss>\0</rss>", 12), g) == Result::NotXml);
    CHECK(run("\xFF\xFE<\0r\0", g) == Result::NotXml);
    CHECK(run("<!DOCTYPE html><html><head><title>x</title></head><body/></html>", g) == Result::NotFeed);
    CHECK(!g.channel);
    // nesting
    std::string deep = "<rss>";
    for (int i = 0; i < kMaxDepth + 2; ++i) deep += "<a>";
    CHECK(run(deep, g) == Result::TooDeep);
    // a byte-order mark and a doctype with an internal subset are fine
    CHECK(run("\xEF\xBB\xBF<!DOCTYPE rss [<!ENTITY x \"y\">]><rss><channel><title>t</title></channel></rss>", g) ==
          Result::Ok);
    CHECK_EQ(g.chanTitle, std::string("t"));
}

TEST(feed_entities)
{
    char u[4];
    size_t n = 0;
    CHECK_EQ(decodeEntity("&amp;", 5, u, &n), (size_t)5);
    CHECK(n == 1 && u[0] == '&');
    CHECK_EQ(decodeEntity("&AMP;", 5, u, &n), (size_t)5);  // the five: any case
    CHECK_EQ(decodeEntity("&Nbsp;", 6, u, &n), (size_t)0);  // the rest: exact
    CHECK_EQ(decodeEntity("&nbsp;", 6, u, &n), (size_t)6);
    CHECK(n == 2 && (unsigned char)u[0] == 0xC2 && (unsigned char)u[1] == 0xA0);
    CHECK_EQ(decodeEntity("&#233;", 6, u, &n), (size_t)6);
    CHECK(n == 2 && std::string(u, 2) == "\xC3\xA9");
    CHECK_EQ(decodeEntity("&#x1F600;", 9, u, &n), (size_t)9);
    CHECK(n == 4);
    CHECK_EQ(decodeEntity("&#0;", 4, u, &n), (size_t)4);  // NUL → U+FFFD
    CHECK(n == 3 && std::string(u, 3) == "\xEF\xBF\xBD");
    CHECK_EQ(decodeEntity("&#xD800;", 8, u, &n), (size_t)8);
    CHECK(n == 3);
    CHECK_EQ(decodeEntity("&unknown;", 9, u, &n), (size_t)0);
    CHECK_EQ(decodeEntity("& b", 3, u, &n), (size_t)0);
    CHECK_EQ(decodeEntity("&amp", 4, u, &n), (size_t)0);

    // unknown entities are kept as written; a bare & is kept
    Got g;
    CHECK(run("<rss><channel><item><guid>1</guid><title>A &foo; B & C &#8211; D</title></item></channel></rss>", g) ==
          Result::Ok);
    CHECK_EQ(g.items[0].title, std::string("A &foo; B & C \xE2\x80\x93 D"));
}

TEST(feed_latin1)
{
    Got g;
    CHECK(run("<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><rss><channel><title>Caf\xE9 \x93q\x94</title>"
              "</channel></rss>",
              g) == Result::Ok);
    CHECK_EQ(g.chanTitle, std::string("Caf\xC3\xA9 \xE2\x80\x9Cq\xE2\x80\x9D"));
}

TEST(feed_html_to_text)
{
    char out[256];
    auto h = [&](const char *s, bool line = false) {
        htmlToText(s, strlen(s), out, sizeof out, line);
        return std::string(out);
    };
    CHECK_EQ(h("<p>a</p><p>b</p>"), std::string("a\n\nb"));
    CHECK_EQ(h("a<br>b<br/>c"), std::string("a\nb\nc"));
    CHECK_EQ(h("  lots   of\n\n space  "), std::string("lots of space"));
    CHECK_EQ(h("<h2>Head</h2>Body"), std::string("Head\n\nBody"));
    CHECK_EQ(h("x<script>var a = '<p>';</script>y<style>p{}</style>z"), std::string("xyz"));
    CHECK_EQ(h("<a href=\"u?a=1&amp;b>2\">link</a> text"), std::string("link text"));
    CHECK_EQ(h("<img src=x alt=pic>after"), std::string("after"));
    CHECK_EQ(h("a < b && c > d"), std::string("a < b && c > d"));  // not tags
    CHECK_EQ(h("<!-- hidden <p> -->shown"), std::string("shown"));
    CHECK_EQ(h("<pre>line 1\n  line 2</pre>after"), std::string("line 1\n  line 2\n\nafter"));
    CHECK_EQ(h("<table><tr><td>a</td><td>b</td></tr><tr><td>c</td></tr></table>"), std::string("a b\nc"));
    CHECK_EQ(h("<p>a</p><p>b</p>", true), std::string("a b"));
    CHECK_EQ(h("caf&eacute;&nbsp;&mdash;&#33;"), std::string("caf\xC3\xA9 \xE2\x80\x94!"));
    CHECK_EQ(h(""), std::string(""));
    CHECK_EQ(h("<p></p><br><p> </p>"), std::string(""));

    // cut at the cap: at a paragraph in the last half, with "…"; never mid-character
    std::string big;
    for (int i = 0; i < 20; ++i) big += "<p>paragraph number " + std::to_string(i) + " text</p>";
    char small[120];
    const size_t n = htmlToText(big.data(), big.size(), small, sizeof small, false);
    CHECK(n < sizeof small);
    const std::string s = small;
    CHECK(s.size() >= 3 && s.substr(s.size() - 3) == "\xE2\x80\xA6");
    CHECK(s.find("paragraph number 0 text") == 0);
    CHECK(s.substr(s.size() - 7, 4) == "text");  // ends on a whole paragraph
    std::string utf;
    for (int i = 0; i < 100; ++i) utf += "\xC3\xA9";
    char tiny[16];
    htmlToText(utf.data(), utf.size(), tiny, sizeof tiny, true);
    const std::string t = tiny;
    CHECK(t.size() % 2 == 1);  // é pairs, then the 3-byte "…"
    CHECK(t.substr(t.size() - 3) == "\xE2\x80\xA6");
}

TEST(feed_dates)
{
    int64_t t = 0;
    CHECK(parseRfc822("Sun, 20 Dec 2026 14:05:00 +0300", &t));
    CHECK_EQ(t, (int64_t)1797764700);
    CHECK(parseRfc822("20 Dec 2026 11:05:00 GMT", &t));
    CHECK_EQ(t, (int64_t)1797764700);
    CHECK(parseRfc822("Sun, 20 Dec 2026 06:05 EST", &t));
    CHECK_EQ(t, (int64_t)1797764700);
    CHECK(parseRfc822("Sun, 20 December 2026 11:05:00 Z", &t));
    CHECK_EQ(t, (int64_t)1797764700);
    CHECK(parseRfc822("1 Jan 70 00:00:00 +0000", &t));  // 70 → 1970
    CHECK_EQ(t, (int64_t)0);
    CHECK(parseRfc822("Thu, 29 Feb 2024 23:59:59 -0130", &t));
    CHECK_EQ(t, (int64_t)1709251199 + 5400);
    CHECK(!parseRfc822("Fri, 30 Feb 2026 10:00:00 GMT", &t));
    CHECK(!parseRfc822("yesterday", &t));
    CHECK(!parseRfc822("", &t));

    CHECK(parseRfc3339("2026-12-20T11:05:00Z", &t));
    CHECK_EQ(t, (int64_t)1797764700);
    CHECK(parseRfc3339("2026-12-20T14:05:00+03:00", &t));
    CHECK_EQ(t, (int64_t)1797764700);
    CHECK(parseRfc3339("2026-12-20t11:05:00.123456z", &t));
    CHECK_EQ(t, (int64_t)1797764700);
    CHECK(parseRfc3339("2026-12-20 06:35:00-0430", &t));
    CHECK_EQ(t, (int64_t)1797764700);
    CHECK(!parseRfc3339("2026-13-01T00:00:00Z", &t));
    CHECK(!parseRfc3339("2026-12-20T25:00:00Z", &t));
    CHECK(!parseRfc3339("2026-12-20T11:05:00Z junk", &t));

    CHECK(parseDate(" 2026-12-20T11:05:00Z", &t));
    CHECK(parseDate("Sun, 20 Dec 2026 11:05:00 GMT", &t));
    CHECK_EQ(t, (int64_t)1797764700);
}

TEST(feed_item_id_fallback_and_caps)
{
    // no guid, no link: a hash of title and date, the same each time
    const char *doc = "<rss><channel><item><title>Same</title><pubDate>20 Dec 2026 10:00 GMT</pubDate></item>"
                      "<item><title>Same</title><pubDate>20 Dec 2026 10:00 GMT</pubDate></item>"
                      "<item><title>Other</title></item></channel></rss>";
    Got g;
    CHECK(run(doc, g) == Result::Ok);
    CHECK_EQ(g.items.size(), (size_t)3);
    CHECK(g.items[0].id.size() == 17 && g.items[0].id[0] == 'h');
    CHECK_EQ(g.items[0].id, g.items[1].id);
    CHECK(g.items[2].id != g.items[0].id);
    CHECK(!g.items[2].hasDate);

    // a huge description is cut to kMaxText with "…"; a huge title to kMaxTitle
    std::string body;
    while (body.size() < kMaxText * 2) body += "word ";
    std::string longTitle(kMaxTitle * 3, 'T');
    const std::string big = "<rss><channel><item><guid>1</guid><title>" + longTitle + "</title><description>" +
                            body + "</description></item></channel></rss>";
    Got b;
    CHECK(run(big, b) == Result::Ok);
    CHECK(b.items[0].text.size() <= kMaxText + 3);
    CHECK(b.items[0].text.size() > kMaxText / 2);
    CHECK(b.items[0].text.substr(b.items[0].text.size() - 3) == "\xE2\x80\xA6");
    CHECK(b.items[0].title.size() <= kMaxTitle);

    // scratch too small is refused
    std::vector<char> few(1024);
    Sink s;
    CHECK(parse(doc, strlen(doc), few.data(), few.size(), s) == Result::BadArgs);
    CHECK(parse(nullptr, 0, few.data(), few.size(), s) == Result::BadArgs);
}
