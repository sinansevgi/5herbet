# hb_app_word — Word (docs/apps/word.md). Its bold, italic and code
# faces are the shell's (hb_theme.h).
idf_component_register(
    SRCS "src/word.cpp" "src/editor.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell hb_word
    PRIV_REQUIRES hb_input hb_store hb_alerts hb_time hb_json lvgl__lvgl freertos log esp_timer
)
