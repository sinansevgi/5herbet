// hb_fetch platform glue: esp_http_client on a worker that lives only while a
// fetch runs. The rules (addresses, redirects, statuses, whole bodies) are
// fetch_rules.cpp's, host-tested.

#include "hb_fetch.h"

#include <strings.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hb_net.h"

namespace hb::net {

static const char *TAG = "fetch";

// Measured on hardware (DECISIONS 2026-12-20 "The fetcher"): a TLS handshake
// with the full certificate bundle peaks well under this.
constexpr uint32_t kStack = 8192;
constexpr UBaseType_t kPriority = 3;  // waits on the network; parsing in done() runs at idle

namespace {

struct Job {
    FetchRequest req;
    FetchResult res;
    FetchDone done;
    void *ctx;
    char location[kMaxUrlLen + 1];
    char url[kMaxUrlLen + 1];
    char next[kMaxUrlLen + 1];
};

std::atomic<bool> s_busy{false};
std::atomic<uint32_t> s_stackFree{0};
TaskHandle_t s_worker = nullptr;  // the running worker (it sets it)
Job *s_chained = nullptr;         // fetchChain() from inside done(): the worker's next job

void copyHeader(char *dst, size_t n, const char *v)
{
    if (!v) return;
    snprintf(dst, n, "%s", v);
}

esp_err_t onEvent(esp_http_client_event_t *e)
{
    Job *j = (Job *)e->user_data;
    if (e->event_id != HTTP_EVENT_ON_HEADER || !j || !e->header_key) return ESP_OK;
    if (strcasecmp(e->header_key, "Location") == 0)
        copyHeader(j->location, sizeof j->location, e->header_value);
    else if (strcasecmp(e->header_key, "ETag") == 0)
        copyHeader(j->res.etag, sizeof j->res.etag, e->header_value);
    else if (strcasecmp(e->header_key, "Last-Modified") == 0)
        copyHeader(j->res.lastModified, sizeof j->res.lastModified, e->header_value);
    else if (strcasecmp(e->header_key, "Content-Type") == 0)
        copyHeader(j->res.contentType, sizeof j->res.contentType, e->header_value);
    return ESP_OK;
}

void fail(Job *j, FetchOutcome o, const char *why)
{
    j->res.outcome = o;
    if (why) snprintf(j->res.error, sizeof j->res.error, "%s", why);
}

// One hop. Returns true when the fetch is finished (j->res set), false when
// it should follow j->next.
bool hop(Job *j, char *&body, bool &allPermanent)
{
    FetchResult &r = j->res;
    j->location[0] = 0;
    r.etag[0] = 0;
    r.lastModified[0] = 0;
    r.contentType[0] = 0;

    esp_http_client_config_t cfg = {};
    cfg.url = j->url;
    cfg.event_handler = onEvent;
    cfg.user_data = j;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.timeout_ms = (int)j->req.timeoutMs;
    cfg.disable_auto_redirect = true;
    cfg.buffer_size = 4096;
    cfg.buffer_size_tx = 2048;
    cfg.user_agent = "5herbet/1 (Tab5 feed reader)";
    cfg.keep_alive_enable = false;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        fail(j, FetchOutcome::NoMemory, "client");
        return true;
    }
    esp_http_client_set_header(c, "Accept",
                               "application/rss+xml, application/atom+xml, application/xml;q=0.9, text/xml;q=0.9, "
                               "*/*;q=0.5");
    esp_http_client_set_header(c, "Accept-Encoding", "identity");
    if (j->req.etag[0]) esp_http_client_set_header(c, "If-None-Match", j->req.etag);
    if (j->req.lastModified[0]) esp_http_client_set_header(c, "If-Modified-Since", j->req.lastModified);
    if (j->req.authorization[0]) esp_http_client_set_header(c, "Authorization", j->req.authorization);
    const bool post = j->req.postBody != nullptr;
    if (post) {
        esp_http_client_set_method(c, HTTP_METHOD_POST);
        esp_http_client_set_header(c, "Content-Type", "application/x-www-form-urlencoded");
    }

    bool finished = true;
    esp_err_t err = esp_http_client_open(c, post ? (int)j->req.postLen : 0);
    if (err == ESP_OK && post && j->req.postLen > 0) {
        size_t sent = 0;
        while (sent < j->req.postLen) {
            const int n = esp_http_client_write(c, j->req.postBody + sent, (int)(j->req.postLen - sent));
            if (n <= 0) {
                err = ESP_FAIL;
                break;
            }
            sent += (size_t)n;
        }
        if (err != ESP_OK) {
            fail(j, FetchOutcome::Failed, "send failed");
            esp_http_client_close(c);
            esp_http_client_cleanup(c);
            return true;
        }
    }
    if (err != ESP_OK) {
        fail(j, FetchOutcome::Failed, esp_err_to_name(err));
        esp_http_client_cleanup(c);
        return true;
    }
    const int64_t hl = esp_http_client_fetch_headers(c);
    if (hl < 0) {
        fail(j, FetchOutcome::Failed, hl == -ESP_ERR_HTTP_EAGAIN ? "timed out" : "no answer");
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        return true;
    }
    r.httpStatus = esp_http_client_get_status_code(c);
    const HttpClass st = classify(r.httpStatus);
    ESP_LOGI(TAG, "%d %s (length %lld%s)", r.httpStatus, j->url, (long long)hl,
             esp_http_client_is_chunked_response(c) ? ", chunked" : "");

    if (post && (st == HttpClass::RedirectPermanent || st == HttpClass::RedirectTemporary)) {
        fail(j, FetchOutcome::HttpError, nullptr);
        snprintf(r.error, sizeof r.error, "HTTP %d (a POST is not redirected)", r.httpStatus);
    } else if (st == HttpClass::RedirectPermanent || st == HttpClass::RedirectTemporary) {
        if (st == HttpClass::RedirectTemporary) allPermanent = false;
        if (!resolveUrl(j->url, j->location, j->next, sizeof j->next)) {
            fail(j, FetchOutcome::Failed, "bad redirect");
        } else {
            finished = false;
        }
    } else if (st == HttpClass::NotModified) {
        r.outcome = FetchOutcome::NotModified;
    } else if (st == HttpClass::Error) {
        fail(j, FetchOutcome::HttpError, nullptr);
        snprintf(r.error, sizeof r.error, "HTTP %d", r.httpStatus);
    } else {
        // 2xx: the body, capped (R9)
        const int64_t cl = hl > 0 ? hl : -1;
        if (cl > (int64_t)j->req.maxBytes) {
            fail(j, FetchOutcome::TooBig, nullptr);
        } else {
            const size_t cap = cl > 0 ? (size_t)cl : j->req.maxBytes;
            body = (char *)heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!body) {
                fail(j, FetchOutcome::NoMemory, "body");
            } else {
                size_t len = 0;
                bool readError = false, tooBig = false;
                while (len < cap) {
                    const int n = esp_http_client_read(c, body + len, (int)(cap - len));
                    if (n < 0) {
                        readError = true;
                        break;
                    }
                    if (n == 0) break;
                    len += (size_t)n;
                }
                if (len == cap && !readError && cl < 0) {
                    char probe;
                    if (esp_http_client_read(c, &probe, 1) > 0) tooBig = true;
                }
                body[len] = 0;
                r.len = len;
                const bool complete = esp_http_client_is_complete_data_received(c);
                if (tooBig) {
                    fail(j, FetchOutcome::TooBig, nullptr);
                } else if (!bodyWhole(cl, len, readError, complete)) {
                    fail(j, FetchOutcome::Cut, readError ? "read failed" : "ended early");
                } else {
                    r.outcome = FetchOutcome::Ok;
                    r.body = body;
                }
            }
        }
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return finished;
}

void runOne(Job *j)
{
    const int64_t t0 = esp_timer_get_time();
    char *body = nullptr;
    bool allPermanent = true;
    FetchResult &r = j->res;

    if (!normalizeUrl(j->req.url, j->url, sizeof j->url)) {
        fail(j, FetchOutcome::BadUrl, nullptr);
    } else if (status().state != State::Connected) {
        fail(j, FetchOutcome::NoNetwork, nullptr);
    } else {
        for (;;) {
            if (hop(j, body, allPermanent)) break;
            if (r.redirects >= kMaxRedirects) {
                fail(j, FetchOutcome::TooManyRedirects, nullptr);
                break;
            }
            ++r.redirects;
            memcpy(j->url, j->next, sizeof j->url);
        }
    }
    memcpy(r.finalUrl, j->url, sizeof r.finalUrl);
    r.movedPermanently = r.redirects > 0 && allPermanent;
    if (r.outcome != FetchOutcome::Ok) {
        r.body = nullptr;
        if (r.outcome != FetchOutcome::Cut && r.outcome != FetchOutcome::TooBig) r.len = 0;
    }
    r.ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    ESP_LOGI(TAG, "%s: %u bytes in %u ms, %d redirect(s)%s%s%s", fetchOutcomeText(r.outcome), (unsigned)r.len,
             (unsigned)r.ms, r.redirects, r.error[0] ? " - " : "", r.error, r.movedPermanently ? ", moved" : "");

    // done() may parse: CPU-bound work runs at idle priority (AGENTS.md §5).
    vTaskPrioritySet(nullptr, tskIDLE_PRIORITY);
    if (j->done) j->done(j->ctx, r);

    heap_caps_free(body);
}

Job *newJob(const FetchRequest &req, FetchDone done, void *ctx)
{
    void *mem = heap_caps_malloc(sizeof(Job), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) return nullptr;
    Job *j = new (mem) Job{};
    j->req = req;
    j->done = done;
    j->ctx = ctx;
    return j;
}

void freeJob(Job *j)
{
    j->~Job();
    heap_caps_free(j);
}

void worker(void *arg)
{
    Job *j = (Job *)arg;
    s_worker = xTaskGetCurrentTaskHandle();  // read only by fetchChain(), on this task
    while (j) {
        runOne(j);
        freeJob(j);
        j = s_chained;  // only this task writes it (fetchChain checks)
        s_chained = nullptr;
        if (j) vTaskPrioritySet(nullptr, kPriority);
    }
    s_stackFree.store((uint32_t)uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t));
    s_worker = nullptr;
    s_busy.store(false);
    vTaskDelete(nullptr);
}

}  // namespace

const char *fetchOutcomeText(FetchOutcome o)
{
    switch (o) {
    case FetchOutcome::Ok:
        return "Fetched";
    case FetchOutcome::NotModified:
        return "Not changed";
    case FetchOutcome::NoNetwork:
        return "No network";
    case FetchOutcome::BadUrl:
        return "Not a web address";
    case FetchOutcome::TooManyRedirects:
        return "Too many redirects";
    case FetchOutcome::HttpError:
        return "The server refused";
    case FetchOutcome::TooBig:
        return "Too large";
    case FetchOutcome::Cut:
        return "The download ended early";
    case FetchOutcome::Failed:
        return "Could not connect";
    case FetchOutcome::NoMemory:
        return "Out of memory";
    }
    return "?";
}

esp_err_t fetchStart(const FetchRequest &req, FetchDone done, void *ctx)
{
    bool expected = false;
    if (!s_busy.compare_exchange_strong(expected, true)) return ESP_ERR_INVALID_STATE;
    Job *j = newJob(req, done, ctx);
    if (!j) {
        s_busy.store(false);
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(worker, "fetch", kStack, j, kPriority, nullptr, tskNO_AFFINITY) != pdPASS) {
        freeJob(j);
        s_busy.store(false);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t fetchChain(const FetchRequest &req, FetchDone done, void *ctx)
{
    if (s_worker == nullptr || xTaskGetCurrentTaskHandle() != s_worker) return ESP_ERR_INVALID_STATE;
    if (s_chained != nullptr) return ESP_ERR_INVALID_STATE;
    Job *j = newJob(req, done, ctx);
    if (!j) return ESP_ERR_NO_MEM;
    s_chained = j;
    return ESP_OK;
}

bool fetchBusy() { return s_busy.load(); }

uint32_t fetchLastStackFree() { return s_stackFree.load(); }

}  // namespace hb::net
