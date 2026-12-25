#pragma once

// hb_app_files — Files: the SD card as folders and files (docs/apps/files.md;
// DECISIONS 2026-10-17 "Data is dropped for Files", 2026-10-18 "M7").
// Every file operation goes through hb_store; a file opens in the app that
// registered its type (hb_open.h) — no app includes another.

#include "hb_shell.h"

namespace hb::app::files {

const hb::shell::App *app();

// Shows Files at a folder under /sd/Home (anything else shows Home).
void showFolder(const char *path);

}  // namespace hb::app::files
