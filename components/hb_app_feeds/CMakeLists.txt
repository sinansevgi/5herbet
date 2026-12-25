# hb_app_feeds — Feeds (docs/apps/feeds.md; M10): the screen (feeds_app.cpp) and
# the store (feeds_store.cpp: feeds.json and items files through hb_store; the
# rules pure in hb_feed_store.h / hb_feed_view.h) and the FreshRSS sync
# (feeds_sync.cpp; pure in hb_feed_sync.h).
idf_component_register(
    SRCS "src/feeds_store.cpp" "src/feeds_sync.cpp" "src/feeds_app.cpp"
    INCLUDE_DIRS "include"
    REQUIRES json hb_shell
    PRIV_REQUIRES hb_feed hb_json hb_net hb_store hb_alerts hb_time hb_input hb_settings esp_timer heap log freertos lvgl__lvgl
)
