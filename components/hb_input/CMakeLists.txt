idf_component_register(
    SRCS "src/keymap.cpp" "src/input.cpp" "src/keyboard.cpp"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES espressif__esp_lvgl_port esp_driver_i2c esp_driver_gpio esp_timer freertos log
)
