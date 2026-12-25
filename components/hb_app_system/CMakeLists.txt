idf_component_register(
    SRCS "src/system.cpp" "src/pages_m4.cpp" "src/pages_web.cpp" "src/pages_storage.cpp" "src/dashboard.cpp" "src/dash_model.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell hb_time
    PRIV_REQUIRES esp_system hb_store hb_alerts hb_board hb_input hb_json hb_net hb_settings hb_web esp_app_format heap lvgl__lvgl
)
