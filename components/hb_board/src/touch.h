#pragma once

// The ST7121's touch controller (a Sitronix TDDI at I²C 0x55, 16-bit register
// addresses), read directly as an LVGL pointer device. Coordinates are the
// panel's native 720×1280 portrait; LVGL rotates them with the display.

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "lvgl.h"
#include "hb_board.h"

namespace hb::board::st7121touch {

// Probes the controller for up to ~1 s, reports its firmware version (1 on an
// ST7121), and creates the LVGL pointer device. Takes the LVGL lock itself.
esp_err_t init(i2c_master_bus_handle_t bus, lv_display_t *disp, lv_indev_t **out, uint8_t *fwVersion);

// hb::board::injectTouch's steps, already in native coordinates.
struct NativeStep {
    int16_t x, y;
    bool pressed;
    uint16_t ms;
};
void inject(const NativeStep *steps, int count);

// hb::board::touchPoints.
int points(hb::board::TouchPoint *out, int max);

}  // namespace hb::board::st7121touch
