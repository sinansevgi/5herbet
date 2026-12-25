idf_component_register(
    SRCS "src/calc.cpp" "src/calc_tape.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell
    PRIV_REQUIRES hb_expr hb_json hb_input hb_store hb_alerts lvgl__lvgl freertos esp_timer log
)
