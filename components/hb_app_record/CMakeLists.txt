# hb_app_record — Record: voice memos (docs/apps/record.md; M9).
idf_component_register(
    SRCS "src/record.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell
    PRIV_REQUIRES hb_audio hb_sound hb_input hb_store hb_json hb_settings log lvgl__lvgl
)
