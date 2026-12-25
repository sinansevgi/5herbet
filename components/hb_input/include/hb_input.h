#pragma once

// hb_input — the machine service for keys (docs/PROJECT.md §4.1, §5.9).
//
// * One LVGL keypad input device that always exists, keyboard or not
//   (LESSONS G37): injected keys, global bindings and focus groups work on a
//   keyboard-less device, and a keyboard plugged in later attaches to it.
// * Every key passes a global handler *before* LVGL (LVGL only delivers keys
//   to the focused widget): Ctrl/Alt commands, Esc, and wake.
// * While "asleep", the first key press wakes the device and is swallowed —
//   it must not also act (PROJECT.md §5.9). So is its release.
// * Ctrl/Alt chords never reach LVGL as text, whether handled or not.
//
// Sources post KeyEvents from their own tasks (the Tab5 Keyboard reader, USB
// HID later); the LVGL keypad read callback drains them on the LVGL task.

#include <cstdint>

#include "esp_err.h"
#include "hb_keymap.h"
#include "lvgl.h"

namespace hb::input {

enum class Source : uint8_t { Tab5Keyboard, Usb, Injected };

struct KeyEvent {
    hb::keymap::Key key;
    bool pressed = true;
    Source source = Source::Injected;
};

// Runs on the LVGL task with the LVGL lock held. Return true to consume the
// event (its release is then consumed too).
using GlobalHandler = bool (*)(const KeyEvent &ev);
using WakeHandler = void (*)();

// Creates the keypad device on `disp`. Call with the LVGL lock *not* held.
esp_err_t start(lv_display_t *disp);
lv_indev_t *keypad();

void setGlobalHandler(GlobalHandler handler);
void setWakeHandler(WakeHandler handler);

// From any task. Never blocks; a full queue drops the event (and logs).
void post(const KeyEvent &ev);

// Key repeat: first repeat after `delayMs`, then every `rateMs` (LVGL's own
// keypad repeat). Call after start(), LVGL lock held.
void setRepeat(uint32_t delayMs, uint32_t rateMs);

// Sleep state as the input layer sees it: set by whoever turns the screen off.
void setAsleep(bool asleep);
bool asleep();
// The bag lock (docs/apps/system.md "Bag lock"): while locked every key is
// swallowed before anything sees it — alerts and the wake rule included —
// except the unlock sequence (hb_unlock.h: Ctrl+U twice within a second).
// The handler runs on the LVGL task, lock held: `unlocked` false = the first
// Ctrl+U (show the hint), true = unlocked (the lock is already released).
using LockedHandler = void (*)(bool unlocked);
void setLockedHandler(LockedHandler handler);
void setLocked(bool locked);
bool locked();
// Milliseconds since the last key event of any kind.
uint32_t idleMs();

// ---- The official Tab5 Keyboard (I²C 0x6D, INT on GPIO50) ----------------
// Starts the reader task: bus on the keyboard connector (GPIO0/1; LP I²C is
// tried first, then HP I²C 1), HID mode, interrupt-driven, hot-plug every 1 s.
// Absent keyboard is a normal state.
esp_err_t startTab5Keyboard();
bool tab5KeyboardConnected();

// Logs every raw Tab5 Keyboard event (modifier, HID usage) at Info — for
// checking what a printed key sends (console `keylog on|off`).
void setKeyLog(bool on);

}  // namespace hb::input
