# hb_app_irc — IRC (docs/apps/irc.md). The protocol and connections: hb_irc.
idf_component_register(
    SRCS "src/irc_app.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell
    PRIV_REQUIRES hb_chat hb_chat_ui hb_irc hb_settings hb_json hb_input hb_store lvgl__lvgl espressif__esp_lvgl_port esp_timer log
)
