// hb_feed_store — see the header. Pure.

#include "hb_feed_store.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace hb::feed::store {

namespace {

using hb::json::Doc;

cJSON *list(cJSON *root, const char *key)
{
    cJSON *a = cJSON_GetObjectItemCaseSensitive(root, key);
    return cJSON_IsArray(a) ? a : nullptr;
}

const cJSON *list(const cJSON *root, const char *key) { return list(const_cast<cJSON *>(root), key); }

Doc emptyDoc(const char *key)
{
    Doc d(cJSON_CreateObject());
    if (!d) return d;
    cJSON_AddNumberToObject(d.get(), "schema", kSchema);
    cJSON_AddItemToObject(d.get(), key, cJSON_CreateArray());
    return d;
}

Load loadDoc(const char *text, size_t len, const char *key, Doc *out)
{
    out->reset();
    if (text == nullptr || len == 0) {
        *out = emptyDoc(key);
        return Load::Ok;
    }
    Doc d = hb::json::parse(text, len);
    if (!d || !cJSON_IsObject(d.get())) return Load::Malformed;
    const int64_t schema = hb::json::schema(d.get());
    if (schema > kSchema) return Load::NewerSchema;
    if (schema < 1) return Load::Malformed;
    cJSON *a = cJSON_GetObjectItemCaseSensitive(d.get(), key);
    if (a == nullptr) {
        cJSON_AddItemToObject(d.get(), key, cJSON_CreateArray());
    } else if (!cJSON_IsArray(a)) {
        return Load::Malformed;
    }
    *out = std::move(d);
    return Load::Ok;
}

bool flag(const cJSON *o, const char *key) { return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, key)); }

// Sets a string only when it differs; true when it changed.
bool update(cJSON *o, const char *key, const char *v)
{
    if (strcmp(hb::json::str(o, key, ""), v) == 0 && cJSON_GetObjectItemCaseSensitive(o, key)) return false;
    hb::json::setStr(o, key, v);
    return true;
}

uint32_t fnv(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; ++s) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

}  // namespace

// --- feeds -------------------------------------------------------------------

Doc emptyFeeds() { return emptyDoc("feeds"); }

Load loadFeeds(const char *text, size_t len, Doc *out) { return loadDoc(text, len, "feeds", out); }

size_t feedCount(const cJSON *feeds)
{
    const cJSON *a = list(feeds, "feeds");
    return a ? (size_t)cJSON_GetArraySize(a) : 0;
}

cJSON *feedAt(cJSON *feeds, size_t i)
{
    cJSON *a = list(feeds, "feeds");
    return a ? cJSON_GetArrayItem(a, (int)i) : nullptr;
}

cJSON *findFeed(cJSON *feeds, const char *id)
{
    cJSON *a = list(feeds, "feeds");
    if (!a || !id) return nullptr;
    cJSON *f;
    cJSON_ArrayForEach(f, a) if (strcmp(hb::json::str(f, "id", ""), id) == 0) return f;
    return nullptr;
}

cJSON *findFeedByUrl(cJSON *feeds, const char *url)
{
    cJSON *a = list(feeds, "feeds");
    if (!a || !url) return nullptr;
    cJSON *f;
    cJSON_ArrayForEach(f, a) if (strcmp(hb::json::str(f, "url", ""), url) == 0) return f;
    return nullptr;
}

Add addFeed(cJSON *feeds, const char *url, const char *title, char idOut[kIdLen + 1])
{
    cJSON *a = list(feeds, "feeds");
    if (!a || !url || !url[0] || !idOut) return Add::BadArgs;
    if (cJSON *f = findFeedByUrl(feeds, url)) {
        snprintf(idOut, kIdLen + 1, "%s", hb::json::str(f, "id", ""));
        return Add::Already;
    }
    if (feedCount(feeds) >= kMaxFeeds) return Add::Full;
    uint32_t h = fnv(url);
    for (;; ++h) {
        snprintf(idOut, kIdLen + 1, "f%08x", (unsigned)h);
        if (!findFeed(feeds, idOut)) break;
    }
    cJSON *f = cJSON_CreateObject();
    if (!f) return Add::BadArgs;
    hb::json::setStr(f, "id", idOut);
    hb::json::setStr(f, "url", url);
    hb::json::setStr(f, "title", title ? title : "");
    cJSON_AddItemToArray(a, f);
    return Add::Added;
}

bool removeFeed(cJSON *feeds, const char *id)
{
    cJSON *a = list(feeds, "feeds");
    cJSON *f = findFeed(feeds, id);
    if (!a || !f) return false;
    cJSON_Delete(cJSON_DetachItemViaPointer(a, f));
    return true;
}

void noteUpdate(cJSON *feed, const Note &n)
{
    if (!feed) return;
    hb::json::setNum(feed, "updatedUtc", (double)n.now);
    if (!n.ok) {
        hb::json::setStr(feed, "error", n.error && n.error[0] ? n.error : "Failed");
        return;
    }
    hb::json::remove(feed, "error");
    hb::json::setNum(feed, "okUtc", (double)n.now);
    if (n.notModified) return;  // R7
    hb::json::setStr(feed, "etag", n.etag && n.etag[0] ? n.etag : nullptr);
    hb::json::setStr(feed, "lastModified", n.lastModified && n.lastModified[0] ? n.lastModified : nullptr);
    if (n.movedTo && n.movedTo[0]) hb::json::setStr(feed, "url", n.movedTo);  // R8
    if (n.title && n.title[0] && hb::json::str(feed, "title", "")[0] == 0) hb::json::setStr(feed, "title", n.title);
}

// --- items -------------------------------------------------------------------

Doc emptyItems() { return emptyDoc("items"); }

Load loadItems(const char *text, size_t len, Doc *out) { return loadDoc(text, len, "items", out); }

Doc emptyFresh() { return Doc(cJSON_CreateArray()); }

size_t freshCount(const cJSON *fresh) { return cJSON_IsArray(fresh) ? (size_t)cJSON_GetArraySize(fresh) : 0; }

void addFresh(cJSON *fresh, const Item &it)
{
    if (!cJSON_IsArray(fresh) || !it.id || !it.id[0]) return;
    cJSON *e;
    cJSON_ArrayForEach(e, fresh) if (strcmp(hb::json::str(e, "id", ""), it.id) == 0) return;
    cJSON *o = cJSON_CreateObject();
    if (!o) return;
    hb::json::setStr(o, "id", it.id);
    hb::json::setStr(o, "title", it.title ? it.title : "");
    hb::json::setStr(o, "link", it.link ? it.link : "");
    hb::json::setStr(o, "author", it.author ? it.author : "");
    hb::json::setStr(o, "text", it.text ? it.text : "");
    if (it.hasDate) hb::json::setNum(o, "dateUtc", (double)it.dateUtc);
    cJSON_AddItemToArray(fresh, o);
}

size_t itemCount(const cJSON *items)
{
    const cJSON *a = list(items, "items");
    return a ? (size_t)cJSON_GetArraySize(a) : 0;
}

cJSON *itemAt(cJSON *items, size_t i)
{
    cJSON *a = list(items, "items");
    return a ? cJSON_GetArrayItem(a, (int)i) : nullptr;
}

cJSON *findItem(cJSON *items, const char *id)
{
    cJSON *a = list(items, "items");
    if (!a || !id) return nullptr;
    cJSON *e;
    cJSON_ArrayForEach(e, a) if (strcmp(hb::json::str(e, "id", ""), id) == 0) return e;
    return nullptr;
}

Merged merge(cJSON *items, const cJSON *fresh, int64_t now)
{
    Merged m;
    cJSON *a = list(items, "items");
    if (!a) return m;
    hb::json::Vec<const cJSON *> listed;  // the items this fetch lists: never dropped
    if (cJSON_IsArray(fresh)) {
        const cJSON *f;
        cJSON_ArrayForEach(f, fresh)
        {
            const char *id = hb::json::str(f, "id", "");
            if (!id[0]) continue;
            const cJSON *date = cJSON_GetObjectItemCaseSensitive(f, "dateUtc");
            // R10: a date more than a day ahead is the publisher's mistake —
            // treated as no date (first sight).
            if (cJSON_IsNumber(date) && (int64_t)date->valuedouble > now + 86400) date = nullptr;
            cJSON *s = findItem(items, id);
            if (s == nullptr) {
                s = cJSON_CreateObject();
                if (!s) break;
                hb::json::setStr(s, "id", id);
                hb::json::setStr(s, "title", hb::json::str(f, "title", ""));
                hb::json::setStr(s, "link", hb::json::str(f, "link", ""));
                hb::json::setStr(s, "author", hb::json::str(f, "author", ""));
                hb::json::setNum(s, "dateUtc", cJSON_IsNumber(date) ? date->valuedouble : (double)now);  // R10
                hb::json::setStr(s, "text", hb::json::str(f, "text", ""));
                hb::json::setBool(s, "read", false);
                hb::json::setBool(s, "starred", false);
                cJSON_AddItemToArray(a, s);
                ++m.added;
            } else {
                bool changed = false;  // R5: read and starred are left alone
                changed |= update(s, "title", hb::json::str(f, "title", ""));
                changed |= update(s, "link", hb::json::str(f, "link", ""));
                changed |= update(s, "author", hb::json::str(f, "author", ""));
                changed |= update(s, "text", hb::json::str(f, "text", ""));
                if (!date && hb::json::num(s, "dateUtc", 0) > now + 86400) {  // stored before R10 said so
                    hb::json::setNum(s, "dateUtc", (double)now);
                    changed = true;
                }
                if (cJSON_IsNumber(date) && hb::json::num(s, "dateUtc", 0) != (int64_t)date->valuedouble) {
                    hb::json::setNum(s, "dateUtc", date->valuedouble);
                    changed = true;
                }
                if (changed) ++m.changed;
            }
            listed.push_back(s);
        }
    }

    // Newest first; equal dates keep their order (a feed's own order).
    hb::json::Vec<cJSON *> all;
    while (cJSON *e = cJSON_DetachItemFromArray(a, 0)) all.push_back(e);
    std::stable_sort(all.begin(), all.end(), [](const cJSON *x, const cJSON *y) {
        return hb::json::num(x, "dateUtc", 0) > hb::json::num(y, "dateUtc", 0);
    });
    const int64_t cutoff = now - kKeepSeconds;
    for (size_t i = 0; i < all.size(); ++i) {
        cJSON *e = all[i];
        const bool keep = i < kKeepItems || hb::json::num(e, "dateUtc", 0) >= cutoff || flag(e, "starred") ||
                          std::find(listed.begin(), listed.end(), e) != listed.end();
        if (keep) {
            cJSON_AddItemToArray(a, e);
        } else {
            cJSON_Delete(e);
            ++m.dropped;
        }
    }
    return m;
}

size_t unreadCount(const cJSON *items)
{
    const cJSON *a = list(items, "items");
    size_t n = 0;
    const cJSON *e;
    if (a) cJSON_ArrayForEach(e, a) if (!flag(e, "read")) ++n;
    return n;
}

bool setRead(cJSON *items, const char *id, bool read)
{
    cJSON *e = findItem(items, id);
    if (!e) return false;
    hb::json::setBool(e, "read", read);
    return true;
}

bool setStarred(cJSON *items, const char *id, bool starred)
{
    cJSON *e = findItem(items, id);
    if (!e) return false;
    hb::json::setBool(e, "starred", starred);
    return true;
}

size_t markAllRead(cJSON *items)
{
    cJSON *a = list(items, "items");
    size_t n = 0;
    cJSON *e;
    if (a)
        cJSON_ArrayForEach(e, a) if (!flag(e, "read"))
        {
            hb::json::setBool(e, "read", true);
            ++n;
        }
    return n;
}

namespace {

struct ImportCtx {
    cJSON *feeds;
    Normalize normalize;
    void (*onAdded)(void *, const char *);
    void *ctx;
    Imported *out;
    bool opml;
};

void importChannel(void *c, const Channel &ch) { static_cast<ImportCtx *>(c)->opml = ch.kind == Kind::Opml; }

void importOutline(void *c, const Outline &o)
{
    ImportCtx &x = *static_cast<ImportCtx *>(c);
    Imported &r = *x.out;
    ++r.found;
    char url[kMaxUrl + 1];
    if (!x.normalize(o.xmlUrl, url, sizeof url)) {
        ++r.bad;
        return;
    }
    char id[kIdLen + 1];
    switch (addFeed(x.feeds, url, o.title, id)) {
        case Add::Added:
            ++r.added;
            if (x.onAdded) x.onAdded(x.ctx, id);
            break;
        case Add::Already: ++r.already; break;
        case Add::Full: ++r.full; break;
        case Add::BadArgs: ++r.bad; break;
    }
}

}  // namespace

Imported importOpml(cJSON *feeds, const char *doc, size_t len, char *scratch, size_t scratchLen, Normalize normalize,
                    void (*onAdded)(void *ctx, const char *id), void *ctx)
{
    Imported r;
    if (!feeds || !normalize) {
        r.parse = Result::BadArgs;
        return r;
    }
    // A first pass counts: a document that fails to parse adds nothing, and
    // a feed (not a list) is refused, so nothing is added from it either.
    ImportCtx probe{nullptr, normalize, nullptr, nullptr, &r, false};
    Sink s;
    s.ctx = &probe;
    s.channel = importChannel;
    r.parse = parse(doc, len, scratch, scratchLen, s);
    if (r.parse != Result::Ok) return r;
    if (!probe.opml) {
        r.notOpml = true;
        return r;
    }
    ImportCtx x{feeds, normalize, onAdded, ctx, &r, true};
    s.ctx = &x;
    s.outline = importOutline;
    r.parse = parse(doc, len, scratch, scratchLen, s);
    return r;
}

}  // namespace hb::feed::store
