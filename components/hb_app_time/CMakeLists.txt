idf_component_register(
    SRCS "src/time_app.cpp" "src/world.cpp" "src/alarms.cpp" "src/timers_view.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell hb_time
    PRIV_REQUIRES hb_input hb_json lvgl__lvgl log esp_timer heap
)
