#pragma once

// hb_settings — the device's settings, in NVS namespace "5herbet"
// (PROJECT.md §7: settings, incl. credentials, live in NVS, never on the card).
//
// Every setting has a default and a range in one pure table (settings_table.h,
// host-tested); get() returns the default for a missing key, set() clamps and
// writes through. Reads and writes are cheap (NVS is in flash, cached), but
// set() is not for every keystroke.

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "settings_keys.h"

namespace hb::settings {

// Opens NVS. If NVS needs erasing to initialise, it is NOT erased (the user
// decides — CLAUDE.md): this logs, returns the error, and settings run on
// their defaults, unsaved.
esp_err_t init();

int32_t get(Key k);
void set(Key k, int32_t value);  // clamped to the key's range, written through
bool persistent();               // false when NVS could not be opened

// Raw blobs under their own NVS keys (≤ 15 chars), for values that are not
// small integers (the PIN's salt and hash). `len` is in/out. ESP_ERR_NOT_FOUND
// when absent.
esp_err_t getBlob(const char *key, void *buf, size_t *len);
esp_err_t setBlob(const char *key, const void *buf, size_t len);
esp_err_t eraseKey(const char *key);

}  // namespace hb::settings
