// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "dash_model.h"

#include <cstdio>
#include <cstring>

namespace hb::app::system::dash {

// ---- packing -------------------------------------------------------------------------------

static bool fits(const bool (&taken)[kRows][kCols], int col, int row, int w, int h)
{
    if (col + w > kCols || row + h > kRows) return false;
    for (int r = row; r < row + h; ++r)
        for (int c = col; c < col + w; ++c)
            if (taken[r][c]) return false;
    return true;
}

static void take(bool (&taken)[kRows][kCols], const Place &p)
{
    for (int r = p.row; r < p.row + p.h; ++r)
        for (int c = p.col; c < p.col + p.w; ++c) taken[r][c] = true;
}

int pack(const Want *in, int n, Place *out)
{
    bool taken[kRows][kCols] = {};
    int placed = 0;
    for (int i = 0; i < n; ++i) {
        out[i] = Place{};
        const int w = in[i].w, h = in[i].h;
        if (w <= 0 || h <= 0) continue;
        for (int cell = 0; cell < kRows * kCols && !out[i].placed(); ++cell) {
            const int r = cell / kCols, c = cell % kCols;
            if (!fits(taken, c, r, w, h)) continue;
            out[i] = Place{c, r, w, h};
            take(taken, out[i]);
            ++placed;
        }
    }
    // Grow into what is left: every widget right first (a row reads across),
    // then every widget down.
    for (int i = 0; i < n; ++i) {
        Place &p = out[i];
        while (p.placed() && fits(taken, p.col + p.w, p.row, 1, p.h)) {
            take(taken, Place{p.col + p.w, p.row, 1, p.h});
            ++p.w;
        }
    }
    for (int i = 0; i < n; ++i) {
        Place &p = out[i];
        while (p.placed() && fits(taken, p.col, p.row + p.h, p.w, 1)) {
            take(taken, Place{p.col, p.row + p.h, p.w, 1});
            ++p.h;
        }
    }
    return placed;
}

// ---- the user's choice ---------------------------------------------------------------------

int Layout::add(const char *id, bool dflt)
{
    if (count >= kMaxWidgets) return -1;
    ids[count] = id;
    defaultOn[count] = dflt;
    order[count] = count;
    on[count] = dflt;
    return count++;
}

int Layout::indexOf(const char *id) const
{
    for (int i = 0; i < count; ++i)
        if (std::strcmp(ids[i], id) == 0) return i;
    return -1;
}

int Layout::position(int widget) const
{
    for (int p = 0; p < count; ++p)
        if (order[p] == widget) return p;
    return -1;
}

void Layout::reset()
{
    for (int i = 0; i < count; ++i) {
        order[i] = i;
        on[i] = defaultOn[i];
    }
}

void Layout::load(const char *saved)
{
    bool seen[kMaxWidgets] = {};
    int n = 0;
    const char *p = saved != nullptr ? saved : "";
    while (*p != '\0') {
        const char *end = std::strchr(p, ',');
        const size_t len = end != nullptr ? (size_t)(end - p) : std::strlen(p);
        bool off = false;
        const char *name = p;
        size_t nameLen = len;
        if (nameLen > 0 && name[0] == '-') {
            off = true;
            ++name;
            --nameLen;
        }
        char id[24];
        if (nameLen > 0 && nameLen < sizeof id) {
            std::memcpy(id, name, nameLen);
            id[nameLen] = '\0';
            const int w = indexOf(id);
            if (w >= 0 && !seen[w]) {
                seen[w] = true;
                order[n++] = w;
                on[w] = !off;
            }
        }
        if (end == nullptr) break;
        p = end + 1;
    }
    for (int i = 0; i < count; ++i)
        if (!seen[i]) {
            order[n++] = i;
            on[i] = defaultOn[i];
        }
}

bool Layout::save(char *buf, size_t size) const
{
    size_t used = 0;
    if (size == 0) return false;
    buf[0] = '\0';
    for (int p = 0; p < count; ++p) {
        const int w = order[p];
        const int k = snprintf(buf + used, size - used, "%s%s%s", p ? "," : "", on[w] ? "" : "-", ids[w]);
        if (k < 0 || (size_t)k >= size - used) return false;
        used += (size_t)k;
    }
    return true;
}

void Layout::toggle(int widget)
{
    if (widget >= 0 && widget < count) on[widget] = !on[widget];
}

bool Layout::move(int widget, int delta)
{
    const int p = position(widget), q = p + delta;
    if (p < 0 || q < 0 || q >= count) return false;
    order[p] = order[q];
    order[q] = widget;
    return true;
}

}  // namespace hb::app::system::dash
