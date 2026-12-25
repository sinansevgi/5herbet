#pragma once

// hb_fetch — one HTTP(S) GET into memory, on the fetch worker (PROJECT.md
// §4.3: a task that exists only while a fetch runs). For feeds now, podcast
// downloads later (docs/apps/feeds.md §2, R7–R9; LESSONS 50).
//
// - Redirects followed by hand, at most kMaxRedirects; a permanent one is
//   reported so the caller can update the stored address (R8).
// - ETag / Last-Modified sent when given; a 304 is NotModified (R7).
// - The body is capped (R9) and checked two ways for an early end (LESSONS 50).
// - No network is a normal state (principle 6): NoNetwork, at once.
// - One fetch at a time: a second start while one runs is Busy.
//
// The body lives in PSRAM. done() runs on the worker, at idle priority (it may
// parse), and must copy what it keeps: the body is freed when it returns.

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "hb_fetch_rules.h"

namespace hb::net {

enum class FetchOutcome : uint8_t {
    Ok,
    NotModified,
    NoNetwork,
    BadUrl,
    TooManyRedirects,
    HttpError,   // a status other than 2xx / 304 / redirect: see httpStatus
    TooBig,      // over maxBytes (R9)
    Cut,         // the body ended early or a read failed
    Failed,      // could not connect, TLS, timeout: see error
    NoMemory,
};

const char *fetchOutcomeText(FetchOutcome o);  // a sentence for the user

struct FetchRequest {
    char url[kMaxUrlLen + 1] = {};
    char etag[128] = {};          // "" = none
    char lastModified[64] = {};   // "" = none
    size_t maxBytes = 2 * 1024 * 1024;
    uint32_t timeoutMs = 15000;   // per connection, for each read
    // An API call (FreshRSS, feeds.md §7a). postBody != nullptr makes it a
    // POST of an application/x-www-form-urlencoded body; the caller keeps the
    // body alive until done() has run. A POST does not follow redirects.
    const char *postBody = nullptr;
    size_t postLen = 0;
    char authorization[192] = {};  // "" = none; never logged
};

struct FetchResult {
    FetchOutcome outcome = FetchOutcome::Failed;
    int httpStatus = 0;
    char finalUrl[kMaxUrlLen + 1] = {};  // after redirects
    bool movedPermanently = false;       // every hop was 301 / 308: finalUrl is the new address
    int redirects = 0;
    char etag[128] = {};
    char lastModified[64] = {};
    char contentType[64] = {};
    const char *body = nullptr;  // terminated; valid only during done()
    size_t len = 0;
    uint32_t ms = 0;             // wall time of the whole fetch
    char error[64] = {};         // the transport's reason, for the log
};

using FetchDone = void (*)(void *ctx, const FetchResult &r);

// Starts the worker. ESP_OK: done() will be called exactly once.
// ESP_ERR_INVALID_STATE: a fetch is running (Busy). ESP_ERR_NO_MEM: no task.
esp_err_t fetchStart(const FetchRequest &req, FetchDone done, void *ctx);

// Only from inside done(): the same worker runs this fetch next (one task for
// a whole update run). ESP_ERR_INVALID_STATE anywhere else, or when one is
// already chained. done() of the chained fetch is called exactly once.
esp_err_t fetchChain(const FetchRequest &req, FetchDone done, void *ctx);

bool fetchBusy();

// Stack headroom of the last fetch worker, in bytes (measured at its end).
uint32_t fetchLastStackFree();

}  // namespace hb::net
