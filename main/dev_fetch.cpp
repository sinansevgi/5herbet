// `fetch <url>` — the fetcher and the feed parser end to end, for checks.

#include "dev_fetch.h"

#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "hb_feed.h"
#include "hb_fetch.h"

namespace wiring {

static const char *TAG = "fetch";

namespace {

struct Count {
    int items = 0;
};

void onChannel(void *, const hb::feed::Channel &c)
{
    ESP_LOGI(TAG, "channel (%s): \"%s\" %s",
             c.kind == hb::feed::Kind::Atom ? "Atom" : c.kind == hb::feed::Kind::Opml ? "OPML" : "RSS", c.title,
             c.link);
}

void onItem(void *ctx, const hb::feed::Item &it)
{
    Count &n = *(Count *)ctx;
    if (n.items < 3)
        ESP_LOGI(TAG, "  item: \"%.80s\" date %lld%s, text %u bytes, id %.60s%s%s", it.title, (long long)it.dateUtc,
                 it.hasDate ? "" : " (none)", (unsigned)strlen(it.text), it.id, it.enclosureUrl[0] ? ", enclosure " : "",
                 it.enclosureUrl);
    ++n.items;
}

void onOutline(void *ctx, const hb::feed::Outline &o)
{
    Count &n = *(Count *)ctx;
    if (n.items < 3) ESP_LOGI(TAG, "  outline: \"%s\" %s", o.title, o.xmlUrl);
    ++n.items;
}

void done(void *, const hb::net::FetchResult &r)
{
    ESP_LOGI(TAG, "%s: HTTP %d, %u bytes, %u ms, %d redirect(s)%s, final %s, type \"%s\", etag \"%s\", modified \"%s\"",
             hb::net::fetchOutcomeText(r.outcome), r.httpStatus, (unsigned)r.len, (unsigned)r.ms, r.redirects,
             r.movedPermanently ? " (moved)" : "", r.finalUrl, r.contentType, r.etag, r.lastModified);
    if (r.outcome != hb::net::FetchOutcome::Ok) return;
    char *scratch = (char *)heap_caps_malloc(hb::feed::kScratchBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!scratch) {
        ESP_LOGE(TAG, "no memory for the parser");
        return;
    }
    Count n;
    hb::feed::Sink s;
    s.ctx = &n;
    s.channel = onChannel;
    s.item = onItem;
    s.outline = onOutline;
    const int64_t t0 = esp_timer_get_time();
    const hb::feed::Result res = hb::feed::parse(r.body, r.len, scratch, hb::feed::kScratchBytes, s);
    const unsigned ms = (unsigned)((esp_timer_get_time() - t0) / 1000);
    heap_caps_free(scratch);
    ESP_LOGI(TAG, "parse: %s, %d item(s) in %u ms", hb::feed::resultText(res), n.items, ms);
}

}  // namespace

void cmdFetch(const char *args)
{
    if (strcmp(args, "status") == 0) {
        ESP_LOGI(TAG, "busy %d, last stack free %u B, internal free %u KB largest %u KB",
                 (int)hb::net::fetchBusy(), (unsigned)hb::net::fetchLastStackFree(),
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
        return;
    }
    hb::net::FetchRequest req;
    char etag[128] = {};
    // `fetch <url> [etag]`: an ETag to check the 304 path
    if (sscanf(args, "%1023s %127s", req.url, etag) < 1) {
        ESP_LOGW(TAG, "fetch <url> [etag] | fetch status");
        return;
    }
    snprintf(req.etag, sizeof req.etag, "%s", etag);
    ESP_LOGI(TAG, "start %s, internal free %u KB largest %u KB", req.url,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
    const esp_err_t err = hb::net::fetchStart(req, done, nullptr);
    if (err != ESP_OK) ESP_LOGW(TAG, "not started: %s", err == ESP_ERR_INVALID_STATE ? "busy" : esp_err_to_name(err));
}

}  // namespace wiring
