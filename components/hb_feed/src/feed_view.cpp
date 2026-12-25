// hb_feed_view — see the header. Pure.

#include "hb_feed_view.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "hb_feed_store.h"
#include "hb_json.h"

namespace hb::feed::view {

namespace fs = hb::feed::store;

namespace {

bool flag(const cJSON *o, const char *key) { return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, key)); }

const cJSON *feedAt(const cJSON *feeds, size_t i) { return fs::feedAt(const_cast<cJSON *>(feeds), i); }

bool wanted(const Place &p, size_t feed, const cJSON *item)
{
    switch (p.kind) {
    case PlaceKind::Unread: return !flag(item, "read");
    case PlaceKind::Starred: return flag(item, "starred");
    case PlaceKind::Feed: return (int)feed == p.feed;
    case PlaceKind::Category: return false;  // decided per feed in rows()
    }
    return false;
}

// Newer first; a tie keeps feed order, then the item's place in its file.
bool before(const Row &a, const Row &b)
{
    if (a.dateUtc != b.dateUtc) return a.dateUtc > b.dateUtc;
    if (a.feed != b.feed) return a.feed < b.feed;
    return a.item < b.item;
}

}  // namespace

const char *categoryOf(const cJSON *feed) { return hb::json::str(feed, "cat", ""); }

size_t places(const cJSON *feeds, ItemsOf items, Place *out, size_t max, const char *openCategory)
{
    if (!out || max == 0) return 0;
    const size_t n = fs::feedCount(feeds);
    Place all, starred;
    all.kind = PlaceKind::Unread;
    starred.kind = PlaceKind::Starred;
    // Each feed's counts first, in feeds.json's order (PSRAM on the device:
    // the caller's out array is large; this is the feeds' own count).
    Place *f = (Place *)calloc(n ? n : 1, sizeof(Place));
    if (!f) return 0;
    for (size_t i = 0; i < n; ++i) {
        const cJSON *feed = feedAt(feeds, i);
        const cJSON *its = items ? items(i) : nullptr;
        f[i] = Place{};
        f[i].kind = PlaceKind::Feed;
        f[i].feed = (int)i;
        f[i].category = categoryOf(feed);
        f[i].failed = hb::json::str(feed, "error", "")[0] != 0;
        const cJSON *arr = its ? cJSON_GetObjectItemCaseSensitive(its, "items") : nullptr;
        const cJSON *e;
        if (cJSON_IsArray(arr))
            cJSON_ArrayForEach(e, arr)
            {
                ++f[i].total;
                ++all.total;
                if (!flag(e, "read")) {
                    ++f[i].unread;
                    ++all.unread;
                }
                if (flag(e, "starred")) {
                    ++starred.total;
                    ++starred.unread;
                }
            }
    }
    size_t w = 0;
    auto put = [&](const Place &p) {
        if (w < max) out[w] = p;
        ++w;
    };
    put(all);
    put(starred);
    // Categories in first-seen order, each with its totals; the open one's feeds after it.
    for (size_t i = 0; i < n; ++i) {
        const char *c = f[i].category;
        if (!c[0]) continue;
        bool seenBefore = false;
        for (size_t k = 0; k < i && !seenBefore; ++k) seenBefore = strcmp(f[k].category, c) == 0;
        if (seenBefore) continue;
        Place cat;
        cat.kind = PlaceKind::Category;
        cat.category = c;
        cat.open = openCategory && strcmp(openCategory, c) == 0;
        for (size_t k = i; k < n; ++k)
            if (strcmp(f[k].category, c) == 0) {
                cat.unread += f[k].unread;
                cat.total += f[k].total;
                cat.failed = cat.failed || f[k].failed;
            }
        put(cat);
        if (!cat.open) continue;
        for (size_t k = i; k < n; ++k)
            if (strcmp(f[k].category, c) == 0) {
                Place p = f[k];
                p.inCategory = true;
                put(p);
            }
    }
    for (size_t i = 0; i < n; ++i)
        if (!f[i].category[0]) put(f[i]);
    free(f);
    return std::min(w, max);
}

size_t rows(const cJSON *feeds, ItemsOf items, const Place &p, Row *out, size_t max, size_t *total)
{
    size_t all = 0, w = 0;
    const size_t n = fs::feedCount(feeds);
    for (size_t i = 0; i < n; ++i) {
        if (p.kind == PlaceKind::Feed && (int)i != p.feed) continue;
        const bool wholeFeed = p.kind == PlaceKind::Category;
        if (wholeFeed && strcmp(categoryOf(feedAt(feeds, i)), p.category) != 0) continue;
        const cJSON *its = items ? items(i) : nullptr;
        const cJSON *arr = its ? cJSON_GetObjectItemCaseSensitive(its, "items") : nullptr;
        if (!cJSON_IsArray(arr)) continue;
        int k = 0;
        const cJSON *e;
        cJSON_ArrayForEach(e, arr)
        {
            const int idx = k++;
            if (!wholeFeed && !wanted(p, i, e)) continue;
            ++all;
            Row r;
            r.feed = (int)i;
            r.item = idx;
            r.dateUtc = hb::json::num(e, "dateUtc", 0);
            r.read = flag(e, "read");
            r.starred = flag(e, "starred");
            if (max == 0 || !out) continue;
            // Keep the newest `max`: insert in order, drop the oldest when full.
            if (w == max && !before(r, out[w - 1])) continue;
            size_t at = w < max ? w++ : max - 1;
            while (at > 0 && before(r, out[at - 1])) {
                out[at] = out[at - 1];
                --at;
            }
            out[at] = r;
        }
    }
    if (total) *total = all;
    return w;
}

int nextUnread(const Row *rows, size_t n, int from)
{
    for (size_t i = (size_t)(from + 1); rows && i < n; ++i)
        if (!rows[i].read) return (int)i;
    return -1;
}

}  // namespace hb::feed::view
