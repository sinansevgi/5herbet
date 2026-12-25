#pragma once

// hb_lock — the optional screen-lock PIN (DECISIONS 2026-10-16; system.md).
// No encryption: it deters casual use; the card stays readable on a PC.
// The PIN is never stored — a salted SHA-256 is, in NVS ("pin_salt",
// "pin_hash"). When enabled, the lock shows at boot and on every wake (after
// the waking key has been swallowed); while locked, every shortcut is blocked
// and Esc does nothing.
//
// All functions run on the LVGL task / with the LVGL lock held.

namespace hb::lock {

bool enabled();
bool locked();

// Shows the lock if enabled (Ctrl+L, wake, boot).
void lockNow();

// Asks for a new PIN twice and enables the lock; `done(true)` when set.
void choosePin(void (*done)(bool ok));
// Asks for the current PIN and disables the lock.
void disableWithPin(void (*done)(bool ok));

}  // namespace hb::lock
