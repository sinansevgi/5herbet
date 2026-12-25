#pragma once

// The fetcher's pure rules (docs/apps/feeds.md R8, R9; LESSONS 50): which
// addresses it accepts, where a redirect goes, what a status means, and
// whether a body arrived whole. Host-tested; fetch.cpp is the glue.

#include <cstddef>
#include <cstdint>

namespace hb::net {

constexpr int kMaxRedirects = 5;
constexpr size_t kMaxUrlLen = 1023;

// A typed address made fetchable: trimmed, "https://" put in front when it
// has no scheme. Only http and https; a host is required. False: not an
// address we can fetch.
bool normalizeUrl(const char *typed, char *out, size_t outLen);

// Location (absolute, "//host/…", "/path" or "relative") against the URL it
// came from. Fragments are dropped. False: not usable (empty, another scheme,
// too long).
bool resolveUrl(const char *base, const char *location, char *out, size_t outLen);

enum class HttpClass : uint8_t {
    Ok,                  // 200 (and other 2xx)
    NotModified,         // 304
    RedirectPermanent,   // 301, 308: the stored address follows it (R8)
    RedirectTemporary,   // 302, 303, 307
    Error,               // everything else
};
HttpClass classify(int httpStatus);

// Did the whole body arrive (LESSONS 50: checked two ways)?
// contentLength < 0: not given (chunked); then the transport's own "complete"
// flag decides. A read error is never whole.
bool bodyWhole(int64_t contentLength, size_t received, bool readError, bool transportComplete);

}  // namespace hb::net
