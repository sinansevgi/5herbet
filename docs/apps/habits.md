# Habits — spec (M6)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware. |
| **Code** | `components/hb_app_habits/` — the smallest app; the model for a new one (GUIDE.md §5.1) |
| **Logic (pure, host-tested)** | `hb_time`: `hb_habits.h`, `hb_draft.h` |
| **Tests** | `tests/test_agenda.cpp` (habits) |
| **Decisions** | DECISIONS 2026-10-17 "To-dos and habits become apps" |

A small app (Extras by default; DECISIONS 2026-10-17). Ticked here or on the
dashboard's *Habits* tile.

## View (toolbar: *New · Tick · Edit · Delete*)

- Rows: name, the last 7 days as ✓ / · / blank (blank = not due that day),
  the current streak ("12 days").
- Space or a tap on today's cell toggles today. Enter edits; Ctrl+N new.


## Dialog

Name; Days (every day / weekdays / pick: seven toggles). Delete keeps nothing
(asks to confirm).


## File

`agenda/habits.json`

```json
{ "schema": 1,
  "habits": [
    { "id": "h1", "name": "Walk", "days": ["mo","tu","we","th","fr","sa","su"],
      "done": ["2026-10-15", "2026-10-16"], "created": "2026-10-01" } ] }
```

- `done` is a sorted list of civil dates (floating, home zone). Dates older
  than 400 days are dropped on save (the streak never looks that far).
- **Streak**: consecutive *due* days ending today (or yesterday if today is
  due and not yet done) that are in `done`. Days not due are skipped.


## Menu bar

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| File | New habit | Ctrl+N |
| | Edit | Enter |
| | Delete | Ctrl+X |
| Edit | Tick today | Space |

## Tests

Host: streaks (non-due days, today open, gaps), pruning (`test_agenda.cpp`).
Hardware: tick by key, tap on any of the last seven days, captured.
