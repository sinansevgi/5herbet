#pragma once

// Word's editor widget (docs/apps/word.md "Modes", "Performance budget").
// One LVGL object that draws the visible lines itself from hb::word::Text:
// a key relays out only the lines on screen (~30) and invalidates only the
// lines whose picture changed. Document mode styles Markdown in place (markup
// shown on the cursor's line only); code mode is monospace with line numbers
// and syntax colours. LVGL task only.

#include "hb_input.h"
#include "hb_markdown.h"
#include "hb_syntax.h"
#include "hb_text.h"
#include "lvgl.h"

namespace hb::app::word::editor {

enum class Mode : uint8_t { Document, Code };

// Fills `parent`; the object joins `group` (it takes the plain keys, with
// LVGL's key repeat).
lv_obj_t *create(lv_obj_t *parent, lv_group_t *group);

hb::word::Text &text();
void setMode(Mode m, hb::word::Lang lang);
Mode mode();
hb::word::Lang lang();
void setZoom(int level);  // 0..3
void setShowMarks(bool on);
bool showMarks();
void setReadOnly(bool ro);
bool readOnly();

// After the text was replaced (a load): back to the top, everything redrawn.
void reset();
// After edits made through text() by the app: relayout, follow the cursor.
void refresh();

using Notify = void (*)();
void setOnEdit(Notify fn);    // after every edit
void setOnCursor(Notify fn);  // after the cursor or selection moved

// Chords and keys LVGL's group would eat (Tab). True when consumed.
bool chord(const hb::input::KeyEvent &ev);

// Cursor moves (Ctrl+Alt+arrows; the Tab5 keyboard has no Home / End / PgUp / PgDn).
void lineStart();
void lineEnd();
void pageUp();
void pageDown();

// Commands.
void cut();
void copy();
void paste();
void undo();
void redo();
void selectAll();
bool find(const char *needle);  // from the cursor on, wrapping; selects the match
int replaceAll(const char *needle, const char *with);
void gotoLine(int line);        // 0-based
void style(hb::word::Block b);  // the cursor's lines; the same style again = Body
void toggleInline(const char *marker);  // "**", "*", "~~", "`"
void codeBlock();
// The checkbox button: ticks / unticks a checkbox line, else makes the
// cursor's lines checkboxes.
void toggleCheck();
// After a checkbox line was ticked or unticked here (button or tap).
using TickFn = void (*)(int line, bool checked);
void setOnTick(TickFn fn);  // fences the cursor's lines in ``` (or removes the fences around them)

// Tables (docs/apps/word.md "Tables"): the Table menu. Each says why in a
// toast when it cannot run.
bool inTable();  // the cursor is on a table line (Styled view)
void tableInsert();
void tableAddRow();
void tableAddColumn();
void tableDeleteRow();
void tableDeleteColumn();
// After replaceAll: matches left alone because they would change a row's cells.
int replaceSkipped();

// For the format bar: the cursor line's block style (fences counted from the
// top) and the inline style bits (hb::word::Style) at the cursor.
hb::word::Block currentBlock();
uint8_t inlineAtCursor();

}  // namespace hb::app::word::editor
