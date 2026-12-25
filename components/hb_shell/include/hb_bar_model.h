#pragma once

// The app bar's pinned apps (DECISIONS 2026-10-17 "App bar: pinned apps + an
// Extras folder"). Pure: no ESP-IDF, no LVGL; host-tested.
//
// The bar is: System (fixed, Alt+1) · up to kMaxPinned pinned apps (Alt+2…8)
// · Extras (fixed, Alt+9). Every other app is in Extras. Pinning moves an app
// out of Extras; unpinning moves it back. Saved as the pinned app ids, comma
// separated, in bar order ("agenda,time,word,data").

#include <cstddef>

namespace hb::shell {

constexpr int kMaxPinned = 7;
constexpr int kMaxApps = 24;

struct BarModel {
    // The pinnable apps (System and Extras are not), in registration order —
    // which is also Extras' order.
    const char *ids[kMaxApps] = {};
    int appCount = 0;
    // Indexes into ids[], bar order.
    int pinned[kMaxPinned] = {};
    int pinnedCount = 0;

    int indexOf(const char *id) const;  // -1 if not registered
    int barPosition(int app) const;     // 0..pinnedCount-1, or -1 (in Extras)
    bool isPinned(int app) const { return barPosition(app) >= 0; }

    // Replaces the pinned list from its saved form. Unknown ids (an app that
    // no longer exists) and duplicates are dropped; at most kMaxPinned kept.
    void load(const char *saved);
    // Writes the saved form into buf; false if it does not fit.
    bool save(char *buf, size_t size) const;

    bool pin(int app);    // to the end of the bar; false if full or already pinned
    bool unpin(int app);  // back to Extras
    bool move(int app, int delta);  // along the bar; false at an end or if unpinned

    // Extras: the apps not on the bar, in registration order. Returns count.
    int extras(int *out, int max) const;
};

constexpr const char *kDefaultPinned = "agenda,time,word,files";  // DECISIONS 2026-10-18 (lists are in Agenda)

}  // namespace hb::shell
