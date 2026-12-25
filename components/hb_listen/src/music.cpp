// The Music folder's rules (hb_music.h). Pure.

#include "hb_music.h"

#include <cstdio>
#include <cstring>

namespace hb::listen::music {

namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }
bool digit(char c) { return c >= '0' && c <= '9'; }

bool endsWith(const char *s, const char *ext)
{
    const size_t n = strlen(s), e = strlen(ext);
    if (n <= e) return false;
    for (size_t i = 0; i < e; ++i)
        if (lower(s[n - e + i]) != ext[i]) return false;
    return true;
}

}  // namespace

bool playable(const char *name)
{
    return name[0] != '.' && (endsWith(name, ".mp3") || endsWith(name, ".wav"));
}

int naturalCompare(const char *a, const char *b)
{
    const char *p = a, *q = b;
    while (*p != '\0' && *q != '\0') {
        if (digit(*p) && digit(*q)) {
            while (*p == '0') ++p;  // leading zeros do not count
            while (*q == '0') ++q;
            const char *ps = p, *qs = q;
            while (digit(*p)) ++p;
            while (digit(*q)) ++q;
            const ptrdiff_t lp = p - ps, lq = q - qs;
            if (lp != lq) return lp < lq ? -1 : 1;  // fewer digits: smaller
            const int c = strncmp(ps, qs, (size_t)lp);
            if (c != 0) return c < 0 ? -1 : 1;
            continue;
        }
        const char x = lower(*p), y = lower(*q);
        if (x != y) return (unsigned char)x < (unsigned char)y ? -1 : 1;
        ++p;
        ++q;
    }
    if (*p != *q) return *p == '\0' ? -1 : 1;  // a prefix comes first
    const int c = strcmp(a, b);
    return c < 0 ? -1 : c > 0 ? 1 : 0;
}

void title(const char *name, char *out, size_t n)
{
    const char *dot = strrchr(name, '.');
    const size_t len = dot != nullptr && dot != name ? (size_t)(dot - name) : strlen(name);
    snprintf(out, n, "%.*s", (int)len, name);
}

void formatTime(uint32_t ms, bool estimate, char *out, size_t n)
{
    if (estimate && ms == 0) {
        snprintf(out, n, "--:--");
        return;
    }
    const uint32_t s = ms / 1000;
    const char *pre = estimate ? "~" : "";
    if (s >= 3600)
        snprintf(out, n, "%s%u:%02u:%02u", pre, (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    else
        snprintf(out, n, "%s%u:%02u", pre, (unsigned)(s / 60), (unsigned)(s % 60));
}

bool parent(const char *dir, const char *root, char *out, size_t n)
{
    const size_t lr = strlen(root), ld = strlen(dir);
    if (ld <= lr || strncmp(dir, root, lr) != 0 || dir[lr] != '/') return false;
    const char *slash = strrchr(dir, '/');
    snprintf(out, n, "%.*s", (int)(slash - dir), dir);
    return true;
}

}  // namespace hb::listen::music
