# Sheet — spec (M12)

A small spreadsheet in the spirit of Psion Sheet and Pocket Excel: a grid of
cells, simple formulas, kept as a CSV file a PC opens as it is.

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware 2026-12-24. §9 decided as recommended (D1–D7) |
| **Code** | `components/hb_app_sheet/` (new; in Extras) |
| **Logic (pure, host-tested)** | `hb_expr` `hb_expr.h` (Calc's evaluator), `hb_sheet` `hb_sheet.h` (grid, references, recalculation, CSV) |
| **Tests** | `tests/test_sheet.cpp` |
| **Decisions** | DECISIONS 2026-10-16 (noted for later), 2026-12-20 "Feeds: spec and its answers; Sheet into M12", 2026-12-24 "Sheet built" |

## 1. Purpose

Lists with numbers that add up: a budget, expenses on a trip, a packing list
with weights, hours worked, a log of readings. It serves *commitments* (what
is owed, spent, planned) and *thinking*.

It deliberately does **not**: chart, pivot, format cells by colour, keep more
than one sheet per file, macro, or open `.xlsx` / `.ods`. A file is one sheet;
another sheet is another file.

## 2. Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| Cells, references (`A1`, `$A$1`, `A1:B9`), dependency order, recalculation, fill-down adjustment, CSV read / write | `hb_sheet` `hb_sheet.h` (a shared pure lib) | yes |
| Formula evaluation | `hb_expr` (with a callback that returns a cell's value or a range) | yes |
| Grid view, cell editor, dialogs | `hb_app_sheet` | UI |
| Files | `hb_store` (atomic write), opened from Files | platform |

Cells live in PSRAM (sparse: only filled cells). The UI draws only the
visible cells, as the Feeds list does.

## 3. Views

```
┌────────────────────────────────────────────────────────────────────────┐
│ B4  =SUM(B1:B3)                                         (formula bar)  │
├────┬──────────────┬──────────┬──────────┬──────────┬──────────┬───────┤
│    │ A            │ B        │ C        │ D        │ E        │ F     │
│  1 │ Rent         │   12 000 │          │          │          │       │
│  2 │ Food         │    6 450 │          │          │          │       │
│  3 │ Transport    │    1 200 │          │          │          │       │
│  4 │ Total        │ [19 650] │          │          │          │       │
│  … │              │          │          │          │          │       │
└────┴──────────────┴──────────┴──────────┴──────────┴──────────┴───────┘
 budget.csv · 4 rows · saved
```

- **Formula bar**: the cell's name and what was typed (its formula, or its
  text). Editing happens here (Enter or typing starts it).
- **Grid**: column letters, row numbers, cells; the current cell framed in
  `SelectionBg`; numbers right-aligned, text left. A selection (`Ctrl+arrows`
  extend it from the cell, as the keyboard has no Shift) is tinted.
- **Status line**: file name, size, "saved" / "not saved", the sum and count
  of the selection ("Sum 19 650 · 3 cells").
- **Empty state** (a new sheet): an empty grid, the formula bar saying
  "Type in A1 — a number, text, or =SUM(…)".
- Toolbar: **New** (`Ctrl+N`), **Open** (`Ctrl+O`), **Save** (`Ctrl+S`),
  **Fill down** (`Ctrl+D`).

## 4. Keys and touch

`=` needs Sym on the Tab5 Keyboard, so a formula may also start with `+`
(as Lotus and Psion Sheet allow): `+B1*2`. `/` needs Sym: `\` also divides.
`:` for ranges needs Sym: `..` also works (`A1..A9`, Lotus style).

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| File | New · Open · Save · Save as | `Ctrl+N` · `Ctrl+O` · `Ctrl+S` · `Ctrl+Alt+S` |
| Edit | Edit the cell / confirm / cancel | `Enter` / `Enter` / `Esc` |
| Edit | Move | arrows; `Tab` right; `Enter` down after typing |
| Edit | Extend the selection | `Ctrl+arrows` |
| Edit | Clear the cells | `Del` |
| Edit | Copy · Cut · Paste (cells; text to the shared clipboard) | `Ctrl+C` · `Ctrl+X` · `Ctrl+V` |
| Edit | Undo · Redo | `Ctrl+Z` · `Ctrl+Y` |
| Edit | Fill down (adjusting references) | `Ctrl+D` |
| Edit | Sum of the column above (inserts `=SUM(…)`) | `Alt+S` |
| Cells | Insert / delete rows; insert / delete columns | `Ctrl+I` / `Ctrl+Alt+I`; `Ctrl+J` / `Ctrl+Alt+J` |
| Cells | Sort by this column (A–Z / Z–A) | `Ctrl+R` / `Ctrl+Alt+R` |
| Cells | Number format | `Ctrl+.` |
| Edit | Select all | `Ctrl+A` |
| View | Go to a cell | `Ctrl+G` |
| View | Column wider / narrower | `Alt+Right` / `Alt+Left` |
| View | Freeze the top row / first column | `Ctrl+F` / `Ctrl+Alt+F` |

Touch: tap a cell to select it, tap again (or the formula bar) to edit; drag
to scroll; long-press opens the cell menu (copy, paste, insert, delete);
without the keyboard the on-screen keyboard opens under the formula bar, as
in Word. The final letters are checked against SHORTCUTS.md when the step
starts.

## 5. Dialogs

- **Open**: the `.csv` files under `Home/Sheets` (newest first) — also a
  `.csv` opened from Files.
- **Save as**: name (prefilled "Sheet 3"), folder `Home/Sheets`.
- **Go to**: a cell name.
- **Number format** (`Ctrl+.`… final key when built): General, 2 decimals,
  thousands separator, percent, date (from the International settings).
- **Not saved — save first?** Save / Discard / Cancel, on New, Open, leaving.

## 6. Data

`Home/Sheets/<name>.csv`, UTF-8, comma-separated (D2), quoted where needed
(RFC 4180). A formula is stored as its text (`=SUM(B1:B3)`), which Excel and
LibreOffice evaluate when they open a CSV; a `+` start is stored as `=`.
Column widths, number formats and frozen panes go in a side file
`<name>.csv.sheet` (JSON, `schema: 1`) that a PC ignores. Saved by `Ctrl+S`
(D3), atomically (`.tmp` → rename). No card: "No card — the sheet cannot be
saved", editing still works.

## 7. Rules

- R1. A cell is empty, a number, text, or a formula (starts with `=` or `+`).
  Numbers are typed and shown with the International decimal mark (D4);
  the file always uses `.`.
- R2. Functions: `SUM AVERAGE MIN MAX COUNT COUNTA ROUND ABS INT IF AND OR
  NOT` and everything in Calc's `hb_expr` (`sqrt`, `^`, `%`…); comparisons
  `< > <= >= <>`, text in quotes, `&` joins text.
- R3. Recalculation in dependency order after every change; a cycle shows
  `#CYCLE` in every cell on it and a status sentence naming the first.
- R4. Errors show in the cell: `#DIV/0`, `#REF` (a deleted cell), `#NAME`,
  `#VALUE`; the formula bar says it in words.
- R5. Fill down and paste adjust relative references, not `$` ones.
- R6. Inserting or deleting rows / columns moves references that point past
  them; a reference to a deleted cell becomes `#REF`.
- R7. CSV round trip: a file written and read again is the same cells;
  a file from Excel / LibreOffice (`;` or `,`, quotes, CRLF, BOM) reads.
- R8. Limits as D5 decides; a bigger CSV opens read-only, with a sentence
  saying so.
- R9. Undo covers the last 50 changes of this session.

## 8. Edge cases

No card (§6) · no keyboard (§4 touch) · the file changed on the card by Web
access while open: on save, "Changed elsewhere — keep yours / reload" · a
huge CSV (R8) · a CSV that is not a table (ragged rows): read, short rows
padded · text that looks like a number with leading zeros (`007`): kept as
text · dates in a CSV: kept as text unless the cell has a date format.

## 9. Open decisions

| # | Question | Options | Recommendation | Needed by |
| :-: | :--- | :--- | :--- | :-: |
| D1 | File format | (a) CSV, formulas as text, a side file for widths and formats · (b) our own JSON format · (c) `.xlsx` | (a): a PC opens it, data outlives firmware (principle 5) | step 1 |
| D2 | Separator | (a) comma, reading `;` too · (b) `;` (Turkish Excel default) | (a) writing `,`; (b) if you open the files in Turkish Excel | step 1 |
| D3 | Saving | (a) `Ctrl+S`, asked on leaving · (b) automatic, as Word does | (b) like Word if you prefer; (a) is safer for a sheet a PC also edits | step 3 |
| D4 | Decimal mark | (a) follow International (`,` in Turkish) · (b) always `.` | (a) on screen; the file always `.` | step 1 |
| D5 | Size | (a) 26 columns × 999 rows · (b) 52 × 9999 | (a): enough for lists by hand; fast to recalc | step 1 |
| D6 | Where it lives | (a) Extras · (b) a pinned bar slot | (a) | step 3 |
| D7 | Functions beyond R2 (dates, `VLOOKUP`, `COUNTIF`, `SUMIF`) | (a) not in v1 · (b) `SUMIF` / `COUNTIF` now | (a), add on request | — |

## 10. Tests

Host: `sheet_refs_parse` (A1, $A$1, ranges, `..`), `sheet_recalc_order` (R3),
`sheet_cycle` (R3), `sheet_errors` (R4), `sheet_fill_adjust` (R5),
`sheet_insert_delete_refs` (R6), `sheet_csv_roundtrip` (R7),
`sheet_csv_from_excel` (R7: `;`, quotes, CRLF, BOM), `sheet_limits` (R8),
`sheet_undo` (R9).

Hardware: a budget typed in by keys, `=SUM`, fill down, save, open on the
PC through Web access → same totals in LibreOffice; a 999-row CSV opened,
scrolled, recalculated (time < 200 ms); 20 open / close cycles flat; log
clean.

## 11. Build order

| Step | Ends in |
| :-: | :--- |
| 1 | `hb_sheet` cells, refs, recalc, CSV + tests (after Calc's `hb_expr`) |
| 2 | Grid view, moving, editing, formula bar; on hardware |
| 3 | Files: new, open from Files, save, save as; on hardware |
| 4 | Fill, copy / paste, insert / delete, sort, undo |
| 5 | Formats, widths, freeze; soak; record |

## 12. As built (2026-12-24)

- **Arithmetic as Excel and LibreOffice**, not as Calc: `10%` is 0.1
  everywhere (`200+10%` = 200.1), `-2^2` = 4, `2^3^2` = 64. The file must give
  the same totals on a PC. (`hb::expr::Options::spreadsheet`.)
- **The decimal mark** is International's "Decimals (Sheet)" (`12.5` first).
  With `12,5`, arguments are separated by `;`. The file always has `.`.
- **What is not saved survives a power-off**: a draft in
  `/sd/5herbet/sheet/draft.json`, 3 s after a change and on leaving. It is
  shown again, still "not saved"; the user's file is touched only by Save.
- **Save checks the file** (time and size): changed elsewhere, it asks to keep
  yours or open the changed one.
- A leading `+` starts a formula when typed, not in a file (`+90…` is a phone
  number there).
- **Speed**: 999 rows open in 68 ms; a change or a sort 44 ms at most. Each
  change works out every formula: a running total down all 999 rows (500,000
  cell reads) takes 0.58 s, and past 600,000 reads the sheet says "Too many
  sums over too many cells" instead of hanging.
- While a formula waits for a value (`=`, `+`, `(` …) a tap on a cell types
  its name.
