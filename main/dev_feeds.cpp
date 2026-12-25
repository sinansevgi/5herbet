// `feeds …` — the Feeds store from the console (see dev_feeds.h).

#include "dev_feeds.h"

#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "hb_fetch.h"
#include "hb_feed_store.h"
#include "hb_feeds_store.h"
#include "hb_json.h"

namespace wiring {

static const char *TAG = "feeds";

namespace {

namespace fs = hb::feed::store;

void list(const hb::feeds::Data &d, void *)
{
    const size_t n = fs::feedCount(d.feeds);
    for (size_t i = 0; i < n; ++i) {
        const cJSON *f = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(d.feeds, "feeds"), (int)i);
        const cJSON *items = d.items(i);
        ESP_LOGI(TAG, "%s \"%.60s\" %s: %u items, %u unread, updated %lld, ok %lld%s%s", hb::json::str(f, "id", ""),
                 hb::json::str(f, "title", ""), hb::json::str(f, "url", ""), (unsigned)fs::itemCount(items),
                 (unsigned)fs::unreadCount(items), (long long)hb::json::num(f, "updatedUtc", 0),
                 (long long)hb::json::num(f, "okUtc", 0), hb::json::str(f, "error", "")[0] ? ", error: " : "",
                 hb::json::str(f, "error", ""));
    }
    ESP_LOGI(TAG, "%u feed(s)", (unsigned)n);
}

struct ItemsQuery {
    char feed[16];
    int max;
};

void items(const hb::feeds::Data &d, void *ctx)
{
    const ItemsQuery &q = *(const ItemsQuery *)ctx;
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(d.feeds, "feeds");
    for (size_t i = 0; i < fs::feedCount(d.feeds); ++i) {
        if (strcmp(hb::json::str(cJSON_GetArrayItem(arr, (int)i), "id", ""), q.feed) != 0) continue;
        const cJSON *its = cJSON_GetObjectItemCaseSensitive(d.items(i), "items");
        int k = 0;
        const cJSON *e;
        cJSON_ArrayForEach(e, its)
        {
            if (k++ >= q.max) break;
            ESP_LOGI(TAG, "%c%c %lld \"%.70s\" %u B, id %.60s",
                     cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(e, "read")) ? ' ' : '*',
                     cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(e, "starred")) ? 'S' : ' ',
                     (long long)hb::json::num(e, "dateUtc", 0), hb::json::str(e, "title", ""),
                     (unsigned)strlen(hb::json::str(e, "text", "")), hb::json::str(e, "id", ""));
        }
        return;
    }
    ESP_LOGW(TAG, "no feed %s", q.feed);
}

void report(hb::feeds::Start s)
{
    ESP_LOGI(TAG, "%s; internal free %u KB largest %u KB", hb::feeds::startText(s),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
}

}  // namespace

void cmdFeeds(const char *args)
{
    char verb[16] = {}, a[1024] = {}, b[512] = {};
    sscanf(args, "%15s %1023s %511s", verb, a, b);
    if (verb[0] == 0) {
        hb::feeds::withData(list, nullptr);
    } else if (strcmp(verb, "add") == 0) {
        report(hb::feeds::subscribe(a));
    } else if (strcmp(verb, "update") == 0) {
        report(hb::feeds::updateAll());
    } else if (strcmp(verb, "status") == 0) {
        char msg[160];
        hb::feeds::lastMessage(msg, sizeof msg);
        const hb::feeds::Progress p = hb::feeds::progress();
        ESP_LOGI(TAG, "running %d, %d of %d; \"%s\"; rev %u; fetch stack free %u B", (int)p.running, p.done, p.total,
                 msg, (unsigned)hb::feeds::revision(), (unsigned)hb::net::fetchLastStackFree());
    } else if (strcmp(verb, "items") == 0) {
        ItemsQuery q{};
        snprintf(q.feed, sizeof q.feed, "%s", a);
        q.max = b[0] ? atoi(b) : 5;
        hb::feeds::withData(items, &q);
    } else if (strcmp(verb, "read") == 0) {
        ESP_LOGI(TAG, "read: %d", (int)hb::feeds::setRead(a, b, true));
    } else if (strcmp(verb, "star") == 0) {
        ESP_LOGI(TAG, "star: %d", (int)hb::feeds::setStarred(a, b, true));
    } else if (strcmp(verb, "allread") == 0) {
        ESP_LOGI(TAG, "marked %u read", (unsigned)hb::feeds::markAllRead(a[0] ? a : nullptr));
    } else if (strcmp(verb, "del") == 0) {
        ESP_LOGI(TAG, "unsubscribe: %s", hb::feeds::startText(hb::feeds::unsubscribe(a)));
    } else {
        ESP_LOGW(TAG, "feeds | add <url> | update | status | items <feed> [n] | read|star <feed> <item> | allread [feed] | del <feed>");
    }
}

}  // namespace wiring
