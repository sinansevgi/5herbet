# hb_imaging — the picture service (docs/apps/pictures.md): the hardware
# JPEG decoder, LVGL's tjpgd / lodepng / gifdec, the PPA.
idf_component_register(
    SRCS "src/imaging.cpp"
    INCLUDE_DIRS "include"
    REQUIRES hb_image
    PRIV_REQUIRES hb_store esp_driver_jpeg esp_driver_ppa esp_mm heap esp_timer freertos log lvgl__lvgl
)
