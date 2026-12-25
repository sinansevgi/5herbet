#pragma once

// hb_app_irc — an IRC client (docs/apps/irc.md).

#include "hb_shell.h"

namespace hb::app::irc {

const hb::shell::App *app();

// The servers, the last lines of each conversation, the connections. At boot,
// off the UI task, after the card and the zone and before hb::alerts::start().
void start();

}  // namespace hb::app::irc
