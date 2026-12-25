# hb_app_listen — Listen: the Music folder now, podcasts next (docs/apps/listen.md; M9).
idf_component_register(
    SRCS "src/listen.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell
    PRIV_REQUIRES hb_listen hb_audio heap hb_input hb_store hb_json hb_settings log lvgl__lvgl
)
