# esp_lcd_st7121 (vendored)

ST7121 MIPI-DSI panel driver, Apache-2.0 (SPDX header in the source; Espressif
Systems). Vendored for 5herbet from M5Tab5-UserDemo
`platforms/tab5/components/esp_lcd_st7121`, commit b4e356b (2026-09-15).

Change: removed `include(package_manager)` / `cu_pkg_define_version()` from
`CMakeLists.txt` (they need `espressif/cmake_utilities`, which is not a
dependency). The source is unchanged.
