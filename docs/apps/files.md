# Files — spec (M7)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware. |
| **Code** | `components/hb_app_files/` |
| **Logic (pure, host-tested)** | `files_model.h` (sort, kinds, read-only rules); `hb_shell/hb_open.h` |
| **Tests** | `tests/test_files_model.cpp`, `test_open.cpp` |
| **Decisions** | DECISIONS 2026-10-18 "Word bar buttons, task extraction and Files as built", "Home folder …" |

Bar cell 5. The SD card as folders and files (DECISIONS 2026-10-17 "Data is
dropped for Files", 2026-10-18 "M7 decisions"). Replaces System's read-only
M3 listing (Ctrl+B there opens Files).

## As rebuilt (DECISIONS 2026-10-18 "Home folder, opening files by type")

Places pane (Home, Documents, Journal, Pictures, Music, Books, Downloads,
Card, App data) · path bar (Back, Up, tappable path) · Name · Kind · Date ·
Size table. Toolbar *Home · New folder · Rename · Move*. A file opens in the
app registered for its type (`hb_open.h`); *Open with…* Ctrl+O. App data
(`/sd/5herbet`) is read-only; the home folders themselves cannot be renamed,
moved or deleted. The text below is the first M7 version.

## View (toolbar: *Open · New folder · Rename · Move*)

- A path line (`/sd/5herbet/word/journal`) and a list: folders first, then
  files, by name (Ctrl+S cycles name / date / size). Each row: icon, name,
  size or item count, date modified.
- Enter or a tap opens: a folder goes in; a text file opens in Word; anything
  else shows its details (size, date, type). Backspace or Esc goes up; Esc at
  the card's root does nothing.
- No card: "No card." — not an error.
- Hidden (dot) files are off by default; Ctrl+H shows them.
- As built: Name · Date · Size (tap a header to sort); a protected entry says
  "read-only" in the Size column. `files <path>` on the console opens a folder.

## Operations

| Item | Shortcut | Rule |
| :--- | :--- | :--- |
| Open | Enter | |
| New folder | Ctrl+N | asks a name |
| Rename | Ctrl+R | asks a name; refuses one that exists |
| Move | Ctrl+M | pick a folder in a folder dialog; refuses a clash |
| Delete | Ctrl+X | **always asks** (name, size); a folder only when empty; the next file is selected afterwards, as after a move (2026-12-24, ran on hardware) |
| Details | Ctrl+I | size, dates, type, full path |

- Files under `/sd/5herbet/` other than `word/` belong to the stores: shown,
  opened read-only, never renamed, moved or deleted here ("Used by Agenda").
- A document open in Word is closed (saved) before it is renamed, moved or
  deleted.
- Every operation goes through `hb_store` (rename, mkdir, rmdir, listDir,
  stat); none runs on the UI task longer than a frame — a big directory is
  read on the store worker and shown when ready.

## Tests

Host: the pure listing model (sort orders, protected paths, name rules:
no `/ \ : * ? " < > |`, no leading/trailing space, FAT 255-char limit).
Hardware: each operation by key and by touch, captured; delete asked first.
