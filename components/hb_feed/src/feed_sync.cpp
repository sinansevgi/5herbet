// The FreshRSS sync's rules (hb_feed_sync.h; docs/apps/feeds.md §7a).

#include "hb_feed_sync.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "hb_feed.h"
#include "hb_feed_store.h"

namespace hb::feed::sync {

namespace fs = hb::feed::store;
using hb::json::str;

namespace {

// Full-width ASCII forms (U+FF01–U+FF5E, UTF-8 EF BC 81 – EF BD 9E) to ASCII.
void asciiPunct(const char *in, char *out, size_t cap)
{
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && w + 1 < cap;) {
        if (p[0] == 0xEF && (p[1] == 0xBC || p[1] == 0xBD) && p[2] >= 0x80 && p[2] <= 0xBF) {
            const unsigned cp = 0xFF00u + ((unsigned)(p[1] - 0xBC) << 6) + (p[2] - 0x80);
            if (cp >= 0xFF01 && cp <= 0xFF5E) {
                out[w++] = (char)(cp - 0xFF01 + 0x21);
                p += 3;
                continue;
            }
        }
        out[w++] = (char)*p++;
    }
    out[w] = 0;
}

cJSON *itemsArray(cJSON *items) { return cJSON_GetObjectItemCaseSensitive(items, "items"); }

bool flag(const cJSON *o, const char *key) { return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, key)); }

uint64_t frOf(const cJSON *item) { return parseItemId(str(item, "fr", "")); }

void setFr(cJSON *item, uint64_t id)
{
    char buf[24];
    snprintf(buf, sizeof buf, "%" PRIu64, id);
    hb::json::setStr(item, "fr", buf);
}

const char *firstHref(const cJSON *o, const char *key)
{
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsArray(a)) return "";
    return str(cJSON_GetArrayItem(a, 0), "href", "");
}

}  // namespace

// --- answers ----------------------------------------------------------------

bool parseLogin(const char *body, char *auth, size_t authLen)
{
    if (!body || !auth || authLen == 0) return false;
    for (const char *p = body; *p;) {
        const char *eol = strchr(p, '\n');
        const size_t n = eol ? (size_t)(eol - p) : strlen(p);
        if (n > 5 && strncmp(p, "Auth=", 5) == 0) {
            size_t v = n - 5;
            while (v > 0 && (p[5 + v - 1] == '\r' || p[5 + v - 1] == ' ')) --v;
            if (v == 0 || v >= authLen) return false;
            memcpy(auth, p + 5, v);
            auth[v] = 0;
            return true;
        }
        if (!eol) break;
        p = eol + 1;
    }
    return false;
}

uint64_t parseItemId(const char *s)
{
    if (!s || !*s) return 0;
    const char *slash = strrchr(s, '/');
    if (strncmp(s, "tag:", 4) == 0 && slash) {
        const char *h = slash + 1;
        if (strlen(h) == 0 || strlen(h) > 16) return 0;
        uint64_t v = 0;
        for (; *h; ++h) {
            const char c = *h;
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return 0;
            v = v << 4 | (uint64_t)d;
        }
        return v;
    }
    uint64_t v = 0;
    for (const char *p = s; *p; ++p) {
        if (*p < '0' || *p > '9') return 0;
        if (v > (UINT64_MAX - 9) / 10) return 0;
        v = v * 10 + (uint64_t)(*p - '0');
    }
    return v;
}

size_t parseItemIds(const cJSON *root, uint64_t *out, size_t max, size_t *total)
{
    size_t n = 0, all = 0;
    const cJSON *refs = hb::json::array(root, "itemRefs");
    const cJSON *r;
    cJSON_ArrayForEach(r, refs)
    {
        const uint64_t id = parseItemId(str(r, "id", ""));
        if (id == 0) continue;
        ++all;
        if (n < max) out[n++] = id;
    }
    std::sort(out, out + n);
    if (total) *total = all;
    return n;
}

bool contains(const uint64_t *sorted, size_t n, uint64_t id) { return sorted && std::binary_search(sorted, sorted + n, id); }

size_t parseContents(const cJSON *root, Remote *out, size_t max)
{
    size_t n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, hb::json::array(root, "items"))
    {
        if (n >= max) break;
        Remote r;
        r.id = parseItemId(str(it, "id", ""));
        if (r.id == 0) continue;
        r.feed = str(cJSON_GetObjectItemCaseSensitive(it, "origin"), "streamId", "");
        r.link = firstHref(it, "canonical");
        if (!r.link[0]) r.link = firstHref(it, "alternate");
        r.title = str(it, "title", "");
        r.published = hb::json::num(it, "published", 0);
        out[n++] = r;
    }
    return n;
}

// --- requests ---------------------------------------------------------------

size_t formAdd(char *buf, size_t cap, size_t len, const char *key, const char *value)
{
    static const char *hex = "0123456789ABCDEF";
    size_t o = len;
    auto put = [&](char c) {
        if (o + 1 >= cap) return false;
        buf[o++] = c;
        return true;
    };
    auto enc = [&](const char *s) {
        for (; s && *s; ++s) {
            const unsigned char c = (unsigned char)*s;
            const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                               c == '_' || c == '.' || c == '~';
            if (plain) {
                if (!put((char)c)) return false;
            } else if (!put('%') || !put(hex[c >> 4]) || !put(hex[c & 15])) {
                return false;
            }
        }
        return true;
    };
    if (!buf || cap == 0) return 0;
    if ((len > 0 && !put('&')) || !enc(key) || !put('=') || !enc(value)) {
        if (len < cap) buf[len] = 0;
        return 0;
    }
    buf[o] = 0;
    return o;
}

// --- the list ---------------------------------------------------------------

const char *streamOf(const cJSON *feed) { return str(feed, "fr", ""); }
void setStream(cJSON *feed, const char *streamId)
{
    hb::json::setStr(feed, "fr", streamId);
    hb::json::remove(feed, "frAdd");
}
void markToAdd(cJSON *feed)
{
    if (feed) hb::json::setBool(feed, "frAdd", true);
}
bool toAdd(const cJSON *feed) { return flag(feed, "frAdd"); }

cJSON *findFeedByStream(cJSON *feeds, const char *streamId)
{
    if (!streamId || !*streamId) return nullptr;
    for (size_t i = 0, n = fs::feedCount(feeds); i < n; ++i) {
        cJSON *f = fs::feedAt(feeds, i);
        if (strcmp(streamOf(f), streamId) == 0) return f;
    }
    return nullptr;
}

bool syncList(cJSON *feeds, const cJSON *subs, bool first, Normalize normalize, const ListHooks &hooks,
              ListResult *out)
{
    ListResult r;
    const cJSON *list = hb::json::array(subs, "subscriptions");
    if (!feeds || !list || !normalize) return false;

    // Pair, move, rename, add. "seen" marks the device feeds FreshRSS has.
    const size_t before = fs::feedCount(feeds);
    bool *seen = before ? (bool *)calloc(before, sizeof(bool)) : nullptr;
    if (before && !seen) return false;
    auto indexOf = [&](const cJSON *f) -> int {
        for (size_t i = 0; i < before; ++i)
            if (fs::feedAt(feeds, i) == f) return (int)i;
        return -1;
    };
    const cJSON *s;
    cJSON_ArrayForEach(s, list)
    {
        const char *stream = str(s, "id", "");
        char url[kMaxUrl + 1];
        if (!stream[0] || !normalize(str(s, "url", ""), url, sizeof url)) continue;
        // FreshRSS writes "," and "/" in titles as full-width (U+FF0C, U+FF0F):
        // back to ASCII, which the fonts have.
        char title[256];
        asciiPunct(str(s, "title", ""), title, sizeof title);
        const cJSON *cats = cJSON_GetObjectItemCaseSensitive(s, "categories");
        const char *cat = cJSON_IsArray(cats) ? str(cJSON_GetArrayItem(cats, 0), "label", "") : "";
        auto setCat = [&](cJSON *feed) {
            if (strcmp(str(feed, "cat", ""), cat) == 0) return;
            if (cat[0]) hb::json::setStr(feed, "cat", cat);
            else hb::json::remove(feed, "cat");
        };
        cJSON *f = findFeedByStream(feeds, stream);
        if (!f) {
            f = fs::findFeedByUrl(feeds, url);
            if (f && streamOf(f)[0]) f = nullptr;  // paired with another stream already
            if (f) setStream(f, stream);
        }
        if (f) {
            const int i = indexOf(f);
            if (i >= 0) seen[i] = true;
            if (strcmp(str(f, "url", ""), url) != 0) {
                hb::json::setStr(f, "url", url);
                hb::json::remove(f, "etag");  // a new address: its validators do not apply
                hb::json::remove(f, "lastModified");
                ++r.moved;
            }
            if (title[0] && strcmp(str(f, "title", ""), title) != 0) {
                hb::json::setStr(f, "title", title);
                ++r.renamed;
            }
            setCat(f);
            continue;
        }
        char id[fs::kIdLen + 1];
        const fs::Add a = fs::addFeed(feeds, url, title, id);
        if (a == fs::Add::Full) ++r.full;
        if (a != fs::Add::Added) continue;
        setStream(fs::findFeed(feeds, id), stream);
        setCat(fs::findFeed(feeds, id));
        ++r.added;
        if (hooks.added) hooks.added(hooks.ctx, id);
    }

    // What FreshRSS does not have: reported on the first sync, else removed
    // (from the end, so indexes of the earlier ones hold).
    for (size_t k = before; k-- > 0;) {
        if (seen[k]) continue;
        cJSON *f = fs::feedAt(feeds, k);
        if (flag(f, "frAdd")) {  // added on the device, not yet in FreshRSS: kept
            ++r.pendingAdd;
            continue;
        }
        char id[fs::kIdLen + 1];
        snprintf(id, sizeof id, "%s", str(f, "id", ""));
        if (first) {
            ++r.localOnly;
            if (hooks.localOnly) hooks.localOnly(hooks.ctx, id);
        } else {
            fs::removeFeed(feeds, id);
            ++r.removed;
            if (hooks.removed) hooks.removed(hooks.ctx, id);
        }
    }
    free(seen);
    if (out) *out = r;
    return true;
}

// --- items --------------------------------------------------------------------

size_t queued(const cJSON *items, Queued *out, size_t max)
{
    size_t n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, hb::json::array(items, "items"))
    {
        const bool sr = flag(it, "syncRead"), ss = flag(it, "syncStar");
        if (!sr && !ss) continue;
        const uint64_t fr = frOf(it);
        if (fr == 0) continue;
        if (n >= max) break;
        out[n++] = Queued{fr, flag(it, "read"), flag(it, "starred"), sr, ss};
    }
    return n;
}

void clearQueued(cJSON *items, const Queued *sent, size_t n)
{
    cJSON *it;
    cJSON_ArrayForEach(it, itemsArray(items))
    {
        const uint64_t fr = frOf(it);
        if (fr == 0) continue;
        for (size_t i = 0; i < n; ++i) {
            if (sent[i].fr != fr) continue;
            if (sent[i].sendRead && flag(it, "read") == sent[i].read) hb::json::remove(it, "syncRead");
            if (sent[i].sendStar && flag(it, "starred") == sent[i].starred) hb::json::remove(it, "syncStar");
            break;
        }
    }
}

void queueRead(cJSON *item)
{
    if (item) hb::json::setBool(item, "syncRead", true);
}
void queueStar(cJSON *item)
{
    if (item) hb::json::setBool(item, "syncStar", true);
}

namespace {

// The device item a FreshRSS item is: same link, else same title near the
// same time. Only items without an "fr".
cJSON *findMatch(cJSON *items, const char *link, const char *title, int64_t published)
{
    cJSON *it, *byTitle = nullptr;
    cJSON_ArrayForEach(it, itemsArray(items))
    {
        if (str(it, "fr", "")[0]) continue;
        if (link[0] && strcmp(str(it, "link", ""), link) == 0) return it;
        if (!byTitle && title[0] && strcmp(str(it, "title", ""), title) == 0 && published > 0) {
            const int64_t d = hb::json::num(it, "dateUtc", 0) - published;
            if (d <= kSameTime && d >= -kSameTime) byTitle = it;
        }
    }
    return byTitle;
}

bool haveFr(cJSON *items, uint64_t id)
{
    cJSON *it;
    cJSON_ArrayForEach(it, itemsArray(items)) if (frOf(it) == id) return true;
    return false;
}

void pruneWait(cJSON *wait, int64_t now)
{
    // Newest first by id; drop past the window and past kMaxWait.
    const int n = cJSON_GetArraySize(wait);
    uint64_t *ids = n ? (uint64_t *)malloc((size_t)n * sizeof(uint64_t)) : nullptr;
    if (n && !ids) return;
    for (int i = 0; i < n; ++i) ids[i] = parseItemId(str(cJSON_GetArrayItem(wait, i), "fr", ""));
    std::sort(ids, ids + n);
    const uint64_t floorKeep = n > (int)kMaxWait ? ids[n - kMaxWait] : 0;
    const uint64_t floorAge = idAt(now - kWindowSeconds);
    for (int i = n; i-- > 0;) {
        const uint64_t id = parseItemId(str(cJSON_GetArrayItem(wait, i), "fr", ""));
        if (id < floorKeep || id < floorAge) cJSON_DeleteItemFromArray(wait, i);
    }
    free(ids);
}

cJSON *waitList(cJSON *items, bool create)
{
    cJSON *w = cJSON_GetObjectItemCaseSensitive(items, "frWait");
    if (!cJSON_IsArray(w)) {
        if (!create) return nullptr;
        if (w) cJSON_DeleteItemFromObjectCaseSensitive(items, "frWait");
        w = cJSON_AddArrayToObject(items, "frWait");
    }
    return w;
}

}  // namespace

int match(cJSON *items, const Remote *remote, size_t n, int64_t now)
{
    if (!items || !itemsArray(items)) return 0;
    int matched = 0;
    cJSON *wait = waitList(items, true);
    for (size_t i = 0; i < n; ++i) {
        const Remote &r = remote[i];
        if (r.id == 0 || haveFr(items, r.id)) continue;
        if (cJSON *it = findMatch(items, r.link, r.title, r.published)) {
            setFr(it, r.id);
            ++matched;
            continue;
        }
        if (!wait) continue;
        bool dup = false;
        cJSON *w;
        cJSON_ArrayForEach(w, wait) if (parseItemId(str(w, "fr", "")) == r.id) dup = true;
        if (dup) continue;
        cJSON *o = cJSON_CreateObject();
        if (!o) continue;
        setFr(o, r.id);
        hb::json::setStr(o, "link", r.link);
        hb::json::setStr(o, "title", r.title);
        hb::json::setNum(o, "published", (double)r.published);
        cJSON_AddItemToArray(wait, o);
    }
    if (wait) pruneWait(wait, now);
    return matched;
}

int matchWaiting(cJSON *items, int64_t now)
{
    cJSON *wait = waitList(items, false);
    if (!wait) return 0;
    int matched = 0;
    for (int i = cJSON_GetArraySize(wait); i-- > 0;) {
        cJSON *w = cJSON_GetArrayItem(wait, i);
        const uint64_t id = parseItemId(str(w, "fr", ""));
        cJSON *it = id && !haveFr(items, id)
                        ? findMatch(items, str(w, "link", ""), str(w, "title", ""), hb::json::num(w, "published", 0))
                        : nullptr;
        if (it) {
            setFr(it, id);
            ++matched;
        }
        if (it || id == 0 || haveFr(items, id)) cJSON_DeleteItemFromArray(wait, i);
    }
    pruneWait(wait, now);
    return matched;
}

int applyState(cJSON *items, const uint64_t *unread, size_t nUnread, const uint64_t *starred, size_t nStarred,
               uint64_t windowStartId)
{
    int changed = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, itemsArray(items))
    {
        const uint64_t fr = frOf(it);
        if (fr == 0) continue;
        if (!flag(it, "syncRead") && fr >= windowStartId) {
            const bool read = !contains(unread, nUnread, fr);
            if (read != flag(it, "read")) {
                hb::json::setBool(it, "read", read);
                ++changed;
            }
        }
        if (!flag(it, "syncStar")) {
            const bool st = contains(starred, nStarred, fr);
            if (st != flag(it, "starred")) {
                hb::json::setBool(it, "starred", st);
                ++changed;
            }
        }
    }
    return changed;
}

// --- what the device keeps ---------------------------------------------------

int64_t seenUntil(uint64_t high)
{
    if (high == 0) return 0;
    return (int64_t)(high / 1000000ull) - kSameTime;
}

size_t dropSeen(cJSON *fresh, const cJSON *items, int64_t cutoff)
{
    if (cutoff <= 0) return 0;
    cJSON *arr = fresh;  // emptyFresh(): a bare array
    if (!cJSON_IsArray(arr)) return 0;
    const cJSON *wait = cJSON_GetObjectItemCaseSensitive(items, "frWait");
    size_t dropped = 0;
    for (int i = cJSON_GetArraySize(arr); i-- > 0;) {
        const cJSON *it = cJSON_GetArrayItem(arr, i);
        if (!cJSON_GetObjectItemCaseSensitive(it, "dateUtc")) continue;  // undated: new to the device, kept
        if (hb::json::num(it, "dateUtc", 0) >= cutoff) continue;
        if (fs::findItem(const_cast<cJSON *>(items), str(it, "id", ""))) continue;  // the device has it
        bool waited = false;
        const cJSON *w;
        cJSON_ArrayForEach(w, wait)
        {
            const char *link = str(w, "link", "");
            if ((link[0] && strcmp(link, str(it, "link", "")) == 0) ||
                (str(w, "title", "")[0] && strcmp(str(w, "title", ""), str(it, "title", "")) == 0)) {
                waited = true;
                break;
            }
        }
        if (waited) continue;
        cJSON_DeleteItemFromArray(arr, i);
        ++dropped;
    }
    return dropped;
}

size_t prune(cJSON *items, int64_t cutoff)
{
    cJSON *arr = itemsArray(items);
    if (!cJSON_IsArray(arr)) return 0;
    size_t gone = 0;
    for (int i = cJSON_GetArraySize(arr); i-- > 0;) {
        const cJSON *it = cJSON_GetArrayItem(arr, i);
        if (flag(it, "starred") || flag(it, "syncRead") || flag(it, "syncStar")) continue;
        const bool matched = frOf(it) != 0;
        const bool goes = matched ? flag(it, "read") : cutoff > 0 && hb::json::num(it, "dateUtc", 0) < cutoff;
        if (!goes) continue;
        cJSON_DeleteItemFromArray(arr, i);
        ++gone;
    }
    return gone;
}

bool knows(const cJSON *items, uint64_t id)
{
    cJSON *m = const_cast<cJSON *>(items);
    if (haveFr(m, id)) return true;
    const cJSON *w;
    cJSON_ArrayForEach(w, cJSON_GetObjectItemCaseSensitive(items, "frWait")) if (frOf(w) == id) return true;
    return false;
}

size_t toLookUp(const uint64_t *unread, size_t nUnread, const uint64_t *starred, size_t nStarred, uint64_t floor,
                bool (*known)(void *ctx, uint64_t id), void *ctx, uint64_t *out, size_t max)
{
    size_t a = 0, b = 0, w = 0;
    uint64_t last = 0;
    while ((a < nUnread || b < nStarred) && w < max) {
        uint64_t id;
        if (b >= nStarred || (a < nUnread && unread[a] <= starred[b])) id = unread[a++];
        else id = starred[b++];
        if (id == last || id < floor) continue;
        last = id;
        if (known && known(ctx, id)) continue;
        out[w++] = id;
    }
    return w;
}

size_t keepWaitingFor(cJSON *items, const uint64_t *unread, size_t nUnread, const uint64_t *starred, size_t nStarred)
{
    cJSON *wait = waitList(items, false);
    size_t gone = 0;
    for (int i = wait ? cJSON_GetArraySize(wait) : 0; i-- > 0;) {
        const uint64_t id = frOf(cJSON_GetArrayItem(wait, i));
        if (contains(unread, nUnread, id) || contains(starred, nStarred, id)) continue;
        cJSON_DeleteItemFromArray(wait, i);
        ++gone;
    }
    return gone;
}

size_t waitingIds(const cJSON *items, uint64_t *out, size_t max)
{
    size_t n = 0;
    const cJSON *w;
    cJSON_ArrayForEach(w, cJSON_GetObjectItemCaseSensitive(items, "frWait"))
    {
        if (n >= max) break;
        if (const uint64_t id = frOf(w)) out[n++] = id;
    }
    return n;
}

size_t takeFromFreshRSS(cJSON *items, const cJSON *contents, const char *stream, char *scratch, size_t scratchLen,
                        int64_t now)
{
    cJSON *wait = waitList(items, false);
    if (!wait || !itemsArray(items) || !stream || !stream[0] || !scratch || scratchLen < 2) return 0;
    size_t added = 0;
    const cJSON *c;
    cJSON_ArrayForEach(c, hb::json::array(contents, "items"))
    {
        if (strcmp(str(cJSON_GetObjectItemCaseSensitive(c, "origin"), "streamId", ""), stream) != 0) continue;
        const uint64_t fr = parseItemId(str(c, "id", ""));
        int at = -1, k = 0;
        const cJSON *w;
        cJSON_ArrayForEach(w, wait)
        {
            if (frOf(w) == fr) at = k;
            ++k;
        }
        if (fr == 0 || at < 0) continue;
        const char *link = firstHref(c, "canonical");
        if (!link[0]) link = firstHref(c, "alternate");
        char id[40];
        snprintf(id, sizeof id, "fr:%" PRIu64, fr);
        char title[256];
        const char *rawTitle = str(c, "title", "");
        hb::feed::htmlToText(rawTitle, strlen(rawTitle), title, sizeof title, true);
        const cJSON *body = cJSON_GetObjectItemCaseSensitive(c, "summary");
        if (!body) body = cJSON_GetObjectItemCaseSensitive(c, "content");
        const char *html = str(body, "content", "");
        hb::feed::htmlToText(html, strlen(html), scratch, scratchLen, false);
        Item it{};
        it.id = link[0] && strlen(link) <= hb::feed::kMaxUrl ? link : id;
        it.title = title;
        it.link = link;
        it.author = str(c, "author", "");
        it.text = scratch;
        it.enclosureUrl = it.enclosureType = "";
        const int64_t published = hb::json::num(c, "published", 0);
        it.hasDate = published > 0;
        it.dateUtc = published;
        cJSON *have = fs::findItem(items, it.id);
        if (!have) {
            hb::json::Doc fresh = fs::emptyFresh();
            fs::addFresh(fresh.get(), it);
            fs::merge(items, fresh.get(), now);
            have = fs::findItem(items, it.id);
        }
        if (!have) continue;  // the keep rule did not take it
        if (!str(have, "fr", "")[0]) setFr(have, fr);
        cJSON_DeleteItemFromArray(wait, at);
        ++added;
    }
    return added;
}

}  // namespace hb::feed::sync
