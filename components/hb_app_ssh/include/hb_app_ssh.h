#pragma once

// hb_app_ssh — a terminal to the user's own machines (docs/apps/ssh.md).

#include "hb_shell.h"

namespace hb::app::ssh {

const hb::shell::App *app();

// Makes the Tab5's key pair if there is none (~40 ms, once) and puts its public
// half in Home/SSH/tab5.pub. At boot, off the UI task, after the card is up.
void start();

}  // namespace hb::app::ssh
