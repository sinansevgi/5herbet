// hb_fetch_rules.h — pure.
#include "hb_fetch_rules.h"

#include <cstdio>
#include <cstring>

namespace hb::net {
namespace {

char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

bool prefixCase(const char *s, const char *lit)
{
    for (; *lit; ++s, ++lit)
        if (lower(*s) != *lit) return false;
    return true;
}

// Length of "scheme://" when s starts with http:// or https:// (any case), else 0.
size_t httpScheme(const char *s)
{
    if (prefixCase(s, "https://")) return 8;
    if (prefixCase(s, "http://")) return 7;
    return 0;
}

bool hasOtherScheme(const char *s)
{
    // "word:" before any '/', '?' or '#' — mailto:, ftp://, javascript: …
    for (const char *p = s; *p && *p != '/' && *p != '?' && *p != '#'; ++p) {
        if (*p == ':') {
            // "host:8080/path" has digits after ':' — a port, not a scheme
            const char *q = p + 1;
            while (*q >= '0' && *q <= '9') ++q;
            return !(q > p + 1 && (*q == 0 || *q == '/'));
        }
    }
    return false;
}

bool put(char *out, size_t outLen, size_t *n, const char *s, size_t len)
{
    if (*n + len >= outLen) return false;
    memcpy(out + *n, s, len);
    *n += len;
    out[*n] = 0;
    return true;
}

// Copies s without its fragment and without spaces at the ends.
bool copyClean(const char *s, char *out, size_t outLen)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    size_t len = strcspn(s, "#");
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) --len;
    if (len == 0 || len >= outLen || len > kMaxUrlLen) return false;
    for (size_t i = 0; i < len; ++i)
        if ((unsigned char)s[i] < 0x20 || s[i] == ' ') return false;  // no spaces or controls inside
    memcpy(out, s, len);
    out[len] = 0;
    return true;
}

// The host part must be non-empty: "https://" + at least one character before '/', '?' or end.
bool hasHost(const char *url)
{
    const size_t sl = httpScheme(url);
    if (sl == 0) return false;
    const char *h = url + sl;
    return *h && *h != '/' && *h != '?' && *h != ':';
}

}  // namespace

bool normalizeUrl(const char *typed, char *out, size_t outLen)
{
    if (!typed || !out || outLen == 0) return false;
    char tmp[kMaxUrlLen + 1];
    if (!copyClean(typed, tmp, sizeof tmp)) return false;
    size_t n = 0;
    out[0] = 0;
    if (httpScheme(tmp) == 0) {
        if (hasOtherScheme(tmp) || tmp[0] == '/') return false;
        if (!put(out, outLen, &n, "https://", 8)) return false;
        if (!put(out, outLen, &n, tmp, strlen(tmp))) return false;
    } else {
        // the scheme in lower case
        const size_t sl = httpScheme(tmp);
        for (size_t i = 0; i < sl; ++i) tmp[i] = lower(tmp[i]);
        if (!put(out, outLen, &n, tmp, strlen(tmp))) return false;
    }
    if (n > kMaxUrlLen || !hasHost(out)) {
        out[0] = 0;
        return false;
    }
    return true;
}

bool resolveUrl(const char *base, const char *location, char *out, size_t outLen)
{
    if (!base || !location || !out || outLen == 0) return false;
    out[0] = 0;
    char loc[kMaxUrlLen + 1];
    if (!copyClean(location, loc, sizeof loc)) return false;
    const size_t bs = httpScheme(base);
    if (bs == 0) return false;
    size_t n = 0;
    bool ok;
    if (httpScheme(loc) > 0) {
        ok = put(out, outLen, &n, loc, strlen(loc));
        for (size_t i = 0; i < httpScheme(out); ++i) out[i] = lower(out[i]);
    } else if (hasOtherScheme(loc)) {
        return false;
    } else if (loc[0] == '/' && loc[1] == '/') {  // scheme-relative
        ok = put(out, outLen, &n, base, bs - 2) && put(out, outLen, &n, loc, strlen(loc));
    } else {
        // the base's origin: scheme://host[:port]
        const char *host = base + bs;
        const size_t hostLen = strcspn(host, "/?#");
        const char *path = host + hostLen;
        ok = put(out, outLen, &n, base, bs + hostLen);
        if (ok && loc[0] == '/') {
            ok = put(out, outLen, &n, loc, strlen(loc));
        } else if (ok && loc[0] == '?') {
            ok = put(out, outLen, &n, path, strcspn(path, "?#")) && put(out, outLen, &n, loc, strlen(loc));
        } else if (ok) {
            // relative: the base path up to its last '/', then loc; "./" and "../" folded
            const size_t pathLen = strcspn(path, "?#");
            size_t dir = 0;
            for (size_t i = 0; i < pathLen; ++i)
                if (path[i] == '/') dir = i + 1;
            char buf[kMaxUrlLen + 1];
            size_t bl = 0;
            if (dir == 0) buf[bl++] = '/';
            if (bl + dir + strlen(loc) + 1 > sizeof buf) return false;
            memcpy(buf + bl, path, dir);
            bl += dir;
            memcpy(buf + bl, loc, strlen(loc) + 1);
            // fold "." and ".." segments (a stack of segments)
            const char *query = buf + strcspn(buf, "?");
            struct Seg {
                const char *s;
                size_t n;
            };
            Seg segs[64];
            int ns = 0;
            bool trail = false;
            const char *p = buf + 1;  // buf starts with '/'
            for (;;) {
                const char *se = p;
                while (se < query && *se != '/') ++se;
                const size_t sl = (size_t)(se - p);
                const bool last = se >= query;
                if (sl == 1 && p[0] == '.') {
                    trail = true;
                } else if (sl == 2 && p[0] == '.' && p[1] == '.') {
                    if (ns > 0) --ns;
                    trail = true;
                } else if (sl == 0 && last) {
                    trail = true;
                } else {
                    if (ns >= 64) return false;
                    segs[ns++] = Seg{p, sl};
                    trail = false;
                }
                if (last) break;
                p = se + 1;
            }
            char outPath[kMaxUrlLen + 1];
            size_t ol = 0;
            for (int i = 0; i < ns; ++i) {
                if (ol + 1 + segs[i].n >= sizeof outPath) return false;
                outPath[ol++] = '/';
                memcpy(outPath + ol, segs[i].s, segs[i].n);
                ol += segs[i].n;
            }
            if (ns == 0 || trail) outPath[ol++] = '/';
            ok = put(out, outLen, &n, outPath, ol) && put(out, outLen, &n, query, strlen(query));
        }
    }
    if (!ok || n > kMaxUrlLen || !hasHost(out)) {
        out[0] = 0;
        return false;
    }
    return true;
}

HttpClass classify(int s)
{
    if (s >= 200 && s < 300) return HttpClass::Ok;
    if (s == 304) return HttpClass::NotModified;
    if (s == 301 || s == 308) return HttpClass::RedirectPermanent;
    if (s == 302 || s == 303 || s == 307) return HttpClass::RedirectTemporary;
    return HttpClass::Error;
}

bool bodyWhole(int64_t contentLength, size_t received, bool readError, bool transportComplete)
{
    if (readError) return false;
    if (contentLength >= 0) return (int64_t)received == contentLength;
    return transportComplete;
}

}  // namespace hb::net
