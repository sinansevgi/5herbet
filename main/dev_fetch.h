#pragma once

namespace wiring {

// `fetch <url>`: fetch a feed on the fetch worker (hb_fetch.h) and parse it
// with hb_feed; logs the outcome, timing, the channel, the item count and the
// first items, plus memory and the worker's stack headroom. For checks
// (docs/apps/feeds.md build order step 3).
void cmdFetch(const char *args);

}  // namespace wiring
