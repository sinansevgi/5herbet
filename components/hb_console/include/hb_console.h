#pragma once

// hb_console — a line-oriented developer console on the USB-Serial-JTAG port
// (/dev/ttyACM0). Tools in tools/ send one command per line. (A UART0 mirror
// for a USB-UART adapter on the M5-Bus was removed on 2026-12-10: no adapter,
// and the bus carries the GPS module.)
//
// No task of its own: an LVGL timer polls the port every 100 ms, so command
// handlers run on the LVGL task *with the LVGL lock held* and may touch the UI
// directly (and freeze it while they run — fine for developer commands).
//
// The console keeps IDF's default no-driver mode, which drops output when the
// host is not reading instead of blocking: a stalled USB link can never stall
// the firmware.

#include <cstddef>

#include "esp_err.h"

namespace hb::console {

// Runs on the LVGL task, lock held. `args` is the rest of the line ("" if none).
using Handler = void (*)(const char *args);

// Starts polling. Call once, after the display (LVGL) is up.
esp_err_t start();

// Registers a command. Names and handlers must outlive the program.
void add(const char *name, Handler handler);

// Writes raw bytes with no newline conversion and with every other log line
// suppressed while it runs, for binary replies (screen capture). Returns false
// if the host stopped reading part-way (the reply is then incomplete; the
// tool's checksum will say so).
//
// Busy-waits on the USB FIFO: call it from a task at tskIDLE_PRIORITY, never
// from the LVGL task — a long reply there starves IDLE1 and the task
// watchdog's register dump, which no log level silences, lands inside the
// reply (LESSONS 66).
bool writeRaw(const void *data, size_t len);

// Raw input (the developer `put`): while paused, the poll timer leaves the
// USB port alone and readRaw() reads its FIFO directly, from any task.
void pauseInput(bool paused);
size_t readRaw(void *buf, size_t max);

// Brackets a binary reply: logs off and LF-only line endings, then back.
void beginBinary();
void endBinary();

}  // namespace hb::console
