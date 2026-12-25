#include "hb_board.h"

#include <algorithm>
#include <cstdio>

#include "bsp/m5stack_tab5.h"
#include "esp_cache.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/task.h"

#include "touch.h"

namespace hb::board {

static const char *TAG = "board";

static i2c_master_bus_handle_t s_bus = nullptr;
static lv_display_t *s_disp = nullptr;
static lv_indev_t *s_touch = nullptr;

esp_err_t initBus()
{
    esp_err_t err = bsp_i2c_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "system I2C init failed: %s", esp_err_to_name(err));
        return err;
    }
    s_bus = bsp_i2c_get_handle();

    // Releases LCD/touch reset, sets the rails; leaves charging off.
    bsp_io_expander_pi4ioe_init(s_bus);

    // The factory firmware turns charging on right after the expanders
    // (M5Tab5-UserDemo hal_esp32.cpp); without this the battery never charges.
    bsp_set_charge_qc_en(true);
    vTaskDelay(pdMS_TO_TICKS(50));
    bsp_set_charge_en(true);
    return ESP_OK;
}

// The BSP's expander setters are unlocked read-modify-writes of 0x43's
// output register (antenna and the 5 V rail share it): one lock for both.
static SemaphoreHandle_t expanderLock()
{
    static SemaphoreHandle_t mutex = xSemaphoreCreateMutex();
    return mutex;
}

void setExternalAntenna(bool external)
{
    xSemaphoreTake(expanderLock(), portMAX_DELAY);
    bsp_set_ext_antenna_enable(external);
    xSemaphoreGive(expanderLock());
    ESP_LOGI(TAG, "Wi-Fi antenna: %s", external ? "external" : "internal");
}

void setExt5V(bool on)
{
    xSemaphoreTake(expanderLock(), portMAX_DELAY);
    bsp_set_ext_5v_en(on);
    xSemaphoreGive(expanderLock());
    ESP_LOGI(TAG, "5 V to Port A / M5-Bus / side header: %s", on ? "on" : "off");
}

void setUsb5V(bool on)
{
    xSemaphoreTake(expanderLock(), portMAX_DELAY);
    bsp_set_usb_5v_en(on);
    xSemaphoreGive(expanderLock());
    ESP_LOGI(TAG, "5 V to USB-A: %s", on ? "on" : "off");
}

// Reads back both PI4IOE5V6408 expanders' output and input registers and
// names the rails (bit maps: HARDWARE.md §2, from M5Unified Power_Class.inl).
void logExpanders()
{
    struct Bit {
        uint8_t mask;
        const char *name;
    };
    static const Bit k43[] = {{0x02, "SPK_EN"}, {0x04, "EXT5V_EN"}, {0x10, "LCD_RST"}, {0x20, "TP_RST"},
                              {0x01, "RF_EXT_ANT"}};
    static const Bit k44[] = {{0x01, "WLAN_PWR_EN"}, {0x08, "USB5V_EN"}, {0x80, "CHG_EN"},
                              {0x20, "nCHG_QC_EN"}};
    const struct {
        uint8_t addr;
        const Bit *bits;
        size_t n;
    } chips[] = {{0x43, k43, sizeof(k43) / sizeof(k43[0])}, {0x44, k44, sizeof(k44) / sizeof(k44[0])}};

    for (const auto &c : chips) {
        i2c_master_dev_handle_t dev = nullptr;
        const i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = c.addr,
            .scl_speed_hz = 400000,
            .scl_wait_us = 0,
            .flags = {},
        };
        if (i2c_master_bus_add_device(s_bus, &cfg, &dev) != ESP_OK) continue;
        uint8_t out = 0, in = 0;
        const uint8_t regOut = 0x05, regIn = 0x0F;
        esp_err_t err = i2c_master_transmit_receive(dev, &regOut, 1, &out, 1, 50);
        if (err == ESP_OK) err = i2c_master_transmit_receive(dev, &regIn, 1, &in, 1, 50);
        i2c_master_bus_rm_device(dev);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "expander 0x%02X unreadable: %s", (unsigned)c.addr, esp_err_to_name(err));
            continue;
        }
        char line[160];
        int n = snprintf(line, sizeof(line), "expander 0x%02X out 0x%02X in 0x%02X:", (unsigned)c.addr,
                         (unsigned)out, (unsigned)in);
        for (size_t i = 0; i < c.n && n < (int)sizeof(line) - 24; ++i) {
            n += snprintf(line + n, sizeof(line) - n, " %s=%d", c.bits[i].name, (out & c.bits[i].mask) ? 1 : 0);
        }
        ESP_LOGI(TAG, "%s", line);
    }
}

void logI2cScan()
{
    if (s_bus == nullptr) return;
    char line[160];
    int n = snprintf(line, sizeof(line), "system I2C:");
    for (uint16_t addr = 0x08; addr < 0x78 && n < (int)sizeof(line) - 6; ++addr) {
        if (i2c_master_probe(s_bus, addr, 20) == ESP_OK) {
            n += snprintf(line + n, sizeof(line) - n, " %02X", (unsigned)addr);
        }
    }
    ESP_LOGI(TAG, "%s", line);
}

esp_err_t initDisplay()
{
    if (s_bus == nullptr) return ESP_ERR_INVALID_STATE;

    bsp_display_cfg_t cfg = {};
    cfg.lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    // The UI, every developer command, dialogs and the PIN hash run on this
    // task. esp_lvgl_port's 7 KB default left 936 B at boot in M3 (the old
    // firmware overflowed it outright); 12 KB, cut back later from the
    // headroom report (LESSONS E29).
    cfg.lvgl_port_cfg.task_stack = 12288;
    // Two full-frame buffers in PSRAM: partial redraws stay cheap and a full
    // one is a single PPA rotation (docs/LESSONS.md D21–D22).
    cfg.buffer_size = BSP_LCD_H_RES * BSP_LCD_V_RES;
    cfg.double_buffer = true;
    cfg.flags.buff_dma = true;
    cfg.flags.buff_spiram = true;
    cfg.flags.sw_rotate = true;  // done by the PPA (CONFIG_LVGL_PORT_ENABLE_PPA)

    s_disp = bsp_display_start_with_config(&cfg);
    if (s_disp == nullptr) {
        ESP_LOGE(TAG, "display start failed");
        return ESP_FAIL;
    }

    {
        LvglLock guard;
        // The panel is 720×1280 portrait, mounted sideways.
        lv_display_set_rotation(s_disp, LV_DISPLAY_ROTATION_90);
    }
    // The touch controller is part of the panel (a TDDI); probed before the
    // panel was initialised it was absent on some boots, so it is probed after,
    // with retries. A dead touch controller is not a dead device — the
    // keyboard still works (PROJECT.md §1, principle 6).
    uint8_t fw = 0;
    if (st7121touch::init(s_bus, s_disp, &s_touch, &fw) != ESP_OK) {
        ESP_LOGE(TAG, "touch unavailable");
    } else if (fw != 1) {
        // 1 = ST7121; 3 = ST7123. This firmware drives the ST7121 only
        // (docs/DECISIONS.md 2026-10-16), so another panel is mis-timed.
        ESP_LOGE(TAG, "panel is not an ST7121 (touch firmware %u): unsupported", (unsigned)fw);
    }

    ESP_LOGI(TAG, "display %dx%d, ST7121", (int)lv_display_get_horizontal_resolution(s_disp),
             (int)lv_display_get_vertical_resolution(s_disp));
    return ESP_OK;
}

esp_err_t framebuffer(const uint16_t **pixels, int *width, int *height)
{
    esp_lcd_panel_handle_t panel = bsp_display_get_panel();
    if (panel == nullptr) return ESP_ERR_INVALID_STATE;
    void *fb = nullptr;
    esp_err_t err = esp_lcd_dpi_panel_get_frame_buffer(panel, 1, &fb);
    if (err != ESP_OK) return err;
    const size_t bytes = (size_t)BSP_LCD_H_RES * BSP_LCD_V_RES * 2;
    // The PPA/DMA2D wrote it behind the cache: drop any stale cached lines.
    err = esp_cache_msync(fb, bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
    if (err != ESP_OK) return err;
    *pixels = static_cast<const uint16_t *>(fb);
    *width = BSP_LCD_H_RES;
    *height = BSP_LCD_V_RES;
    return ESP_OK;
}

i2c_master_bus_handle_t sysBus() { return s_bus; }
lv_display_t *display() { return s_disp; }
lv_indev_t *touch() { return s_touch; }

void injectTouch(const TouchStep *steps, int count)
{
    // Screen → native, the inverse of LVGL's ROTATION_90 mapping
    // (lv_indev.c: screen x = 1279 − raw y, screen y = raw x).
    st7121touch::NativeStep native[48];
    if (count > 48) count = 48;
    for (int i = 0; i < count; ++i)
        native[i] = {steps[i].y, (int16_t)(1279 - steps[i].x), steps[i].pressed, steps[i].ms};
    st7121touch::inject(native, count);
}

int touchPoints(TouchPoint *out, int max) { return st7121touch::points(out, max); }

static void (*s_onPowerOff)(bool going) = nullptr;
void onPowerOff(void (*fn)(bool going)) { s_onPowerOff = fn; }

void powerOff()
{
    ESP_LOGW(TAG, "powering off");
    if (s_onPowerOff != nullptr) s_onPowerOff(true);
    for (int i = 0; i < 10; ++i) {
        bsp_set_power_off_pulse(i & 1);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    ESP_LOGE(TAG, "power off: still running after the pulse");
    if (s_onPowerOff != nullptr) s_onPowerOff(false);
}

void setBrightness(int percent)
{
    bsp_display_brightness_set(std::clamp(percent, 0, 100));
}

bool lock(uint32_t timeoutMs) { return lvgl_port_lock(timeoutMs); }
void unlock() { lvgl_port_unlock(); }

}  // namespace hb::board
