idf_component_register(
    SRCS "src/console.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES espressif__esp_lvgl_port lvgl__lvgl esp_driver_usb_serial_jtag vfs freertos log hal esp_system soc esp_timer esp_rom
)
