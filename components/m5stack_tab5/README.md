# m5stack_tab5 (vendored, trimmed)

M5Stack Tab5 board support, Apache-2.0 (`LICENSE`; Espressif Systems, adapted
by M5Stack). Vendored for 5herbet from M5Tab5-UserDemo
`platforms/tab5/components/m5stack_tab5`, commit b4e356b (2026-09-15).

What is kept is upstream code, unchanged except as listed. Higher layers reach
it only through `hb_board`.

## Changes from upstream

- **ST7121 panel only** (user decision, docs/DECISIONS.md 2026-10-16). Removed
  the ILI9881C/GT911 and ST7123 paths, `esp_lcd_st7123.c`, the ST7123 init
  table and `ili9881_init_data.c`. The three-way autodetect (which probed the
  touch controller *before* the panel was initialised, and on this unit found
  it absent on some boots) is gone: `bsp_display_new_with_handles()` is the
  former `..._to_st7123()` with the ST7121 branch of every choice taken, and
  `hb_board` verifies the panel identity from the touch firmware version after
  the panel is up.
- **Touch removed** (`bsp_touch_new`, the LVGL indev functions, `touch.h`):
  `hb_board` reads the ST7121 touch controller itself, so no `esp_lcd_touch`
  dependency.
- **SD card mount removed** (`bsp_sdcard_init/deinit`): it acquires the on-chip
  LDO channel 4, which drives the Tab5's card rail to 0 V (docs/LESSONS.md C15).
  `hb_board` mounts the card with `pwr_ctrl_handle = NULL`.
- **SPIFFS and the camera clock removed** (no use; LESSONS G38).
- **ES7210 mic enum**: `ES7120_SEL_*` → `ES7210_SEL_*` (esp_codec_dev ≥ 1.4
  fixed the typo; LESSONS F33).
- `bsp_display_start()` removed; `bsp_display_start_with_config()` no longer
  initialises touch and no longer configures the backlight twice.
- Kconfig reduced to `BSP_ERROR_CHECK` (default **off** — errors return rather
  than abort) and `BSP_I2S_NUM`. Dependencies: `esp_codec_dev ^1.4`,
  `esp_lvgl_port ^2.9`, `lvgl ~9.3`.

The IO-expander init is upstream's newer sequence (LCD_RST released by input
pull-up rather than driven to 3.3 V), which differs from the factory writes
listed in docs/HARDWARE.md §2; it is what upstream ships as of b4e356b.
- Removed two unused locals from `bsp_audio_codec_speaker_init()` (an
  `audio_codec_new_gpio()` result that was never used and leaked, and an
  `esp_codec_dev_hw_gain_t` never passed to the codec). Behaviour unchanged.
- Added `bsp_display_get_panel()` (the DPI panel handle), so `hb_board` can
  read the framebuffer for screen capture.
