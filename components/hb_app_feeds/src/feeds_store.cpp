// The Feeds store, platform half — see hb_feeds_store.h. No logic here beyond
// moving data between the fetcher, the pure rules (hb_feed_store.h) and files.

#include "hb_feeds_store.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "feeds_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hb_alerts.h"
#include "hb_feed.h"
#include "hb_feed_store.h"
#include "hb_feed_view.h"
#include "hb_fetch.h"
#include "hb_fetch_rules.h"
#include "hb_json.h"
#include "hb_net.h"
#include "hb_store.h"

namespace hb::feeds {

namespace fs = hb::feed::store;
namespace fsync = hb::feed::sync;
using hb::json::Doc;

static const char *TAG = "feeds";

namespace detail {

constexpr const char *kDir = "feeds";
constexpr const char *kItemsDir = "feeds/items";
constexpr const char *kFeedsPath = "/sd/5herbet/feeds/feeds.json";
constexpr size_t kFeedsMax = 256 * 1024;
constexpr size_t kItemsMax = 8 * 1024 * 1024;  // 200 items of long text; PSRAM

SemaphoreHandle_t s_lock = nullptr;
bool s_card = false;
bool s_readOnly = false;
Doc s_feeds;
hb::json::Vec<Entry> *s_entries = nullptr;
hb::json::Vec<Removed> *s_removed = nullptr;
bool s_feedsDirty = false;
char s_msg[160] = {};
std::atomic<uint32_t> s_rev{1};
std::atomic<bool> s_running{false};
std::atomic<int> s_done{0}, s_total{0};
Run *s_run = nullptr;

// An OPML import: Requested (the flush reads the file) → Ready (the UI's
// importStep parses it: CPU only, ~1 KB of stack for the parser, which the
// 4 KB alerts task cannot spare) → Idle.
enum Import : int { kImportIdle, kImportRequested, kImportReady };
constexpr size_t kOpmlMax = 1024 * 1024;
std::atomic<int> s_import{kImportIdle};
char s_importPath[256] = {};
hb::store::Buffer s_importBuf;
size_t s_importLen = 0;

void itemsPath(const char *id, char *out, size_t n) { snprintf(out, n, "/sd/5herbet/feeds/items/%s.json", id); }

int64_t nowUtc() { return (int64_t)time(nullptr); }

Entry *entry(const char *id)
{
    for (Entry &e : *s_entries)
        if (strcmp(e.id, id) == 0) return &e;
    return nullptr;
}

void changed() { s_rev.fetch_add(1); }

void addEntry(const char *id)
{
    Entry e;
    snprintf(e.id, sizeof e.id, "%s", id);
    e.items = fs::emptyItems();  // no file until the first update writes one
    s_entries->push_back(std::move(e));
}

void removeEntry(const char *id)
{
    for (size_t i = 0; i < s_entries->size(); ++i)
        if (strcmp((*s_entries)[i].id, id) == 0) {
            s_entries->erase(s_entries->begin() + (ptrdiff_t)i);
            break;
        }
    Removed r;
    snprintf(r.id, sizeof r.id, "%s", id);
    s_removed->push_back(r);
    s_feedsDirty = true;
}

void setMessage(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    {
        Lock l;
        vsnprintf(s_msg, sizeof s_msg, fmt, ap);
    }
    va_end(ap);
    changed();
}

Doc loadItemsFile(const char *id)
{
    char path[64];
    itemsPath(id, path, sizeof path);
    hb::store::Buffer buf;
    size_t len = 0;
    const esp_err_t err = hb::store::readAll(path, &buf, &len, kItemsMax);
    Doc d;
    if (err == ESP_ERR_NOT_FOUND) return fs::emptyItems();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "%s: unreadable (%s) - shown empty", path, esp_err_to_name(err));
        return fs::emptyItems();
    }
    switch (fs::loadItems(buf.get(), len, &d)) {
    case fs::Load::Ok:
        return d;
    case fs::Load::Malformed:
        ESP_LOGE(TAG, "%s: malformed - kept aside, starting empty", path);
        hb::store::quarantine(path, nowUtc());
        return fs::emptyItems();
    case fs::Load::NewerSchema:
        ESP_LOGW(TAG, "%s: written by newer firmware - not shown", path);
        s_readOnly = true;
        return fs::emptyItems();
    }
    return fs::emptyItems();
}

// --- the flush (hb_alerts daemon): every write happens here -----------------

// `id`: the feed whose items these are; nullptr for feeds.json. On failure
// the dirty mark goes back (found again by id: the list may have changed).
void writeDoc(const char *path, hb::json::Text &text, const char *id)
{
    const esp_err_t err = hb::store::writeAtomic(path, text.get(), strlen(text.get()));
    if (err == ESP_OK) return;
    ESP_LOGE(TAG, "%s: not written (%s) - retried at the next flush", path, esp_err_to_name(err));
    Lock l;
    if (id == nullptr) {
        s_feedsDirty = true;
    } else if (Entry *e = entry(id)) {
        e->dirty = true;
    }
}

void readImport()
{
    if (s_import.load() != kImportRequested) return;
    const esp_err_t err = hb::store::readAll(s_importPath, &s_importBuf, &s_importLen, kOpmlMax);
    if (err != ESP_OK) {
        s_importBuf.reset();
        ESP_LOGW(TAG, "import %s: not read (%s)", s_importPath, esp_err_to_name(err));
        setMessage("Could not read the file%s", err == ESP_ERR_INVALID_SIZE ? ": larger than 1 MB" : "");
    }
    s_import.store(kImportReady);  // the UI says what happened either way
}

void flush()
{
    if (!s_card || s_readOnly || s_lock == nullptr) return;
    readImport();
    for (;;) {  // files of removed feeds
        Removed r;
        {
            Lock l;
            if (s_removed->empty()) break;
            r = s_removed->back();
            s_removed->pop_back();
        }
        char path[64];
        itemsPath(r.id, path, sizeof path);
        const esp_err_t err = hb::store::removeFile(path);
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) ESP_LOGE(TAG, "%s: not removed (%s)", path, esp_err_to_name(err));
    }
    for (size_t i = 0;; ++i) {
        hb::json::Text text;
        char id[fs::kIdLen + 1];
        {
            Lock l;
            if (i >= s_entries->size()) break;
            Entry &e = (*s_entries)[i];
            if (!e.dirty) continue;
            e.dirty = false;  // cleared at the snapshot (LESSONS C18)
            text = hb::json::print(e.items.get());
            if (!text) {
                e.dirty = true;
                ESP_LOGE(TAG, "out of memory printing %s", e.id);
                continue;
            }
            memcpy(id, e.id, sizeof id);
        }
        char path[64];
        itemsPath(id, path, sizeof path);
        bool still;  // unsubscribed meanwhile: its file is being removed, not written
        {
            Lock l;
            still = entry(id) != nullptr;
        }
        if (still) writeDoc(path, text, id);
    }
    hb::json::Text text;
    {
        Lock l;
        if (!s_feedsDirty) return;
        s_feedsDirty = false;
        text = hb::json::print(s_feeds.get());
        if (!text) {
            s_feedsDirty = true;
            return;
        }
    }
    writeDoc(kFeedsPath, text, nullptr);
}

// --- the fetch worker ---------------------------------------------------------

void onChannel(void *ctx, const hb::feed::Channel &c)
{
    Run &r = *(Run *)ctx;
    r.kind = c.kind;
    snprintf(r.title, sizeof r.title, "%s", c.title);
}

void onItem(void *ctx, const hb::feed::Item &it)
{
    Run &r = *(Run *)ctx;
    fs::addFresh(r.fresh, it);
}

// Parses the body into r.fresh; "" when it is a feed, else the reason.
const char *parse(Run &r, const hb::net::FetchResult &res)
{
    char *scratch = (char *)heap_caps_malloc(hb::feed::kScratchBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!scratch) return "Out of memory";
    Doc fresh = fs::emptyFresh();
    r.fresh = fresh.get();
    r.title[0] = 0;
    r.kind = hb::feed::Kind::Rss;
    hb::feed::Sink s;
    s.ctx = &r;
    s.channel = onChannel;
    s.item = onItem;
    const hb::feed::Result pr = hb::feed::parse(res.body, res.len, scratch, hb::feed::kScratchBytes, s);
    heap_caps_free(scratch);
    if (pr != hb::feed::Result::Ok) {
        r.fresh = nullptr;
        return hb::feed::resultText(pr);
    }
    if (r.kind == hb::feed::Kind::Opml) {
        r.fresh = nullptr;
        return "This is a subscription list (OPML), not a feed";
    }
    r.fresh = fresh.release();
    return "";
}

void fillRequest(Run &r, const cJSON *feed)
{
    r.req = hb::net::FetchRequest{};
    snprintf(r.req.url, sizeof r.req.url, "%s", hb::json::str(feed, "url", ""));
    snprintf(r.req.etag, sizeof r.req.etag, "%s", hb::json::str(feed, "etag", ""));
    snprintf(r.req.lastModified, sizeof r.req.lastModified, "%s", hb::json::str(feed, "lastModified", ""));
}

void finishRun()
{
    Run *r = s_run;
    char sync[112] = {};
    syncFinish(*r, sync, sizeof sync);
    if (r->phase != Phase::Feeds && !r->feedsDone) {
        // subscribe, sign-in, unsubscribe: the message was set as it went
        if (sync[0]) setMessage("%s", sync);
    } else if (r->failed > 0) {
        setMessage("Updated %d of %d feeds, %d new - %.60s%s", r->total - r->failed, r->total, r->added,
                   r->firstError, sync);
    } else {
        setMessage("Updated %d feed%s, %d new%s", r->total, r->total == 1 ? "" : "s", r->added, sync);
    }
    s_run = nullptr;
    heap_caps_free(r);
    s_running.store(false);
    changed();
    hb::alerts::wake();  // the flush writes what changed
}

void onFetched(void *, const hb::net::FetchResult &res);

void onSubscribed(Run &r, const hb::net::FetchResult &res)
{
    const bool fetched = res.outcome == hb::net::FetchOutcome::Ok;
    const char *why = fetched ? parse(r, res) : hb::net::fetchOutcomeText(res.outcome);
    if (why[0]) {
        setMessage("%s", why);
        ESP_LOGI(TAG, "subscribe %s: %s", r.subUrl, why);
        return;
    }
    Doc fresh(r.fresh);
    r.fresh = nullptr;
    const char *url = res.movedPermanently ? res.finalUrl : r.subUrl;  // R8
    char id[fs::kIdLen + 1];
    fs::Merged m;
    {
        Lock l;
        const fs::Add a = fs::addFeed(s_feeds.get(), url, r.title, id);
        if (a == fs::Add::Already && r.subStream[0]) {  // there, waiting to be added: now it is
            cJSON *f = fs::findFeedByUrl(s_feeds.get(), url);
            if (f) fsync::setStream(f, r.subStream);
            s_feedsDirty = true;
        }
        if (a != fs::Add::Added) {
            snprintf(s_msg, sizeof s_msg, "%s", a == fs::Add::Already ? "Already subscribed" : "Too many feeds");
            changed();
            return;
        }
        if (r.subStream[0]) fsync::setStream(fs::findFeed(s_feeds.get(), id), r.subStream);
        addEntry(id);
        Entry &e = s_entries->back();
        m = fs::merge(e.items.get(), fresh.get(), nowUtc());
        e.dirty = true;
        fs::Note n;
        n.ok = true;
        n.etag = res.etag;
        n.lastModified = res.lastModified;
        n.title = r.title;
        n.now = nowUtc();
        fs::noteUpdate(fs::findFeed(s_feeds.get(), id), n);
        s_feedsDirty = true;
    }
    setMessage("Subscribed to %.100s, %d items", r.title[0] ? r.title : url, m.added);
    ESP_LOGI(TAG, "subscribed %s as %s: \"%s\", %d items", url, id, r.title, m.added);
}

void onUpdated(Run &r, const hb::net::FetchResult &res)
{
    const char *id = r.ids[r.cur];
    const bool notModified = res.outcome == hb::net::FetchOutcome::NotModified;
    const char *why = res.outcome == hb::net::FetchOutcome::Ok ? parse(r, res)
                      : notModified                           ? ""
                                                              : hb::net::fetchOutcomeText(res.outcome);
    Doc fresh(r.fresh);
    r.fresh = nullptr;
    fs::Merged m;
    {
        Lock l;
        cJSON *feed = fs::findFeed(s_feeds.get(), id);
        Entry *e = entry(id);
        if (feed == nullptr || e == nullptr) return;  // unsubscribed meanwhile
        fs::Note n;
        n.ok = why[0] == 0;
        n.notModified = notModified;
        n.error = why;
        n.etag = res.etag;
        n.lastModified = res.lastModified;
        n.movedTo = res.movedPermanently ? res.finalUrl : "";
        n.title = r.title;
        n.now = nowUtc();
        if (fresh) {
            beforeMerge(*e, fresh.get());
            m = fs::merge(e->items.get(), fresh.get(), n.now);
            e->dirty = true;
            afterMerge(*e);
        }
        fs::noteUpdate(feed, n);
        s_feedsDirty = true;
    }
    if (why[0]) {
        if (r.failed++ == 0) snprintf(r.firstError, sizeof r.firstError, "%s", why);
    }
    r.added += m.added;
    ESP_LOGI(TAG, "update %s: %s, +%d new, %d changed, %d dropped (%u ms)", id,
             why[0] ? why : notModified ? "not changed" : "ok", m.added, m.changed, m.dropped, (unsigned)res.ms);
}

// The next feed of the Feeds phase; false when there is none left.
bool nextFeed(Run &r)
{
    while (r.cur < r.total) {
        {
            Lock l;
            const cJSON *feed = fs::findFeed(s_feeds.get(), r.ids[r.cur]);
            if (feed) fillRequest(r, feed);
            else r.req.url[0] = 0;
        }
        if (r.req.url[0] && hb::net::fetchChain(r.req, onFetched, nullptr) == ESP_OK) return true;
        s_done.store(++r.cur);  // gone meanwhile, or no memory: skipped
    }
    return false;
}

// Fills the Feeds phase from the list as it is now (a sync may have changed it).
void fillFeeds(Run &r)
{
    Lock l;
    r.phase = Phase::Feeds;
    r.cur = 0;
    r.total = (int)fs::feedCount(s_feeds.get());
    for (int i = 0; i < r.total; ++i)
        snprintf(r.ids[i], sizeof r.ids[i], "%s", hb::json::str(fs::feedAt(s_feeds.get(), (size_t)i), "id", ""));
    if (r.total > 0) fillRequest(r, fs::feedAt(s_feeds.get(), 0));
    s_done.store(0);
    s_total.store(r.total);
}

bool startFeeds(Run &r)
{
    fillFeeds(r);
    changed();
    if (r.total == 0) {
        r.feedsDone = true;
        return syncAfterFeeds(r);
    }
    if (hb::net::fetchChain(r.req, onFetched, nullptr) == ESP_OK) return true;
    r.feedsDone = true;
    return syncAfterFeeds(r);
}

void onFetched(void *, const hb::net::FetchResult &res)
{
    Run &r = *s_run;
    if (r.phase == Phase::Subscribe) {
        onSubscribed(r, res);
        s_done.store(1);
        finishRun();
        return;
    }
    if (r.phase != Phase::Feeds) {
        if (!syncStep(r, res)) finishRun();
        return;
    }
    onUpdated(r, res);
    s_done.store(++r.cur);
    changed();
    hb::alerts::wake();  // written as it goes
    if (nextFeed(r)) return;
    r.feedsDone = true;
    if (syncAfterFeeds(r)) return;
    finishRun();
}

Start begin(Phase phase)
{
    if (!s_card || s_readOnly) return Start::NoCard;
    if (hb::net::status().state != hb::net::State::Connected) return Start::NoNetwork;
    bool expected = false;
    if (!s_running.compare_exchange_strong(expected, true)) return Start::Busy;
    if (hb::net::fetchBusy()) {
        s_running.store(false);
        return Start::Busy;
    }
    s_run = (Run *)heap_caps_calloc(1, sizeof(Run), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_run) {
        s_running.store(false);
        return Start::NoMemory;
    }
    new (s_run) Run{};
    s_run->phase = phase;
    return Start::Started;
}

Start launch()
{
    if (hb::net::fetchStart(s_run->req, onFetched, nullptr) != ESP_OK) {
        heap_caps_free(s_run);
        s_run = nullptr;
        s_running.store(false);
        return Start::Busy;
    }
    return Start::Started;
}

const cJSON *itemsAt(size_t i)
{
    const cJSON *f = fs::feedAt(s_feeds.get(), i);
    Entry *e = f ? entry(hb::json::str(f, "id", "")) : nullptr;
    return e ? e->items.get() : nullptr;
}

}  // namespace detail

using namespace detail;

const char *startText(Start s)
{
    switch (s) {
    case Start::Started: return "Started";
    case Start::Busy: return "An update is already running";
    case Start::NoCard: return "Feeds need the card";
    case Start::NoNetwork: return "No network - showing what is on the card";
    case Start::BadUrl: return "Not a web address";
    case Start::Already: return "Already subscribed";
    case Start::Full: return "Too many feeds";
    case Start::NoMemory: return "Out of memory";
    case Start::NoAccount: return "No FreshRSS account";
    }
    return "?";
}

void start()
{
    s_lock = xSemaphoreCreateMutex();
    s_entries = new hb::json::Vec<Entry>();
    s_removed = new hb::json::Vec<Removed>();
    s_feeds = fs::emptyFeeds();
    s_card = hb::store::available() && hb::store::prepareDir(kDir) == ESP_OK &&
             hb::store::prepareDir(kItemsDir) == ESP_OK;
    if (!s_card) {
        ESP_LOGW(TAG, "no card: Feeds are off");
        return;
    }
    hb::store::Buffer buf;
    size_t len = 0;
    const esp_err_t err = hb::store::readAll(kFeedsPath, &buf, &len, kFeedsMax);
    if (err == ESP_OK) {
        Doc d;
        switch (fs::loadFeeds(buf.get(), len, &d)) {
        case fs::Load::Ok:
            s_feeds = std::move(d);
            break;
        case fs::Load::Malformed:
            ESP_LOGE(TAG, "%s: malformed - kept aside, starting empty", kFeedsPath);
            hb::store::quarantine(kFeedsPath, nowUtc());
            break;
        case fs::Load::NewerSchema:
            ESP_LOGW(TAG, "%s: written by newer firmware - Feeds are off", kFeedsPath);
            s_readOnly = true;
            break;
        }
    } else if (err != ESP_ERR_NOT_FOUND) {
        ESP_LOGE(TAG, "%s: unreadable (%s) - Feeds are off this boot", kFeedsPath, esp_err_to_name(err));
        s_readOnly = true;
    }
    size_t items = 0;
    for (size_t i = 0; i < fs::feedCount(s_feeds.get()); ++i) {
        Entry e;
        snprintf(e.id, sizeof e.id, "%s", hb::json::str(fs::feedAt(s_feeds.get(), i), "id", ""));
        e.items = loadItemsFile(e.id);
        items += fs::itemCount(e.items.get());
        s_entries->push_back(std::move(e));
    }
    loadAccount();
    hb::alerts::addFlushHook(flush);
    ESP_LOGI(TAG, "%u feeds, %u items%s", (unsigned)fs::feedCount(s_feeds.get()), (unsigned)items,
             s_readOnly ? " (read-only)" : "");
}

bool available() { return s_card && !s_readOnly; }
bool readOnly() { return s_readOnly; }
uint32_t revision() { return s_rev.load(); }

Progress progress()
{
    Progress p;
    p.running = s_running.load();
    p.done = s_done.load();
    p.total = s_total.load();
    p.syncing = p.running && p.total == 0;  // FreshRSS phases set no feed count
    return p;
}

void lastMessage(char *out, size_t n)
{
    if (!out || n == 0) return;
    if (!s_lock) {
        out[0] = 0;
        return;
    }
    Lock l;
    snprintf(out, n, "%s", s_msg);
}

Start subscribe(const char *url)
{
    char norm[hb::net::kMaxUrlLen + 1];
    if (!url || !hb::net::normalizeUrl(url, norm, sizeof norm)) return Start::BadUrl;
    if (s_card && !s_readOnly) {
        Lock l;
        if (fs::findFeedByUrl(s_feeds.get(), norm)) return Start::Already;
        if (fs::feedCount(s_feeds.get()) >= fs::kMaxFeeds) return Start::Full;
    }
    const Start b = begin(Phase::Subscribe);
    if (b != Start::Started) return b;
    snprintf(s_run->subUrl, sizeof s_run->subUrl, "%s", norm);
    snprintf(s_run->req.url, sizeof s_run->req.url, "%s", norm);
    if (hasAccount()) subscribeFirst(*s_run);  // FreshRSS's list first (§7a)
    s_run->total = 1;
    s_done.store(0);
    s_total.store(1);
    changed();
    return launch();
}

Start updateAll()
{
    const Start b = begin(Phase::Feeds);
    if (b != Start::Started) return b;
    Run &r = *s_run;
    if (hasAccount()) {  // FreshRSS first, then the publishers (§7a)
        syncFirst(r);
        s_done.store(0);
        s_total.store(0);
        changed();
        return launch();
    }
    fillFeeds(r);
    if (r.total == 0) {
        heap_caps_free(s_run);
        s_run = nullptr;
        s_running.store(false);
        setMessage("No feeds to update");
        return Start::Started;
    }
    changed();
    return launch();
}

Start importOpml(const char *path)
{
    if (!s_card || s_readOnly) return Start::NoCard;
    if (!path || strlen(path) >= sizeof s_importPath) return Start::BadUrl;
    int expected = kImportIdle;
    if (s_import.load() != kImportIdle) return Start::Busy;
    snprintf(s_importPath, sizeof s_importPath, "%s", path);
    if (!s_import.compare_exchange_strong(expected, kImportRequested)) return Start::Busy;
    hb::alerts::wake();
    return Start::Started;
}

static void onImported(void *, const char *id)  // under the lock
{
    addEntry(id);
    if (hasAccount()) fsync::markToAdd(fs::findFeed(s_feeds.get(), id));  // the next Ctrl+U quickadds it
}

bool importStep()
{
    if (s_import.load() != kImportReady) return false;
    if (!s_importBuf) {  // the read failed; readImport set the message
        s_import.store(kImportIdle);
        return true;
    }
    const int64_t t0 = esp_timer_get_time();
    char *scratch = (char *)heap_caps_malloc(hb::feed::kScratchBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    fs::Imported r;
    if (scratch == nullptr) {
        r.parse = hb::feed::Result::BadArgs;
    } else {
        Lock l;
        r = fs::importOpml(s_feeds.get(), s_importBuf.get(), s_importLen, scratch, hb::feed::kScratchBytes,
                           hb::net::normalizeUrl, onImported, nullptr);
        if (r.added > 0) s_feedsDirty = true;
    }
    heap_caps_free(scratch);
    s_importBuf.reset();
    ESP_LOGI(TAG, "import %s: %s, %d found, %d added, %d already, %d bad, %d over the limit (%u ms)", s_importPath,
             hb::feed::resultText(r.parse), r.found, r.added, r.already, r.bad, r.full,
             (unsigned)((esp_timer_get_time() - t0) / 1000));
    if (scratch == nullptr) setMessage("Out of memory");
    else if (r.parse != hb::feed::Result::Ok) setMessage("Not imported: %s", hb::feed::resultText(r.parse));
    else if (r.notOpml) setMessage("Not a subscription list (OPML) - Ctrl+N subscribes to one feed");
    else if (r.found == 0) setMessage("No feeds in this file");
    else {
        char more[96] = {};
        int n = 0;
        if (r.already) n += snprintf(more + n, sizeof more - n, ", %d already there", r.already);
        if (r.bad && n < (int)sizeof more) n += snprintf(more + n, sizeof more - n, ", %d not %s", r.bad, r.bad == 1 ? "a web address" : "web addresses");
        if (r.full && n < (int)sizeof more) snprintf(more + n, sizeof more - n, ", %d over the %u-feed limit", r.full, (unsigned)fs::kMaxFeeds);
        setMessage("Imported %d feed%s%s%s", r.added, r.added == 1 ? "" : "s", more,
                   !r.added ? "" : hasAccount() ? " - Ctrl+U adds them to FreshRSS" : " - Ctrl+U fetches them");
    }
    s_import.store(kImportIdle);
    if (r.added > 0) hb::alerts::wake();
    return true;
}

Start unsubscribe(const char *feedId)
{
    if (!available()) return Start::NoCard;
    if (!feedId) return Start::BadUrl;
    char stream[64] = {};
    {
        Lock l;
        if (!fs::findFeed(s_feeds.get(), feedId)) return Start::BadUrl;
        if (hasAccount()) streamFor(feedId, stream, sizeof stream);
    }
    if (stream[0]) {  // FreshRSS's list first; removed here when it answers (§7a)
        const Start b = begin(Phase::Unsubscribe);
        if (b != Start::Started) return b;
        snprintf(s_run->unsubId, sizeof s_run->unsubId, "%s", feedId);
        unsubscribeFirst(*s_run);
        s_done.store(0);
        s_total.store(0);
        changed();
        return launch();
    }
    {
        Lock l;
        if (!fs::removeFeed(s_feeds.get(), feedId)) return Start::BadUrl;
        removeEntry(feedId);
    }
    setMessage("Unsubscribed");
    hb::alerts::wake();
    return Start::Started;
}

bool rename(const char *feedId, const char *title)
{
    if (!available() || !feedId || !title) return false;
    {
        Lock l;
        cJSON *f = fs::findFeed(s_feeds.get(), feedId);
        if (!f) return false;
        hb::json::setStr(f, "title", title);
        s_feedsDirty = true;
    }
    changed();
    hb::alerts::wake();
    return true;
}

static bool editItem(const char *feedId, const char *itemId, bool on, bool (*fn)(cJSON *, const char *, bool))
{
    if (!available() || !feedId || !itemId) return false;
    {
        Lock l;
        Entry *e = entry(feedId);
        if (!e || !fn(e->items.get(), itemId, on)) return false;
        e->dirty = true;
        if (hasAccount())
            queueEdit(fs::findItem(e->items.get(), itemId), fn == fs::setRead, fn == fs::setStarred);
    }
    changed();
    hb::alerts::wake();
    return true;
}

bool setRead(const char *feedId, const char *itemId, bool read)
{
    return editItem(feedId, itemId, read, fs::setRead);
}

bool setStarred(const char *feedId, const char *itemId, bool starred)
{
    return editItem(feedId, itemId, starred, fs::setStarred);
}

size_t markCategoryRead(const char *category)
{
    if (!available() || !category || !category[0]) return 0;
    using Ids = char[fs::kMaxFeeds][fs::kIdLen + 1];
    Ids *ids = (Ids *)heap_caps_malloc(sizeof(Ids), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!ids) return 0;
    size_t n = 0;
    {
        Lock l;
        for (size_t i = 0, c = fs::feedCount(s_feeds.get()); i < c && n < fs::kMaxFeeds; ++i) {
            const cJSON *f = fs::feedAt(s_feeds.get(), i);
            if (strcmp(hb::feed::view::categoryOf(f), category) == 0)
                snprintf((*ids)[n++], fs::kIdLen + 1, "%s", hb::json::str(f, "id", ""));
        }
    }
    size_t marked = 0;
    for (size_t i = 0; i < n; ++i) marked += markAllRead((*ids)[i]);
    heap_caps_free(ids);
    return marked;
}

size_t markAllRead(const char *feedId)
{
    if (!available()) return 0;
    size_t n = 0;
    {
        Lock l;
        for (Entry &e : *s_entries) {
            if (feedId && strcmp(e.id, feedId) != 0) continue;
            if (hasAccount())
                for (size_t i = 0, c = fs::itemCount(e.items.get()); i < c; ++i) {
                    cJSON *it = fs::itemAt(e.items.get(), i);
                    if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(it, "read"))) queueEdit(it, true, false);
                }
            const size_t k = fs::markAllRead(e.items.get());
            if (k) e.dirty = true;
            n += k;
        }
    }
    if (n) {
        changed();
        hb::alerts::wake();
    }
    return n;
}

void withData(void (*fn)(const Data &d, void *ctx), void *ctx)
{
    if (!fn || !s_lock) return;
    Lock l;
    Data d{s_feeds.get(), itemsAt};
    fn(d, ctx);
}

}  // namespace hb::feeds
