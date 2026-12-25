#pragma once

#include <string>

// hb_shell — the EPOC-style shell (PROJECT.md §4.2, §5.1):
//
//   ┌──────────────────────────────── content 1088×624 ──┬─ toolbar 192 ─┐
//   │ menu bar (Ctrl+Space / tap the title) overlays here │ title (= menu) │
//   │                                                      │ 4 commands     │
//   │                                                      │ analog clock   │
//   │                                                      │ status line    │
//   ├──────────────────────────────── app bar 1280×96 ─────┴────────────────┤
//   │ System · up to 7 pinned apps · Extras — Alt+1…9 by position          │
//
// The bar (DECISIONS 2026-10-17): System is always first, Extras always last;
// between them the apps the user pinned. Every other app is in Extras, a
// folder the shell draws itself. Pinning moves an app out of Extras;
// unpinning moves it back (long-press, Ctrl+K, or the App bar page).
//
// Apps are resident: each gets a content container created on first show and
// kept; switching hides one and shows another, so state survives. There is no
// Save: apps persist on their own. Every command lives in the menu with its
// shortcut (Ctrl/Alt only — the Tab5 Keyboard has no Shift or Fn).
//
// All functions run on the LVGL task or with the LVGL lock held.

#include <cstdint>

#include "esp_err.h"
#include "hb_dialog.h"
#include "hb_input.h"
#include "hb_palette.h"
#include "lvgl.h"

namespace hb::shell {

constexpr int kSlots = 9;  // bar cells: System, 7 pinned, Extras
constexpr int kScreenW = 1280, kScreenH = 720;
constexpr int kAppBarH = 96;
constexpr int kToolbarW = 192;
constexpr int kContentW = kScreenW - kToolbarW;  // 1088
constexpr int kContentH = kScreenH - kAppBarH;   // 624
constexpr int kToolCount = 4;                    // commands that fit above the clock

using Action = void (*)();

// A toolbar command: placeholder icon (an LV_SYMBOL_* string) + short label,
// and the shortcut printed under it (PROJECT.md §1.4: every command shows its
// shortcut); nullptr prints nothing.
struct Tool {
    const char *symbol;
    const char *label;
    Action run;
    const char *shortcut = nullptr;
};

// A menu item. `code` + `mods` are the shortcut (hb::keymap codes; mods
// kCtrl/kAlt); code 0 = no shortcut. `shortcut` is how it is printed.
struct MenuItem {
    const char *label;
    const char *shortcut;
    uint32_t code;
    uint8_t mods;
    Action run;
};

struct Menu {
    const char *title;
    const MenuItem *items;
    int count;
};

struct App {
    const char *id;      // stable, saved in the pinned list: "agenda"
    const char *name;    // toolbar title and app-bar label
    const char *symbol;  // placeholder app-bar icon (LV_SYMBOL_*)
    const Tool *tools;   // up to kToolCount
    int toolCount;
    const Menu *menus;
    int menuCount;
    void (*create)(lv_obj_t *content);                // once, on first show
    void (*onShow)();                                 // may be nullptr
    void (*onHide)();                                 // may be nullptr
    bool (*onKey)(const hb::input::KeyEvent &ev);     // before LVGL focus; may be nullptr
    lv_group_t *(*group)();                           // the app's focus group; may be nullptr
    void (*onZoom)(int level);                        // 0..3; may be nullptr
    // Asked for every Ctrl+letter before the shell's and the menus' own, while
    // no dialog or menu is open: a terminal sends them to its host (nano needs
    // Ctrl+K and Ctrl+T). Ctrl+L (the bag lock) stays the shell's.
    bool (*takesCtrl)(const hb::input::KeyEvent &ev) = nullptr;
};

// System: bar cell 1, never in Extras.
void setSystemApp(const App *app);
// Every other app, in Extras' order. Up to 24.
void registerApp(const App *app);

// Builds the frame, loads the pinned list, installs the global key handler
// and the sleep timer, and shows System. Call with the LVGL lock NOT held.
esp_err_t start();

// A shortcut that works in every app (outside dialogs and the menu), wired by
// main: Ctrl+Q -> Word's journal capture. Up to 4. `keys` / `does` label it
// in the shortcut list ("Ctrl+Q", "capture into today's journal").
void setGlobalShortcut(uint32_t code, uint8_t mods, Action run, const char *keys, const char *does);

// The shortcut list (Alt+H, from any app): this app's keys first, then the
// global ones, then every other app's — built from the menus.
void openShortcuts();
// The same list as Markdown (for a file). Call after every app is registered.
std::string shortcutsMarkdown();

void switchTo(int cell);  // bar cell 0–8 (Alt+1…9); an empty cell does nothing
void switchToApp(const char *id);
const App *currentApp();

// Pin / unpin / move one app: a small dialog (also what a long-press opens).
void openAppActions(const char *id, hb::dialog::Done after = nullptr);
// The Control-panel "App bar" page: every app, where it is, tap to change.
void openAppBarPage(hb::dialog::Done back);

// Rebuilds the toolbar clock after the clock-face setting changed.
void applyClockFace();

void openMenu();
void closeMenu();
bool menuOpen();

// The view the current app is showing ("Week"), in small type under the
// toolbar title; nullptr clears it. Cleared on every app switch — the app's
// onShow sets it again.
void setViewTitle(const char *view);

void setToolbarVisible(bool visible);
// Changes toolbar button `i`'s symbol and label (and the shortcut printed
// under it, when given) while `app` is on screen (the app's own table returns
// on the next switch). Cheap when unchanged.
void setToolFace(const App *app, int i, const char *symbol, const char *label, const char *shortcut = nullptr);
bool toolbarVisible();

// A short mark for the status line from below the shell ("TRK" while a
// track records), read with each status refresh (LVGL task). Wired in main.
using StatusMark = const char *(*)();
void setStatusMark(StatusMark fn);

// One line at the bottom of the content area for 3 s (PROJECT.md §5.5).
void toast(const char *text);

// Wakes a sleeping screen as a key would (and shows the PIN lock when set);
// on a lit screen, restarts the sleep countdown. For alerts.
void wakeScreen();

// The panel correction as saved in settings (Screen -> Colour).
palette::Correction correctionFromSettings();

// A mode that takes the device over (Web desk): no app switch, shortcut or menu
// while it is on, only its dialog, alerts, brightness and the bag lock. The PIN
// is not asked when the screen wakes; if it would have been, it is asked when
// the mode ends.
void setTakeover(bool on);

// Screen off now, as the timeout would (alarms keep ringing).
void sleepNow();

// The bag lock (docs/apps/system.md "Bag lock", Ctrl+L in every app): screen
// off, every touch and key ignored until Ctrl+U twice within a second or the
// slider on the lock panel. Alarms still ring and light the screen, but can
// only be answered after unlocking. The state survives a power cycle.
// LVGL task / lock held.
void bagLock();
bool bagLocked();
// Any task: seconds since the bag lock was engaged, -1 when not locked.
int64_t bagLockedSeconds();

// Called by the Screen settings when brightness or sleep time change.
void applyScreenSettings();

}  // namespace hb::shell
