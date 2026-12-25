# Dashboard — spec (M6)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware. Widgets on a 4×3 grid. |
| **Code** | `components/hb_app_system/src/dashboard.cpp`, `dash_model.cpp` |
| **Logic (pure, host-tested)** | `dash_model.h` (grid packing, order, on/off) |
| **Tests** | `tests/test_dash_model.cpp` |
| **Decisions** | DECISIONS 2026-10-18 "The dashboard as built", "Dashboard: widgets on a cell grid" |

System's root view, and the screen the device boots and wakes to (PROJECT.md
§1 principle 3; §13 #8; DECISIONS 2026-10-17 "M6 scope"). "A proper
dashboard": what is next, what is due, what is running, the device's state —
each tile one tap (or Enter) from its app.

## Model — widgets (DECISIONS 2026-10-18 "Dashboard: widgets on a cell grid")

A **widget registry** in `hb_app_system` (`dashboard.cpp`, `kSpecs`). A widget
has an id, a name, a symbol, whether it is on by default, `want()` (how many
cells it needs now; none = its source has nothing to show, and it is not
drawn), `build(card)` and `open(row)` (the app it leads to). Later sources
(Feeds, Listen, the C6L mesh, the mail indicator) add a widget; nothing else
changes.

The page is a **4 × 3 grid of cells** (257 × 192 px). The enabled widgets
are packed in the user's order, each into the first free place it fits;
then every widget grows right into free cells, then down
(`dash_model.h`, host-tested). No holes, nothing scrolls; a widget that no
longer fits is left out.

**Which widgets, in what order** is the user's: Control panel → *Dashboard*,
View → *Dashboard widgets…* (Ctrl+E), or a long press on any widget. Space
shows / hides, Ctrl+Up / Ctrl+Down move, the last row puts everything back.
Saved in NVS (`dash_w`: ids in order, `-` before a hidden one); ids the
firmware does not know are dropped, new widgets are appended with their
default.

The dashboard reads domains by named functions and copies under their locks,
as before. It rebuilds on a store change, the minute and a theme change;
only a running timer's ring and digits change once a second.

| Widget | Cells | Drawn as | Shown when | Enter / tap |
| :--- | :--- | :--- | :--- | :--- |
| **Today** | 2×1 | a timeline of the day (07–22, stretched to cover the day's items and now): items as blocks (two lanes when they overlap, past ones muted), the past shaded, a now mark; all-day items above; "Now: … until" or "Next: … in 55 min" below; grown taller, the day's list | always | Agenda Day |
| **Month** | 1×1 | the month grid, today inverted, a bar under each day with something on it | always | Agenda Day |
| **Due** | 1×1 | checkboxes; late in `danger` with "2d"; "+N more"; count (and late count) in the header | always ("Nothing due") | Agenda To-do; Space ticks |
| **Habits** | 2×1 | checkbox, name, the last 7 days as dots (filled done, ring missed, speck not due), streak; "1 of 3 today" | always (hint when none exist) | Habits; Space toggles |
| **Alarm** | 1×1 | the time large, Today / Tomorrow / weekday, its name; "in 18 h 03" | an alarm in the next 8 days | Time Alarms |
| **Timers** | 1×1 | the running timer as a ring that empties (stopwatch: the second hand), digits inside; the others beside it | a timer runs or is paused | Time Timers |
| **World** | 1×1 (≤ 2 cities) or 2×1 | a dial per pinned city, name, time and offset | a city is pinned | Time World |
| **Notes** | 1×1 | pinned notes as cards, two lines while they fit | always (hint) | edit the note; header: new note |
| **Clock** | 1×1, **off** | a dial with the date | — | Time World |
| **Headlines** | 2×1 | Feeds' newest 3 unread: title, feed, age ("25 min", "3 h", "2 d"); "269 unread" in the header | something is unread in Feeds | that item as Feeds' article (marks it read); header: Feeds |

Colour: ink shades only; `danger` for late items and an unwritable file
(a line under the grid, only then). The quick-action strip and status line
are gone: Lock / Sleep / Power off stay in the toolbar and Tools menu with
their shortcuts; battery, Wi-Fi and the clock are in the sidebar.

## Keys and touch

- Every widget's header is a focus stop, then its rows (Due, Habits, Notes,
  World's cities, Today's next line). Up/Down move through a widget's rows,
  then to the widget above / below as drawn; Left/Right to the widget beside.
  Enter opens; Space ticks (Due, Habits).
- Ctrl+N new note · Ctrl+E widgets · Ctrl+L lock · Ctrl+S sleep ·
  Ctrl+O power off · Ctrl+D Documents · Ctrl+P Control panel.
- Touch: tap a row = its action; tap anywhere else on a widget = open its
  app; long-press = hide / move / all widgets.
- Console (checks only): `dash demo` draws sample data held in RAM;
  `dash off` goes back to the books.

## System's toolbar and menus (changed)

Toolbar at the dashboard: *Documents · Control panel · New note · Power*.
Documents (the M3 root list) becomes a pushed view (Esc returns to the
dashboard). The Control panel and file browser are unchanged.

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| File | New note | Ctrl+N |
| | Documents | Ctrl+D |
| | Browse files… | Ctrl+B |
| Tools | Control panel… | Ctrl+P |
| | Lock keys and screen | Ctrl+L |
| | Sleep | Ctrl+S |
| | Power off… | Ctrl+O |
| Help | Keyboard shortcuts | Ctrl+H |

Play/pause on the dashboard is Space on the focused Now playing tile (Ctrl+P
stays the Control panel).

## Waking to the dashboard

- **Boot** opens System at the dashboard (replacing "until Agenda exists the
  shell opens on System").
- **Wake from sleep**: if the screen was off for **10 minutes or more**, the
  shell switches to the dashboard (the other app keeps its state — apps are
  resident); a shorter sleep returns to where the user was. Screen → *Wake
  to*: Dashboard after 10 min (default) · Always · Never. NVS `wake_dash`.
- An alert that woke the screen stays on top either way.

## Notes

`agenda/notes.json` (`agenda.md` "Files"). Note dialog: Text (one line,
Enter = OK; long text waits for Word), Pinned (checkbox, default on). Unpinned notes are kept and listed
under *All notes…* (dashboard menu), so nothing written is lost.

## Edge cases

- **No card**: every tile works from memory; the status line says "no card".
- **Untrusted clock**: Now is faint and says "time not set"; Next/Today still
  list (dated from the clock as it is).
- **Empty diary**: Next says "Nothing coming up"; Today "Nothing today"; Due
  and Habits are hidden when there is nothing (Habits shows a one-line hint
  "Add habits in Agenda" only while none exist at all).
- A theme change or zoom rebuilds the dashboard once.
- Refresh cost: a store change rebuilds only the affected tiles' rows; the
  minute tick touches Now, Next's "in …" and the World times.

## Tests

- **Host**: the pure parts it relies on — "next N items after now" across
  entries/reminders/all-day (in `hb_agenda_query`), due-today/overdue to-dos,
  today's habits and streaks, next alarm, timer remaining.
- **Hardware**: captured with an empty and a full diary; each tile opens its
  app by key and by touch; a tick on Due and Habits persists; the wake rule
  (9 min vs 11 min asleep); Power off shows the warning; boot lands here.
