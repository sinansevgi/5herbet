# Lists — a view of Agenda (M6)

| | |
| :--- | :--- |
| **Status** | Built **as a view of Agenda** (`Ctrl+J`), not as an app. The app described first was dropped the same day. |
| **Code** | `components/hb_app_agenda/` (the Lists view) |
| **Logic (pure, host-tested)** | `hb_time`: `hb_agenda_query.h` (to-do rows and sort), `hb_draft.h` |
| **Tests** | `tests/test_agenda.cpp` |
| **Decisions** | DECISIONS 2026-10-17 "Lists go back into Agenda"; 2026-10-18 "Lists in Agenda, as built" |

To-dos, shopping lists, any checklist: Agenda's **Lists** view (Week · Day ·
Month · Lists, `Ctrl+J`). The data is `agenda/todos.json`, the M5 to-do model
(`time-engine.md`), with the same reminder engine.

**An item is one of three kinds** (`"time"`, `"timeKind"` in `todos.json`):
*date only* — due any time that day; *by a time* ("Pay rent by Fri 17:00") —
overdue after that time, not at midnight; *at a time* ("Call Ali at 09:30") —
shown on the Day page's hour grid with a checkbox, and it can remind at that
time. A "before" reminder counts from the item's time. Due
to-dos still appear on Agenda's Week and Day pages, and overdue / due-today
ones on the dashboard's *Due* tile.

## View (toolbar: *Lists · New · Done · Delete*)

- Left: the lists (`list` field; "Inbox" when empty; "All" first). Right:
  rows sorted **overdue first, then by due date, then priority**, no-due last.
  Each row: checkbox, title, due (relative: "today", "tomorrow", "Fri",
  "3 days late"), priority mark (! / !! for 2 / 1 — no colour).
- Space or a tap on the box ticks it (repeating ones move their due date —
  the engine's `markDone`); ticked one-off to-dos stay visible, struck, until
  the next day, then show only under *Show done* (Ctrl+.).
- Ctrl+N new to-do in the focused list.


- Keys: Up/Down within a column, Left/Right between the lists and the items,
  Enter edits, Space ticks, Ctrl+N new item in the focused list, Ctrl+X
  deletes (asks), Ctrl+. shows / hides done items.
- A **shopping list** is just a list without due dates: ticked items stay
  visible, struck, until the next day (or *Clear done*, Ctrl+E, which deletes
  the ticked one-offs of that list after asking).

## Dialog

Title, List (choice of existing + New…), Due (date or "None"), Priority
(High / Normal / Low), Repeat (None · Daily · Weekly · Monthly · Yearly ·
Custom; *from completion* default, *from due date* choice), Remind (None ·
on the day 09:00 · 1 day before 18:00), Note.


The list is typed (empty = Inbox); a new item goes into the list in view.

## Menu bar

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| File | New item | Ctrl+N |
| | Edit | Enter |
| | Delete | Ctrl+X |
| | Clear done items of this list | Ctrl+E |
| View | Show done | Ctrl+. |
| Edit | Tick / untick | Space |

## Tests

Host: to-do sort, lists, done visibility (`test_agenda.cpp`). Hardware: each
path by key and by touch, captured; a ticked repeating item moves its due
date; a reminder rings.
