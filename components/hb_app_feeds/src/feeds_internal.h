// The Feeds store's insides, shared by feeds_store.cpp (files, the publisher
// fetches) and feeds_sync.cpp (FreshRSS, docs/apps/feeds.md §7a). Not a
// public header: other components use hb_feeds_store.h.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hb_feed.h"
#include "hb_feed_store.h"
#include "hb_feed_sync.h"
#include "hb_feeds_store.h"
#include "hb_fetch.h"
#include "hb_fetch_rules.h"
#include "hb_json.h"

namespace hb::feeds::detail {

namespace fs = hb::feed::store;
namespace fsync = hb::feed::sync;
using hb::json::Doc;

struct Entry {
    char id[fs::kIdLen + 1] = {};
    Doc items;
    bool dirty = false;
};

struct Removed {
    char id[fs::kIdLen + 1] = {};
};

extern SemaphoreHandle_t s_lock;
extern bool s_card;
extern bool s_readOnly;
extern Doc s_feeds;
extern hb::json::Vec<Entry> *s_entries;  // one per feed, by id
extern hb::json::Vec<Removed> *s_removed;
extern bool s_feedsDirty;
extern std::atomic<int> s_done, s_total;

struct Lock {
    Lock() { xSemaphoreTake(s_lock, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(s_lock); }
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;
};

// What the fetch worker is doing in a run. Without an account a run is
// Subscribe, or Feeds. With one, Ctrl+U is Login → Token → QuickAdd → Push →
// List → Feeds → Ids → Contents → Unread → Starred (feeds.md §7a).
enum class Phase : uint8_t {
    Subscribe,    // the publisher's feed, to subscribe
    Feeds,        // the publishers' feeds, one after another
    SignIn,       // the account dialog's test
    Login,
    Token,
    AddOne,       // subscribe with an account: quickadd, then Subscribe
    QuickAdd,     // feeds marked frAdd
    Push,         // queued read / starred
    List,
    Ids,
    Contents,
    Unread,
    Starred,
    Unsubscribe,  // with an account: subscription/edit, then local
    Fallback,     // after the publishers: FreshRSS's copy of what waits for a failed feed
};

constexpr size_t kMaxQueued = 1000;  // changes sent per run (the rest next time)
constexpr size_t kBatchIds = 100;    // ids per edit-tag
constexpr int kContentsBatch = 20;   // ids per items/contents
constexpr size_t kMaxIds = 50000;

// One run; PSRAM, owned by the fetch worker while it runs (its stack is
// small: nothing large lives on it).
struct Run {
    hb::net::FetchRequest req;
    Phase phase = Phase::Feeds;
    Phase afterLogin = Phase::Token;  // where a Login goes on to
    char ids[fs::kMaxFeeds][fs::kIdLen + 1];
    int total = 0;
    int cur = 0;
    char subUrl[hb::net::kMaxUrlLen + 1] = {};
    char title[hb::feed::kMaxTitle + 1] = {};
    hb::feed::Kind kind = hb::feed::Kind::Rss;
    int added = 0;
    int failed = 0;
    char firstError[64] = {};
    cJSON *fresh = nullptr;

    // FreshRSS (feeds_sync.cpp)
    bool sync = false;          // this Ctrl+U syncs
    bool feedsDone = false;
    bool fallbackDone = false;
    char *scratch = nullptr;  // PSRAM, Fallback: an article's text
    int fromFreshRSS = 0;
    char syncError[80] = {};    // the first FreshRSS failure ("" none)
    char form[8192] = {};       // a POST body; alive until done() has run
    char subStream[64] = {};    // AddOne's answer, given to the new feed
    char unsubId[fs::kIdLen + 1] = {};
    char addIds[fs::kMaxFeeds][fs::kIdLen + 1];
    int nAdd = 0, curAdd = 0, quickAdded = 0, quickFailed = 0;
    fsync::Queued q[kMaxQueued];
    size_t nQ = 0;
    int qGroup = 0;             // 0 a=read, 1 r=read, 2 a=starred, 3 r=starred
    size_t qPos = 0, qStart = 0;  // the call in flight sent q[qStart, qPos)
    int sent = 0;
    uint64_t *list = nullptr;   // the ids being paged in (Ids / Unread / Starred)
    size_t nList = 0, capList = 0;
    uint64_t *unread = nullptr;
    size_t nUnread = 0;
    uint64_t *starred = nullptr;
    size_t nStarred = 0;
    size_t pos = 0;             // Contents: next index into `list`
    int batch = kContentsBatch;
    size_t slowUntil = 0;       // after a too-large batch: one id at a time up to here
    uint64_t high = 0;          // ids examined up to here (feeds.json "frHigh")
    int matched = 0;
    int stateChanged = 0;
    int pruned = 0;
    fsync::ListResult listResult;
    fsync::Remote remote[kContentsBatch];
};
extern Run *s_run;

int64_t nowUtc();
void changed();
void setMessage(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
Entry *entry(const char *id);           // under the lock
void addEntry(const char *id);          // under the lock: an empty items document
void removeEntry(const char *id);       // under the lock: its items, and its file at the next flush
void onFetched(void *, const hb::net::FetchResult &res);  // every run's done()
bool startFeeds(Run &r);                // Feeds phase from the current list; false: no feed to fetch
Start begin(Phase phase);
Start launch();

// feeds_sync.cpp
void loadAccount();                     // at start(), from NVS
bool hasAccount();
// The first request of a Ctrl+U with an account (Login or Token or QuickAdd…).
void syncFirst(Run &r);
// A FreshRSS phase's answer: true when it chained the next request.
bool syncStep(Run &r, const hb::net::FetchResult &res);
// After the Feeds phase: true when it chained FreshRSS's state calls.
bool syncAfterFeeds(Run &r);
bool endFallback(Run &r);               // Fallback done: then the state
void syncFinish(Run &r, char *msg, size_t n);  // its part of the closing sentence; frees its buffers
void queueEdit(cJSON *item, bool read, bool star);  // under the lock, with an account
void beforeMerge(Entry &e, cJSON *fresh);  // under the lock: drops what FreshRSS has seen and the device need not keep
void afterMerge(Entry &e);              // under the lock: frWait matches
bool streamFor(const char *feedId, char *out, size_t n);  // under the lock
void subscribeFirst(Run &r);            // AddOne's request
void unsubscribeFirst(Run &r);          // Unsubscribe's request

}  // namespace hb::feeds::detail
