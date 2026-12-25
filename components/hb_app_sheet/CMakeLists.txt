idf_component_register(
    SRCS "src/sheet_app.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell
    PRIV_REQUIRES hb_sheet hb_expr hb_json hb_input hb_store hb_alerts hb_settings hb_time lvgl__lvgl freertos esp_timer log
)
