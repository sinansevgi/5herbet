# Word — spec (M7)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware. On-screen keyboard: ran on hardware (2026-12-19). Outline folding and tables: ran on hardware (2026-12-19). |
| **Code** | `components/hb_app_word/` (`word.cpp`, `editor.cpp`) |
| **Logic (pure, host-tested)** | `hb_word`: `hb_text.h`, `hb_markdown.h`, `hb_syntax.h`, `hb_tasks.h` |
| **Tests** | `tests/test_text.cpp`, `test_markdown.cpp`, `test_syntax.cpp`, `test_tasks.cpp` |
| **Decisions** | DECISIONS 2026-10-18 "M7 decisions", "Word as built", "Word looks like Pocket Word", "Home folder …" |

Bar cell 4. Writing and thinking: documents, the daily journal, quick capture,
code and plain text (PROJECT.md §6.3; DECISIONS 2026-10-16 "one editor app",
2026-10-18 "M7 decisions"). Files on the card are GitHub/Obsidian-flavoured
Markdown; the interface is Psion Word's.

## Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| Text buffer: lines in PSRAM, cursor, selection, edit operations | `hb_word` `hb_text.h` | yes |
| Undo / redo: grouped operations (typing a word is one step) | `hb_word` `hb_text.h` | yes |
| Markdown classes: a line's block style + inline spans (with the markup's byte ranges, so it can be hidden) | `hb_word` `hb_markdown.h` | yes |
| Syntax colouring: per-line tokens with a carried state (block comments, fences) | `hb_word` `hb_syntax.h` | yes |
| Find / replace, word count, outline (headings), go-to-line | `hb_word` | yes |
| Task lines: `- [ ]` detection, the `<!-- todo:ID -->` anchor, the date words ("tomorrow", "fri", "21 oct", "at 15:00") | `hb_word` `hb_tasks.h` | yes |
| Journal paths and the capture heading | `hb_word` | yes |
| Document load/save (atomic, off the UI task), autosave timer | `hb_app_word` via `hb_store` | platform |
| `Editor` widget: visible rows only, one object per row | `hb_app_word` | UI |
| Task → to-do, tick reconciliation | `main` wiring (Word ↔ `hb_time`) | platform |

## Modes

Chosen by extension, switched with **Ctrl+M**:

- **Document** (`.md`, `.markdown`, journal): proportional face, styles drawn
  in place, markup hidden except on the cursor's line. Text wraps at the
  window; a soft-wrapped row is not a line.
- **Code** (everything else, and `.md` on request): monospace face, line
  numbers in a gutter, syntax colouring, no wrap (horizontal scroll), the
  current line tinted, auto-indent (keeps the previous line's indent; Tab
  inserts 4 spaces, or a tab in a file that already uses tabs).

Colouring languages (basic: keywords, strings, comments, numbers, and for
Markdown the block styles): C/C++ (`.c .h .cpp .hpp .ino`), Python (`.py`),
JavaScript/JSON (`.js .ts .json`), shell (`.sh`), INI/TOML/YAML
(`.ini .toml .yml .yaml .conf`), CSV (columns tinted), Markdown. Anything
else is plain text. Colours are theme roles (`syntax.keyword`, …).

## Document mode — what Markdown can say

| Style (Styles menu) | Markdown | Drawn as |
| :--- | :--- | :--- |
| Title / Heading 1–3 | `#`, `##`, `###` | larger/bold face |
| Body | plain paragraph | body face |
| Bullet | `- ` | • with hanging indent |
| Numbered | `1. ` | renumbered as typed |
| Checkbox | `- [ ] ` / `- [x] ` | ☐ / ☑, tap toggles |
| Quote | `> ` | bar at the left, muted |
| Code block | ```` ``` ```` fence | monospace, framed |
| Rule | `---` | a line |

Inline: **bold** `**…**`, *italic* `*…*`, ~~strike~~ `~~…~~`, `code`,
links `[text](url)`, wiki links `[[name]]` (open a document by name), tables
(`| a | b |`, drawn as aligned columns and edited cell by cell — "Tables" below). Nothing else:
no underline, alignment or font size (DECISIONS 2026-10-18).

Show formatting marks (**Ctrl+P**): ¶ at line ends, · for spaces, → for tabs,
and the markup shown on every line.

**Outline** (**Ctrl+O**): the headings as an indented list; Enter or a tap
jumps. A heading with sub-headings shows ▸ (folded) or ▾ in its label
column: **Left** folds the focused heading's sub-headings, **Right** unfolds
them (Left on a heading with none goes to its parent); a tap on the ▸/▾
toggles. Folding only hides rows of the list — the text never hides
(DECISIONS 2026-12-19). The fold state lasts while the document is open.
The list shows up to 40 rows; a longer outline says how many more are
folded away or below.

## Tables (DECISIONS 2026-12-19)

A table is a run of lines that start with `|`. In Styled view:

- **Drawn as columns:** every column as wide as its widest cell (across the
  whole run), cells' outer spaces hidden, the `|` marks drawn faint at the
  column edges. The row above a `|---|` row is the header (bold); the `|---|`
  row is drawn as a thin rule. A table wider than the page is cut at its right
  edge (Raw view, Ctrl+M, shows all of it).
- **Edited cell by cell — the structure is kept:** typing goes into the cell
  under the cursor (a cursor before the first `|` or after the last moves into
  the nearest cell first). Backspace at a cell's start and Delete at its end do
  nothing, so a `|` cannot be removed by a key; typing `|` is refused with a
  toast. An edit over a selection is allowed inside one cell or over whole
  lines; one that would cut across cells is refused with a toast. Pasting text
  with a line break or `|` into a cell is refused the same way. The `|---|`
  row takes no typing.
- **Tab** goes to the next cell (the next row's first after the last); Tab in
  the last cell adds a row; Tab selects the next cell's text, so typing replaces it. **Enter** in a row adds an empty row below it
  (cursor in its first cell); Enter in an **empty last row** removes it and leaves the table,
  as an empty list item ends a list. Left/Right/Up/Down move as in text.
- **Table menu:** Insert table (a 2-column table with a header) — Alt+I · Add
  row below — Alt+R · Add column right — Alt+K · Delete row — Alt+D · Delete
  column — Alt+X. Deleting the header or `|---|` row is refused (delete the
  table by selecting its lines). Each is an undo step.
- Raw view (Ctrl+M) edits the table as plain text, with no protection.

## Views (toolbar: *New · Open · Find · Journal*) — DECISIONS 2026-10-18 "Pocket Word"

1. **Documents** (root): a table of every document under `word/` (folders
   three deep): Name · Folder · Date · Size; a tap on a header sorts by it
   (again: the other way), Ctrl+S cycles the column. *Today's journal* is
   pinned on top. Enter opens; Ctrl+N new (asks a name).
2. **Editor**: a **format bar** on top, the document, a status strip at the
   bottom (line, column, words, language, mode, "Saved" / "Unsaved" / "Read
   only"). Title in the toolbar's view line.
   - Document mode bar: the **style dropdown** (shows the cursor's paragraph
     style; the list draws each style in its own look; Alt+S opens it from
     the keyboard), **B · I · S · <>** (lit while the cursor is inside), then
     **bullet · numbered · checkbox · quote** (lit for the paragraph; a tap on
     a lit one returns to Body), *Outline*.
   - Code mode bar: the **language dropdown** (colouring), Find, Go to line,
     Marks, Document view.

## Journal in Agenda

Agenda's Day page lists that day's journal under the to-dos: each entry's
time and first line (`hb::word::journalEntries`), then *Write in journal*
(today: a new time heading, as Ctrl+Q) or *Open this day's journal*. Links are
wired by main (`hb::app::agenda::setJournalLinks`); Agenda reads no file.

## Capture (Ctrl+Q, global)

From any app, including the wake dashboard: opens
`word/journal/YYYY-MM-DD.md` (created with `# Saturday 18 October 2026`),
appends `## 14:05` and a blank line, and puts the cursor there. Budget: the
cursor is ready in < 2 s from the waking key (the key that wakes is swallowed,
so wake + Ctrl+Q). A capture left empty is removed on leaving.

## Task extraction (Alt+T on a line)

On a `- [ ]` line (or any line: it becomes one): parse the date words, open
the to-do dialog prefilled (title without the date words, due date/time),
OK creates the to-do in Lists and appends `<!-- todo:ID -->` to the line.
The to-do stores `{"doc": "word/…md", "anchor": "ID"}` (unknown fields are
kept by the store). Ticking: in Word it completes the to-do; a to-do
completed in Agenda shows ticked the next time the document is opened (and
the line is rewritten then, as an ordinary edit with undo).

## Touch — the on-screen keyboard (2026-12-19)

The user's week without the keyboard found Word the one app that could not be
used by touch (principles 4 and 6). Now:

- While a **writable** document is open and **no Tab5 Keyboard** is attached,
  LVGL's keyboard (300 px, the same look as the dialogs') sits under the
  status line and the text area shrinks above it. Read-only documents and the
  Documents view have none.
- Its keys are sent to the editor as key events: a letter types, ⌫ is
  Backspace, ↵ is Enter (lists and checkboxes continue as from the keyboard),
  ◀ ▶ move the cursor. `ABC` / `1#` / `abc` change the layout.
- The keyboard key (bottom left) or ✓ puts it away; a tap in the text brings
  it back. Plugging the Tab5 Keyboard in hides it within 0.5 s; unplugging
  shows it again.
- After `ABC` it stays in capitals until `abc` (LVGL's behaviour).
- Not on it: Up/Down (tap where to go), the chords — the toolbar and the menu
  bar do those by touch.

## Keys

All `Ctrl`/`Alt` (no Shift on the keyboard; Alt+digit is the app bar).

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| File | New | Ctrl+N |
| | Open (at Documents) | Enter |
| | Save now | Ctrl+S |
| | Close | Esc |
| Edit | Undo / Redo | Ctrl+Z / Ctrl+Y |
| | Cut / Copy / Paste | Ctrl+X / Ctrl+C / Ctrl+V |
| | Select all | Ctrl+A |
| | Extend selection | Alt+arrows (USB: Shift+arrows) |
| | Find / Find next | Ctrl+F / Ctrl+G |
| | Replace… | Ctrl+R |
| | Go to line… | Ctrl+J |
| Style | Body / Heading 1–3 | Ctrl+0 / Ctrl+1…3 |
| | Bullet / Numbered / Checkbox | Ctrl+8 / Ctrl+9 / Ctrl+D |
| | Bold / Italic / Strike / Code | Ctrl+B / Ctrl+I / Ctrl+U / Ctrl+E |
| | Code block | Alt+C |
| | Style list (dropdown) | Alt+S |
| | Make to-do | Alt+T |
| Table | Insert table / Add row / Add column | Alt+I / Alt+R / Alt+K |
| | Delete row / Delete column | Alt+D / Alt+X |
| | Next cell (in a table) | Tab |
| View | Outline | Ctrl+O |
| | Formatting marks | Ctrl+P |
| | Document / Code mode | Ctrl+M |
| | Word count | Ctrl+W |
| | Zoom | Ctrl+= / Ctrl+- (shell) |

Navigation: arrows, Home/End, PageUp/PageDown, Ctrl+Left/Right by word,
Ctrl+Home/End (Ctrl+Up/Down) to the document's ends.

## Files and limits

`/sd/Home/Documents/*.md` (and folders below), `/sd/Home/Journal/YYYY-MM-DD.md`
(DECISIONS 2026-10-18 "Home folder"; first built in `/sd/5herbet/word/`). Any text file
on the card opens from Files. Line endings kept as found (LF or CRLF); UTF-8;
a file that is not valid UTF-8 opens read-only. Over 512 KB: read-only.
Autosave 2 s after the last edit and on leaving — **for documents under
`word/` only**; any other text file (opened from Files) saves on Save /
Ctrl+S and asks on Esc (DECISIONS 2026-10-18 "Word bar buttons…"). Atomic
(`.tmp` → fsync → remove → rename). No card: Word says so and keeps the text
in RAM until a card appears or the user discards it.

## Performance budget

A key in a 10 000-line document: one row redrawn, < 10 ms on the UI task.
Opening 512 KB: < 1 s (load off the UI task, then lay out the visible rows).
Every line's style is cached and recomputed only for the lines an edit
touches (plus following lines while a carried state changes, e.g. a fence).

## Tests

Host: buffer edits and cursor movement (UTF-8, line joins/splits), undo
grouping, selection, find/replace, Markdown classes and markup ranges,
syntax tokens with carried state, outline, word count, task date words and
anchors, journal paths. Hardware: captured in both modes, typing speed in a
long document measured, Ctrl+Q from sleep timed, autosave survives a reset.
