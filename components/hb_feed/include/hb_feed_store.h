// hb_feed_store — the rules of the Feeds store (docs/apps/feeds.md §6, R5–R8,
// R10): the subscription list (feeds.json) and one items file per feed.
//
// Pure: works on cJSON documents (hb_json), so a field this firmware does not
// know is kept as it is (PROJECT.md §7). No I/O; `now` is an argument. The
// platform half (files, the fetch worker) lives in hb_app_feeds.
#pragma once

#include <cstddef>
#include <cstdint>

#include "hb_feed.h"
#include "hb_json.h"

namespace hb::feed::store {

constexpr int kSchema = 1;
constexpr size_t kMaxFeeds = 250;  // DECISIONS "FreshRSS sync: first use" (was 100)
constexpr size_t kKeepItems = 200;                // per feed: the newest 200 …
constexpr int64_t kKeepSeconds = 60 * 86400;      // … or 60 days, whichever keeps more; starred always
constexpr size_t kIdLen = 9;                      // "f" + 8 hex digits

enum class Load : uint8_t { Ok, Malformed, NewerSchema };

// --- feeds.json: {schema:1, feeds:[{id, url, title, etag, lastModified,
//     updatedUtc, okUtc, error}]} ------------------------------------------

hb::json::Doc emptyFeeds();
// Null / empty text is an empty list (Ok). On Malformed / NewerSchema *out is
// left empty and must not be written back.
Load loadFeeds(const char *text, size_t len, hb::json::Doc *out);

enum class Add : uint8_t { Added, Already, Full, BadArgs };
// `url` normalised by the caller (hb::net::normalizeUrl). The id is a hash of
// the address, unique in the list, and never changes (a moved feed keeps it).
Add addFeed(cJSON *feeds, const char *url, const char *title, char idOut[kIdLen + 1]);
size_t feedCount(const cJSON *feeds);
cJSON *feedAt(cJSON *feeds, size_t i);
cJSON *findFeed(cJSON *feeds, const char *id);
cJSON *findFeedByUrl(cJSON *feeds, const char *url);
bool removeFeed(cJSON *feeds, const char *id);

// OPML import (feeds.md R12): every outline with an xmlUrl not already in the
// list is added, titled by the outline. Nothing is fetched (Ctrl+U does). All
// or nothing on a document that does not parse; addresses that cannot be
// fetched are counted, not added. `normalize` is hb::net::normalizeUrl (the
// store's caller passes it: pure libraries do not reach hb_net).
struct Imported {
    Result parse = Result::Ok;  // the parser's verdict
    bool notOpml = false;       // it parsed, but as a feed, not a subscription list
    int found = 0;              // outlines with an xmlUrl
    int added = 0;
    int already = 0;            // in the list before, or earlier in this file
    int bad = 0;                // not an address we can fetch
    int full = 0;               // left out: kMaxFeeds reached
};
using Normalize = bool (*)(const char *typed, char *out, size_t outLen);
// `onAdded(ctx, id)` for each feed added (the caller makes its items entry).
// scratch: hb::feed::kScratchBytes.
Imported importOpml(cJSON *feeds, const char *doc, size_t len, char *scratch, size_t scratchLen, Normalize normalize,
                    void (*onAdded)(void *ctx, const char *id), void *ctx);

// What one update of a feed brought (from hb::net::FetchResult and the parse).
struct Note {
    bool ok = false;            // fetched and parsed, or not modified
    bool notModified = false;   // R7: only updatedUtc changes (and the error clears)
    const char *error = "";     // the sentence shown when !ok
    const char *etag = "";
    const char *lastModified = "";
    const char *movedTo = "";   // R8: every hop permanent → the new address; "" otherwise
    const char *title = "";     // the channel's title; used only while the feed has none
    int64_t now = 0;
};
void noteUpdate(cJSON *feed, const Note &n);

// --- items/<id>.json: {schema:1, items:[{id, title, link, author, dateUtc,
//     text, read, starred}]} --------------------------------------------------

hb::json::Doc emptyItems();
Load loadItems(const char *text, size_t len, hb::json::Doc *out);

// One fetch's items, copied out of the parser's callback (its strings live
// only during the call). An id seen twice in one fetch: the first wins.
hb::json::Doc emptyFresh();
void addFresh(cJSON *fresh, const Item &it);
size_t freshCount(const cJSON *fresh);

struct Merged {
    int added = 0;
    int changed = 0;  // title, link, author, text or date updated in place (R5)
    int dropped = 0;  // past the keep rule (R6)
};
// R5: a known item keeps read / starred; its fields are updated in place.
// R10: an item without a date takes `now` once and keeps it.
// R6: items past the keep rule are dropped — never a starred one, never one
// the feed still lists. Items end newest first.
Merged merge(cJSON *items, const cJSON *fresh, int64_t now);

size_t itemCount(const cJSON *items);
cJSON *itemAt(cJSON *items, size_t i);
cJSON *findItem(cJSON *items, const char *id);
size_t unreadCount(const cJSON *items);
bool setRead(cJSON *items, const char *id, bool read);
bool setStarred(cJSON *items, const char *id, bool starred);
size_t markAllRead(cJSON *items);  // returns how many changed

}  // namespace hb::feed::store
