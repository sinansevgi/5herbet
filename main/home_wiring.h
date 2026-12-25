#pragma once

namespace wiring {

// Creates /sd/Home and its folders; moves the old /sd/5herbet/word documents
// there once. After the card is mounted, before the apps start.
void prepareHome();

}  // namespace wiring
