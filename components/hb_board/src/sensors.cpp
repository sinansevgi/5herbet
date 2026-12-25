// M1 bring-up of the small I²C peripherals: RTC, power monitor, IMU.
// Each is read and logged. The RTC is also read and written for hb_time.

#include "hb_board.h"

#include <ctime>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace hb::board {

static const char *TAG = "sensors";

static i2c_master_dev_handle_t addDevice(uint8_t addr)
{
    i2c_master_dev_handle_t dev = nullptr;
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400000,
        .scl_wait_us = 0,
        .flags = {},
    };
    if (i2c_master_bus_add_device(sysBus(), &cfg, &dev) != ESP_OK) return nullptr;
    return dev;
}

static esp_err_t readRegs(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *data, size_t len)
{
    return i2c_master_transmit_receive(dev, &reg, 1, data, len, 50);
}

static esp_err_t writeReg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t value)
{
    const uint8_t buf[2] = {reg, value};
    return i2c_master_transmit(dev, buf, sizeof(buf), 50);
}

static int bcd(uint8_t v) { return (v >> 4) * 10 + (v & 0x0F); }

// ---- RTC: Epson RX8130 at 0x32 ------------------------------------------
// Registers 0x10–0x16: sec, min, hour, weekday (one-hot), day, month (1–12),
// year (00–99), BCD. 0x1D flags (bit 1 VLF: oscillator stopped, time invalid).
// 0x1F control 1. Facts from M5Stack's MIT rx8130 driver (M5Tab5-UserDemo)
// and LESSONS G35 — which also says that driver writes the month as 0–11.
static i2c_master_dev_handle_t s_rtc = nullptr;

esp_err_t logRtc()
{
    if (s_rtc == nullptr) s_rtc = addDevice(0x32);
    if (s_rtc == nullptr) return ESP_FAIL;

    // Backup-supply switchover/charge bits, set by the factory firmware on
    // every boot; without them the clock may not survive a power loss.
    uint8_t ctrl1 = 0;
    esp_err_t err = readRegs(s_rtc, 0x1F, &ctrl1, 1);
    if (err == ESP_OK && (ctrl1 & 0x30) != 0x30) {
        err = writeReg(s_rtc, 0x1F, ctrl1 | 0x30);
    }

    uint8_t t[7] = {};
    uint8_t flags = 0;
    if (err == ESP_OK) err = readRegs(s_rtc, 0x10, t, sizeof(t));
    if (err == ESP_OK) err = readRegs(s_rtc, 0x1D, &flags, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "RTC unreadable: %s", esp_err_to_name(err));
        return err;
    }
    // Raw, as stored: no timezone and no month correction is applied here.
    ESP_LOGI(TAG, "RTC raw 20%02d-%02d-%02d %02d:%02d:%02d, weekday bits 0x%02X, ctrl1 0x%02X%s",
             bcd(t[6]), bcd(t[5] & 0x1F), bcd(t[4] & 0x3F), bcd(t[2] & 0x3F), bcd(t[1] & 0x7F),
             bcd(t[0] & 0x7F), (unsigned)t[3], (unsigned)(ctrl1 | 0x30),
             (flags & 0x02) ? ", VLF set: time INVALID" : "");
    return ESP_OK;
}

// Days since 1970-01-01 for a proleptic Gregorian date (Howard Hinnant's
// days_from_civil). Newlib has no timegm(), and mktime() reads local time.
static int64_t daysFromCivil(int y, int m, int d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + doe - 719468;
}

static uint8_t toBcd(int v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

esp_err_t rtcRead(int64_t *utc)
{
    if (s_rtc == nullptr) s_rtc = addDevice(0x32);
    if (s_rtc == nullptr) return ESP_FAIL;
    uint8_t r[7] = {}, flags = 0;
    esp_err_t err = readRegs(s_rtc, 0x10, r, sizeof(r));
    if (err == ESP_OK) err = readRegs(s_rtc, 0x1D, &flags, 1);
    if (err != ESP_OK) return err;
    if (flags & 0x02) return ESP_ERR_INVALID_STATE;  // VLF: the oscillator stopped; time unknown
    const int sec = bcd(r[0] & 0x7F), min = bcd(r[1] & 0x7F), hour = bcd(r[2] & 0x3F);
    const int day = bcd(r[4] & 0x3F), month = bcd(r[5] & 0x1F), year = 2000 + bcd(r[6]);
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || min > 59 || sec > 59)
        return ESP_ERR_INVALID_RESPONSE;
    // Civil -> epoch with no timezone at all.
    *utc = daysFromCivil(year, month, day) * 86400 + hour * 3600 + min * 60 + sec;
    return ESP_OK;
}

esp_err_t rtcWrite(int64_t utc)
{
    if (s_rtc == nullptr) s_rtc = addDevice(0x32);
    if (s_rtc == nullptr) return ESP_FAIL;
    const time_t t = (time_t)utc;
    struct tm c;
    gmtime_r(&t, &c);
    if (c.tm_year < 100 || c.tm_year > 199) return ESP_ERR_INVALID_ARG;  // the chip holds 2000–2099
    // One burst from 0x10: sec, min, hour, weekday (one-hot), day, month
    // 1–12 (not M5's 0–11, LESSONS G35), year.
    const uint8_t buf[8] = {0x10,
                            toBcd(c.tm_sec),
                            toBcd(c.tm_min),
                            toBcd(c.tm_hour),
                            (uint8_t)(1u << c.tm_wday),
                            toBcd(c.tm_mday),
                            toBcd(c.tm_mon + 1),
                            toBcd(c.tm_year - 100)};
    esp_err_t err = i2c_master_transmit(s_rtc, buf, sizeof(buf), 50);
    // Clear VLF so the next boot trusts the chip again (M5Unified never does).
    uint8_t flags = 0;
    if (err == ESP_OK) err = readRegs(s_rtc, 0x1D, &flags, 1);
    if (err == ESP_OK && (flags & 0x02)) err = writeReg(s_rtc, 0x1D, flags & (uint8_t)~0x02);
    if (err != ESP_OK) ESP_LOGE(TAG, "RTC write failed: %s", esp_err_to_name(err));
    return err;
}

// Alarm: 0x17 minute, 0x18 hour, 0x19 day (bit 7 of each = AE, 1 = not
// compared); extension 0x1C bit 3 WADA (1 = day of month); flag 0x1D bit 3 AF
// (write 0 to clear; nIRQ stays low until then); control 0x1E bit 3 AIE.
// Epson RX8130CE manual §14.3. The factory firmware arms it with all three AE
// set (every minute) for its "sleep and RTC wake" demo.
static constexpr uint8_t kAf = 0x08, kAie = 0x08, kWada = 0x08;

static esp_err_t clearAlarmFlag(bool *was)
{
    uint8_t flags = 0;
    esp_err_t err = readRegs(s_rtc, 0x1D, &flags, 1);
    if (was != nullptr) *was = err == ESP_OK && (flags & kAf) != 0;
    // Only AF goes to 0; the other flags are written back as read (VLF must
    // not be cleared here — it says the time is lost).
    if (err == ESP_OK && (flags & kAf)) err = writeReg(s_rtc, 0x1D, flags & (uint8_t)~kAf);
    return err;
}

esp_err_t rtcAlarmSet(int64_t utc)
{
    if (s_rtc == nullptr) s_rtc = addDevice(0x32);
    if (s_rtc == nullptr) return ESP_FAIL;
    uint8_t ctrl0 = 0;
    esp_err_t err = readRegs(s_rtc, 0x1E, &ctrl0, 1);
    if (err == ESP_OK) err = writeReg(s_rtc, 0x1E, ctrl0 & (uint8_t)~kAie);  // no interrupt while changing
    if (err == ESP_OK && utc != 0) {
        const time_t t = (time_t)utc;
        struct tm c;
        gmtime_r(&t, &c);
        uint8_t ext = 0;
        err = readRegs(s_rtc, 0x1C, &ext, 1);
        if (err == ESP_OK && !(ext & kWada)) err = writeReg(s_rtc, 0x1C, ext | kWada);
        if (err == ESP_OK) err = writeReg(s_rtc, 0x17, toBcd(c.tm_min));
        if (err == ESP_OK) err = writeReg(s_rtc, 0x18, toBcd(c.tm_hour));
        if (err == ESP_OK) err = writeReg(s_rtc, 0x19, toBcd(c.tm_mday));
    }
    if (err == ESP_OK) err = clearAlarmFlag(nullptr);
    if (err == ESP_OK && utc != 0) err = writeReg(s_rtc, 0x1E, (ctrl0 & 0x7F) | kAie);  // bit 7 TEST stays 0
    if (err != ESP_OK) ESP_LOGE(TAG, "RTC alarm not %s: %s", utc != 0 ? "armed" : "cleared", esp_err_to_name(err));
    return err;
}

esp_err_t rtcAlarmTake(bool *fired)
{
    *fired = false;
    if (s_rtc == nullptr) s_rtc = addDevice(0x32);
    if (s_rtc == nullptr) return ESP_FAIL;
    // Only an alarm this firmware armed counts (AIE on): the factory firmware
    // leaves the alarm matching every minute with the interrupt off.
    uint8_t ctrl0 = 0;
    bool flag = false;
    esp_err_t err = readRegs(s_rtc, 0x1E, &ctrl0, 1);
    if (err == ESP_OK) err = clearAlarmFlag(&flag);
    *fired = err == ESP_OK && flag && (ctrl0 & kAie) != 0;
    return err;
}

// ---- Power monitor: TI INA226 at 0x41 ------------------------------------
// Config as M5Unified / the factory firmware: 16-sample average, 1.1 ms bus
// and shunt conversion, continuous. Shunt 0.005 Ω (HARDWARE.md §2). Current is
// computed from the shunt voltage (2.5 µV/LSB), so no calibration register.
static i2c_master_dev_handle_t s_ina = nullptr;

static esp_err_t inaRead16(uint8_t reg, uint16_t *out)
{
    uint8_t b[2];
    esp_err_t err = readRegs(s_ina, reg, b, 2);
    *out = (uint16_t)((b[0] << 8) | b[1]);
    return err;
}

static esp_err_t inaInit()
{
    if (s_ina != nullptr) return ESP_OK;
    s_ina = addDevice(0x41);
    if (s_ina == nullptr) return ESP_FAIL;
    // AVG=16 (010), VBUSCT=1.1 ms (100), VSHCT=1.1 ms (100), MODE=111.
    const uint16_t config = 0x4000 | (2u << 9) | (4u << 6) | (4u << 3) | 7u;
    const uint8_t buf[3] = {0x00, (uint8_t)(config >> 8), (uint8_t)(config & 0xFF)};
    esp_err_t err = i2c_master_transmit(s_ina, buf, sizeof(buf), 50);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "INA226 config failed: %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(s_ina);
        s_ina = nullptr;
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(40));  // one full averaged conversion (~35 ms)
    return ESP_OK;
}

// The last reading, so the UI task never waits on I2C (PROJECT.md §1.2).
static portMUX_TYPE s_powerMux = portMUX_INITIALIZER_UNLOCKED;
static float s_volts = 0, s_milliamps = 0;
static bool s_powerValid = false;

esp_err_t refreshPower()
{
    esp_err_t err = inaInit();
    uint16_t bus = 0, shunt = 0;
    if (err == ESP_OK) err = inaRead16(0x02, &bus);
    if (err == ESP_OK) err = inaRead16(0x01, &shunt);
    taskENTER_CRITICAL(&s_powerMux);
    if (err == ESP_OK) {
        s_volts = bus * 1.25e-3f;
        s_milliamps = (int16_t)shunt * 2.5e-6f / 0.005f * 1000.0f;
    }
    s_powerValid = err == ESP_OK;  // a failed read is "unknown", never a stale number
    taskEXIT_CRITICAL(&s_powerMux);
    return err;
}

esp_err_t readPower(float *volts, float *milliamps)
{
    taskENTER_CRITICAL(&s_powerMux);
    const bool valid = s_powerValid;
    *volts = s_volts;
    *milliamps = s_milliamps;
    taskEXIT_CRITICAL(&s_powerMux);
    return valid ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t logPower()
{
    esp_err_t err = inaInit();
    uint16_t id = 0;
    if (err == ESP_OK) err = inaRead16(0xFE, &id);
    float volts = 0, milliamps = 0;
    if (err == ESP_OK) err = refreshPower();
    if (err == ESP_OK) err = readPower(&volts, &milliamps);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "INA226 unreadable: %s", esp_err_to_name(err));
        return err;
    }
    // The cell count is detected, never assumed (LESSONS G34): 2S ≈ 6–8.4 V,
    // 1S ≈ 3–4.2 V; below that no pack is connected.
    const char *pack = volts > 5.0f ? "2S pack" : volts > 2.8f ? "1S pack" : "no battery?";
    ESP_LOGI(TAG, "INA226 (mfr 0x%04X): %.3f V (%s), %+.0f mA through the shunt", (unsigned)id, volts, pack,
             milliamps);
    return ESP_OK;
}

// ---- IMU: Bosch BMI270 at 0x68 --------------------------------------------
// M1 checks presence only (chip ID 0x24). Reading motion needs Bosch's 8 KB
// config upload, which waits until a feature uses the IMU.
esp_err_t logImu()
{
    i2c_master_dev_handle_t dev = addDevice(0x68);
    if (dev == nullptr) return ESP_FAIL;
    uint8_t id = 0;
    esp_err_t err = readRegs(dev, 0x00, &id, 1);
    i2c_master_bus_rm_device(dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "IMU unreadable: %s", esp_err_to_name(err));
        return err;
    }
    if (id != 0x24) {
        ESP_LOGE(TAG, "IMU chip ID 0x%02X, expected 0x24 (BMI270)", (unsigned)id);
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "IMU BMI270 present (chip ID 0x24)");
    return ESP_OK;
}

}  // namespace hb::board
