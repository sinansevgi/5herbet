# hb_app_pictures — Pictures (docs/apps/pictures.md; M8).
idf_component_register(
    SRCS "src/pictures.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell
    PRIV_REQUIRES hb_image hb_imaging hb_input hb_store hb_json esp_timer log lvgl__lvgl
)
