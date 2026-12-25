#pragma once

// hb_app_pictures — Pictures: a basic viewer (docs/apps/pictures.md; M8).
// Opened from Files through hb_open; never changes a file.

#include "hb_shell.h"

namespace hb::app::pictures {

const hb::shell::App *app();
// Shows `path` (absolute) and switches to Pictures.
void openPath(const char *path, bool readOnly);
// Before Files renames, moves or deletes `path`: let go of it.
void releasePath(const char *path);

}  // namespace hb::app::pictures
