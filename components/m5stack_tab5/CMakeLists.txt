idf_component_register(
    SRCS "m5stack_tab5.c"
    INCLUDE_DIRS "include" "include/bsp"
    PRIV_INCLUDE_DIRS "priv_include"
    REQUIRES
        driver
        esp_driver_i2c
        esp_driver_i2s
        esp_driver_ledc
        esp_lcd
        esp_codec_dev
        esp_lvgl_port
        esp_lcd_st7121
    PRIV_REQUIRES usb esp_hw_support
)
