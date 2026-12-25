# hb_feed — RSS / Atom / OPML parsing, our own (docs/apps/feeds.md; no XML
# library in ESP-IDF, DECISIONS 2026-10-17). A shared pure lib below the
# domains. hb_xml.h: the scanner, Books uses
# it too. hb_feed_store.h: the store's rules; hb_feed_view.h: what the list shows; hb_feed_sync.h: the FreshRSS sync; all on hb_json documents. Listed in
# tests/CMakeLists.txt too.
idf_component_register(
    SRCS "src/xml.cpp" "src/feed.cpp" "src/feed_store.cpp" "src/feed_view.cpp" "src/feed_sync.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_json
)
