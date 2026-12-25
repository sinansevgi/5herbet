file(GLOB HB_FONTS "${CMAKE_CURRENT_LIST_DIR}/fonts/*.c")

idf_component_register(
    SRCS "src/palette.cpp" "src/theme.cpp" "src/widgets.cpp" "src/dialog.cpp" "src/alert.cpp" "src/shell.cpp" "src/lock.cpp" "src/bar_model.cpp" "src/focus.cpp" "src/row_list.cpp" "src/open.cpp" "src/keys_list.cpp" "src/clipboard.cpp" ${HB_FONTS}
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl hb_input hb_time hb_json
    PRIV_REQUIRES espressif__esp_lvgl_port hb_audio hb_board hb_net hb_settings log mbedtls esp_hw_support esp_timer
)
