idf_component_register(
    SRCS "src/board.cpp" "src/touch.cpp" "src/bench.cpp" "src/storage.cpp" "src/sensors.cpp"
         "src/audio.cpp" "src/lvgl_mem.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
    REQUIRES esp_driver_i2c lvgl__lvgl
    PRIV_REQUIRES m5stack_tab5 espressif__esp_lvgl_port freertos log esp_timer heap
                  fatfs wear_levelling sdmmc esp_driver_sdmmc vfs esp_mm esp_lcd
)

# LVGL's heap (src/lvgl_mem.c, CONFIG_LV_USE_CUSTOM_MALLOC): this library
# links before LVGL's, so nothing asks for these symbols when it is scanned —
# force them in.
foreach(sym lv_mem_init lv_mem_deinit lv_mem_add_pool lv_mem_remove_pool lv_malloc_core lv_realloc_core
            lv_free_core lv_mem_monitor_core lv_mem_test_core)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ${sym}")
endforeach()
