// What the Feeds list shows (hb_feed_view.h; docs/apps/feeds.md §3).

#include <cstring>
#include <string>

#include "harness.h"
#include "hb_feed_store.h"
#include "hb_feed_view.h"

using namespace hb::feed;
using namespace hb::feed::view;
using hb::json::Doc;

namespace {

Doc g_feeds;
Doc g_items[3];

const cJSON *itemsOf(size_t i) { return i < 3 ? g_items[i].get() : nullptr; }

void addItem(int feed, const char *id, int64_t date)
{
    Item it{};
    it.id = id;
    it.title = id;
    it.link = it.author = it.text = it.enclosureUrl = it.enclosureType = "";
    it.dateUtc = date;
    it.hasDate = true;
    Doc f = store::emptyFresh();
    store::addFresh(f.get(), it);
    store::merge(g_items[feed].get(), f.get(), 2000000000);
}

void setup()
{
    g_feeds = store::emptyFeeds();
    char id[store::kIdLen + 1];
    store::addFeed(g_feeds.get(), "https://a/", "A", id);
    store::addFeed(g_feeds.get(), "https://b/", "B", id);
    store::addFeed(g_feeds.get(), "https://c/", "C (empty)", id);
    for (Doc &d : g_items) d = store::emptyItems();
    addItem(0, "a1", 100);
    addItem(0, "a2", 300);
    addItem(1, "b1", 200);
    addItem(1, "b2", 300);  // same time as a2: feed order breaks the tie
    addItem(1, "b3", 50);
    store::setRead(g_items[0].get(), "a1", true);
    store::setStarred(g_items[1].get(), "b3", true);
    hb::json::setStr(store::feedAt(g_feeds.get(), 1), "error", "Could not connect");
}

std::string idOf(const Row &r)
{
    return hb::json::str(store::itemAt(g_items[r.feed].get(), (size_t)r.item), "id", "?");
}

}  // namespace

TEST(feed_view_places)
{
    setup();
    Place p[8];
    const size_t n = places(g_feeds.get(), itemsOf, p, 8);
    CHECK_EQ(n, (size_t)5);
    CHECK(p[0].kind == PlaceKind::Unread);
    CHECK_EQ(p[0].unread, (size_t)4);
    CHECK_EQ(p[0].total, (size_t)5);
    CHECK(p[1].kind == PlaceKind::Starred);
    CHECK_EQ(p[1].total, (size_t)1);
    CHECK(p[2].kind == PlaceKind::Feed && p[2].feed == 0);
    CHECK_EQ(p[2].unread, (size_t)1);
    CHECK(!p[2].failed);
    CHECK(p[3].failed);
    CHECK_EQ(p[3].unread, (size_t)3);
    CHECK_EQ(p[4].total, (size_t)0);
    // A short array still gets the two fixed places.
    CHECK_EQ(places(g_feeds.get(), itemsOf, p, 3), (size_t)3);
    CHECK(p[1].kind == PlaceKind::Starred);
}

TEST(feed_view_rows)
{
    setup();
    Place p[8];
    places(g_feeds.get(), itemsOf, p, 8);
    Row r[8];
    size_t total = 0;
    size_t n = rows(g_feeds.get(), itemsOf, p[0], r, 8, &total);  // all unread
    CHECK_EQ(n, (size_t)4);
    CHECK_EQ(total, (size_t)4);
    CHECK_EQ(idOf(r[0]), std::string("a2"));
    CHECK_EQ(idOf(r[1]), std::string("b2"));
    CHECK_EQ(idOf(r[2]), std::string("b1"));
    CHECK_EQ(idOf(r[3]), std::string("b3"));

    n = rows(g_feeds.get(), itemsOf, p[1], r, 8, &total);  // starred
    CHECK_EQ(n, (size_t)1);
    CHECK_EQ(idOf(r[0]), std::string("b3"));

    n = rows(g_feeds.get(), itemsOf, p[2], r, 8, &total);  // feed A, read ones too
    CHECK_EQ(n, (size_t)2);
    CHECK_EQ(idOf(r[1]), std::string("a1"));
    CHECK(r[1].read);

    // Capped: the newest two of the four, and the total says how many.
    n = rows(g_feeds.get(), itemsOf, p[0], r, 2, &total);
    CHECK_EQ(n, (size_t)2);
    CHECK_EQ(total, (size_t)4);
    CHECK_EQ(idOf(r[0]), std::string("a2"));
    CHECK_EQ(idOf(r[1]), std::string("b2"));

    CHECK_EQ(rows(g_feeds.get(), itemsOf, p[4], r, 8, &total), (size_t)0);
}

TEST(feed_view_next_unread)
{
    Row r[4];
    r[0].read = true;
    r[1].read = false;
    r[2].read = true;
    r[3].read = false;
    CHECK_EQ(nextUnread(r, 4, -1), 1);
    CHECK_EQ(nextUnread(r, 4, 1), 3);
    CHECK_EQ(nextUnread(r, 4, 3), -1);
    CHECK_EQ(nextUnread(nullptr, 0, -1), -1);
}

TEST(feed_view_categories)
{
    // A and C in "News", B in "Comics": categories in first-seen order, the
    // open one followed by its feeds; a category's rows are all its feeds'.
    setup();
    hb::json::setStr(store::feedAt(g_feeds.get(), 0), "cat", "News");
    hb::json::setStr(store::feedAt(g_feeds.get(), 1), "cat", "Comics");
    hb::json::setStr(store::feedAt(g_feeds.get(), 2), "cat", "News");
    Place p[8];
    size_t n = places(g_feeds.get(), itemsOf, p, 8);
    CHECK_EQ(n, (size_t)4);
    CHECK(p[2].kind == PlaceKind::Category && std::string(p[2].category) == "News" && !p[2].open);
    CHECK_EQ(p[2].unread, (size_t)1);
    CHECK_EQ(p[2].total, (size_t)2);
    CHECK(p[3].kind == PlaceKind::Category && std::string(p[3].category) == "Comics");
    CHECK(p[3].failed);  // B's last update failed
    CHECK_EQ(p[3].unread, (size_t)3);

    n = places(g_feeds.get(), itemsOf, p, 8, "News");
    CHECK_EQ(n, (size_t)6);
    CHECK(p[2].open);
    CHECK(p[3].kind == PlaceKind::Feed && p[3].feed == 0 && p[3].inCategory);
    CHECK(p[4].kind == PlaceKind::Feed && p[4].feed == 2 && p[4].inCategory);
    CHECK(p[5].kind == PlaceKind::Category && !p[5].open);

    Row r[8];
    size_t total = 0;
    CHECK_EQ(rows(g_feeds.get(), itemsOf, p[2], r, 8, &total), (size_t)2);  // News: a2, a1 (read ones too)
    CHECK_EQ(idOf(r[0]), std::string("a2"));
    CHECK_EQ(idOf(r[1]), std::string("a1"));

    // A feed with no category stays at the end, flat.
    hb::json::remove(store::feedAt(g_feeds.get(), 2), "cat");
    n = places(g_feeds.get(), itemsOf, p, 8);
    CHECK_EQ(n, (size_t)5);
    CHECK(p[4].kind == PlaceKind::Feed && p[4].feed == 2 && !p[4].inCategory);
}
