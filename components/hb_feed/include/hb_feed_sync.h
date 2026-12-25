// hb_feed_sync — the rules of the FreshRSS sync (docs/apps/feeds.md §7a,
// R13): reading the Google Reader API's answers, making the device's list
// match FreshRSS's, matching FreshRSS items to the device's, and applying
// read / starred state.
//
// Pure: cJSON documents (hb_json), no I/O, `now` an argument. The run (calls,
// order, retries) lives in hb_app_feeds.
#pragma once

#include <cstddef>
#include <cstdint>

#include "hb_json.h"

namespace hb::feed::sync {

constexpr const char *kRead = "user/-/state/com.google/read";
constexpr const char *kStarred = "user/-/state/com.google/starred";
constexpr const char *kReadingList = "user/-/state/com.google/reading-list";
constexpr int64_t kWindowSeconds = 60 * 86400;  // the keep rule's 60 days
constexpr size_t kMaxWait = 200;                // frWait entries per feed
constexpr int64_t kSameTime = 86400;            // title match: published within a day

// --- the API's answers ----------------------------------------------------

// ClientLogin's text body → the token after "Auth=" (without the prefix).
bool parseLogin(const char *body, char *auth, size_t authLen);

// FreshRSS ids: decimal ("1765123456789012") or the tag form
// ("tag:google.com,2005:reader/item/000645b2a1c3f004", 16 hex). 0 = not an id.
uint64_t parseItemId(const char *s);

// items/ids → the ids, sorted ascending (for contains()). Returns the count
// (at most max); *total gets how many the answer had.
size_t parseItemIds(const cJSON *root, uint64_t *out, size_t max, size_t *total = nullptr);
bool contains(const uint64_t *sorted, size_t n, uint64_t id);

// One item of stream/items/contents. Strings point into the cJSON document.
struct Remote {
    uint64_t id = 0;
    const char *feed = "";   // origin.streamId, "feed/52"
    const char *link = "";   // canonical[0].href, else alternate[0].href
    const char *title = "";
    int64_t published = 0;
};
size_t parseContents(const cJSON *root, Remote *out, size_t max);

// --- requests -------------------------------------------------------------

// Appends "&key=value" (no "&" when len is 0), value percent-encoded. Returns
// the new length, or 0 when it does not fit (buf is then unchanged up to len).
size_t formAdd(char *buf, size_t cap, size_t len, const char *key, const char *value);

// --- the list (feeds.json; each feed gains "fr": "feed/52") ---------------

struct ListResult {
    int added = 0;      // FreshRSS feeds the device lacked
    int removed = 0;    // device feeds FreshRSS no longer has
    int moved = 0;      // a FreshRSS address change taken
    int renamed = 0;
    int localOnly = 0;  // first sync: device feeds FreshRSS lacks (not removed)
    int pendingAdd = 0; // device feeds marked "frAdd" (to quickadd): never removed
    int full = 0;       // FreshRSS feeds left out: kMaxFeeds reached
};
using Normalize = bool (*)(const char *typed, char *out, size_t outLen);
struct ListHooks {
    void *ctx = nullptr;
    void (*added)(void *ctx, const char *id) = nullptr;    // make its items entry
    void (*removed)(void *ctx, const char *id) = nullptr;  // drop its items (file)
    void (*localOnly)(void *ctx, const char *id) = nullptr;
};
// `subs` is subscription/list's root ({"subscriptions":[…]}). Feeds pair by
// "fr", else by address. On the first sync a device feed FreshRSS lacks is
// reported, not removed; afterwards it is removed. A feed's FreshRSS
// category (categories[0].label) is kept as its "cat". False: `subs` is not a
// subscription list (nothing changed).
bool syncList(cJSON *feeds, const cJSON *subs, bool first, Normalize normalize, const ListHooks &hooks,
              ListResult *out);
// A feed added on the device while an account is set up (OPML import, the
// first sync's "add them"): "frAdd": true until a quickadd gives it a stream.
void markToAdd(cJSON *feed);
bool toAdd(const cJSON *feed);
// The feed's FreshRSS stream id ("feed/52"), or "".
const char *streamOf(const cJSON *feed);
void setStream(cJSON *feed, const char *streamId);
cJSON *findFeedByStream(cJSON *feeds, const char *streamId);

// --- items (each item may gain "fr" (decimal), "syncRead", "syncStar"; the
//     items document gains "frWait": [{fr, link, title, published}]) --------

// A queued change, to send: read / starred are the item's current values.
struct Queued {
    uint64_t fr;
    bool read, starred;
    bool sendRead, sendStar;
};
// The items with a queued change and a FreshRSS id (others wait for a match).
size_t queued(const cJSON *items, Queued *out, size_t max);
// After FreshRSS answered OK: clears the flags that were sent, unless the
// item changed again since (its value differs from what was sent).
void clearQueued(cJSON *items, const Queued *sent, size_t n);
// Marks a local change for the next sync (the store calls it with setRead /
// setStarred while an account is set up).
void queueRead(cJSON *item);
void queueStar(cJSON *item);

// Matches FreshRSS items of this feed to the device's items without an "fr":
// same link, else same title and published within kSameTime. Unmatched ones
// wait in frWait (deduplicated, newest kMaxWait, pruned to the window).
// Returns how many matched.
int match(cJSON *items, const Remote *remote, size_t n, int64_t now);
// Tries frWait again (after the publisher's update brought new items).
int matchWaiting(cJSON *items, int64_t now);

// FreshRSS's state onto matched items without a queued change: starred = in
// `starred`; read = not in `unread`, for ids at or after `windowStartId`
// (older ones are outside what the unread list covered). Returns how many
// items changed.
int applyState(cJSON *items, const uint64_t *unread, size_t nUnread, const uint64_t *starred, size_t nStarred,
               uint64_t windowStartId);

// --- what the device keeps with an account (DECISIONS "FreshRSS sync: first
//     use": unread and starred only) ------------------------------------------

// The publisher's items FreshRSS has already seen are those published before
// FreshRSS's newest examined crawl (`high`, an id) less kSameTime. 0: none.
int64_t seenUntil(uint64_t high);
// Drops, before a merge, the publisher's items the device does not have that
// FreshRSS has already seen (older than `cutoff`), unless one is waiting in
// frWait (FreshRSS has it; the merge brings it and it matches). Returns how
// many were dropped.
size_t dropSeen(cJSON *fresh, const cJSON *items, int64_t cutoff);
// After the state is applied: removes items that are neither unread nor
// starred on FreshRSS and have no queued change — matched ones FreshRSS has
// read, and unmatched ones older than `cutoff` (FreshRSS saw them and has
// them neither unread nor starred). Returns how many went.
size_t prune(cJSON *items, int64_t cutoff);

// True when the device has FreshRSS item `id` in this feed: matched, or
// waiting in frWait for the publisher to list it.
bool knows(const cJSON *items, uint64_t id);
// The FreshRSS items to look up: unread ∪ starred (both sorted), at or above
// `floor` (the window), for which `known` is false. Written sorted, without
// duplicates; returns how many (at most max).
size_t toLookUp(const uint64_t *unread, size_t nUnread, const uint64_t *starred, size_t nStarred, uint64_t floor,
                bool (*known)(void *ctx, uint64_t id), void *ctx, uint64_t *out, size_t max);

// Drops from frWait what FreshRSS no longer has unread or starred (both
// sorted): only those are worth waiting for. Returns how many went.
size_t keepWaitingFor(cJSON *items, const uint64_t *unread, size_t nUnread, const uint64_t *starred, size_t nStarred);
// The frWait ids of a feed (at most max): what FreshRSS has unread or
// starred that the device has not got.
size_t waitingIds(const cJSON *items, uint64_t *out, size_t max);
// After the publishers, for what they did not bring — the feed failed, or no
// longer lists the article (DECISIONS "FreshRSS sync: articles from
// FreshRSS"): the items of `contents` (an items/contents answer) from
// `stream` that wait in frWait become articles from FreshRSS's copy — title,
// link, author, summary as text, published — matched to their FreshRSS id
// and taken off the wait. The article's id is its link (a publisher's guid
// is often the link), else "fr:" and the FreshRSS id. `scratch` holds the
// text while it is reduced. Returns how many were added.
size_t takeFromFreshRSS(cJSON *items, const cJSON *contents, const char *stream, char *scratch, size_t scratchLen,
                        int64_t now);

// FreshRSS ids are the crawl time in microseconds: the id at `utc`.
inline uint64_t idAt(int64_t utc) { return utc <= 0 ? 0 : (uint64_t)utc * 1000000ull; }

}  // namespace hb::feed::sync
