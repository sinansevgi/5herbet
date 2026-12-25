// Pure: no ESP-IDF, no LVGL (tests/ compiles this file on the host).

#include <cstdio>
#include <cstring>

#include "hb_bar_model.h"

namespace hb::shell {

int BarModel::indexOf(const char *id) const
{
    for (int i = 0; i < appCount; ++i)
        if (strcmp(ids[i], id) == 0) return i;
    return -1;
}

int BarModel::barPosition(int app) const
{
    for (int p = 0; p < pinnedCount; ++p)
        if (pinned[p] == app) return p;
    return -1;
}

void BarModel::load(const char *saved)
{
    pinnedCount = 0;
    if (saved == nullptr) return;
    char id[32];
    const char *s = saved;
    while (*s && pinnedCount < kMaxPinned) {
        const char *end = strchr(s, ',');
        const size_t n = end ? (size_t)(end - s) : strlen(s);
        if (n > 0 && n < sizeof(id)) {
            memcpy(id, s, n);
            id[n] = '\0';
            const int app = indexOf(id);
            if (app >= 0 && !isPinned(app)) pinned[pinnedCount++] = app;
        }
        if (end == nullptr) break;
        s = end + 1;
    }
}

bool BarModel::save(char *buf, size_t size) const
{
    if (size == 0) return false;
    size_t used = 0;
    buf[0] = '\0';
    for (int p = 0; p < pinnedCount; ++p) {
        const int n = snprintf(buf + used, size - used, "%s%s", p ? "," : "", ids[pinned[p]]);
        if (n < 0 || (size_t)n >= size - used) return false;
        used += (size_t)n;
    }
    return true;
}

bool BarModel::pin(int app)
{
    if (app < 0 || app >= appCount || isPinned(app) || pinnedCount == kMaxPinned) return false;
    pinned[pinnedCount++] = app;
    return true;
}

bool BarModel::unpin(int app)
{
    const int p = barPosition(app);
    if (p < 0) return false;
    for (int i = p; i + 1 < pinnedCount; ++i) pinned[i] = pinned[i + 1];
    --pinnedCount;
    return true;
}

bool BarModel::move(int app, int delta)
{
    const int p = barPosition(app);
    const int q = p + delta;
    if (p < 0 || q < 0 || q >= pinnedCount) return false;
    pinned[p] = pinned[q];
    pinned[q] = app;
    return true;
}

int BarModel::extras(int *out, int max) const
{
    int n = 0;
    for (int i = 0; i < appCount && n < max; ++i)
        if (!isPinned(i)) out[n++] = i;
    return n;
}

}  // namespace hb::shell
