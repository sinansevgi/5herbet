// hb_feed_view — what the Feeds list shows (docs/apps/feeds.md §3): the places
// on the left (All unread, Starred, each category with the open one's feeds,
// then feeds without a category) with their counts, and the
// items of one place, newest first. Pure, on the store's cJSON documents.
//
// Indexes are valid only for the documents they were computed from (one
// hb::feeds::withData call); the app copies what it draws.
#pragma once

#include <cstddef>
#include <cstdint>

#include "cJSON.h"

namespace hb::feed::view {

// The items document of feed i (hb::feeds::Data::items); null is "no items".
using ItemsOf = const cJSON *(*)(size_t feedIndex);

enum class PlaceKind : uint8_t { Unread, Starred, Feed, Category };

struct Place {
    PlaceKind kind = PlaceKind::Unread;
    int feed = -1;        // PlaceKind::Feed: its index in feeds.json
    const char *category = "";  // Category: its name; Feed: its category ("" none). Points into feeds.
    bool inCategory = false;    // a feed shown under its open category (indented)
    bool open = false;          // Category: its feeds follow
    size_t unread = 0;    // Starred: the starred count
    size_t total = 0;
    bool failed = false;  // the feed's last update failed (it has an "error")
};

// All unread, Starred, then the categories (a feed's "cat", FreshRSS's; in
// the order they first appear) — the one named `openCategory` followed by its
// feeds — then the feeds with no category, in feeds.json's order. Returns how
// many were written (at most max; 2 + categories + feeds shows them all).
size_t places(const cJSON *feeds, ItemsOf items, Place *out, size_t max, const char *openCategory = nullptr);
// A feed's category ("" none).
const char *categoryOf(const cJSON *feed);

struct Row {
    int feed = -1;
    int item = -1;  // index in that feed's items
    int64_t dateUtc = 0;
    bool read = false;
    bool starred = false;
};

// The rows of a place, newest first (equal dates: feed order, then item
// order). At most max are written; *total (may be null) gets how many there
// are in all, so the view can say "and 340 older".
size_t rows(const cJSON *feeds, ItemsOf items, const Place &p, Row *out, size_t max, size_t *total);

// The first unread row after `from` (from = -1 starts at the top); -1 when
// none follows.
int nextUnread(const Row *rows, size_t n, int from);

}  // namespace hb::feed::view
