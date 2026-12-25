#pragma once

namespace wiring {

// `put <bytes> <crc32 hex> <path>`: the next <bytes> on the USB port are the
// file (tools/tab5d.py put). New files only; written as <path>.part and
// renamed once the CRC matches. For getting test files onto the card.
void cmdPut(const char *args);

// `get <path>`: the file as a binary reply (tools/tab5d.py get), framed like
// a capture: "HBGET1 <bytes> <crc32 hex>\n", the bytes, "\nHBEND\n".
// Up to 32 MB, read whole into PSRAM — on the reply task, not the LVGL task.
void cmdGet(const char *args);

// `capture`: the panel framebuffer (tools/tab5d.py capture):
// "HBCAP1 <w> <h> <bytes> <crc32 hex>\n", RGB565, "\nHBEND\n". The frame is
// copied to PSRAM under the LVGL lock and sent by the reply task at idle
// priority, so the LVGL task is free within milliseconds (LESSONS 66).
void cmdCapture(const char *args);

}  // namespace wiring
