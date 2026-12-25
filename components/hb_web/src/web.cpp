// Platform: the HTTP server for Web access (docs/apps/web.md). The rules are
// web_rules.cpp (pure, host-tested); this file is the glue to esp_http_server,
// hb_store and hb_settings.
//
// esp_http_server runs every handler on its one task, one request at a time:
// during an upload other requests wait (R9). Its scratch buffer (32 KB) is in
// PSRAM and exists only while the server runs.

#include "hb_web.h"

#include <atomic>
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hb_alerts.h"
#include "hb_net.h"
#include "hb_pin_policy.h"
#include "hb_settings.h"
#include "hb_store.h"
#include "hb_web_call.h"

extern const char kPageStart[] asm("_binary_web_page_gz_start");
extern const char kPageEnd[] asm("_binary_web_page_gz_end");

namespace hb::web {

static const char *TAG = "web";

constexpr size_t kBuf = 32 * 1024;            // one piece of an upload or download (R3)
constexpr uint64_t kSpareBytes = 1024 * 1024;  // R4: the card keeps 1 MB free
constexpr int kMaxTimeouts = 6;                // 6 x recv_wait_timeout (5 s): the browser has gone
constexpr const char *kCodeKey = "web_code";   // NVS blob (D2)
// Measured, docs/apps/web.md §10 (DECISIONS 2026-12-21 "Web access, as built").
constexpr size_t kStack = 4096;  // 2844 B used after every handler ran (2026-12-21)

constexpr size_t kDeskStack = 8192;  // the desk's handlers go through the stores and cJSON

struct Route {
    const char *uri;
    Method method;
    Handler fn;
    bool streamed;
};
static Route s_routes[kMaxRoutes];  // filled before the server first starts
static int s_routeCount = 0;
static const uint8_t *s_deskPage = nullptr;
static size_t s_deskPageLen = 0;
static std::atomic<Mode> s_wantMode{Mode::Files};
static Mode s_mode = Mode::Files;  // of the running server; set before it starts

static SemaphoreHandle_t s_mutex = nullptr;
static Status s_status;                 // under s_mutex
static char s_token[kTokenLen + 1];     // under s_mutex
static std::atomic<bool> s_want{false};
static std::atomic<bool> s_abort{false};  // stop asked: a running transfer ends at its next piece
static std::atomic<bool> s_running{false};
static httpd_handle_t s_server = nullptr;  // the tick hook's only
static uint8_t *s_buf = nullptr;           // PSRAM, while running; the server task's only
static hb::pin::Attempts s_tries;          // the server task's only

// Scratch for one request at a time (the server task only).
static char s_query[600];
static char s_rel[kMaxPath];
static char s_abs[kMaxPath];
static char s_hdr[512];

template <class F>
static void update(F &&f)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    f(s_status);
    xSemaphoreGive(s_mutex);
}

static void noteStack()
{
    const uint32_t free = (uint32_t)uxTaskGetStackHighWaterMark(nullptr);
    update([&](Status &s) {
        if (s.stackFree == 0 || free < s.stackFree) s.stackFree = free;
    });
}

static void newToken()
{
    uint8_t r[kTokenLen / 2];
    esp_fill_random(r, sizeof r);
    char t[kTokenLen + 1];
    for (size_t i = 0; i < sizeof r; ++i) snprintf(t + 2 * i, 3, "%02x", r[i]);
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    memcpy(s_token, t, sizeof t);
    s_status.signedIn = false;
    xSemaphoreGive(s_mutex);
}

// ---- replies -------------------------------------------------------------------

static esp_err_t sendJson(httpd_req_t *r, const char *status, const char *json)
{
    httpd_resp_set_status(r, status);
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_sendstr(r, json);
}

// An error the page shows as it is. Returns ESP_FAIL when the request still
// has a body we will not read (the socket is closed then; httpd would read
// and drop the whole body otherwise).
static esp_err_t fail(httpd_req_t *r, const char *status, const char *message, bool bodyLeft = false)
{
    char json[160];
    size_t at = 0;
    strcpy(json, "{\"error\":\"");
    at = strlen(json);
    jsonEscape(message, json, sizeof json - 3, &at);
    strcpy(json + at, "\"}");
    sendJson(r, status, json);
    noteStack();
    return bodyLeft ? ESP_FAIL : ESP_OK;
}

static bool authorised(httpd_req_t *r)
{
    if (httpd_req_get_hdr_value_str(r, "Cookie", s_hdr, sizeof s_hdr) != ESP_OK) return false;
    char v[kTokenLen + 1];
    if (!cookieValue(s_hdr, kCookie, v, sizeof v)) return false;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const bool ok = sameSecret(v, s_token);
    xSemaphoreGive(s_mutex);
    return ok;
}

// Another website open in the same browser cannot send this header without
// asking first, and we never answer such a question (web-apps.md R1).
static bool ourPage(httpd_req_t *r)
{
    char v[4];
    return httpd_req_get_hdr_value_str(r, "X-HB", v, sizeof v) == ESP_OK && strcmp(v, "1") == 0;
}

static bool queryArg(httpd_req_t *r, const char *key, char *out, size_t outLen)
{
    const size_t n = httpd_req_get_url_query_len(r);
    if (n == 0 || n >= sizeof s_query) return false;
    if (httpd_req_get_url_query_str(r, s_query, sizeof s_query) != ESP_OK) return false;
    return queryValue(s_query, key, out, outLen);
}

// The request's ?path= as an absolute path under /sd/Home (R1, R2) in s_abs.
// `homeIfAbsent`: no path means Home itself (the list).
static bool pathArg(httpd_req_t *r, bool homeIfAbsent)
{
    if (!queryArg(r, "path", s_rel, sizeof s_rel)) {
        if (!homeIfAbsent) return false;
        s_rel[0] = '\0';
    }
    return homePath(s_rel, s_abs, sizeof s_abs);
}

static bool flagArg(httpd_req_t *r, const char *key)
{
    char v[4];
    return queryArg(r, key, v, sizeof v) && strcmp(v, "1") == 0;
}

static const char *baseName(const char *path)
{
    const char *s = strrchr(path, '/');
    return s != nullptr ? s + 1 : path;
}

// ---- handlers ------------------------------------------------------------------

static esp_err_t pageGet(httpd_req_t *r)
{
    // "/files" is always the file page; "/" the desk's while it is the desk.
    const bool desk = s_mode == Mode::Desk && strncmp(r->uri, "/files", 6) != 0 && s_deskPage != nullptr;
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "Content-Encoding", "gzip");  // stored so (tools/webpage.py)
    const esp_err_t e = desk ? httpd_resp_send(r, (const char *)s_deskPage, (ssize_t)s_deskPageLen)
                             : httpd_resp_send(r, kPageStart, (ssize_t)(kPageEnd - kPageStart));
    noteStack();
    return e;
}

static esp_err_t infoGet(httpd_req_t *r)
{
    const bool auth = authorised(r);
    uint64_t free = 0;
    const bool card = hb::store::available() && hb::store::freeBytes(&free) == ESP_OK;
    char json[96];
    snprintf(json, sizeof json, "{\"auth\":%s,\"desk\":%s,\"card\":%s,\"free\":%llu}", auth ? "true" : "false",
             s_mode == Mode::Desk ? "true" : "false",
             card ? "true" : "false", auth ? (unsigned long long)free : 0ULL);
    sendJson(r, "200 OK", json);
    noteStack();
    return ESP_OK;
}

static esp_err_t loginPost(httpd_req_t *r)
{
    const int64_t nowMs = esp_timer_get_time() / 1000;
    if (!s_tries.canTry(nowMs)) {
        char msg[64];
        snprintf(msg, sizeof msg, "Too many wrong codes - wait %d s", (int)((s_tries.waitLeftMs(nowMs) + 999) / 1000));
        return fail(r, "429 Too Many Requests", msg, r->content_len > 0);
    }
    char body[40];
    if (r->content_len >= sizeof body) return fail(r, "400 Bad Request", "Bad request", true);
    size_t got = 0;
    while (got < r->content_len) {
        const int n = httpd_req_recv(r, body + got, r->content_len - got);
        if (n <= 0) return ESP_FAIL;
        got += (size_t)n;
    }
    body[got] = '\0';
    char code[kCodeLen + 2];
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    char want[kCodeLen + 1];
    memcpy(want, s_status.code, sizeof want);
    xSemaphoreGive(s_mutex);
    if (!queryValue(body, "code", code, sizeof code) || !sameSecret(code, want)) {
        s_tries.failed(nowMs);
        if (s_tries.canTry(nowMs)) ESP_LOGW(TAG, "wrong code (%d in a row)", s_tries.failures());
        else ESP_LOGW(TAG, "wrong code: logins refused for %d s", (int)(hb::pin::kWaitMs / 1000));
        return fail(r, "401 Unauthorized", "Wrong code");
    }
    s_tries.succeeded();
    char cookie[96];
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    snprintf(cookie, sizeof cookie, "%s=%s; Path=/; HttpOnly; SameSite=Strict", kCookie, s_token);
    xSemaphoreGive(s_mutex);
    httpd_resp_set_hdr(r, "Set-Cookie", cookie);
    sendJson(r, "200 OK", "{\"ok\":true}");
    update([](Status &s) { s.signedIn = true; });
    ESP_LOGI(TAG, "a browser signed in");
    noteStack();
    return ESP_OK;
}

struct ListCtx {
    httpd_req_t *r;
    size_t at;
    bool first;
    bool ok;
};

static void flushList(ListCtx &c)
{
    if (c.ok && c.at > 0 && httpd_resp_send_chunk(c.r, (const char *)s_buf, (ssize_t)c.at) != ESP_OK) c.ok = false;
    c.at = 0;
}

static void listEntry(const hb::store::DirEntry &e, void *p)
{
    ListCtx &c = *static_cast<ListCtx *>(p);
    if (!c.ok || e.name[0] == '.') return;  // dot files are not served (R1)
    char *out = (char *)s_buf;
    if (c.at > kBuf - 1024) flushList(c);
    size_t at = c.at;
    at += (size_t)snprintf(out + at, kBuf - at, "%s{\"n\":\"", c.first ? "" : ",");
    if (!jsonEscape(e.name, out, kBuf - 128, &at)) return;  // a 255-byte name fits in 1024 escaped ×4
    // "h": a home folder apps use, never deleted (R8); the page offers no Delete.
    char full[kMaxPath];
    const bool home = e.dir && snprintf(full, sizeof full, "%s/%s", s_abs, e.name) < (int)sizeof full &&
                      hb::store::homeFolder(full);
    at += (size_t)snprintf(out + at, kBuf - at, "\",\"d\":%d,\"h\":%d,\"s\":%lu,\"t\":%lld}", e.dir ? 1 : 0,
                           home ? 1 : 0, (unsigned long)e.size, (long long)e.mtime);
    c.at = at;
    c.first = false;
}

static esp_err_t listGet(httpd_req_t *r)
{
    if (!authorised(r)) return fail(r, "401 Unauthorized", "Enter the code");
    if (!hb::store::available()) return fail(r, "503 Service Unavailable", "No card");
    if (!pathArg(r, true)) return fail(r, "400 Bad Request", "Not a path under Home");
    hb::store::DirEntry st;
    if (hb::store::statPath(s_abs, &st) != ESP_OK || !st.dir) return fail(r, "404 Not Found", "No such folder");
    uint64_t free = 0;
    hb::store::freeBytes(&free);
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    ListCtx c{r, 0, true, true};
    char *out = (char *)s_buf;
    c.at = (size_t)snprintf(out, kBuf, "{\"free\":%llu,\"entries\":[", (unsigned long long)free);
    hb::store::listDir(s_abs, listEntry, &c);
    if (c.ok) {
        c.at += (size_t)snprintf(out + c.at, kBuf - c.at, "]}");
        flushList(c);
    }
    httpd_resp_send_chunk(r, nullptr, 0);
    noteStack();
    return c.ok ? ESP_OK : ESP_FAIL;
}

static esp_err_t fileGet(httpd_req_t *r)
{
    if (!authorised(r)) return fail(r, "401 Unauthorized", "Enter the code");
    if (!hb::store::available()) return fail(r, "503 Service Unavailable", "No card");
    if (!pathArg(r, false)) return fail(r, "400 Bad Request", "Not a path under Home");
    uint64_t size = 0;
    hb::store::ReadFile *f = hb::store::openRead(s_abs, &size);
    if (f == nullptr) return fail(r, "404 Not Found", "No such file");
    httpd_resp_set_type(r, "application/octet-stream");
    bool ok = true;
    for (uint64_t off = 0; ok && off < size;) {
        const size_t n = size - off < kBuf ? (size_t)(size - off) : kBuf;
        ok = !s_abort && hb::store::readAt(f, off, s_buf, n) == ESP_OK &&
             httpd_resp_send_chunk(r, (const char *)s_buf, (ssize_t)n) == ESP_OK;
        off += n;
    }
    hb::store::closeRead(f);
    if (ok) httpd_resp_send_chunk(r, nullptr, 0);
    noteStack();
    return ok ? ESP_OK : ESP_FAIL;
}

static esp_err_t uploadFailed(httpd_req_t *r, hb::store::WriteFile *w, const char *why)
{
    hb::store::abortWrite(w);
    ESP_LOGE(TAG, "upload %s failed: %s", s_abs, why);
    update([&](Status &s) {
        s.uploading = false;
        snprintf(s.lastError, sizeof s.lastError, "%.24s: %.36s", baseName(s_abs), why);
    });
    return fail(r, "500 Internal Server Error", why, true);
}

static esp_err_t filePut(httpd_req_t *r)
{
    const bool body = r->content_len > 0;
    if (!authorised(r)) return fail(r, "401 Unauthorized", "Enter the code", body);
    if (!ourPage(r)) return fail(r, "403 Forbidden", "Not from the Tab5's own page", body);
    if (!hb::store::available()) return fail(r, "503 Service Unavailable", "No card", body);
    if (!pathArg(r, false) || hb::store::homeFolder(s_abs))
        return fail(r, "400 Bad Request", "Not a file name under Home", body);
    const bool replace = flagArg(r, "replace");
    const size_t len = r->content_len;
    hb::store::DirEntry st;
    if (hb::store::statPath(s_abs, &st) == ESP_OK) {
        if (st.dir) return fail(r, "409 Conflict", "A folder has that name", body);
        if (!replace) return fail(r, "409 Conflict", "A file has that name", body);
    }
    {
        char parent[kMaxPath];
        memcpy(parent, s_abs, sizeof parent);
        *strrchr(parent, '/') = '\0';
        if (hb::store::statPath(parent, &st) != ESP_OK || !st.dir) return fail(r, "404 Not Found", "No such folder", body);
    }
    uint64_t free = 0;
    if (hb::store::freeBytes(&free) != ESP_OK || (uint64_t)len + kSpareBytes > free)
        return fail(r, "507 Insufficient Storage", "Not enough space on the card", body);

    hb::store::WriteFile *w = hb::store::openWrite(s_abs);
    if (w == nullptr) return fail(r, "500 Internal Server Error", "Cannot write on the card", body);
    update([&](Status &s) {
        s.uploading = true;
        snprintf(s.file, sizeof s.file, "%.60s", baseName(s_abs));
        s.done = 0;
        s.total = len;
        s.kbps = 0;
        s.lastError[0] = '\0';
    });
    ESP_LOGI(TAG, "upload %s: %u bytes%s", s_abs, (unsigned)len, replace ? " (replace)" : "");
    const int64_t t0 = esp_timer_get_time();
    size_t got = 0, fill = 0;
    uint32_t crc = 0;
    int timeouts = 0;
    int64_t writeUs = 0;  // of the whole, the time spent writing the card
    while (got < len) {
        if (s_abort) return uploadFailed(r, w, "the server was stopped");
        const size_t want = len - got < kBuf - fill ? len - got : kBuf - fill;
        const int n = httpd_req_recv(r, (char *)s_buf + fill, want);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > kMaxTimeouts) return uploadFailed(r, w, "the browser stopped sending");
            continue;
        }
        if (n <= 0) return uploadFailed(r, w, "the connection broke");
        timeouts = 0;
        crc = esp_rom_crc32_le(crc, s_buf + fill, (uint32_t)n);
        fill += (size_t)n;
        got += (size_t)n;
        if (fill == kBuf || got == len) {
            const int64_t w0 = esp_timer_get_time();
            if (hb::store::writeChunk(w, s_buf, fill) != ESP_OK) return uploadFailed(r, w, "the card write failed");
            writeUs += esp_timer_get_time() - w0;
            fill = 0;
            const int64_t us = esp_timer_get_time() - t0;
            update([&](Status &s) {
                s.done = got;
                s.kbps = us > 0 ? (uint32_t)((int64_t)got * 1000 / us) : 0;
            });
        }
    }
    const esp_err_t c = hb::store::commitWrite(w, replace);
    const int64_t us = esp_timer_get_time() - t0;
    const uint32_t kbps = us > 0 ? (uint32_t)((int64_t)len * 1000 / us) : 0;
    if (c != ESP_OK) {
        const char *why = c == ESP_ERR_INVALID_STATE ? "A file has that name" : "Could not finish the file (in use?)";
        ESP_LOGE(TAG, "upload %s: commit failed: %s", s_abs, esp_err_to_name(c));
        update([&](Status &s) {
            s.uploading = false;
            snprintf(s.lastError, sizeof s.lastError, "%.24s: %.36s", baseName(s_abs), why);
        });
        return fail(r, c == ESP_ERR_INVALID_STATE ? "409 Conflict" : "500 Internal Server Error", why);
    }
    ESP_LOGI(TAG, "upload ok %s (%u bytes, %lld ms of which card %lld ms, %u KB/s, crc32 %08lx, internal min free %u B)",
             s_abs, (unsigned)len, (long long)(us / 1000), (long long)(writeUs / 1000), (unsigned)kbps,
             (unsigned long)crc, (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    update([&](Status &s) {
        s.uploading = false;
        s.done = len;
        s.kbps = kbps;
        snprintf(s.lastResult, sizeof s.lastResult, "%.48s: %u KB in %u s", baseName(s_abs), (unsigned)(len / 1024),
                 (unsigned)(us / 1000000));
    });
    char json[96];
    snprintf(json, sizeof json, "{\"size\":%u,\"crc\":\"%08lx\",\"ms\":%lld}", (unsigned)len, (unsigned long)crc,
             (long long)(us / 1000));
    sendJson(r, "200 OK", json);
    noteStack();
    return ESP_OK;
}

static esp_err_t fileDelete(httpd_req_t *r)
{
    if (!authorised(r)) return fail(r, "401 Unauthorized", "Enter the code");
    if (!ourPage(r)) return fail(r, "403 Forbidden", "Not from the Tab5's own page", false);
    if (!hb::store::available()) return fail(r, "503 Service Unavailable", "No card");
    if (!pathArg(r, false)) return fail(r, "400 Bad Request", "Not a path under Home");
    if (hb::store::homeFolder(s_abs)) return fail(r, "403 Forbidden", "A home folder apps use - it cannot be deleted");
    hb::store::DirEntry st;
    if (hb::store::statPath(s_abs, &st) != ESP_OK) return fail(r, "404 Not Found", "Not there");
    const esp_err_t e = st.dir ? hb::store::removeDir(s_abs) : hb::store::removeFile(s_abs);
    if (e == ESP_ERR_INVALID_STATE) return fail(r, "409 Conflict", "The folder is not empty");
    if (e != ESP_OK) return fail(r, "500 Internal Server Error", "Could not delete it");
    ESP_LOGI(TAG, "deleted %s", s_abs);
    sendJson(r, "200 OK", "{\"ok\":true}");
    noteStack();
    return ESP_OK;
}

static esp_err_t mkdirPost(httpd_req_t *r)
{
    if (!authorised(r)) return fail(r, "401 Unauthorized", "Enter the code", r->content_len > 0);
    if (!ourPage(r)) return fail(r, "403 Forbidden", "Not from the Tab5's own page", r->content_len > 0);
    if (!hb::store::available()) return fail(r, "503 Service Unavailable", "No card", r->content_len > 0);
    if (!pathArg(r, false) || strcmp(s_abs, hb::store::kHome) == 0)
        return fail(r, "400 Bad Request", "Not a folder name", r->content_len > 0);
    hb::store::DirEntry st;
    if (hb::store::statPath(s_abs, &st) == ESP_OK) return fail(r, "409 Conflict", "That name is taken", r->content_len > 0);
    if (hb::store::makeDirs(s_abs) != ESP_OK) return fail(r, "500 Internal Server Error", "Could not make it", r->content_len > 0);
    sendJson(r, "200 OK", "{\"ok\":true}");
    noteStack();
    return ESP_OK;
}

// ---- the desk's routes (hb_web_call.h) ----------------------------------------------

// Every browser signs in again.
static esp_err_t lockPost(httpd_req_t *r)
{
    if (!authorised(r)) return fail(r, "401 Unauthorized", "Enter the code", r->content_len > 0);
    if (!ourPage(r)) return fail(r, "403 Forbidden", "Not from the Tab5's own page", r->content_len > 0);
    newToken();
    return sendJson(r, "200 OK", "{\"ok\":true}");
}

static esp_err_t routed(httpd_req_t *r)
{
    const Route &route = *static_cast<const Route *>(r->user_ctx);
    const bool body = r->content_len > 0;
    if (!authorised(r)) return fail(r, "401 Unauthorized", "Enter the code", body);
    if (route.method != Method::Get && !ourPage(r))
        return fail(r, "403 Forbidden", "Not from the Tab5's own page", body);
    Call c;
    c.req = r;
    c.left = r->content_len;
    char *buf = nullptr;
    if (!route.streamed) {
        if (r->content_len > kMaxBody) return fail(r, "413 Content Too Large", "Too long to save", true);
        buf = static_cast<char *>(heap_caps_malloc(r->content_len + 1, MALLOC_CAP_SPIRAM));
        if (buf == nullptr) return fail(r, "500 Internal Server Error", "Out of memory", body);
        size_t got = 0;
        int n = 1;
        while (got < r->content_len && (n = c.receive(buf + got, r->content_len - got)) > 0) got += (size_t)n;
        if (got < r->content_len) {
            heap_caps_free(buf);
            return ESP_FAIL;
        }
        buf[got] = '\0';
        c.body = buf;
        c.length = got;
    }
    route.fn(c);
    heap_caps_free(buf);
    noteStack();
    return c.failed || c.left > 0 ? ESP_FAIL : ESP_OK;
}

bool Call::arg(const char *key, char *out, size_t outLen) { return queryArg(req, key, out, outLen); }

void Call::json(const char *text, size_t len)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (httpd_resp_send(req, text, (ssize_t)len) != ESP_OK) failed = true;
}

void Call::error(const char *status, const char *message) { fail(req, status, message); }

void Call::begin(const char *type, const char *fileName)
{
    httpd_resp_set_type(req, type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (fileName != nullptr) {  // s_hdr lives until the first piece is sent
        snprintf(s_hdr, sizeof s_hdr, "attachment; filename=\"%.100s\"", fileName);
        httpd_resp_set_hdr(req, "Content-Disposition", s_hdr);
    }
}

bool Call::send(const void *data, size_t len)
{
    if (len == 0) return !failed;
    if (failed || s_abort || httpd_resp_send_chunk(req, static_cast<const char *>(data), (ssize_t)len) != ESP_OK)
        failed = true;
    return !failed;
}

void Call::end()
{
    if (!failed && httpd_resp_send_chunk(req, nullptr, 0) != ESP_OK) failed = true;
}

int Call::receive(void *buf, size_t len)
{
    if (left == 0) return 0;
    if (len > left) len = left;
    for (int i = 0; i <= kMaxTimeouts && !s_abort; ++i) {
        const int n = httpd_req_recv(req, static_cast<char *>(buf), len);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) break;
        left -= (size_t)n;
        return n;
    }
    failed = true;
    return -1;
}

bool addRoute(const char *uri, Method m, Handler fn, bool streamed)
{
    if (s_routeCount == kMaxRoutes) {
        ESP_LOGE(TAG, "route table full: %s", uri);
        return false;
    }
    s_routes[s_routeCount++] = {uri, m, fn, streamed};
    return true;
}

void setDeskPage(const uint8_t *gz, size_t len)
{
    s_deskPage = gz;
    s_deskPageLen = len;
}

// ---- start and stop, on the hb_alerts tick ------------------------------------------

static void startServer()
{
    s_buf = static_cast<uint8_t *>(heap_caps_aligned_alloc(64, kBuf, MALLOC_CAP_SPIRAM));
    if (s_buf == nullptr) {
        s_want = false;
        update([](Status &s) {
            s.state = State::Failed;
            snprintf(s.lastError, sizeof s.lastError, "No memory for the server");
        });
        return;
    }
    newToken();
    s_tries.succeeded();
    s_abort = false;
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    s_mode = s_wantMode;
    const bool desk = s_mode == Mode::Desk;
    c.stack_size = desk ? kDeskStack : kStack;
    c.task_priority = 3;  // waits on the socket and the card (AGENTS.md §5)
    c.max_open_sockets = 4;
    c.lru_purge_enable = true;
    c.recv_wait_timeout = 5;
    c.send_wait_timeout = 10;
    c.max_uri_handlers = (uint16_t)(10 + (desk ? s_routeCount : 0));
    const esp_err_t e = httpd_start(&s_server, &c);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start: %s", esp_err_to_name(e));
        heap_caps_free(s_buf);
        s_buf = nullptr;
        s_server = nullptr;
        s_want = false;
        update([&](Status &s) {
            s.state = State::Failed;
            snprintf(s.lastError, sizeof s.lastError, "Could not start: %s", esp_err_to_name(e));
        });
        return;
    }
    static const httpd_uri_t kUris[] = {
        {"/", HTTP_GET, pageGet, nullptr},
        {"/api/info", HTTP_GET, infoGet, nullptr},
        {"/api/login", HTTP_POST, loginPost, nullptr},
        {"/api/list", HTTP_GET, listGet, nullptr},
        {"/api/file", HTTP_GET, fileGet, nullptr},
        {"/api/file", HTTP_PUT, filePut, nullptr},
        {"/api/file", HTTP_DELETE, fileDelete, nullptr},
        {"/api/mkdir", HTTP_POST, mkdirPost, nullptr},
        {"/files", HTTP_GET, pageGet, nullptr},
        {"/api/lock", HTTP_POST, lockPost, nullptr},
    };
    for (const httpd_uri_t &u : kUris)
        if (httpd_register_uri_handler(s_server, &u) != ESP_OK) ESP_LOGE(TAG, "handler %s not registered", u.uri);
    for (int i = 0; desk && i < s_routeCount; ++i) {
        static const httpd_method_t kMethods[] = {HTTP_GET, HTTP_POST, HTTP_PUT};
        const httpd_uri_t u = {s_routes[i].uri, kMethods[(int)s_routes[i].method], routed, &s_routes[i]};
        if (httpd_register_uri_handler(s_server, &u) != ESP_OK) ESP_LOGE(TAG, "handler %s not registered", u.uri);
    }
    s_running = true;
    update([](Status &s) {
        s.state = State::Running;
        s.mode = s_mode;
        s.lastError[0] = '\0';
        s.stackFree = 0;
    });
    const hb::net::Status n = hb::net::status();
    ESP_LOGI(TAG, "%s on http://%s/ (stack %u B, internal free %u B)", desk ? "Web desk" : "Web access",
             n.ip[0] ? n.ip : "(no address yet)", (unsigned)c.stack_size, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

static void stopServer()
{
    s_abort = true;
    httpd_stop(s_server);
    s_server = nullptr;
    s_running = false;
    s_abort = false;
    heap_caps_free(s_buf);
    s_buf = nullptr;
    uint32_t stackFree = 0;
    update([&](Status &s) {
        s.state = State::Stopped;
        s.uploading = false;
        s.signedIn = false;
        stackFree = s.stackFree;
    });
    ESP_LOGI(TAG, "stopped (least stack free %u B, internal free %u B)", (unsigned)stackFree,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

static void tick(int64_t)
{
    const bool want = s_want;
    if (want && s_server == nullptr) startServer();
    else if (!want && s_server != nullptr) stopServer();
    else if (want && s_mode != s_wantMode) {
        stopServer();
        startServer();
    }
}

// ---- the public functions -----------------------------------------------------------

void init()
{
    s_mutex = xSemaphoreCreateMutex();
    char code[kCodeLen + 1] = {};
    size_t len = kCodeLen;
    if (hb::settings::getBlob(kCodeKey, code, &len) != ESP_OK || len != kCodeLen || !validCode(code)) {
        makeCode(esp_random(), code);
        if (hb::settings::setBlob(kCodeKey, code, kCodeLen) != ESP_OK) ESP_LOGW(TAG, "code not saved (NVS)");
    }
    memcpy(s_status.code, code, sizeof code);
    if (!hb::alerts::addTickHook(tick)) ESP_LOGE(TAG, "tick hook table full: Web access cannot start");
}

void requestStart(Mode m)
{
    s_wantMode = m;
    s_want = true;
    hb::alerts::wake();
}

void requestStop()
{
    s_want = false;
    s_abort = true;  // a running transfer ends at its next piece; the tick clears it
    hb::alerts::wake();
}

Status status()
{
    Status out;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    out = s_status;
    xSemaphoreGive(s_mutex);
    out.wanted = s_want;
    const hb::net::Status n = hb::net::status();
    out.connected = (n.state == hb::net::State::Connected || n.state == hb::net::State::Hotspot) && n.ip[0] != '\0';
    memcpy(out.ip, n.ip, sizeof out.ip);
    return out;
}

void newCode()
{
    char code[kCodeLen + 1];
    makeCode(esp_random(), code);
    if (hb::settings::setBlob(kCodeKey, code, kCodeLen) != ESP_OK) ESP_LOGW(TAG, "code not saved (NVS)");
    update([&](Status &s) { memcpy(s.code, code, sizeof code); });
    newToken();  // browsers signed in with the old code must sign in again
}

bool deskWanted() { return s_want && s_wantMode == Mode::Desk; }

const char *statusMark() { return s_running ? "WEB" : nullptr; }

}  // namespace hb::web
