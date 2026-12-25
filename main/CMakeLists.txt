# Every first-party component goes in REQUIRES the moment it exists: a
# component main does not require is silently not built (docs/LESSONS.md A4).
idf_component_register(
    SRCS "main.cpp" "sysreport.cpp" "schedule_wiring.cpp" "power_wiring.cpp" "home_wiring.cpp" "storage_wiring.cpp" "dev_testimg.cpp" "dev_put.cpp" "dev_ssh.cpp" "dev_fetch.cpp" "dev_feeds.cpp"
    INCLUDE_DIRS "."
    REQUIRES hb_alerts hb_audio hb_sound hb_listen hb_feed hb_expr hb_app_agenda hb_app_books hb_book hb_app_calc hb_app_feeds hb_app_files hb_app_habits hb_app_irc hb_chat_ui hb_app_listen hb_app_pictures hb_app_record hb_app_sheet hb_app_ssh hb_sheet hb_usb hb_term hb_ssh hb_irc hb_chat hb_app_system hb_app_time hb_app_word hb_board hb_console hb_input hb_settings hb_json hb_net hb_shell hb_store hb_web hb_web_apps hb_time hb_word hb_image hb_imaging lvgl__lvgl
             esp_hw_support esp_psram esp_rom spi_flash heap esp_driver_jpeg freertos log
)
