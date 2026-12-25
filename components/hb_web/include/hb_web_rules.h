#pragma once

// Web access's pure rules (docs/apps/web.md §7): which paths a browser may
// name, how a query and a cookie are read, the access code, and JSON text.
// Host-tested (tests/test_web.cpp); web.cpp is the glue.

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace hb::web {

constexpr size_t kMaxPath = 256;     // a whole path under /sd/Home, with its NUL
constexpr size_t kCodeLen = 6;       // the access code: 6 digits (D2)
constexpr size_t kTokenLen = 32;     // the cookie: 128 random bits as hex
constexpr const char *kCookie = "hb";

// Percent-decoding of a URL part. `plusIsSpace` for query values. False on a
// bad or cut escape, an encoded NUL, or when `out` is too small.
bool percentDecode(std::string_view in, char *out, size_t outLen, bool plusIsSpace);

// The decoded value of `key` in "a=1&b=x%20y". False when absent or invalid.
// A key without '=' has the value "".
bool queryValue(std::string_view query, std::string_view key, char *out, size_t outLen);

// R1, R2: a decoded path relative to /sd/Home made absolute in `out`. Every
// component must be a valid name (hb::store::validName), not start with '.',
// and not end in ".tmp" (any case). Empty components ("a//b", a leading or
// trailing '/') are dropped; an empty path is /sd/Home itself.
bool homePath(std::string_view rel, char *out, size_t outLen);

// The value of cookie `name` in a Cookie header ("a=1; hb=xyz").
bool cookieValue(std::string_view header, std::string_view name, char *out, size_t outLen);

// Six ASCII digits.
bool validCode(std::string_view code);
// A code from a random number: six digits, zeros kept ("004211").
void makeCode(uint32_t random, char out[kCodeLen + 1]);
// Compares two secrets without stopping at the first difference.
bool sameSecret(std::string_view a, std::string_view b);

// Appends `s` as the inside of a JSON string ("…" not included) to out
// (NUL-terminated, at `*at`). False when it does not fit; `*at` is left where
// it was then.
bool jsonEscape(std::string_view s, char *out, size_t outLen, size_t *at);

}  // namespace hb::web
