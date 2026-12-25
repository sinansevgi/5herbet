#pragma once

// hb_app_feeds — Feeds (docs/apps/feeds.md; M10): the places and their items,
// an item's text, subscribe, update (Ctrl+U only), read and starred. The data
// is hb::feeds (hb_feeds_store.h); what the list shows is hb_feed_view.h.

#include <cstddef>
#include <cstdint>

#include "hb_shell.h"

namespace hb::app::feeds {

const hb::shell::App *app();
// Files' open-with for .opml / .xml (hb_open.h): switches to Feeds and
// imports the subscription list (feeds.md R12).
void importPath(const char *path, bool readOnly);

// The dashboard's Headlines widget (wired in main): the newest unread items,
// All unread's first rows. UI task; a short read under the store's lock.
struct Headline {
    char title[96];
    char feed[48];
    int64_t dateUtc;
};
constexpr int kMaxHeadlines = 4;
// Returns how many were written (0: no card, nothing unread); *unread (may
// be null) gets the unread count in all.
int headlines(Headline *out, int max, size_t *unread);
// Opens headline `index` of the last headlines() call as Feeds' article.
void openHeadline(int index);
// Bumped on every change to the feeds (the widget compares and redraws).
uint32_t revision();

}  // namespace hb::app::feeds
