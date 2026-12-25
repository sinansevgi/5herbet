// The official Tab5 Keyboard (A164): STM32 at I²C 0x6D on the keyboard
// connector (SDA GPIO0, SCL GPIO1), INT on GPIO50, used in HID mode.
// Register map and behaviour: docs/HARDWARE.md §3 (from M5Stack's I²C protocol
// PDF and its MIT driver in M5Tab5-Keyboard-UserDemo, which this replaces with
// ~200 lines over i2c_master — docs/DECISIONS.md 2026-10-16).

#include "hb_input.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace hb::input {

static const char *TAG = "kbd";

constexpr gpio_num_t kSda = GPIO_NUM_0, kScl = GPIO_NUM_1, kInt = GPIO_NUM_50;
constexpr uint8_t kAddr = 0x6D;
constexpr uint32_t kSpeedHz = 400000;  // as the factory demo

constexpr uint8_t kRegIntCfg = 0x00;
constexpr uint8_t kRegIntSta = 0x01;    // write 0: clear, releases INT
constexpr uint8_t kRegEventNum = 0x02;  // write 0: clear the queue
constexpr uint8_t kRegMode = 0x10;      // 1 = HID
constexpr uint8_t kRegHidEvent = 0x30;  // 2 bytes: modifier, usage; FF FF = empty
constexpr uint8_t kRegVersion = 0xFE;
constexpr uint8_t kStaHid = 1u << 1;

constexpr int kHealthMs = 1000;        // hot-plug check period (factory demo)
constexpr int kFailsToDisconnect = 3;  // consecutive failed reads
constexpr int kReconnectMs = 2000;

static i2c_master_bus_handle_t s_bus = nullptr;
static const char *s_busName = "none";
static i2c_master_dev_handle_t s_dev = nullptr;
static TaskHandle_t s_task = nullptr;
static volatile bool s_connected = false;
static volatile bool s_keyLog = false;  // console `keylog on`: every raw event at Info

// The key currently held, so a "modifier + 0" release can name it.
static bool s_held = false;
static hb::keymap::Key s_heldKey;

static esp_err_t readRegs(uint8_t reg, uint8_t *data, size_t len)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, data, len, 50);
}

static esp_err_t writeReg(uint8_t reg, uint8_t value)
{
    const uint8_t buf[2] = {reg, value};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), 50);
}

static esp_err_t newBus(i2c_port_num_t port, bool lp, i2c_master_bus_handle_t *out)
{
    i2c_master_bus_config_t cfg = {};
    cfg.i2c_port = port;
    cfg.sda_io_num = kSda;
    cfg.scl_io_num = kScl;
    if (lp) {
        cfg.lp_source_clk = LP_I2C_SCLK_DEFAULT;
    } else {
        cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    }
    cfg.glitch_ignore_cnt = 7;
    cfg.flags.enable_internal_pullup = true;
    return i2c_new_master_bus(&cfg, out);
}

// The M2 spike (PROJECT.md §13 #2): LP I²C first, so HP I²C 1 stays free for
// Grove; keep LP_I2C_NUM_0 as s_bus even if the keyboard is unplugged at boot!
// Only fall back to HP I²C 1 if opening LP_I2C_NUM_0 itself fails.
static void chooseBus()
{
    esp_err_t err = newBus(LP_I2C_NUM_0, true, &s_bus);
    if (err == ESP_OK) {
        s_busName = "LP I2C";
        if (i2c_master_probe(s_bus, kAddr, 50) == ESP_OK) {
            ESP_LOGI(TAG, "keyboard answers on LP I2C (GPIO0/1)");
        } else {
            ESP_LOGI(TAG, "no keyboard at boot; LP I2C kept for hot-plug (HP I2C 1 stays free for Grove)");
        }
        return;
    }
    ESP_LOGW(TAG, "LP I2C failed (%s); falling back to HP I2C 1", esp_err_to_name(err));
    rtc_gpio_deinit(kSda);
    rtc_gpio_deinit(kScl);
    err = newBus(I2C_NUM_1, false, &s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HP I2C 1 bus failed: %s", esp_err_to_name(err));
        s_bus = nullptr;
        return;
    }
    s_busName = "HP I2C 1";
    if (i2c_master_probe(s_bus, kAddr, 50) == ESP_OK) {
        ESP_LOGW(TAG, "keyboard answers on HP I2C 1");
    } else {
        ESP_LOGI(TAG, "no keyboard on HP I2C 1; kept for hot-plug");
    }
}

static void releaseHeld()
{
    if (!s_held) return;
    KeyEvent ev;
    ev.key = s_heldKey;
    ev.pressed = false;
    ev.source = Source::Tab5Keyboard;
    post(ev);
    s_held = false;
}

static bool connect()
{
    if (s_bus == nullptr) return false;
    if (i2c_master_probe(s_bus, kAddr, 50) != ESP_OK) return false;
    if (s_dev == nullptr) {
        const i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = kAddr,
            .scl_speed_hz = kSpeedHz,
            .scl_wait_us = 0,
            .flags = {},
        };
        if (i2c_master_bus_add_device(s_bus, &cfg, &s_dev) != ESP_OK) return false;
    }
    uint8_t intCfg = 0, version = 0, sta = 0;
    esp_err_t err = readRegs(kRegIntCfg, &intCfg, 1);
    if (err == ESP_OK) err = readRegs(kRegVersion, &version, 1);
    if (err == ESP_OK) err = writeReg(kRegMode, 1);  // HID; clears the old mode's queue
    // Keys typed while nobody was listening (before boot, or while unplugged
    // from this Tab5) are still queued in HID mode, and writing 0 to EVENT_NUM
    // did not drop them on this keyboard: read them out and throw them away,
    // or they replay as text.
    int stale = 0;
    for (uint8_t count = 0; err == ESP_OK && stale < 64; ) {
        err = readRegs(kRegEventNum, &count, 1);
        if (err != ESP_OK || count == 0) break;
        uint8_t ev[2];
        err = readRegs(kRegHidEvent, ev, 2);
        if (ev[0] == 0xFF && ev[1] == 0xFF) break;
        ++stale;
    }
    if (err == ESP_OK) err = readRegs(kRegIntSta, &sta, 1);
    if (err == ESP_OK) err = writeReg(kRegEventNum, 0);
    if (err == ESP_OK) err = writeReg(kRegIntSta, 0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "keyboard setup failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "keyboard connected on %s: firmware 0x%02X, INT_CFG 0x%02X, HID mode, %d stale events dropped",
             s_busName, (unsigned)version, (unsigned)intCfg, stale);
    return true;
}

void setKeyLog(bool on) { s_keyLog = on; }

static void handleHid(uint8_t modifier, uint8_t usage)
{
    if (s_keyLog) ESP_LOGI(TAG, "raw mod 0x%02X usage 0x%02X", (unsigned)modifier, (unsigned)usage);
    if (usage == 0) {  // "modifier + 0" = release
        releaseHeld();
        return;
    }
    hb::keymap::Key key;
    if (!hb::keymap::translate(usage, modifier, &key)) return;
    releaseHeld();  // one key at a time: a new press ends the last
    KeyEvent ev;
    ev.key = key;
    ev.pressed = true;
    ev.source = Source::Tab5Keyboard;
    post(ev);
    s_held = true;
    s_heldKey = key;
}

// Reads every queued HID event, then clears the status to release INT.
static esp_err_t drain()
{
    for (int pass = 0; pass < 8; ++pass) {
        uint8_t sta = 0, count = 0;
        esp_err_t err = readRegs(kRegIntSta, &sta, 1);
        if (err != ESP_OK) return err;
        if (sta & kStaHid) {
            err = readRegs(kRegEventNum, &count, 1);
            if (err != ESP_OK) return err;
            for (int i = 0; i < count && i < 32; ++i) {
                uint8_t ev[2];
                err = readRegs(kRegHidEvent, ev, 2);
                if (err != ESP_OK) return err;
                if (ev[0] == 0xFF && ev[1] == 0xFF) break;
                handleHid(ev[0], ev[1]);
            }
        }
        err = writeReg(kRegIntSta, 0);
        if (err != ESP_OK) return err;
        if (gpio_get_level(kInt) != 0) break;  // INT released: queue empty
    }
    return ESP_OK;
}

static void IRAM_ATTR intIsr(void *)
{
    BaseType_t woken = pdFALSE;
    if (s_task != nullptr) vTaskNotifyGiveFromISR(s_task, &woken);
    portYIELD_FROM_ISR(woken);
}

static void disconnect(const char *why)
{
    ESP_LOGW(TAG, "keyboard disconnected (%s)", why);
    releaseHeld();
    s_connected = false;
    if (s_dev != nullptr) {
        i2c_master_bus_rm_device(s_dev);
        s_dev = nullptr;
    }
}

static void keyboardTask(void *)
{
    chooseBus();
    int fails = 0;
    for (;;) {
        if (!s_connected) {
            if (connect()) {
                s_connected = true;
                fails = 0;
            } else {
                vTaskDelay(pdMS_TO_TICKS(kReconnectMs));
                continue;
            }
        }
        const bool woke = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(kHealthMs)) > 0;
        if (woke || gpio_get_level(kInt) == 0) {
            if (drain() == ESP_OK) {
                fails = 0;
            } else if (++fails >= kFailsToDisconnect) {
                disconnect("reads failing");
            }
            continue;
        }
        // Quiet for a second: the hot-plug check — not while a key is held or the
        // interrupt line is low (a probe then races the report read).
        if (s_held || gpio_get_level(kInt) == 0) continue;
        uint8_t version = 0;
        if (readRegs(kRegVersion, &version, 1) == ESP_OK) {
            fails = 0;
        } else if (++fails >= kFailsToDisconnect) {
            disconnect("no answer");
        }
    }
}

esp_err_t startTab5Keyboard()
{
    if (s_task != nullptr) return ESP_OK;
    gpio_config_t io = {};
    io.pin_bit_mask = 1ULL << kInt;
    io.mode = GPIO_MODE_INPUT;
    io.pull_up_en = GPIO_PULLUP_ENABLE;
    io.intr_type = GPIO_INTR_NEGEDGE;  // INT is low while the queue is non-empty
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) return err;
    err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
    // The one task this keyboard costs (PROJECT.md §4.3): 3 KB, sized down
    // later from the stack-headroom report.
    if (xTaskCreate(keyboardTask, "kbd", 3072, nullptr, 5, &s_task) != pdPASS) return ESP_ERR_NO_MEM;
    return gpio_isr_handler_add(kInt, intIsr, nullptr);
}

bool tab5KeyboardConnected() { return s_connected; }

}  // namespace hb::input
