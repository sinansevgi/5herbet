#include "hb_console.h"

#include <unistd.h>

#include <cstdio>
#include <cstring>

#include "driver/usb_serial_jtag_vfs.h"
#include "hal/usb_serial_jtag_ll.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_lvgl_port.h"

namespace hb::console {

static const char *TAG = "console";

struct Command {
    const char *name;
    Handler handler;
};

constexpr int kMaxCommands = 48;
static Command s_commands[kMaxCommands];
static int s_count = 0;
// The command line being typed.
static char s_line[192];
static size_t s_len = 0;
static volatile bool s_inputPaused = false;

void add(const char *name, Handler handler)
{
    if (s_count == kMaxCommands) {
        ESP_LOGE(TAG, "command table full; '%s' not added", name);
        return;
    }
    s_commands[s_count++] = {name, handler};
}

static void cmdHelp(const char *)
{
    printf("commands:");
    for (int i = 0; i < s_count; ++i) printf(" %s", s_commands[i].name);
    printf("\n");
}

static void dispatch(char *line)
{
    char *args = strchr(line, ' ');
    if (args != nullptr) *args++ = '\0';
    else args = line + strlen(line);
    for (int i = 0; i < s_count; ++i) {
        if (strcmp(line, s_commands[i].name) == 0) {
            s_commands[i].handler(args);
            return;
        }
    }
    ESP_LOGW(TAG, "unknown command '%s' (try 'help')", line);
}

// LVGL timer: drain whatever has arrived, one line at a time.
//
// Straight from the hardware FIFO: without the USB-Serial-JTAG driver, IDF's
// non-blocking read() never returns data (its "bytes available" is 0 unless the
// driver is installed), the 64-byte FIFO then never drains, and the host's
// writes stall ("Write timeout"). Nothing else reads stdin here.
static void feed(const uint8_t *buf, uint32_t n)
{
    for (uint32_t i = 0; i < n; ++i) {
        const char c = buf[i];
        if (c == '\r' || c == '\n') {
            s_line[s_len] = '\0';
            if (s_len > 0) dispatch(s_line);
            s_len = 0;
        } else if (s_len < sizeof(s_line) - 1) {
            s_line[s_len++] = c;
        } else {
            s_len = 0;  // overlong line: drop it
        }
    }
}

static void poll(lv_timer_t *)
{
    uint8_t buf[64];
    uint32_t n;
    while (!s_inputPaused && usb_serial_jtag_ll_rxfifo_data_available() &&
           (n = usb_serial_jtag_ll_read_rxfifo(buf, sizeof(buf))) > 0)
        feed(buf, n);
}

// `reboot`: a clean restart, e.g. so tools see the port re-enumerate.
static void cmdReboot(const char *)
{
    ESP_LOGW(TAG, "rebooting on request");
    esp_restart();
}

esp_err_t start()
{
    add("help", cmdHelp);
    add("reboot", cmdReboot);
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    lv_timer_create(poll, 100, nullptr);
    lvgl_port_unlock();
    ESP_LOGI(TAG, "developer console ready ('help')");
    return ESP_OK;
}

void pauseInput(bool paused) { s_inputPaused = paused; }

size_t readRaw(void *buf, size_t max)
{
    if (!usb_serial_jtag_ll_rxfifo_data_available()) return 0;
    return usb_serial_jtag_ll_read_rxfifo(static_cast<uint8_t *>(buf), (uint32_t)max);
}

void beginBinary()
{
    fflush(stdout);
    esp_log_level_set("*", ESP_LOG_NONE);
    usb_serial_jtag_vfs_set_tx_line_endings(ESP_LINE_ENDINGS_LF);
}

void endBinary()
{
    fflush(stdout);
    usb_serial_jtag_vfs_set_tx_line_endings(ESP_LINE_ENDINGS_CRLF);
    esp_log_level_set("*", ESP_LOG_INFO);
}

bool writeRaw(const void *data, size_t len)
{
    // Straight to the FIFO, waiting up to 2 s for the host per packet: IDF's
    // console writer drops data after 50 ms without a host read, and through
    // the old dev machine's VM the host was sometimes slower than that — a
    // capture then failed its checksum. Blocking is fine on the idle-priority
    // sender task (main/dev_put.cpp), never on the LVGL task (LESSONS 66).
    const auto *p = static_cast<const uint8_t *>(data);
    while (len > 0) {
        const int64_t deadline = esp_timer_get_time() + 2000000;
        while (!usb_serial_jtag_ll_txfifo_writable()) {
            if (esp_timer_get_time() > deadline) return false;
            esp_rom_delay_us(20);
        }
        const uint32_t n = usb_serial_jtag_ll_write_txfifo(p, len > 64 ? 64 : (uint32_t)len);
        usb_serial_jtag_ll_txfifo_flush();
        p += n;
        len -= n;
    }
    return true;
}

}  // namespace hb::console
