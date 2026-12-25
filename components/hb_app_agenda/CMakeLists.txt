idf_component_register(
    SRCS "src/agenda.cpp" "src/views.cpp" "src/dialogs.cpp" "src/lists_view.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_shell hb_time
    PRIV_REQUIRES hb_input hb_json lvgl__lvgl log
)
