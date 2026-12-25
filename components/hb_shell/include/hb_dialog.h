#pragma once

// hb_dialog — the shell's one dialog (PROJECT.md §5.1): centred, framed,
// titled; fields stacked as label / value rows; buttons labelled with their
// keys, "[Esc] Cancel  [Enter] OK". Tab or Up/Down move between fields;
// Left/Right change the focused value. One dialog at a time. A tap outside
// the dialog closes it like Esc (Cancel), unless it is not escapable.
//
// Fields apply as they change (no Save — PROJECT.md §4.2); OK and Cancel both
// just close unless the caller passes handlers.

#include "hb_calendar.h"
#include "lvgl.h"

namespace hb::dialog {

using Done = void (*)(bool ok);

// Opens a dialog of `width` px and returns its body container, to which the
// field helpers below add rows. `done` (may be nullptr) runs when the dialog
// is closed by OK/Cancel — not when another open() replaces it.
lv_obj_t *open(const char *title, int width, Done done = nullptr);
void close(bool ok);
bool isOpen();

// Routes a key while a dialog is open; returns true when consumed. Arrows and
// Enter go to the focused item when it is a list row or grid cell (it carries
// kActivatable); elsewhere Enter is OK and Up/Down move between fields.
bool handleKey(uint32_t code, uint8_t mods);

// The dialog's focus group (for a grid or list placed in its body).
lv_group_t *group();

// Marks an object that handles its own arrows/Enter inside a dialog.
constexpr lv_obj_flag_t kActivatable = LV_OBJ_FLAG_USER_1;

using IntChanged = void (*)(int32_t value);
using Changed = void (*)();

// A labelled slider; Left/Right step by `step`.
lv_obj_t *addSlider(lv_obj_t *body, const char *label, int32_t min, int32_t max, int32_t value,
                    IntChanged changed, int32_t step = 5);

// A labelled choice among `options` (Left/Right or tap cycles). Returns the
// value label.
lv_obj_t *addChoice(lv_obj_t *body, const char *label, const char *const *options, int count, int selected,
                    IntChanged changed);

// A read-only label / value row. Returns the value label (pages refresh it).
lv_obj_t *addInfo(lv_obj_t *body, const char *label, const char *value);

// A labelled button: Enter or a tap runs `action(userData)` — after the
// current event, so the action may open another dialog. Returns the button.
using Action = void (*)(void *userData);
lv_obj_t *addAction(lv_obj_t *body, const char *label, const char *text, Action action, void *userData);

// A one-line text field mirrored into `buf` (size bytes incl. NUL) as it
// changes. Enter is OK. With no hardware keyboard attached an on-screen
// keyboard appears (touch complete), the dialog moves up to make room, and its
// OK key is OK. `password` masks the text.
lv_obj_t *addText(lv_obj_t *body, const char *label, char *buf, size_t size, bool password,
                  Changed changed = nullptr);

// A masked PIN field with a touch number pad (its ✓ key is OK). The digits
// are mirrored into `buf` (size ≥ 9) as they change, so `done` can read them.
lv_obj_t *addPin(lv_obj_t *body, char *buf, size_t size);

// Spinner fields (docs/apps/agenda.md "Dialogs"). Each part is its own focus
// stop: Left/Right step it, digits type it (e.g. "14", "2027"), a tap on its
// left half steps down and on its right half up. The target is written as it
// changes; `changed` (may be nullptr) runs after.
//
// A date as day / month / year in International's order, with its weekday.
lv_obj_t *addDate(lv_obj_t *body, const char *label, hb::time::LocalDate *date, Changed changed = nullptr);
// A wall time as hour : minute; Left/Right move the minute by `step`.
lv_obj_t *addTime(lv_obj_t *body, const char *label, hb::time::WallMinutes *minutes, int step = 5,
                  Changed changed = nullptr);
// A whole number in [min, max] with an optional unit ("days").
lv_obj_t *addNumber(lv_obj_t *body, const char *label, int32_t *value, int32_t min, int32_t max, const char *unit,
                    Changed changed = nullptr);

// Weekdays as seven toggles in International's week order (bit per
// tm_wday, 0 = Sunday). One focus stop: Left/Right move the cursor, Space
// toggles; a tap toggles the day under it.
lv_obj_t *addWeekdays(lv_obj_t *body, const char *label, uint8_t *mask, Changed changed = nullptr);

// Another button left of Cancel, labelled with its key ("[Ctrl+X] Delete").
// Runs after the current event (it may close or reopen the dialog).
void addButton(const char *text, Action action, void *userData);

// Chords for this dialog (Ctrl+X Delete…): asked first, before Esc/Enter.
// Cleared when the dialog closes or is replaced.
using KeyFn = bool (*)(uint32_t code, uint8_t mods);
void setKeyHandler(KeyFn fn);

// Moves the keyboard focus to a field (after a dialog was rebuilt).
void focus(lv_obj_t *field);

// While false, Esc does not close the dialog (the screen lock).
void setEscapable(bool escapable);

// For a dialog with nothing to confirm (an icon grid): leaves one
// "[Esc] Close" button, so touch can always close what Esc can. Hides both
// only when setEscapable(false) was called first (the lock).
void hideButtons();

// Measures the open dialog again. For one that came out too tall: a layout run
// while its rows were still being added fixed its height.
void refit();

// Makes the backdrop opaque, hiding the screen behind (the lock).
void setOpaque();

}  // namespace hb::dialog
