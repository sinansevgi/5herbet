#pragma once

// The logs of Mesh and IRC: Home/Messages/<network>/<conversation>.log, plain
// lines, appended by the hb_alerts task (docs/apps/mesh.md §6).

#include "hb_chat.h"

namespace hb::chat::log {

// Before the first of the others, off the UI task, the card and zone being up.
void start();
// Queued; never waits for the card. Nothing without a card.
void write(const char *network, const char *name, const Message &m);
bool failed();  // the card could not be written
// The last hundred lines of each log of a network, oldest first. `name` is the
// file's, without ".log". Reads the card: at boot only.
void readBack(const char *network, void (*line)(const char *name, Message m));

}  // namespace hb::chat::log
