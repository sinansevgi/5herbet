#pragma once

// hb_app_sheet — the small spreadsheet over CSV files (docs/apps/sheet.md).

#include "hb_shell.h"

namespace hb::app::sheet {

const hb::shell::App *app();

// Reads the draft (what was not saved when the device went off) and registers
// the save hook. At boot, off the UI task, after the card is up.
void start();

// Opens a .csv (hb_open handler). Asks first when the open sheet is unsaved.
void openPath(const char *path, bool readOnly);
// Before the file at or below `path` is renamed, moved or deleted.
void releasePath(const char *path);

// The open sheet's file was changed elsewhere (Web desk): read again, unless
// something here is unsaved (saving then asks, as always).
void reloadIfChanged();

}  // namespace hb::app::sheet
