#pragma once

namespace wiring {

// `feeds …`: the Feeds store from the console, before its screen exists
// (docs/apps/feeds.md build order step 4). `feeds` lists; `feeds add <url>`,
// `feeds update`, `feeds items <feed> [n]`, `feeds read <feed> <item>`,
// `feeds star <feed> <item>`, `feeds allread [feed]`, `feeds del <feed>`.
void cmdFeeds(const char *args);

}  // namespace wiring
