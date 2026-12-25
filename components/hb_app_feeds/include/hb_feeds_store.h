// The Feeds store, platform half (docs/apps/feeds.md §6): feeds.json and one
// items file per feed under /sd/5herbet/feeds, through hb_store. The rules
// are pure in hb_feed_store.h.
//
// Threads: fetches and their merge run on the fetch worker (hb_fetch.h); every
// file write runs in the hb_alerts flush hook. Views read under the store's
// lock (withData) and poll revision(); nothing here runs on the UI task but
// the short reads and the in-memory edits (read / starred).
#pragma once

#include <cstddef>
#include <cstdint>

#include "cJSON.h"
#include "esp_err.h"

namespace hb::feeds {

// At boot, after the card is mounted and before hb::alerts::start().
void start();
// False with no card ("Feeds need the card") or a feeds.json from newer firmware
// (shown, never written).
bool available();
bool readOnly();

// Bumped on every change: views compare and rebuild.
uint32_t revision();

// NoNetwork: nothing is fetched and nothing changes (principle 6: a normal
// state, not a failure of every feed).
enum class Start : uint8_t { Started, Busy, NoCard, NoNetwork, BadUrl, Already, Full, NoMemory, NoAccount };
const char *startText(Start s);

// Fetches the address on the worker; on a feed, adds it with its items.
// The outcome arrives as lastMessage() and a new revision().
Start subscribe(const char *url);
// Updates every feed, one after another on one worker (Ctrl+U, the only way
// feeds update).
Start updateAll();

// Imports an OPML subscription list (feeds.md R12; from Files' open-with):
// the flush reads `path`, then importStep() — on the UI task, which only
// parses — adds every new address. Nothing is fetched; Ctrl+U does that.
// Busy while an import is in flight.
Start importOpml(const char *path);
// Called from the Feeds screen's timer. True once, when an import has just
// finished (lastMessage() says how it went).
bool importStep();

// --- FreshRSS (docs/apps/feeds.md §7a) ----------------------------------------
// With an account, Ctrl+U (updateAll) syncs the list and read / starred state
// with FreshRSS around the publishers' updates; read and starred changes are
// queued until then.

// Tests the account on the worker; kept in NVS only when FreshRSS accepts it.
// `server` like "http://192.168.1.10:8089" (…/api/greader.php is added).
Start signIn(const char *server, const char *user, const char *apiPassword);
// Forgets the account; the list on the card stays as the device's own.
bool signOut();
// The account in use: false when none. `password` is never given out.
bool accountInfo(char *server, size_t serverLen, char *user, size_t userLen);
// The first sync found feeds FreshRSS lacks (feeds.md §7a): how many, and
// their titles one per line in `titles`. 0 = nothing to ask.
int firstSyncQuestion(char *titles, size_t n);
// Yes: they are added to FreshRSS (a Ctrl+U starts); No: they go from the device.
Start answerFirstSync(bool addThem);

struct Progress {
    bool running = false;
    int done = 0;
    int total = 0;
    bool syncing = false;  // talking to FreshRSS (no feed count yet)
};
Progress progress();
// The last subscribe / update's sentence for the status line ("" none yet).
void lastMessage(char *out, size_t n);

// Removes the feed and its items file. With a FreshRSS account and a feed
// FreshRSS has, the removal goes to FreshRSS first (a run: Started, and the
// outcome as lastMessage()); otherwise it is done at once.
Start unsubscribe(const char *feedId);
bool rename(const char *feedId, const char *title);  // "" goes back to the feed's own on the next update
bool setRead(const char *feedId, const char *itemId, bool read);
bool setStarred(const char *feedId, const char *itemId, bool starred);
size_t markAllRead(const char *feedId);  // nullptr: every feed
size_t markCategoryRead(const char *category);  // every feed in a FreshRSS category

// Calls fn with the store locked: `feeds` is feeds.json's document; items(i)
// is the items document of feed i (never null while available()). Keep it
// short: the fetch worker and the flush wait on it.
struct Data {
    const cJSON *feeds;
    const cJSON *(*items)(size_t feedIndex);
};
void withData(void (*fn)(const Data &d, void *ctx), void *ctx);

}  // namespace hb::feeds
