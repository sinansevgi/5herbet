#pragma once

// Which storage this start uses, and the card work the last run asked for
// (docs/STORAGE.md): Prepare card, or copy the Tab5's memory to the card.
// Main task, before any store opens.
namespace wiring {
void startStorage();
}
