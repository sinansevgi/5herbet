// The FreshRSS sync, platform half (docs/apps/feeds.md §7a): the account in
// NVS and the run's FreshRSS phases on the fetch worker. The rules are pure in
// hb_feed_sync.h.
//
// Threads: every phase runs in the fetch worker's done() and chains the next
// request (fetchChain); the store's data is touched under its lock. The
// account is written by signIn / signOut only while no run is going, and read
// by the worker only during a run.

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "feeds_internal.h"
#include "hb_alerts.h"
#include "hb_settings.h"

static const char *TAG = "frsync";

namespace hb::feeds {

namespace detail {

namespace {

// The account. auth / token live in RAM only (FreshRSS's token does not
// expire; a 401 drops it and the next run signs in again).
struct Account {
    char server[160] = {};
    char user[96] = {};
    char pass[160] = {};
    char auth[171] = {};  // fits "GoogleLogin auth=" + it in the request's 192
    char token[80] = {};
    bool firstDone = false;
};
Account s_acc;
std::atomic<bool> s_has{false};

// The first sync's question (feeds the device has and FreshRSS lacks).
using AskIds = char[fs::kMaxFeeds][fs::kIdLen + 1];
AskIds *s_askIds = nullptr;  // PSRAM, made at the first question
std::atomic<int> s_askCount{0};

constexpr const char *kKeyServer = "frUrl";
constexpr const char *kKeyUser = "frUser";
constexpr const char *kKeyPass = "frPass";
constexpr const char *kKeyDone = "frDone";

bool loadKey(const char *key, char *buf, size_t n)
{
    size_t len = n - 1;
    if (hb::settings::getBlob(key, buf, &len) != ESP_OK || len == 0) {
        buf[0] = 0;
        return false;
    }
    buf[len] = 0;
    return true;
}

void saveKey(const char *key, const char *value)
{
    const esp_err_t err = hb::settings::setBlob(key, value, strlen(value));
    if (err != ESP_OK) ESP_LOGE(TAG, "account not saved (%s)", esp_err_to_name(err));
}

void setFirstDone()
{
    s_acc.firstDone = true;
    const uint8_t one = 1;
    hb::settings::setBlob(kKeyDone, &one, 1);
}

// <server>/api/greader.php/<path>
void api(char *out, size_t n, const char *path)
{
    char base[sizeof s_acc.server];
    snprintf(base, sizeof base, "%s", s_acc.server);
    size_t l = strlen(base);
    while (l > 0 && base[l - 1] == '/') base[--l] = 0;
    const char *tail = "/api/greader.php";
    const size_t tl = strlen(tail);
    const bool has = l >= tl && strcmp(base + l - tl, tail) == 0;
    snprintf(out, n, "%s%s/%s", base, has ? "" : tail, path);
}

void request(Run &r, const char *path, bool post, size_t maxBytes = 2 * 1024 * 1024)
{
    r.req = hb::net::FetchRequest{};
    api(r.req.url, sizeof r.req.url, path);
    r.req.maxBytes = maxBytes;
    if (s_acc.auth[0]) snprintf(r.req.authorization, sizeof r.req.authorization, "GoogleLogin auth=%.170s", s_acc.auth);
    if (post) {
        r.req.postBody = r.form;
        r.req.postLen = strlen(r.form);
    }
}

bool chain(Run &r) { return hb::net::fetchChain(r.req, onFetched, nullptr) == ESP_OK; }

void fail(Run &r, const char *fmt, const char *why)
{
    if (!r.syncError[0]) snprintf(r.syncError, sizeof r.syncError, fmt, why);
    ESP_LOGW(TAG, "%s", r.syncError);
}

// Why a call failed, for the toast.
const char *why(const hb::net::FetchResult &res)
{
    if (res.outcome == hb::net::FetchOutcome::HttpError) return res.error;
    return hb::net::fetchOutcomeText(res.outcome);
}

bool ok(const hb::net::FetchResult &res) { return res.outcome == hb::net::FetchOutcome::Ok; }

// A 401: the session is gone (the account stays; the next run signs in).
bool refused(const hb::net::FetchResult &res) { return res.httpStatus == 401; }

// --- requests ---------------------------------------------------------------

void loginRequest(Run &r, Phase after)
{
    r.phase = Phase::Login;
    r.afterLogin = after;
    size_t l = fsync::formAdd(r.form, sizeof r.form, 0, "Email", s_acc.user);
    fsync::formAdd(r.form, sizeof r.form, l, "Passwd", s_acc.pass);
    s_acc.auth[0] = 0;
    request(r, "accounts/ClientLogin", true, 4096);
}

void tokenRequest(Run &r)
{
    r.phase = Phase::Token;
    request(r, "reader/api/0/token", false, 4096);
}

void listRequest(Run &r)
{
    r.phase = Phase::List;
    request(r, "reader/api/0/subscription/list?output=json", false);
}

void idsRequest(Run &r, Phase phase, const char *continuation)
{
    r.phase = phase;
    char path[320];
    switch (phase) {
        case Phase::Ids:
            // Only the newest: FreshRSS's latest crawl, for what it has seen (seenUntil).
            snprintf(path, sizeof path, "reader/api/0/stream/items/ids?s=%s&n=1", fsync::kReadingList);
            break;
        case Phase::Unread:
            // Every unread, however old its id: FreshRSS's ids are not always
            // the crawl time (a February import kept its ids), and the list is small.
            snprintf(path, sizeof path, "reader/api/0/stream/items/ids?s=%s&xt=%s&n=5000", fsync::kReadingList,
                     fsync::kRead);
            break;
        default:
            snprintf(path, sizeof path, "reader/api/0/stream/items/ids?s=%s&n=5000", fsync::kStarred);
            break;
    }
    if (continuation && continuation[0]) {
        const size_t l = strlen(path);
        snprintf(path + l, sizeof path - l, "&c=%s", continuation);
    }
    request(r, path, false, 4 * 1024 * 1024);
}

// The feeds marked frAdd, one quickadd each. False: none left.
bool nextQuickAdd(Run &r)
{
    while (r.curAdd < r.nAdd) {
        char url[hb::net::kMaxUrlLen + 1] = {};
        {
            Lock l;
            const cJSON *f = fs::findFeed(s_feeds.get(), r.addIds[r.curAdd]);
            if (f && fsync::toAdd(f)) snprintf(url, sizeof url, "%s", hb::json::str(f, "url", ""));
        }
        if (url[0]) {
            r.phase = Phase::QuickAdd;
            fsync::formAdd(r.form, sizeof r.form, 0, "quickadd", url);
            request(r, "reader/api/0/subscription/quickadd", true);
            return true;
        }
        ++r.curAdd;
    }
    return false;
}

// The next edit-tag of the queued changes. False: all sent.
bool nextPush(Run &r)
{
    static const char *const kTag[] = {fsync::kRead, fsync::kRead, fsync::kStarred, fsync::kStarred};
    for (; r.qGroup < 4; ++r.qGroup, r.qPos = 0) {
        auto inGroup = [&](const fsync::Queued &q) {
            switch (r.qGroup) {
                case 0: return q.sendRead && q.read;
                case 1: return q.sendRead && !q.read;
                case 2: return q.sendStar && q.starred;
                default: return q.sendStar && !q.starred;
            }
        };
        size_t l = fsync::formAdd(r.form, sizeof r.form, 0, "T", s_acc.token);
        l = fsync::formAdd(r.form, sizeof r.form, l, r.qGroup % 2 == 0 ? "a" : "r", kTag[r.qGroup]);
        r.qStart = r.qPos;
        size_t n = 0, i = r.qPos;
        for (; i < r.nQ && n < kBatchIds; ++i) {
            if (!inGroup(r.q[i])) continue;
            char id[24];
            snprintf(id, sizeof id, "%" PRIu64, r.q[i].fr);
            const size_t l2 = fsync::formAdd(r.form, sizeof r.form, l, "i", id);
            if (l2 == 0) break;  // the form is full: the rest in the next call
            l = l2;
            ++n;
        }
        r.qPos = i;
        if (n > 0) {
            r.phase = Phase::Push;
            request(r, "reader/api/0/edit-tag", true);
            return true;
        }
    }
    return false;
}

// The next items/contents batch of ids above frHigh. False: none left.
bool nextContents(Run &r)
{
    if (r.pos >= r.nList) return false;
    if (r.batch == 1 && r.pos >= r.slowUntil) r.batch = kContentsBatch;
    size_t l = 0;
    int n = 0;
    for (size_t i = r.pos; i < r.nList && n < r.batch; ++i, ++n) {
        char id[24];
        snprintf(id, sizeof id, "%" PRIu64, r.list[i]);
        l = fsync::formAdd(r.form, sizeof r.form, l, "i", id);
    }
    if (r.phase != Phase::Fallback) r.phase = Phase::Contents;
    request(r, "reader/api/0/stream/items/contents", true, 2 * 1024 * 1024);
    return true;
}

// Collects queued changes from every feed (Push).
void collectQueued(Run &r)
{
    Lock l;
    r.nQ = 0;
    for (Entry &e : *s_entries) {
        if (r.nQ >= kMaxQueued) break;
        r.nQ += fsync::queued(e.items.get(), r.q + r.nQ, kMaxQueued - r.nQ);
    }
    r.qGroup = 0;
    r.qPos = 0;
}

void collectToAdd(Run &r)
{
    Lock l;
    r.nAdd = 0;
    r.curAdd = 0;
    for (size_t i = 0, n = fs::feedCount(s_feeds.get()); i < n; ++i) {
        const cJSON *f = fs::feedAt(s_feeds.get(), i);
        if (fsync::toAdd(f))
            snprintf(r.addIds[r.nAdd++], sizeof r.addIds[0], "%s", hb::json::str(f, "id", ""));
    }
}

// After Token: QuickAdd → Push → List.
bool afterToken(Run &r)
{
    collectToAdd(r);
    if (nextQuickAdd(r)) return chain(r);
    collectQueued(r);
    if (nextPush(r)) return chain(r);
    listRequest(r);
    return chain(r);
}

// The FreshRSS part failed: the publishers are still updated (§7a).
bool giveUp(Run &r)
{
    if (r.phase == Phase::SignIn || r.phase == Phase::AddOne || r.phase == Phase::Unsubscribe) return false;
    if (!r.feedsDone) return startFeeds(r);
    return false;
}

bool appendIds(Run &r, const cJSON *root)
{
    const cJSON *refs = hb::json::array(root, "itemRefs");
    const size_t more = refs ? (size_t)cJSON_GetArraySize(refs) : 0;
    if (r.nList + more > r.capList) {
        size_t cap = r.capList ? r.capList : 1024;
        while (cap < r.nList + more) cap *= 2;
        if (cap > kMaxIds) cap = kMaxIds;
        uint64_t *p = (uint64_t *)heap_caps_realloc(r.list, cap * sizeof(uint64_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) return false;
        r.list = p;
        r.capList = cap;
    }
    r.nList += fsync::parseItemIds(root, r.list + r.nList, r.capList - r.nList);
    return true;
}

void sortList(Run &r)
{
    // parseItemIds sorts each page; pages arrive newest first, so sort all.
    std::sort(r.list, r.list + r.nList);
}

uint64_t storedHigh()
{
    Lock l;
    return fsync::parseItemId(hb::json::str(s_feeds.get(), "frHigh", ""));
}

void storeHigh(uint64_t high)
{
    char buf[24];
    snprintf(buf, sizeof buf, "%" PRIu64, high);
    Lock l;
    hb::json::setStr(s_feeds.get(), "frHigh", buf);
    s_feedsDirty = true;
}

// The ids answer of Ids / Unread / Starred; pages on "continuation".
constexpr size_t kScratch = 64 * 1024;  // Fallback: one article's text

bool knownHere(void *, uint64_t id)
{
    for (Entry &e : *s_entries)
        if (fsync::knows(e.items.get(), id)) return true;
    return false;
}


bool onIds(Run &r, const hb::net::FetchResult &res)
{
    Doc d = hb::json::parse(res.body, res.len);
    if (!d || !appendIds(r, d.get())) {
        fail(r, "FreshRSS: %s", d ? "out of memory" : "unexpected answer");
        return giveUp(r);
    }
    const char *cont = hb::json::str(d.get(), "continuation", "");
    if (r.phase != Phase::Ids && cont[0] && r.nList < kMaxIds) {
        idsRequest(r, r.phase, cont);
        return chain(r);
    }
    sortList(r);
    if (r.phase == Phase::Ids) {
        r.high = r.nList ? r.list[r.nList - 1] : 0;
        if (r.high > storedHigh()) storeHigh(r.high);
        heap_caps_free(r.list);
        r.list = nullptr;
        r.nList = r.capList = 0;
        idsRequest(r, Phase::Unread, nullptr);
        return chain(r);
    }
    if (r.phase == Phase::Unread) {
        r.unread = r.list;
        r.nUnread = r.nList;
        r.list = nullptr;
        r.nList = r.capList = 0;
        idsRequest(r, Phase::Starred, nullptr);
        return chain(r);
    }
    r.starred = r.list;
    r.nStarred = r.nList;
    r.list = nullptr;
    r.nList = r.capList = 0;
    const int64_t now = nowUtc();
    if (now < 1700000000) {  // no trusted clock: the window would be wrong
        fail(r, "FreshRSS: %s", "the clock is not set");
        return giveUp(r);
    }
    // Look up only the unread and starred the device does not know yet.
    const size_t want = r.nUnread + r.nStarred;
    r.list = want ? (uint64_t *)heap_caps_malloc(want * sizeof(uint64_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
    if (want && !r.list) {
        fail(r, "FreshRSS: %s", "out of memory");
        return giveUp(r);
    }
    {
        Lock l;
        r.nList = fsync::toLookUp(r.unread, r.nUnread, r.starred, r.nStarred,
                                  fsync::idAt(now - fsync::kWindowSeconds), knownHere, nullptr, r.list, want);
    }
    r.capList = want;
    r.pos = 0;
    r.batch = kContentsBatch;
    ESP_LOGI(TAG, "%u unread, %u starred on FreshRSS; %u to look up", (unsigned)r.nUnread, (unsigned)r.nStarred,
             (unsigned)r.nList);
    if (nextContents(r)) return chain(r);
    if (r.phase == Phase::Fallback) return endFallback(r);
    heap_caps_free(r.list);
    r.list = nullptr;
    r.nList = r.capList = 0;
    return startFeeds(r);
}

bool onContents(Run &r, const hb::net::FetchResult &res)
{
    const size_t end = r.pos + (size_t)r.batch < r.nList ? r.pos + (size_t)r.batch : r.nList;
    if (res.outcome == hb::net::FetchOutcome::TooBig) {
        if (r.batch > 1) {  // one at a time through this batch
            r.slowUntil = end;
            r.batch = 1;
        } else {
            ESP_LOGW(TAG, "item %" PRIu64 " is larger than the cap: skipped", r.list[r.pos]);
            r.pos = end;
        }
    } else if (!ok(res)) {
        if (r.phase == Phase::Fallback) {  // the publishers' part stands; state still applies
            ESP_LOGW(TAG, "articles from FreshRSS: %s", why(res));
            return endFallback(r);
        }
        if (refused(res)) s_acc.auth[0] = 0;
        fail(r, "FreshRSS: %s", why(res));
        return giveUp(r);
    } else if (r.phase == Phase::Fallback) {
        Doc d = hb::json::parse(res.body, res.len);
        const int64_t now = nowUtc();
        if (d) {
            Lock l;
            for (Entry &e : *s_entries) {
                const cJSON *f = fs::findFeed(s_feeds.get(), e.id);
                if (!f || !fsync::streamOf(f)[0]) continue;
                const size_t n = fsync::takeFromFreshRSS(e.items.get(), d.get(), fsync::streamOf(f), r.scratch,
                                                         kScratch, now);
                if (n) {
                    e.dirty = true;
                    r.fromFreshRSS += (int)n;
                }
            }
        }
        r.pos = end;
    } else {
        Doc d = hb::json::parse(res.body, res.len);
        const size_t n = d ? fsync::parseContents(d.get(), r.remote, kContentsBatch) : 0;
        const int64_t now = nowUtc();
        {
            Lock l;
            for (size_t i = 0; i < n; ++i) {
                const cJSON *f = fsync::findFeedByStream(s_feeds.get(), r.remote[i].feed);
                Entry *e = f ? entry(hb::json::str(f, "id", "")) : nullptr;
                if (!e) continue;
                r.matched += fsync::match(e->items.get(), &r.remote[i], 1, now);
                e->dirty = true;
            }
        }
        r.pos = end;
    }
    if (nextContents(r)) return chain(r);
    heap_caps_free(r.list);
    r.list = nullptr;
    r.nList = r.capList = 0;
    return startFeeds(r);
}

bool onList(Run &r, const hb::net::FetchResult &res)
{
    Doc d = hb::json::parse(res.body, res.len);
    if (!d) {
        fail(r, "FreshRSS: %s", "unexpected answer to the list");
        return giveUp(r);
    }
    struct Ctx {
        int asked;
    } ctx{0};
    fsync::ListHooks hooks;
    hooks.ctx = &ctx;
    hooks.added = [](void *, const char *id) { addEntry(id); };
    hooks.removed = [](void *, const char *id) { removeEntry(id); };
    hooks.localOnly = [](void *c, const char *id) {
        Ctx &x = *(Ctx *)c;
        if (!s_askIds)
            s_askIds = (AskIds *)heap_caps_calloc(1, sizeof(AskIds), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_askIds && x.asked < (int)fs::kMaxFeeds) snprintf((*s_askIds)[x.asked++], fs::kIdLen + 1, "%s", id);
    };
    bool okList;
    {
        Lock l;
        okList = fsync::syncList(s_feeds.get(), d.get(), !s_acc.firstDone, hb::net::normalizeUrl, hooks,
                                 &r.listResult);
        if (okList) s_feedsDirty = true;
    }
    if (!okList) {
        fail(r, "FreshRSS: %s", "unexpected answer to the list");
        return giveUp(r);
    }
    const fsync::ListResult &lr = r.listResult;
    ESP_LOGI(TAG, "list: +%d, -%d, %d moved, %d renamed, %d only here, %d to add, %d over the limit", lr.added,
             lr.removed, lr.moved, lr.renamed, lr.localOnly, lr.pendingAdd, lr.full);
    if (!s_acc.firstDone) {
        if (ctx.asked > 0) s_askCount.store(ctx.asked);  // asked when the run ends
        else setFirstDone();
    }
    changed();
    hb::alerts::wake();
    // FreshRSS's unread and starred first, matched or waiting, then the
    // publishers (their merge keeps what waits; DECISIONS "FreshRSS sync: first use").
    idsRequest(r, Phase::Ids, nullptr);
    return chain(r);
}

}  // namespace

// --- the run's FreshRSS phases ----------------------------------------------

void loadAccount()
{
    const bool a = loadKey(kKeyServer, s_acc.server, sizeof s_acc.server);
    const bool b = loadKey(kKeyUser, s_acc.user, sizeof s_acc.user);
    const bool c = loadKey(kKeyPass, s_acc.pass, sizeof s_acc.pass);
    uint8_t done = 0;
    size_t len = 1;
    s_acc.firstDone = hb::settings::getBlob(kKeyDone, &done, &len) == ESP_OK && done == 1;
    s_has.store(a && b && c);
    if (s_has.load()) ESP_LOGI(TAG, "FreshRSS account: %s at %s%s", s_acc.user, s_acc.server,
                               s_acc.firstDone ? "" : " (first sync not done)");
}

bool hasAccount() { return s_has.load(); }

void syncFirst(Run &r)
{
    r.sync = true;
    if (!s_acc.auth[0]) loginRequest(r, Phase::Token);
    else tokenRequest(r);
}

void subscribeFirst(Run &r)
{
    if (!s_acc.auth[0]) {
        loginRequest(r, Phase::AddOne);
        return;
    }
    r.phase = Phase::AddOne;
    fsync::formAdd(r.form, sizeof r.form, 0, "quickadd", r.subUrl);
    request(r, "reader/api/0/subscription/quickadd", true);
}

void unsubscribeFirst(Run &r)
{
    if (!s_acc.auth[0]) {
        loginRequest(r, Phase::Unsubscribe);
        return;
    }
    char stream[64] = {};
    {
        Lock l;
        streamFor(r.unsubId, stream, sizeof stream);
    }
    r.phase = Phase::Unsubscribe;
    size_t l = fsync::formAdd(r.form, sizeof r.form, 0, "ac", "unsubscribe");
    fsync::formAdd(r.form, sizeof r.form, l, "s", stream);
    request(r, "reader/api/0/subscription/edit", true, 4096);
}

bool syncStep(Run &r, const hb::net::FetchResult &res)
{
    switch (r.phase) {
        case Phase::SignIn:
        case Phase::Login: {
            const bool signIn = r.phase == Phase::SignIn;
            if (ok(res) && fsync::parseLogin(res.body, s_acc.auth, sizeof s_acc.auth)) {
                if (signIn) {
                    saveKey(kKeyServer, s_acc.server);
                    saveKey(kKeyUser, s_acc.user);
                    saveKey(kKeyPass, s_acc.pass);
                    hb::settings::eraseKey(kKeyDone);
                    s_acc.firstDone = false;
                    s_has.store(true);
                    setMessage("Signed in to FreshRSS as %.60s - Ctrl+U syncs", s_acc.user);
                    ESP_LOGI(TAG, "signed in as %s at %s", s_acc.user, s_acc.server);
                    return false;
                }
                switch (r.afterLogin) {
                    case Phase::AddOne: subscribeFirst(r); return chain(r);
                    case Phase::Unsubscribe: unsubscribeFirst(r); return chain(r);
                    default: tokenRequest(r); return chain(r);
                }
            }
            const char *w = res.httpStatus == 401 || res.httpStatus == 403 ? "refused the user or API password"
                            : ok(res)                                      ? "gave no sign-in token"
                                                                           : why(res);
            if (signIn) {
                setMessage("FreshRSS %s", w);
                s_acc = Account{};  // not kept
                return false;
            }
            if (r.afterLogin == Phase::AddOne || r.afterLogin == Phase::Unsubscribe) {
                setMessage("FreshRSS %s - nothing changed", w);
                return false;
            }
            fail(r, "FreshRSS %s", w);
            return giveUp(r);
        }
        case Phase::Token: {
            if (!ok(res)) {
                if (refused(res)) s_acc.auth[0] = 0;
                fail(r, "FreshRSS: %s", why(res));
                return giveUp(r);
            }
            size_t n = res.len;
            while (n > 0 && (res.body[n - 1] == '\n' || res.body[n - 1] == '\r' || res.body[n - 1] == ' ')) --n;
            if (n == 0 || n >= sizeof s_acc.token) {
                fail(r, "FreshRSS: %s", "no write token");
                return giveUp(r);
            }
            memcpy(s_acc.token, res.body, n);
            s_acc.token[n] = 0;
            return afterToken(r);
        }
        case Phase::QuickAdd: {
            Doc d = ok(res) ? hb::json::parse(res.body, res.len) : Doc();
            const char *stream = d ? hb::json::str(d.get(), "streamId", "") : "";
            if (stream[0]) {
                Lock l;
                cJSON *f = fs::findFeed(s_feeds.get(), r.addIds[r.curAdd]);
                if (f) fsync::setStream(f, stream);
                s_feedsDirty = true;
                ++r.quickAdded;
            } else {
                ++r.quickFailed;
                ESP_LOGW(TAG, "quickadd %s: %s", r.addIds[r.curAdd],
                         d ? hb::json::str(d.get(), "error", "refused") : why(res));
            }
            ++r.curAdd;
            if (nextQuickAdd(r)) return chain(r);
            collectQueued(r);
            if (nextPush(r)) return chain(r);
            listRequest(r);
            return chain(r);
        }
        case Phase::Push: {
            if (!ok(res)) {  // the queue stays for the next run
                if (refused(res)) s_acc.auth[0] = 0;
                fail(r, "FreshRSS did not take the read marks: %s", why(res));
                listRequest(r);
                return chain(r);
            }
            // What this call sent: the group's entries up to qPos.
            {
                Lock l;
                for (size_t i = r.qStart; i < r.qPos; ++i) {
                    fsync::Queued sent = r.q[i];
                    const bool inRead = r.qGroup < 2, add = r.qGroup % 2 == 0;
                    if (inRead ? !(sent.sendRead && sent.read == add) : !(sent.sendStar && sent.starred == add))
                        continue;
                    sent.sendRead = inRead;
                    sent.sendStar = !inRead;
                    for (Entry &e : *s_entries) {
                        fsync::clearQueued(e.items.get(), &sent, 1);
                        e.dirty = true;
                    }
                    ++r.sent;
                }
            }
            if (nextPush(r)) return chain(r);
            listRequest(r);
            return chain(r);
        }
        case Phase::List:
            if (!ok(res)) {
                if (refused(res)) s_acc.auth[0] = 0;
                fail(r, "FreshRSS: %s", why(res));
                return giveUp(r);
            }
            return onList(r, res);
        case Phase::Ids:
        case Phase::Unread:
        case Phase::Starred:
            if (!ok(res)) {
                if (refused(res)) s_acc.auth[0] = 0;
                fail(r, "FreshRSS: %s", why(res));
                return giveUp(r);
            }
            return onIds(r, res);
        case Phase::Contents:
        case Phase::Fallback:
            return onContents(r, res);
        case Phase::AddOne: {
            Doc d = ok(res) ? hb::json::parse(res.body, res.len) : Doc();
            const char *stream = d ? hb::json::str(d.get(), "streamId", "") : "";
            if (!stream[0]) {
                setMessage("FreshRSS did not add it: %.100s",
                           d ? hb::json::str(d.get(), "error", "refused") : why(res));
                return false;
            }
            snprintf(r.subStream, sizeof r.subStream, "%s", stream);
            r.phase = Phase::Subscribe;  // now the publisher's feed, as without an account
            r.req = hb::net::FetchRequest{};
            snprintf(r.req.url, sizeof r.req.url, "%s", r.subUrl);
            return chain(r);
        }
        case Phase::Unsubscribe: {
            if (!ok(res)) {
                if (refused(res)) s_acc.auth[0] = 0;
                setMessage("FreshRSS did not remove it: %.80s - nothing changed", why(res));
                return false;
            }
            {
                Lock l;
                if (fs::removeFeed(s_feeds.get(), r.unsubId)) removeEntry(r.unsubId);
            }
            setMessage("Unsubscribed here and on FreshRSS");
            changed();
            hb::alerts::wake();
            return false;
        }
        default:
            return false;
    }
}

// The articles FreshRSS has unread or starred that the publishers did not
// bring (the feed failed, or no longer lists them), from FreshRSS's copy (DECISIONS
// "FreshRSS sync: articles from FreshRSS"). False: none.
bool startFallback(Run &r)
{
    r.fallbackDone = true;
    size_t n = 0;
    uint64_t *ids = nullptr;
    {
        Lock l;
        size_t stale = 0;
        for (Entry &e : *s_entries) {
            const size_t g = fsync::keepWaitingFor(e.items.get(), r.unread, r.nUnread, r.starred, r.nStarred);
            if (g) {
                e.dirty = true;
                stale += g;
            }
            const cJSON *f = fs::findFeed(s_feeds.get(), e.id);
            if (f && fsync::streamOf(f)[0])
                n += (size_t)cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(e.items.get(), "frWait"));
        }
        if (stale) ESP_LOGI(TAG, "%u waiting no longer: read on FreshRSS", (unsigned)stale);
        if (n == 0) return false;
        ids = (uint64_t *)heap_caps_malloc(n * sizeof(uint64_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!ids) return false;
        size_t w = 0;
        for (const Entry &e : *s_entries) {
            const cJSON *f = fs::findFeed(s_feeds.get(), e.id);
            if (f && fsync::streamOf(f)[0])
                w += fsync::waitingIds(e.items.get(), ids + w, n - w);
        }
        n = w;
    }
    r.scratch = n ? (char *)heap_caps_malloc(kScratch, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : nullptr;
    if (!r.scratch) {
        heap_caps_free(ids);
        return false;
    }
    std::sort(ids, ids + n);
    heap_caps_free(r.list);
    r.list = ids;
    r.nList = r.capList = n;
    r.pos = 0;
    r.batch = kContentsBatch;
    r.phase = Phase::Fallback;
    ESP_LOGI(TAG, "%u unread / starred the publishers did not bring: from FreshRSS", (unsigned)n);
    return nextContents(r) && chain(r);
}

bool endFallback(Run &r)
{
    heap_caps_free(r.list);
    heap_caps_free(r.scratch);
    r.list = nullptr;
    r.scratch = nullptr;
    r.nList = r.capList = 0;
    ESP_LOGI(TAG, "%d articles taken from FreshRSS", r.fromFreshRSS);
    return syncAfterFeeds(r);
}

// After the publishers: FreshRSS's read and starred, then what is neither goes.
bool syncAfterFeeds(Run &r)
{
    if (!r.sync || r.syncError[0] || !r.unread) return false;
    if (!r.fallbackDone && startFallback(r)) return true;
    const uint64_t windowStart = 0;  // the unread list is complete: every matched item takes its state
    const int64_t cutoff = fsync::seenUntil(storedHigh());  // takes the lock itself
    {
        Lock l;
        for (Entry &e : *s_entries) {
            const int c = fsync::applyState(e.items.get(), r.unread, r.nUnread, r.starred, r.nStarred, windowStart);
            const size_t p = fsync::prune(e.items.get(), cutoff);
            if (c || p) {
                e.dirty = true;
                r.stateChanged += c;
                r.pruned += (int)p;
            }
        }
    }
    ESP_LOGI(TAG, "state: %d changed here, %d read items let go", r.stateChanged, r.pruned);
    changed();
    hb::alerts::wake();
    return false;
}

void syncFinish(Run &r, char *msg, size_t n)
{
    heap_caps_free(r.list);
    heap_caps_free(r.unread);
    heap_caps_free(r.starred);
    heap_caps_free(r.scratch);
    r.scratch = nullptr;
    r.list = r.unread = r.starred = nullptr;
    msg[0] = 0;
    if (!r.sync) return;
    if (r.syncError[0]) {
        snprintf(msg, n, " - %s", r.syncError);
        return;
    }
    const fsync::ListResult &lr = r.listResult;
    int o = snprintf(msg, n, " - FreshRSS synced");
    if (r.sent > 0 && o < (int)n) o += snprintf(msg + o, n - o, ", %d marks sent", r.sent);
    if (lr.added + r.quickAdded > 0 && o < (int)n) o += snprintf(msg + o, n - o, ", %d feeds added", lr.added + r.quickAdded);
    if (lr.removed > 0 && o < (int)n) o += snprintf(msg + o, n - o, ", %d removed", lr.removed);
    if (r.quickFailed > 0 && o < (int)n) o += snprintf(msg + o, n - o, ", %d not taken", r.quickFailed);
    if (lr.full > 0 && o < (int)n) snprintf(msg + o, n - o, ", %d over the %u-feed limit", lr.full, (unsigned)fs::kMaxFeeds);
    ESP_LOGI(TAG, "run: %d marks sent, %d matched, %d state changes, %d let go, %d quickadded, %d refused", r.sent,
             r.matched, r.stateChanged, r.pruned, r.quickAdded, r.quickFailed);
}

void queueEdit(cJSON *item, bool read, bool star)
{
    if (read) fsync::queueRead(item);
    if (star) fsync::queueStar(item);
}

void beforeMerge(Entry &e, cJSON *fresh)
{
    if (!hasAccount()) return;
    const int64_t cutoff = fsync::seenUntil(fsync::parseItemId(hb::json::str(s_feeds.get(), "frHigh", "")));
    const size_t n = fsync::dropSeen(fresh, e.items.get(), cutoff);
    if (n) ESP_LOGI(TAG, "%s: %u of the publisher's older items not taken (read or gone on FreshRSS)", e.id, (unsigned)n);
}

void afterMerge(Entry &e)
{
    if (hasAccount()) fsync::matchWaiting(e.items.get(), nowUtc());
}

bool streamFor(const char *feedId, char *out, size_t n)
{
    const cJSON *f = fs::findFeed(s_feeds.get(), feedId);
    snprintf(out, n, "%s", f ? fsync::streamOf(f) : "");
    return out[0] != 0;
}

}  // namespace detail

using namespace detail;

// --- the account (UI task) ----------------------------------------------------

Start signIn(const char *server, const char *user, const char *apiPassword)
{
    if (!server || !user || !apiPassword || !user[0] || !apiPassword[0]) return Start::NoAccount;
    char norm[sizeof s_acc.server];
    if (!hb::net::normalizeUrl(server, norm, sizeof norm)) return Start::BadUrl;
    if (s_has.load()) return Start::Already;
    const Start b = begin(Phase::SignIn);
    if (b != Start::Started) return b;
    s_acc = Account{};
    snprintf(s_acc.server, sizeof s_acc.server, "%s", norm);
    snprintf(s_acc.user, sizeof s_acc.user, "%s", user);
    snprintf(s_acc.pass, sizeof s_acc.pass, "%s", apiPassword);
    Run &r = *s_run;
    loginRequest(r, Phase::Token);
    r.phase = Phase::SignIn;
    s_done.store(0);
    s_total.store(0);
    changed();
    return launch();
}

bool signOut()
{
    if (progress().running) return false;
    hb::settings::eraseKey(kKeyServer);
    hb::settings::eraseKey(kKeyUser);
    hb::settings::eraseKey(kKeyPass);
    hb::settings::eraseKey(kKeyDone);
    s_has.store(false);
    s_acc = Account{};
    s_askCount.store(0);
    {
        // FreshRSS's ids mean nothing without it: the list is the device's own.
        Lock l;
        for (size_t i = 0, n = fs::feedCount(s_feeds.get()); i < n; ++i) {
            cJSON *f = fs::feedAt(s_feeds.get(), i);
            hb::json::remove(f, "fr");
            hb::json::remove(f, "frAdd");
        }
        hb::json::remove(s_feeds.get(), "frHigh");
        s_feedsDirty = true;
        for (Entry &e : *s_entries) {
            hb::json::remove(e.items.get(), "frWait");
            for (size_t i = 0, n = fs::itemCount(e.items.get()); i < n; ++i) {
                cJSON *it = fs::itemAt(e.items.get(), i);
                hb::json::remove(it, "fr");
                hb::json::remove(it, "syncRead");
                hb::json::remove(it, "syncStar");
            }
            e.dirty = true;
        }
    }
    setMessage("Signed out of FreshRSS - the feeds stay as this device's own");
    hb::alerts::wake();
    return true;
}

bool accountInfo(char *server, size_t serverLen, char *user, size_t userLen)
{
    if (!s_has.load()) {
        if (server && serverLen) server[0] = 0;
        if (user && userLen) user[0] = 0;
        return false;
    }
    if (server && serverLen) snprintf(server, serverLen, "%s", s_acc.server);
    if (user && userLen) snprintf(user, userLen, "%s", s_acc.user);
    return true;
}

int firstSyncQuestion(char *titles, size_t n)
{
    const int c = s_askCount.load();
    if (c == 0 || progress().running) return 0;
    if (titles && n) {
        titles[0] = 0;
        size_t o = 0;
        Lock l;
        for (int i = 0; i < c && o + 1 < n; ++i) {
            const cJSON *f = fs::findFeed(s_feeds.get(), (*s_askIds)[i]);
            if (!f) continue;
            const char *t = hb::json::str(f, "title", "");
            o += (size_t)snprintf(titles + o, n - o, "%s%s", o ? "\n" : "", t[0] ? t : hb::json::str(f, "url", ""));
            if (o >= n) o = n - 1;
        }
    }
    return c;
}

Start answerFirstSync(bool addThem)
{
    const int c = s_askCount.exchange(0);
    if (c == 0) return Start::Started;
    {
        Lock l;
        for (int i = 0; i < c; ++i) {
            cJSON *f = fs::findFeed(s_feeds.get(), (*s_askIds)[i]);
            if (!f) continue;
            if (addThem) {
                fsync::markToAdd(f);
            } else {
                fs::removeFeed(s_feeds.get(), (*s_askIds)[i]);
                removeEntry((*s_askIds)[i]);
            }
        }
        s_feedsDirty = true;
    }
    setFirstDone();
    changed();
    hb::alerts::wake();
    if (addThem) return updateAll();  // the quickadds, as a Ctrl+U
    setMessage("Removed %d feed%s FreshRSS does not have", c, c == 1 ? "" : "s");
    return Start::Started;
}

}  // namespace hb::feeds
