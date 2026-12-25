#include "touch.h"

#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace hb::board::st7121touch {

static const char *TAG = "touch";

// Register map, from M5Stack's MIT-licensed ST7121 touch driver
// (M5Tab5-Keyboard-UserDemo, m5_tab5_component/src/drivers/touch_st7121).
constexpr uint8_t kAddr = 0x55;
constexpr uint16_t kRegFwVersion = 0x0000;
constexpr uint16_t kRegMaxTouches = 0x0009;
constexpr uint16_t kRegAdvInfo = 0x0010;   // bit 3: a coordinate report is ready
constexpr uint16_t kRegReport0 = 0x0014;   // 7-byte reports follow
constexpr uint8_t kAdvWithCoord = 1u << 3;
constexpr int kReportBytes = 7;
constexpr int kMaxReports = 10;

static i2c_master_dev_handle_t s_dev = nullptr;
static uint32_t s_errors = 0;
static bool s_wasPressed = false;

// Every finger at the last read, screen coordinates (the Synth's piano plays
// chords; LVGL's pointer takes only the first). Written and read on the LVGL task.
static hb::board::TouchPoint s_points[kMaxReports];
static int s_pointCount = 0;

// A scripted sequence (developer checks), played by readCb from its first read.
constexpr int kMaxSteps = 48;
static NativeStep s_script[kMaxSteps];
static int s_scriptLen = 0;
static int64_t s_scriptStartMs = -1;

int points(hb::board::TouchPoint *out, int max)
{
    const int n = s_pointCount < max ? s_pointCount : max;
    for (int i = 0; i < n; ++i) out[i] = s_points[i];
    return n;
}

void inject(const NativeStep *steps, int count)
{
    if (count > kMaxSteps) count = kMaxSteps;
    memcpy(s_script, steps, sizeof(NativeStep) * (size_t)count);
    s_scriptLen = count;
    s_scriptStartMs = -1;
}

// True while a script runs; fills `data` from the step due now.
static bool playScript(lv_indev_data_t *data)
{
    if (s_scriptLen == 0) return false;
    const int64_t now = esp_timer_get_time() / 1000;
    if (s_scriptStartMs < 0) s_scriptStartMs = now;
    int64_t t = now - s_scriptStartMs;
    for (int i = 0; i < s_scriptLen; ++i) {
        if (t < s_script[i].ms) {
            data->point.x = s_script[i].x;
            data->point.y = s_script[i].y;
            data->state = s_script[i].pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
            return true;
        }
        t -= s_script[i].ms;
    }
    s_scriptLen = 0;  // ended: released, then the controller again
    data->state = LV_INDEV_STATE_RELEASED;
    return true;
}

static esp_err_t readReg(uint16_t reg, uint8_t *data, size_t len)
{
    const uint8_t addr[2] = {(uint8_t)(reg >> 8), (uint8_t)(reg & 0xFF)};
    return i2c_master_transmit_receive(s_dev, addr, sizeof(addr), data, len, 20);
}

// Runs on the LVGL task, every input-read period.
static void readCb(lv_indev_t *, lv_indev_data_t *data)
{
    data->state = LV_INDEV_STATE_RELEASED;
    s_pointCount = 0;
    if (playScript(data)) {
        if (data->state == LV_INDEV_STATE_PRESSED)  // a script is one finger
            s_points[s_pointCount++] = {(int16_t)(1279 - data->point.y), (int16_t)data->point.x};
        return;
    }

    uint8_t adv = 0;
    if (readReg(kRegAdvInfo, &adv, 1) != ESP_OK) {
        // Log the first failure and then every 100th, not every 33 ms.
        if (s_errors++ % 100 == 0) {
            ESP_LOGW(TAG, "read failed (%u so far)", (unsigned)s_errors);
        }
        return;
    }
    if (!(adv & kAdvWithCoord)) {
        s_wasPressed = false;
        return;
    }

    uint8_t count = 0;
    if (readReg(kRegMaxTouches, &count, 1) != ESP_OK || count == 0) return;
    if (count > kMaxReports) count = kMaxReports;

    uint8_t reports[kMaxReports * kReportBytes];
    if (readReg(kRegReport0, reports, count * kReportBytes) != ESP_OK) return;

    // Every valid report goes to touchPoints(), rotated as LVGL rotates the
    // pointer (screen x = 1279 - raw y, screen y = raw x).
    for (int i = 0; i < count; ++i) {
        const uint8_t *r = &reports[i * kReportBytes];
        if (!(r[0] & 0x80)) continue;
        const int rx = ((r[0] & 0x3F) << 8) | r[1], ry = (r[2] << 8) | r[3];
        s_points[s_pointCount++] = {(int16_t)(1279 - ry), (int16_t)rx};
    }
    // The first valid report is the pointer; multi-touch (pinch zoom) is M3.
    for (int i = 0; i < count; ++i) {
        const uint8_t *r = &reports[i * kReportBytes];
        if (!(r[0] & 0x80)) continue;  // bit 7: valid
        data->point.x = (int32_t)(((r[0] & 0x3F) << 8) | r[1]);
        data->point.y = (int32_t)((r[2] << 8) | r[3]);
        data->state = LV_INDEV_STATE_PRESSED;
        // The raw native coordinates at each press (debug level); the rotation
        // mapping was checked against the four corners in M1.
        if (!s_wasPressed) {
            ESP_LOGD(TAG, "raw press %d,%d (of %u reports)", (int)data->point.x, (int)data->point.y,
                     (unsigned)count);
        }
        s_wasPressed = true;
        return;
    }
    s_wasPressed = false;
}

esp_err_t init(i2c_master_bus_handle_t bus, lv_display_t *disp, lv_indev_t **out, uint8_t *fwVersion)
{
    *out = nullptr;
    // Seen absent right after the panel reset on some boots: wait for it.
    int waitedMs = 0;
    while (i2c_master_probe(bus, kAddr, 20) != ESP_OK) {
        if (waitedMs >= 1000) {
            ESP_LOGE(TAG, "no controller at 0x%02X after %d ms", (unsigned)kAddr, waitedMs);
            return ESP_ERR_NOT_FOUND;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
        waitedMs += 50;
    }

    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = kAddr,
        .scl_speed_hz = 400000,
        .scl_wait_us = 0,
        .flags = {},
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &cfg, &s_dev);
    if (err != ESP_OK) return err;

    uint8_t fw = 0;
    err = readReg(kRegFwVersion, &fw, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "controller not answering: %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(s_dev);
        s_dev = nullptr;
        return err;
    }

    *fwVersion = fw;

    if (!lvgl_port_lock(0)) return ESP_FAIL;
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, readCb);
    lv_indev_set_display(indev, disp);
    lvgl_port_unlock();
    *out = indev;
    ESP_LOGI(TAG, "touch ready after %d ms (firmware %u)", waitedMs, (unsigned)fw);
    return ESP_OK;
}

}  // namespace hb::board::st7121touch
