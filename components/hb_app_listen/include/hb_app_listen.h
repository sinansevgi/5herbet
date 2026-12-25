#pragma once

// hb_app_listen — Listen (docs/apps/listen.md; M9): browse /sd/Home/Music by
// folder and play its tracks in order; playback goes on across apps and with
// the screen off. Podcasts come next.

#include "hb_shell.h"

namespace hb::app::listen {

const hb::shell::App *app();
// Plays `path` (an MP3 or WAV, from Files), then the rest of its folder, and
// switches to Listen.
void openPath(const char *path, bool readOnly);
// Before Files renames, moves or deletes `path`: stop playing it.
void releasePath(const char *path);

}  // namespace hb::app::listen
