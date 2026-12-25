// The FreshRSS sync's rules (hb_feed_sync.h; docs/apps/feeds.md §7a, R13).
// Fixtures follow FreshRSS's greader.php output (DECISIONS "FreshRSS sync:
// the answers").

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_feed_store.h"
#include "hb_feed_sync.h"
#include "hb_fetch_rules.h"

using namespace hb::feed;
using namespace hb::feed::sync;
namespace fs = hb::feed::store;
using hb::json::Doc;

namespace {

constexpr int64_t kNow = 1797780000;  // 2026-12-20

Doc parse(const char *s) { return hb::json::parse(s, strlen(s)); }

Item item(const char *id, const char *title, const char *link, int64_t date)
{
    Item it{};
    it.id = id;
    it.title = title;
    it.link = link;
    it.author = "";
    it.text = "body";
    it.dateUtc = date;
    it.hasDate = true;
    it.enclosureUrl = "";
    it.enclosureType = "";
    return it;
}

Doc itemsWith(std::initializer_list<Item> list)
{
    Doc items = fs::emptyItems();
    Doc fresh = fs::emptyFresh();
    for (const Item &i : list) fs::addFresh(fresh.get(), i);
    fs::merge(items.get(), fresh.get(), kNow);
    return items;
}

std::string frOf(cJSON *items, const char *id) { return hb::json::str(fs::findItem(items, id), "fr", ""); }
bool flagOf(cJSON *items, const char *id, const char *k)
{
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(fs::findItem(items, id), k));
}

std::string g_log;
void logAdded(void *, const char *id) { g_log += std::string("+") + id + " "; }
void logRemoved(void *, const char *id) { g_log += std::string("-") + id + " "; }
void logLocal(void *, const char *id) { g_log += std::string("?") + id + " "; }

}  // namespace

TEST(feed_sync_answers)
{
    char auth[128];
    CHECK(parseLogin("SID=admin/abc123\nLSID=null\nAuth=admin/abc123\n", auth, sizeof auth));
    CHECK_EQ(std::string(auth), std::string("admin/abc123"));
    CHECK(parseLogin("SID=x\r\nAuth=u/h\r\n", auth, sizeof auth));
    CHECK_EQ(std::string(auth), std::string("u/h"));
    CHECK(!parseLogin("Unauthorized!", auth, sizeof auth));
    CHECK(!parseLogin("Auth=", auth, sizeof auth));
    CHECK(!parseLogin("Auth=0123456789", auth, 8));  // does not fit

    CHECK_EQ(parseItemId("1765123456789012"), (uint64_t)1765123456789012ull);
    CHECK_EQ(parseItemId("tag:google.com,2005:reader/item/000645b2a1c3f004"), (uint64_t)0x000645b2a1c3f004ull);
    CHECK_EQ(parseItemId("12a"), (uint64_t)0);
    CHECK_EQ(parseItemId(""), (uint64_t)0);
    CHECK_EQ(parseItemId("99999999999999999999999"), (uint64_t)0);  // overflows

    Doc ids = parse(R"({"itemRefs":[{"id":"30"},{"id":"10"},{"id":"bad"},{"id":"20"}],"continuation":"10"})");
    uint64_t out[2];
    size_t total = 0;
    CHECK_EQ(parseItemIds(ids.get(), out, 2, &total), (size_t)2);
    CHECK_EQ(total, (size_t)3);
    uint64_t all[8];
    const size_t n = parseItemIds(ids.get(), all, 8);
    CHECK_EQ(n, (size_t)3);
    CHECK(all[0] == 10 && all[1] == 20 && all[2] == 30);
    CHECK(contains(all, n, 20));
    CHECK(!contains(all, n, 25));

    Doc contents = parse(R"({"id":"user/-/state/com.google/reading-list","updated":1797780000,"items":[
      {"id":"tag:google.com,2005:reader/item/0000000000000064","crawlTimeMsec":"1","timestampUsec":"1000",
       "published":1797770000,"title":"First","canonical":[{"href":"https://ex.com/1"}],
       "alternate":[{"href":"https://ex.com/1-alt"}],"categories":["user/-/state/com.google/reading-list"],
       "origin":{"streamId":"feed/7","htmlUrl":"https://ex.com","title":"Ex"},"summary":{"content":"<p>x</p>"}},
      {"id":"tag:google.com,2005:reader/item/0000000000000065","published":1797771000,"title":"Second",
       "alternate":[{"href":"https://ex.com/2"}],"origin":{"streamId":"feed/7"}},
      {"id":"not an id","title":"skipped"}]})");
    Remote r[4];
    CHECK_EQ(parseContents(contents.get(), r, 4), (size_t)2);
    CHECK_EQ(r[0].id, (uint64_t)100);
    CHECK_EQ(std::string(r[0].feed), std::string("feed/7"));
    CHECK_EQ(std::string(r[0].link), std::string("https://ex.com/1"));  // canonical first
    CHECK_EQ(std::string(r[1].link), std::string("https://ex.com/2"));  // else alternate
    CHECK_EQ(r[1].published, (int64_t)1797771000);

    char form[64] = {};
    size_t len = formAdd(form, sizeof form, 0, "Email", "admin");
    len = formAdd(form, sizeof form, len, "Passwd", "a b&c=d/é");
    CHECK_EQ(std::string(form), std::string("Email=admin&Passwd=a%20b%26c%3Dd%2F%C3%A9"));
    char small[12] = "keep";
    CHECK_EQ(formAdd(small, sizeof small, 4, "toolong", "value"), (size_t)0);
    CHECK_EQ(std::string(small), std::string("keep"));
}

TEST(feed_sync_list)
{
    Doc feeds = fs::emptyFeeds();
    char bbc[fs::kIdLen + 1], hn[fs::kIdLen + 1], lwn[fs::kIdLen + 1];
    fs::addFeed(feeds.get(), "https://feeds.bbci.co.uk/news/rss.xml", "BBC News", bbc);
    fs::addFeed(feeds.get(), "https://hnrss.org/newest", "HN", hn);
    fs::addFeed(feeds.get(), "https://lwn.net/headlines/rss", "LWN.net", lwn);

    Doc subs = parse(R"({"subscriptions":[
      {"id":"feed/1","title":"BBC","url":"https://feeds.bbci.co.uk/news/rss.xml","htmlUrl":"https://bbc.co.uk",
       "categories":[{"id":"user/-/label/News","label":"News"}]},
      {"id":"feed/2","title":"Ars Technica","url":"feeds.arstechnica.com/arstechnica/index"},
      {"id":"feed/3","title":"No address","url":"mailto:x@y"}]})");
    ListHooks hooks{nullptr, logAdded, logRemoved, logLocal};

    // First sync: BBC pairs by address (FreshRSS's title wins), Ars is added,
    // HN and LWN are reported, not removed.
    g_log.clear();
    ListResult r;
    CHECK(syncList(feeds.get(), subs.get(), true, hb::net::normalizeUrl, hooks, &r));
    CHECK_EQ(r.added, 1);
    CHECK_EQ(r.renamed, 1);
    CHECK_EQ(r.localOnly, 2);
    CHECK_EQ(r.removed, 0);
    CHECK_EQ(fs::feedCount(feeds.get()), (size_t)4);
    CHECK_EQ(std::string(streamOf(fs::findFeed(feeds.get(), bbc))), std::string("feed/1"));
    CHECK_EQ(std::string(hb::json::str(fs::findFeed(feeds.get(), bbc), "title", "")), std::string("BBC"));
    cJSON *ars = findFeedByStream(feeds.get(), "feed/2");
    CHECK(ars != nullptr);
    CHECK_EQ(std::string(hb::json::str(ars, "url", "")),
             std::string("https://feeds.arstechnica.com/arstechnica/index"));
    CHECK(g_log.find(std::string("?") + hn) != std::string::npos);
    CHECK(g_log.find(std::string("?") + lwn) != std::string::npos);

    // A feed marked to add (OPML import, first sync's "add them") whose
    // quickadd has not happened is kept by every later sync.
    char ex[fs::kIdLen + 1];
    fs::addFeed(feeds.get(), "https://example.com/feed", "Pending", ex);
    markToAdd(fs::findFeed(feeds.get(), ex));
    CHECK(toAdd(fs::findFeed(feeds.get(), ex)));

    // Later: FreshRSS moved BBC to a new address and dropped Ars; HN and LWN
    // (never added to FreshRSS) go; the pending one stays.
    Doc subs2 = parse(R"({"subscriptions":[
      {"id":"feed/1","title":"BBC","url":"https://feeds.bbci.co.uk/news/world/rss.xml"}]})");
    cJSON_AddStringToObject(fs::findFeed(feeds.get(), bbc), "etag", "\"old\"");
    g_log.clear();
    CHECK(syncList(feeds.get(), subs2.get(), false, hb::net::normalizeUrl, hooks, &r));
    CHECK_EQ(r.moved, 1);
    CHECK_EQ(r.removed, 3);
    CHECK_EQ(r.pendingAdd, 1);
    CHECK_EQ(r.added, 0);
    CHECK_EQ(fs::feedCount(feeds.get()), (size_t)2);
    CHECK(fs::findFeed(feeds.get(), ex) != nullptr);
    setStream(fs::findFeed(feeds.get(), ex), "feed/9");  // the quickadd answered
    CHECK(!toAdd(fs::findFeed(feeds.get(), ex)));
    fs::removeFeed(feeds.get(), ex);
    cJSON *b = fs::findFeed(feeds.get(), bbc);
    CHECK(b != nullptr);  // keeps its id: items and read state stay
    CHECK_EQ(std::string(hb::json::str(b, "url", "")), std::string("https://feeds.bbci.co.uk/news/world/rss.xml"));
    CHECK_EQ(std::string(hb::json::str(b, "etag", "")), std::string(""));

    // Not a subscription list: nothing changes.
    Doc junk = parse(R"({"error":"x"})");
    CHECK(!syncList(feeds.get(), junk.get(), false, hb::net::normalizeUrl, hooks, &r));
    CHECK_EQ(fs::feedCount(feeds.get()), (size_t)1);
}

TEST(feed_sync_match_and_state)
{
    Doc items = itemsWith({item("a", "Alpha", "https://ex.com/a", kNow - 3600),
                           item("b", "Beta", "https://ex.com/b-device", kNow - 7200),
                           item("c", "Gamma", "https://ex.com/c", kNow - 9000)});
    // FreshRSS ids are crawl times in microseconds.
    const uint64_t A = idAt(kNow - 3000), B = A + 1, D = A + 2, G = A + 3;
    const std::string sA = std::to_string(A), sB = std::to_string(B), sD = std::to_string(D);
    Remote r[4];
    r[0] = Remote{A, "feed/7", "https://ex.com/a", "Alpha", kNow - 3600};
    r[1] = Remote{B, "feed/7", "https://ex.com/b-fresh", "Beta", kNow - 7000};    // same title, near
    r[2] = Remote{D, "feed/7", "https://ex.com/d", "Delta", kNow - 100};          // not here yet
    r[3] = Remote{G, "feed/7", "https://ex.com/old", "Gamma", kNow - 5 * 86400};  // title, but days away
    CHECK_EQ(match(items.get(), r, 4, kNow), 2);
    CHECK_EQ(frOf(items.get(), "a"), sA);
    CHECK_EQ(frOf(items.get(), "b"), sB);
    CHECK_EQ(frOf(items.get(), "c"), std::string(""));
    CHECK_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(items.get(), "frWait")), 2);
    // The same answer again changes nothing and adds no duplicates.
    CHECK_EQ(match(items.get(), r, 4, kNow), 0);
    CHECK_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(items.get(), "frWait")), 2);

    // The publisher's update brings Delta: it matches from the wait list.
    Doc fresh = fs::emptyFresh();
    fs::addFresh(fresh.get(), item("d", "Delta", "https://ex.com/d", kNow - 100));
    fs::merge(items.get(), fresh.get(), kNow);
    CHECK_EQ(matchWaiting(items.get(), kNow), 1);
    CHECK_EQ(frOf(items.get(), "d"), sD);
    CHECK_EQ(cJSON_GetArraySize(cJSON_GetObjectItem(items.get(), "frWait")), 1);

    // State: A unread, B read, D starred and read.
    const uint64_t unread[] = {A};
    const uint64_t starred[] = {D};
    CHECK_EQ(applyState(items.get(), unread, 1, starred, 1, 0), 3);  // b read, d read, d starred
    CHECK(!flagOf(items.get(), "a", "read"));
    CHECK(flagOf(items.get(), "b", "read"));
    CHECK(flagOf(items.get(), "d", "read"));
    CHECK(flagOf(items.get(), "d", "starred"));
    CHECK(!flagOf(items.get(), "c", "read"));  // unmatched: left alone

    // A queued local change wins over the fetched state, and is listed to send.
    fs::setRead(items.get(), "a", true);
    queueRead(fs::findItem(items.get(), "a"));
    fs::setStarred(items.get(), "c", true);
    queueStar(fs::findItem(items.get(), "c"));  // no fr yet: waits
    CHECK_EQ(applyState(items.get(), unread, 1, starred, 1, 0), 0);
    CHECK(flagOf(items.get(), "a", "read"));
    Queued q[4];
    CHECK_EQ(queued(items.get(), q, 4), (size_t)1);
    CHECK(q[0].fr == A && q[0].read && q[0].sendRead && !q[0].sendStar);

    // Changed again before FreshRSS answered: the flag stays for next time.
    fs::setRead(items.get(), "a", false);
    clearQueued(items.get(), q, 1);
    CHECK(flagOf(items.get(), "a", "syncRead"));
    fs::setRead(items.get(), "a", true);
    clearQueued(items.get(), q, 1);
    CHECK(!flagOf(items.get(), "a", "syncRead"));

    // Outside the window an unread list says nothing about an item: with an
    // empty unread list, a (A) stays unread when the window starts at B,
    // and becomes read when it starts at 0.
    fs::setRead(items.get(), "a", false);
    CHECK_EQ(applyState(items.get(), nullptr, 0, starred, 1, B), 0);
    CHECK(!flagOf(items.get(), "a", "read"));
    CHECK_EQ(applyState(items.get(), nullptr, 0, starred, 1, 0), 1);
    CHECK(flagOf(items.get(), "a", "read"));

    // Wait-list prune: entries older than 60 days go.
    Remote old{idAt(kNow - 90 * 86400), "feed/7", "https://ex.com/z", "Zeta", kNow - 90 * 86400};
    match(items.get(), &old, 1, kNow);
    cJSON *w;
    bool found = false;
    cJSON_ArrayForEach(w, cJSON_GetObjectItem(items.get(), "frWait")) if (strcmp(hb::json::str(w, "title", ""), "Zeta") == 0)
        found = true;
    CHECK(!found);
}

TEST(feed_sync_list_cap_and_categories)
{
    // Five on the device, one of them on FreshRSS too, and more on FreshRSS
    // than the device holds: the cap is counted, never silent.
    Doc feeds = fs::emptyFeeds();
    char id[fs::kIdLen + 1];
    const char *mine[] = {"https://feeds.bbci.co.uk/news/rss.xml", "https://github.com/espressif/esp-idf/releases.atom",
                          "https://hnrss.org/newest?count=100", "https://lwn.net/headlines/rss",
                          "https://developer.espressif.com/blog/index.xml"};
    for (const char *u : mine) fs::addFeed(feeds.get(), u, "mine", id);
    std::string subs = "{\"subscriptions\":[{\"id\":\"feed/1\",\"title\":\"Blog on Developer Portal\",\"url\":"
                       "\"https://developer.espressif.com/blog/index.xml\",\"categories\":[{\"id\":\"user/-/label/Tech\","
                       "\"label\":\"Tech\"}]}";
    const int extra = (int)fs::kMaxFeeds + 3;
    for (int i = 2; i < 2 + extra; ++i)
        subs += ",{\"id\":\"feed/" + std::to_string(i) + "\",\"title\":\"T\",\"url\":\"https://f" + std::to_string(i) +
                ".example/rss\",\"categories\":[{\"label\":\"" + (i % 2 ? "Comics" : "News") + "\"}]}";
    subs += "]}";
    Doc s = parse(subs.c_str());
    ListHooks hooks{nullptr, logAdded, logRemoved, logLocal};
    ListResult r;
    CHECK(syncList(feeds.get(), s.get(), true, hb::net::normalizeUrl, hooks, &r));
    CHECK_EQ(r.added, (int)fs::kMaxFeeds - 5);
    CHECK_EQ(r.full, extra - r.added);
    CHECK_EQ(r.localOnly, 4);
    CHECK_EQ(r.renamed, 1);
    CHECK_EQ(fs::feedCount(feeds.get()), fs::kMaxFeeds);
    CHECK_EQ(std::string(hb::json::str(findFeedByStream(feeds.get(), "feed/1"), "cat", "")), std::string("Tech"));
    CHECK_EQ(std::string(hb::json::str(findFeedByStream(feeds.get(), "feed/3"), "cat", "")), std::string("Comics"));

    // FreshRSS's full-width "," and "/" in a title come back as ASCII.
    Doc s3 = parse("{\"subscriptions\":[{\"id\":\"feed/1\",\"title\":\"Makers\xEF\xBC\x8C hackers x64\xEF\xBC\x8F" "ARM\","
                   "\"url\":\"https://developer.espressif.com/blog/index.xml\",\"categories\":[{\"label\":\"Tech\"}]}]}");
    CHECK(syncList(feeds.get(), s3.get(), false, hb::net::normalizeUrl, hooks, &r));
    CHECK_EQ(std::string(hb::json::str(findFeedByStream(feeds.get(), "feed/1"), "title", "")),
             std::string("Makers, hackers x64/ARM"));

    // A category taken away on FreshRSS goes here too.
    Doc s2 = parse(R"({"subscriptions":[{"id":"feed/1","title":"Blog on Developer Portal",
        "url":"https://developer.espressif.com/blog/index.xml","categories":[]}]})");
    CHECK(syncList(feeds.get(), s2.get(), false, hb::net::normalizeUrl, hooks, &r));
    CHECK_EQ(std::string(hb::json::str(findFeedByStream(feeds.get(), "feed/1"), "cat", "-")), std::string("-"));
}

TEST(feed_sync_keeps_unread_and_starred)
{
    const uint64_t high = idAt(kNow);
    const int64_t cutoff = seenUntil(high);
    CHECK_EQ(cutoff, kNow - kSameTime);
    CHECK_EQ(seenUntil(0), (int64_t)0);

    // The publisher lists an archive: old items FreshRSS has seen are not
    // taken, new ones and the one FreshRSS has waiting are.
    Doc items = itemsWith({item("kept", "Kept", "https://ex.com/kept", kNow - 10 * 86400)});
    Remote waiting{idAt(kNow - 5 * 86400), "feed/7", "https://ex.com/w", "Waiting", kNow - 5 * 86400};
    match(items.get(), &waiting, 1, kNow);
    Doc fresh = fs::emptyFresh();
    fs::addFresh(fresh.get(), item("kept", "Kept", "https://ex.com/kept", kNow - 10 * 86400));  // already here
    fs::addFresh(fresh.get(), item("old1", "Old 1", "https://ex.com/o1", kNow - 400 * 86400));
    fs::addFresh(fresh.get(), item("old2", "Old 2", "https://ex.com/o2", kNow - 30 * 86400));
    fs::addFresh(fresh.get(), item("w", "Waiting", "https://ex.com/w", kNow - 5 * 86400));
    fs::addFresh(fresh.get(), item("new", "New", "https://ex.com/new", kNow - 3600));
    Item undated = item("u", "Undated", "https://ex.com/u", 0);
    undated.hasDate = false;
    fs::addFresh(fresh.get(), undated);
    CHECK_EQ(dropSeen(fresh.get(), items.get(), cutoff), (size_t)2);
    CHECK_EQ(dropSeen(fresh.get(), items.get(), 0), (size_t)0);  // nothing examined yet: all taken
    fs::merge(items.get(), fresh.get(), kNow);
    CHECK(fs::findItem(items.get(), "old1") == nullptr);
    CHECK(fs::findItem(items.get(), "w") != nullptr);
    CHECK(fs::findItem(items.get(), "new") != nullptr);
    CHECK(fs::findItem(items.get(), "u") != nullptr);
    CHECK_EQ(matchWaiting(items.get(), kNow), 1);

    // Prune: matched and read on FreshRSS → gone; starred or queued → kept;
    // unmatched older than the cutoff → gone; unmatched new → kept.
    Remote kr{idAt(kNow - 10 * 86400), "feed/7", "https://ex.com/kept", "Kept", kNow - 10 * 86400};
    match(items.get(), &kr, 1, kNow);
    const uint64_t unread[] = {waiting.id};
    applyState(items.get(), unread, 1, nullptr, 0, 0);  // kept: read on FreshRSS; w: unread
    CHECK(flagOf(items.get(), "kept", "read"));
    Doc extra = fs::emptyFresh();
    fs::addFresh(extra.get(), item("star", "Star", "https://ex.com/s", kNow - 90 * 86400));
    fs::addFresh(extra.get(), item("q", "Queued", "https://ex.com/q", kNow - 90 * 86400));
    fs::addFresh(extra.get(), item("stale", "Stale", "https://ex.com/st", kNow - 90 * 86400));
    fs::merge(items.get(), extra.get(), kNow);
    fs::setStarred(items.get(), "star", true);
    fs::setRead(items.get(), "q", true);
    queueRead(fs::findItem(items.get(), "q"));
    const size_t before = fs::itemCount(items.get());
    CHECK_EQ(prune(items.get(), cutoff), (size_t)2);  // kept (read), stale (old, unmatched)
    CHECK_EQ(fs::itemCount(items.get()), before - 2);
    CHECK(fs::findItem(items.get(), "kept") == nullptr);
    CHECK(fs::findItem(items.get(), "stale") == nullptr);
    CHECK(fs::findItem(items.get(), "w") != nullptr);
    CHECK(fs::findItem(items.get(), "star") != nullptr);
    CHECK(fs::findItem(items.get(), "q") != nullptr);
    CHECK(fs::findItem(items.get(), "new") != nullptr);
    CHECK(fs::findItem(items.get(), "u") != nullptr);
}

TEST(feed_sync_look_up_unread_and_starred_only)
{
    // Only FreshRSS's unread and starred are looked up, once each, inside the
    // window, and not those the device already matched or has waiting.
    Doc items = itemsWith({item("a", "A", "https://ex.com/a", kNow - 86400)});
    const uint64_t floor = idAt(kNow - kWindowSeconds);
    const uint64_t matchedId = idAt(kNow - 86400), waitingId = idAt(kNow - 2 * 86400);
    Remote m{matchedId, "feed/1", "https://ex.com/a", "A", kNow - 86400};
    Remote w{waitingId, "feed/1", "https://ex.com/w", "W", kNow - 2 * 86400};
    match(items.get(), &m, 1, kNow);
    match(items.get(), &w, 1, kNow);
    CHECK(knows(items.get(), matchedId));
    CHECK(knows(items.get(), waitingId));
    CHECK(!knows(items.get(), idAt(kNow)));

    const uint64_t old = idAt(kNow - kWindowSeconds - 86400), fresh1 = idAt(kNow - 3600), fresh2 = idAt(kNow - 60);
    const uint64_t unread[] = {old, waitingId, matchedId, fresh1};
    const uint64_t starred[] = {matchedId, fresh1, fresh2};
    uint64_t out[8];
    auto known = [](void *ctx, uint64_t id) { return knows((const cJSON *)ctx, id); };
    const size_t n = toLookUp(unread, 4, starred, 3, floor, known, items.get(), out, 8);
    CHECK_EQ(n, (size_t)2);
    CHECK(out[0] == fresh1 && out[1] == fresh2);
    CHECK_EQ(toLookUp(unread, 4, starred, 3, floor, known, items.get(), out, 1), (size_t)1);
    CHECK_EQ(toLookUp(unread, 4, nullptr, 0, 0, nullptr, nullptr, out, 8), (size_t)4);
}

TEST(feed_sync_take_from_freshrss)
{
    // The publisher failed: what waits comes from FreshRSS's copy, matched,
    // then FreshRSS's state applies to it like any other.
    Doc items = fs::emptyItems();
    const uint64_t a = idAt(kNow - 3600), b = idAt(kNow - 7200), other = idAt(kNow - 60);
    Remote ra{a, "feed/9", "https://ex.com/a", "A &amp; B", kNow - 3600};
    Remote rb{b, "feed/9", "", "No link", kNow - 7200};
    match(items.get(), &ra, 1, kNow);
    match(items.get(), &rb, 1, kNow);
    uint64_t ids[4];
    CHECK_EQ(waitingIds(items.get(), ids, 4), (size_t)2);

    char json[1024];
    snprintf(json, sizeof json, R"({"items":[
        {"id":"%llu","origin":{"streamId":"feed/9"},"title":"A &amp; B","author":"Ann",
         "canonical":[{"href":"https://ex.com/a"}],"published":%lld,"summary":{"content":"<p>Hello <b>there</b></p>"}},
        {"id":"%llu","origin":{"streamId":"feed/9"},"title":"No link","published":%lld,"summary":{"content":"x"}},
        {"id":"%llu","origin":{"streamId":"feed/8"},"title":"Other feed","published":%lld}]})",
             (unsigned long long)a, (long long)(kNow - 3600), (unsigned long long)b, (long long)(kNow - 7200),
             (unsigned long long)other, (long long)(kNow - 60));
    Doc c = parse(json);
    // A third waits that FreshRSS has read meanwhile: it stops waiting.
    Remote rc{idAt(kNow - 9000), "feed/9", "https://ex.com/c", "C", kNow - 9000};
    match(items.get(), &rc, 1, kNow);
    const uint64_t stillUnread[] = {b, a};
    CHECK_EQ(keepWaitingFor(items.get(), stillUnread + 0, 1, stillUnread + 1, 1), (size_t)1);
    CHECK_EQ(waitingIds(items.get(), ids, 4), (size_t)2);
    char scratch[256];
    CHECK_EQ(takeFromFreshRSS(items.get(), c.get(), "feed/9", scratch, sizeof scratch, kNow), (size_t)2);
    CHECK_EQ(waitingIds(items.get(), ids, 4), (size_t)0);
    cJSON *ia = fs::findItem(items.get(), "https://ex.com/a");
    CHECK(ia != nullptr);
    CHECK_EQ(std::string(hb::json::str(ia, "title", "")), std::string("A & B"));
    CHECK_EQ(std::string(hb::json::str(ia, "author", "")), std::string("Ann"));
    CHECK(std::string(hb::json::str(ia, "text", "")).find("Hello there") != std::string::npos);
    char frB[40];
    snprintf(frB, sizeof frB, "fr:%llu", (unsigned long long)b);
    CHECK(fs::findItem(items.get(), frB) != nullptr);
    CHECK(knows(items.get(), a) && knows(items.get(), b));

    const uint64_t unread[] = {b};
    applyState(items.get(), unread, 1, nullptr, 0, 0);
    CHECK(flagOf(items.get(), "https://ex.com/a", "read"));
    CHECK(!flagOf(items.get(), frB, "read"));
    // Again: nothing waits, nothing added twice.
    CHECK_EQ(takeFromFreshRSS(items.get(), c.get(), "feed/9", scratch, sizeof scratch, kNow), (size_t)0);
    CHECK_EQ(fs::itemCount(items.get()), (size_t)2);
}
