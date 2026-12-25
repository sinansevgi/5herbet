// The Feeds store's rules (hb_feed_store.h; docs/apps/feeds.md §6, R5–R8, R10).

#include <algorithm>
#include <cstring>
#include <string>

#include "harness.h"
#include "hb_feed_store.h"

using namespace hb::feed;
using namespace hb::feed::store;
using hb::json::Doc;

namespace {

constexpr int64_t kNow = 1797780000;  // 2026-12-20
constexpr int64_t kDay = 86400;

Item item(const char *id, const char *title, int64_t date, bool hasDate = true, const char *text = "body")
{
    Item it{};
    it.id = id;
    it.title = title;
    it.link = "https://example.com/x";
    it.author = "";
    it.text = text;
    it.dateUtc = date;
    it.hasDate = hasDate;
    it.enclosureUrl = "";
    it.enclosureType = "";
    return it;
}

std::string idAt(cJSON *items, size_t i) { return hb::json::str(itemAt(items, i), "id", "?"); }

bool flagOf(cJSON *items, const char *id, const char *key)
{
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(findItem(items, id), key));
}

std::string text(const Doc &d)
{
    hb::json::Text t = hb::json::print(d.get());
    return t ? std::string(t.get()) : std::string();
}

}  // namespace

TEST(feed_store_add_feeds)
{
    Doc f = emptyFeeds();
    char id[kIdLen + 1], id2[kIdLen + 1], again[kIdLen + 1];
    CHECK(addFeed(f.get(), "https://a.example/rss", "", id) == Add::Added);
    CHECK_EQ(strlen(id), kIdLen);
    CHECK(id[0] == 'f');
    CHECK(addFeed(f.get(), "https://b.example/atom", "B", id2) == Add::Added);
    CHECK(strcmp(id, id2) != 0);
    CHECK(addFeed(f.get(), "https://a.example/rss", "", again) == Add::Already);
    CHECK_EQ(std::string(again), std::string(id));
    CHECK_EQ(feedCount(f.get()), (size_t)2);
    CHECK(addFeed(f.get(), "", "", again) == Add::BadArgs);

    // The id is stable for an address: a fresh list gives the same one.
    Doc g = emptyFeeds();
    char same[kIdLen + 1];
    addFeed(g.get(), "https://a.example/rss", "", same);
    CHECK_EQ(std::string(same), std::string(id));

    CHECK(removeFeed(f.get(), id));
    CHECK(!removeFeed(f.get(), id));
    CHECK(findFeed(f.get(), id) == nullptr);
    CHECK(findFeedByUrl(f.get(), "https://b.example/atom") != nullptr);

    Doc full = emptyFeeds();
    for (size_t i = 0; i < kMaxFeeds; ++i) {
        std::string u = "https://x.example/" + std::to_string(i);
        CHECK(addFeed(full.get(), u.c_str(), "", id) == Add::Added);
    }
    CHECK(addFeed(full.get(), "https://x.example/more", "", id) == Add::Full);
}

TEST(feed_store_note_update)
{
    Doc f = emptyFeeds();
    char id[kIdLen + 1];
    addFeed(f.get(), "http://a.example/rss", "", id);
    cJSON *feed = findFeed(f.get(), id);

    Note ok;
    ok.ok = true;
    ok.etag = "\"v1\"";
    ok.title = "Channel";
    ok.movedTo = "https://a.example/rss";  // R8
    ok.now = kNow;
    noteUpdate(feed, ok);
    CHECK_EQ(std::string(hb::json::str(feed, "etag", "")), std::string("\"v1\""));
    CHECK_EQ(std::string(hb::json::str(feed, "title", "")), std::string("Channel"));
    CHECK_EQ(std::string(hb::json::str(feed, "url", "")), std::string("https://a.example/rss"));
    CHECK_EQ(std::string(hb::json::str(feed, "id", "")), std::string(id));  // a moved feed keeps its id
    CHECK_EQ(hb::json::num(feed, "okUtc", 0), kNow);

    // A renamed feed keeps the user's title.
    hb::json::setStr(feed, "title", "Mine");
    ok.now = kNow + 10;
    ok.title = "Channel 2";
    ok.movedTo = "";
    noteUpdate(feed, ok);
    CHECK_EQ(std::string(hb::json::str(feed, "title", "")), std::string("Mine"));

    Note bad;
    bad.error = "Could not connect";
    bad.now = kNow + 20;
    noteUpdate(feed, bad);
    CHECK_EQ(std::string(hb::json::str(feed, "error", "")), std::string("Could not connect"));
    CHECK_EQ(hb::json::num(feed, "okUtc", 0), kNow + 10);
    CHECK_EQ(hb::json::num(feed, "updatedUtc", 0), kNow + 20);
    CHECK_EQ(std::string(hb::json::str(feed, "etag", "")), std::string("\"v1\""));  // kept for next time

    // R7: a 304 changes only the update time (and clears the error).
    Note same;
    same.ok = true;
    same.notModified = true;
    same.now = kNow + 30;
    noteUpdate(feed, same);
    CHECK(cJSON_GetObjectItemCaseSensitive(feed, "error") == nullptr);
    CHECK_EQ(std::string(hb::json::str(feed, "etag", "")), std::string("\"v1\""));
    CHECK_EQ(hb::json::num(feed, "updatedUtc", 0), kNow + 30);
}

TEST(feed_store_merge_keeps_state)
{
    Doc items = emptyItems();
    Doc fresh = emptyFresh();
    addFresh(fresh.get(), item("a", "A", kNow - 3 * kDay));
    addFresh(fresh.get(), item("b", "B", kNow - kDay));
    addFresh(fresh.get(), item("b", "B twice", kNow));  // the first wins
    addFresh(fresh.get(), item("", "no id", kNow));     // refused
    CHECK_EQ(freshCount(fresh.get()), (size_t)2);
    Merged m = merge(items.get(), fresh.get(), kNow);
    CHECK_EQ(m.added, 2);
    CHECK_EQ(idAt(items.get(), 0), std::string("b"));  // newest first
    CHECK_EQ(unreadCount(items.get()), (size_t)2);

    CHECK(setRead(items.get(), "a", true));
    CHECK(setStarred(items.get(), "b", true));
    CHECK(!setRead(items.get(), "zz", true));

    // R5: the same items again, one with a new title: state kept, not unread.
    Doc again = emptyFresh();
    addFresh(again.get(), item("a", "A, corrected", kNow - 3 * kDay));
    addFresh(again.get(), item("b", "B", kNow - kDay));
    m = merge(items.get(), again.get(), kNow + 60);
    CHECK_EQ(m.added, 0);
    CHECK_EQ(m.changed, 1);
    CHECK(flagOf(items.get(), "a", "read"));
    CHECK(flagOf(items.get(), "b", "starred"));
    CHECK_EQ(std::string(hb::json::str(findItem(items.get(), "a"), "title", "")), std::string("A, corrected"));
    CHECK_EQ(unreadCount(items.get()), (size_t)1);

    CHECK_EQ(markAllRead(items.get()), (size_t)1);
    CHECK_EQ(unreadCount(items.get()), (size_t)0);
    CHECK_EQ(markAllRead(items.get()), (size_t)0);
}

TEST(feed_store_undated_item_keeps_first_seen)
{
    // R10: no date → the fetch time, once.
    Doc items = emptyItems();
    Doc fresh = emptyFresh();
    addFresh(fresh.get(), item("u", "Undated", 0, false));
    merge(items.get(), fresh.get(), kNow);
    CHECK_EQ(hb::json::num(findItem(items.get(), "u"), "dateUtc", 0), kNow);
    Merged m = merge(items.get(), fresh.get(), kNow + kDay);
    CHECK_EQ(m.changed, 0);
    CHECK_EQ(hb::json::num(findItem(items.get(), "u"), "dateUtc", 0), kNow);
}

TEST(feed_store_keep_rule)
{
    // 250 items a day apart: the newest 200 stay, or those within 60 days.
    Doc items = emptyItems();
    Doc fresh = emptyFresh();
    char id[16];
    for (int i = 0; i < 250; ++i) {
        snprintf(id, sizeof id, "i%03d", i);
        addFresh(fresh.get(), item(id, "t", kNow - (int64_t)i * kDay));
    }
    Merged m = merge(items.get(), fresh.get(), kNow);
    CHECK_EQ(m.dropped, 0);  // all 250 are still in the feed: never dropped
    CHECK_EQ(itemCount(items.get()), (size_t)250);
    CHECK(setStarred(items.get(), "i249", true));

    // The feed now lists only the newest 10: the rest go past the keep rule.
    Doc now = emptyFresh();
    for (int i = 0; i < 10; ++i) {
        snprintf(id, sizeof id, "i%03d", i);
        addFresh(now.get(), item(id, "t", kNow - (int64_t)i * kDay));
    }
    m = merge(items.get(), now.get(), kNow);
    CHECK_EQ(itemCount(items.get()), (size_t)201);  // 200 newest + the starred one
    CHECK_EQ(m.dropped, 49);
    CHECK(findItem(items.get(), "i249") != nullptr);
    CHECK(findItem(items.get(), "i200") == nullptr);
    CHECK(findItem(items.get(), "i199") != nullptr);

    // A small feed keeps 60 days even when it has few items.
    Doc small = emptyItems();
    Doc s = emptyFresh();
    addFresh(s.get(), item("new", "t", kNow));
    addFresh(s.get(), item("old", "t", kNow - 59 * kDay));
    addFresh(s.get(), item("older", "t", kNow - 61 * kDay));
    merge(small.get(), s.get(), kNow);
    Doc none = emptyFresh();
    m = merge(small.get(), none.get(), kNow);
    CHECK_EQ(m.dropped, 0);  // fewer than 200: the count rule keeps them all
    CHECK_EQ(itemCount(small.get()), (size_t)3);
}

TEST(feed_store_load_rules)
{
    Doc d;
    CHECK(loadFeeds(nullptr, 0, &d) == Load::Ok);
    CHECK_EQ(feedCount(d.get()), (size_t)0);
    const char *bad = "{\"schema\":1,\"feeds\":[";
    CHECK(loadFeeds(bad, strlen(bad), &d) == Load::Malformed);
    CHECK(!d);
    const char *newer = "{\"schema\":2,\"feeds\":[]}";
    CHECK(loadFeeds(newer, strlen(newer), &d) == Load::NewerSchema);
    const char *notList = "{\"schema\":1,\"items\":{}}";
    CHECK(loadItems(notList, strlen(notList), &d) == Load::Malformed);
    const char *noSchema = "{\"items\":[]}";
    CHECK(loadItems(noSchema, strlen(noSchema), &d) == Load::Malformed);

    // Unknown fields survive a load, a merge and a print (PROJECT.md §7).
    const char *withExtra =
        "{\"schema\":1,\"future\":7,\"items\":[{\"id\":\"a\",\"title\":\"A\",\"dateUtc\":1797780000,"
        "\"read\":true,\"starred\":false,\"mood\":\"calm\"}]}";
    CHECK(loadItems(withExtra, strlen(withExtra), &d) == Load::Ok);
    Doc fresh = emptyFresh();
    addFresh(fresh.get(), item("a", "A", kNow));
    merge(d.get(), fresh.get(), kNow);
    const std::string out = text(d);
    CHECK(out.find("\"mood\"") != std::string::npos);
    CHECK(out.find("\"future\"") != std::string::npos);
    CHECK(flagOf(d.get(), "a", "read"));
}

#include "hb_fetch_rules.h"

namespace {

std::string g_added;
void noteAdded(void *, const char *id)
{
    g_added += id;
    g_added += ' ';
}

Imported runImport(cJSON *feeds, const char *doc)
{
    static char scratch[kScratchBytes];
    g_added.clear();
    return importOpml(feeds, doc, strlen(doc), scratch, sizeof scratch, hb::net::normalizeUrl, noteAdded, nullptr);
}

}  // namespace

TEST(feed_store_import_opml)
{
    Doc feeds = emptyFeeds();
    char id[kIdLen + 1];
    CHECK(addFeed(feeds.get(), "https://feeds.bbci.co.uk/news/rss.xml", "BBC News", id) == Add::Added);

    // Folders nest; text= stands in for a missing title; the same address
    // twice is added once; an address that is not http(s) is counted, not added.
    const char *opml = R"(<?xml version="1.0" encoding="UTF-8"?>
<opml version="1.0"><head><title>Subscriptions</title></head><body>
  <outline text="News" title="News">
    <outline type="rss" text="BBC" title="BBC" xmlUrl="https://feeds.bbci.co.uk/news/rss.xml"/>
    <outline type="rss" text="LWN &amp; friends" xmlUrl="https://lwn.net/headlines/rss"/>
  </outline>
  <outline text="Tech">
    <outline title="Releases" xmlUrl="github.com/espressif/esp-idf/releases.atom" htmlUrl="https://github.com"/>
    <outline title="LWN again" xmlUrl="https://lwn.net/headlines/rss"/>
    <outline title="Mail" xmlUrl="mailto:someone@example.com"/>
  </outline>
  <outline text="A page, not a feed" htmlUrl="https://example.com"/>
</body></opml>)";
    const Imported r = runImport(feeds.get(), opml);
    CHECK(r.parse == Result::Ok);
    CHECK(!r.notOpml);
    CHECK_EQ(r.found, 5);
    CHECK_EQ(r.added, 2);
    CHECK_EQ(r.already, 2);  // BBC was there; LWN came twice
    CHECK_EQ(r.bad, 1);
    CHECK_EQ(r.full, 0);
    CHECK_EQ(feedCount(feeds.get()), (size_t)3);
    CHECK_EQ(std::count(g_added.begin(), g_added.end(), ' '), (long)2);
    cJSON *lwn = findFeedByUrl(feeds.get(), "https://lwn.net/headlines/rss");
    CHECK(lwn != nullptr);
    CHECK_EQ(std::string(hb::json::str(lwn, "title", "")), std::string("LWN & friends"));
    CHECK(findFeedByUrl(feeds.get(), "https://github.com/espressif/esp-idf/releases.atom") != nullptr);
    CHECK_EQ(std::string(hb::json::str(findFeedByUrl(feeds.get(), "https://feeds.bbci.co.uk/news/rss.xml"), "title", "")),
             std::string("BBC News"));  // an existing feed keeps its own title

    // Importing the same file again adds nothing.
    const Imported again = runImport(feeds.get(), opml);
    CHECK_EQ(again.added, 0);
    CHECK_EQ(again.already, 4);
    CHECK_EQ(feedCount(feeds.get()), (size_t)3);
}

TEST(feed_store_import_refusals)
{
    Doc feeds = emptyFeeds();
    // A feed is not a subscription list: nothing added.
    const char *rss = R"(<rss version="2.0"><channel><title>T</title>
<item><title>a</title><link>https://example.com/a</link></item></channel></rss>)";
    Imported r = runImport(feeds.get(), rss);
    CHECK(r.parse == Result::Ok);
    CHECK(r.notOpml);
    CHECK_EQ(feedCount(feeds.get()), (size_t)0);

    // A cut document adds nothing, not the outlines before the cut.
    const char *cut = R"(<opml version="2.0"><body><outline xmlUrl="https://a.example/rss"/>
<outline xmlUrl="https://b.example/rss"/><outline text="x">)";
    r = runImport(feeds.get(), cut);
    CHECK(r.parse == Result::Broken);
    CHECK_EQ(r.added, 0);
    CHECK_EQ(feedCount(feeds.get()), (size_t)0);
    CHECK(g_added.empty());

    // An empty list is a list.
    const char *empty = R"(<opml version="2.0"><head><title>None</title></head><body/></opml>)";
    r = runImport(feeds.get(), empty);
    CHECK(r.parse == Result::Ok);
    CHECK(!r.notOpml);
    CHECK_EQ(r.found, 0);

    // The cap: what does not fit is counted.
    std::string big = "<opml version=\"2.0\"><body>";
    for (size_t i = 0; i < kMaxFeeds + 7; ++i)
        big += "<outline xmlUrl=\"https://f" + std::to_string(i) + ".example/rss\"/>";
    big += "</body></opml>";
    r = runImport(feeds.get(), big.c_str());
    CHECK_EQ(r.added, (int)kMaxFeeds);
    CHECK_EQ(r.full, 7);
    CHECK_EQ(feedCount(feeds.get()), kMaxFeeds);
}

TEST(feed_store_future_date_is_first_sight)
{
    // A publisher dating an item 100 days ahead does not pin it to the top.
    const int64_t now = 1797800000;
    Doc items = store::emptyItems();
    Item it{};
    it.id = "k";
    it.title = "team kirby";
    it.link = it.author = it.text = it.enclosureUrl = it.enclosureType = "";
    it.dateUtc = now + 100 * 86400;
    it.hasDate = true;
    Doc f = store::emptyFresh();
    store::addFresh(f.get(), it);
    store::merge(items.get(), f.get(), now);
    CHECK_EQ(hb::json::num(store::findItem(items.get(), "k"), "dateUtc", 0), now);
    store::merge(items.get(), f.get(), now + 3600);  // listed again: the first sight stays
    CHECK_EQ(hb::json::num(store::findItem(items.get(), "k"), "dateUtc", 0), now);
    hb::json::setNum(store::findItem(items.get(), "k"), "dateUtc", (double)(now + 100 * 86400));  // an older firmware's
    store::merge(items.get(), f.get(), now + 7200);
    CHECK_EQ(hb::json::num(store::findItem(items.get(), "k"), "dateUtc", 0), now + 7200);
    it.dateUtc = now + 3600;  // an hour ahead (clocks differ): taken as given
    it.id = "h";
    Doc g = store::emptyFresh();
    store::addFresh(g.get(), it);
    store::merge(items.get(), g.get(), now);
    CHECK_EQ(hb::json::num(store::findItem(items.get(), "h"), "dateUtc", 0), now + 3600);
}
