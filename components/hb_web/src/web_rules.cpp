// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_web_rules.h"

#include <cstdio>
#include <cstring>

#include "hb_store_names.h"

namespace hb::web {

static int hexValue(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool percentDecode(std::string_view in, char *out, size_t outLen, bool plusIsSpace)
{
    if (outLen == 0) return false;
    size_t n = 0;
    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];
        if (c == '%') {
            if (i + 2 >= in.size()) return false;  // a cut escape
            const int hi = hexValue(in[i + 1]), lo = hexValue(in[i + 2]);
            if (hi < 0 || lo < 0) return false;
            c = (char)(hi * 16 + lo);
            if (c == '\0') return false;
            i += 2;
        } else if (c == '+' && plusIsSpace) {
            c = ' ';
        } else if (c == '\0') {
            return false;
        }
        if (n + 1 >= outLen) return false;
        out[n++] = c;
    }
    out[n] = '\0';
    return true;
}

bool queryValue(std::string_view q, std::string_view key, char *out, size_t outLen)
{
    while (!q.empty()) {
        const size_t amp = q.find('&');
        const std::string_view pair = q.substr(0, amp);
        const size_t eq = pair.find('=');
        const std::string_view k = pair.substr(0, eq);
        if (k == key) {
            const std::string_view v = eq == std::string_view::npos ? std::string_view() : pair.substr(eq + 1);
            return percentDecode(v, out, outLen, true);
        }
        if (amp == std::string_view::npos) break;
        q.remove_prefix(amp + 1);
    }
    return false;
}

static bool endsWithTmp(std::string_view s)
{
    if (s.size() < 4) return false;
    const std::string_view e = s.substr(s.size() - 4);
    return e[0] == '.' && (e[1] | 0x20) == 't' && (e[2] | 0x20) == 'm' && (e[3] | 0x20) == 'p';
}

bool homePath(std::string_view rel, char *out, size_t outLen)
{
    const size_t homeLen = strlen(hb::store::kHome);
    if (outLen <= homeLen) return false;
    memcpy(out, hb::store::kHome, homeLen);
    size_t n = homeLen;
    while (!rel.empty()) {
        const size_t slash = rel.find('/');
        const std::string_view part = rel.substr(0, slash);
        rel = slash == std::string_view::npos ? std::string_view() : rel.substr(slash + 1);
        if (part.empty()) continue;
        if (!hb::store::validName(part) || part.front() == '.' || endsWithTmp(part)) return false;
        if (n + 1 + part.size() + 1 > outLen) return false;
        out[n++] = '/';
        memcpy(out + n, part.data(), part.size());
        n += part.size();
    }
    out[n] = '\0';
    return true;
}

bool cookieValue(std::string_view h, std::string_view name, char *out, size_t outLen)
{
    while (!h.empty()) {
        const size_t semi = h.find(';');
        std::string_view pair = h.substr(0, semi);
        while (!pair.empty() && pair.front() == ' ') pair.remove_prefix(1);
        const size_t eq = pair.find('=');
        if (eq != std::string_view::npos && pair.substr(0, eq) == name) {
            std::string_view v = pair.substr(eq + 1);
            while (!v.empty() && v.back() == ' ') v.remove_suffix(1);
            if (v.size() + 1 > outLen) return false;
            memcpy(out, v.data(), v.size());
            out[v.size()] = '\0';
            return true;
        }
        if (semi == std::string_view::npos) break;
        h.remove_prefix(semi + 1);
    }
    return false;
}

bool validCode(std::string_view c)
{
    if (c.size() != kCodeLen) return false;
    for (char d : c)
        if (d < '0' || d > '9') return false;
    return true;
}

void makeCode(uint32_t random, char out[kCodeLen + 1])
{
    snprintf(out, kCodeLen + 1, "%06u", (unsigned)(random % 1000000u));
}

bool sameSecret(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (size_t i = 0; i < a.size(); ++i) diff |= (unsigned char)(a[i] ^ b[i]);
    return diff == 0;
}

bool jsonEscape(std::string_view s, char *out, size_t outLen, size_t *at)
{
    size_t n = *at;
    for (char c : s) {
        char esc[8];
        size_t len = 0;
        const unsigned char u = (unsigned char)c;
        if (c == '"' || c == '\\') {
            esc[0] = '\\';
            esc[1] = c;
            len = 2;
        } else if (u < 0x20) {
            len = (size_t)snprintf(esc, sizeof esc, "\\u%04x", (unsigned)u);
        } else {
            esc[0] = c;
            len = 1;
        }
        if (n + len + 1 > outLen) {
            if (*at < outLen) out[*at] = '\0';
            return false;
        }
        memcpy(out + n, esc, len);
        n += len;
    }
    out[n] = '\0';
    *at = n;
    return true;
}

}  // namespace hb::web
