# Agenda — spec (M6)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware (README status table). Views: Week · Day · Month · **Lists**. |
| **Code** | `components/hb_app_agenda/` (`agenda.cpp`, views in `src/`) |
| **Logic (pure, host-tested)** | `hb_time`: `hb_agenda_query.h`, `hb_draft.h`, `hb_recur.h`, `hb_schedule.h` |
| **Tests** | `tests/test_agenda.cpp`, `test_recur.cpp`, `test_schedule.cpp` |
| **Decisions** | DECISIONS 2026-10-17 "M6 scope", "Lists go back into Agenda"; 2026-10-18 "Lists in Agenda, as built" |

Bar cell 2. The diary: keeping commitments — the calendar and the lists.
**Lists** is Agenda's fourth view (`Ctrl+J`; its rows, dialog and keys are in
`lists.md`); **Habits** is its own app (`habits.md`). Due to-dos also show on
Agenda's days (PROJECT.md §6.1, Tier 1;
inspiration `psion-7-agenda-week`). It sits on the M5 engine
(`docs/apps/time-engine.md`): it never decides when anything rings, never
touches a file, and never computes local↔UTC itself.

## Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| Agenda queries: a day range → occurrences + to-dos + habits, sorted, laid out | `hb_time` `hb_agenda_query.h` | yes |
| Drafts: an entry / to-do / habit / note as editable fields ↔ its JSON node (unknown fields kept, Custom repeat untouched) | `hb_time` `hb_draft.h` | yes |
| Habits and notes model | `hb_time` `hb_habits.h` | yes |
| Store API for apps: snapshot a range, apply a draft, delete, tick, habit check | `hb_time` `hb_schedule_store.h` (grows) | platform |
| Views, dialogs | `hb_app_agenda` | UI |
| Date / time / number dialog fields | `hb_shell` `hb_dialog.h` (grows) | UI |

The app reads **copies** (a snapshot in PSRAM taken under the store's data
lock), never pointers into the store, so a daemon tick can change the store
while a view is drawn. Every mutation goes through the store and wakes the
daemon; the view refreshes on the store's change notification (an LVGL event
per screen, LESSONS H47), not by polling.

## Views (toolbar: *View · Today · Go to · New*)

`View` cycles Week → Day → Month → Lists. Each view keeps a **focus
date**; switching views keeps it. Esc pops a view pushed from another (Week →
Day → entry); at a root view Esc does nothing.

### Week spread (default, root)

The ring binder (screenshot 7), 1088 × 624:

```
┌───────────────────────────── 520 ─┬28┬─────────────────────────── 520 ─┐
│ Oct 2026                  Week 43 │()│                          Thu 22 │
├───────────────────────────────────┤  │  09:00 Dentist                  │
│ Mon 19   09:30 Standup            │()│  All day: Holiday               │
│          14:00 Review  +1         │  ├─────────────────────────────────┤
├───────────────────────────────────┤  │                          Fri 23 │
│ Tue 20 ▣ Today                    │  ├─────────────────────────────────┤
├───────────────────────────────────┤()│                          Sat 24 │
│ Wed 21                            │  ├─────────────────────────────────┤
│                                   │()│                          Sun 25 │
└───────────────────────────────────┴──┴─────────────────────────────────┘
```

- Left page: a header block (month range, ISO week number) and the first
  three days; right page: the other four. The week starts on International's
  *week starts* day.
- Each day: one-line rows — time (International 24/12 h) + title; all-day
  entries first as "All day: …" (multi-day ones on every day they cover);
  to-dos due that day as "☐ title". A day that overflows ends with
  "+N more" (Enter on it opens the Day view).
- **Today** is marked (the Psion's tab) in `accent` — the one point of colour.
- Binder rings and page corners are drawn by `BinderSpread` (theme roles,
  dithered page edge), its own widget in `hb_shell`.
- Keys: Up/Down move through the rows of the focused day, then on to the next
  day; Left/Right jump between the pages' days; **PageUp/PageDown or
  Ctrl+Left/Right** previous/next week; Enter on a row edits it; Enter on a day
  header opens the Day view; Ctrl+N new entry on the focused day. Touch: tap a
  row to edit, tap a day header to open the day, swipe left/right for weeks.

### Day

- Left page: the all-day strip, then an **hour grid** (one row per hour,
  scrollable, opened at 07:00 or the first entry), timed entries placed by
  start and drawn to their duration; overlaps side by side (at most 3, then
  "+N").
- Right page: the day's **sunrise and sunset** (home-zone times; at the GPS
  fix when one is under 24 h old, else at the home zone's city; "No sunrise"
  / "No sunset" in polar days), then to-dos due that day and overdue ones,
  then today's habits (when the focus date is today).
- Keys: Up/Down through entries, Ctrl+Left/Right previous/next day.

### Month

- A 6 × 7 grid (760 wide) of the focus month, weeks starting per
  International; each day shows its number and **dot density** (1–3 dots for
  1, 2–3, 4+ items); today marked; days outside the month in `inkFaint`.
- Right column (320): the focused day's items as rows (Enter edits).
- Keys: arrows move the day, PageUp/PageDown or Ctrl+Left/Right months,
  Enter on a day opens the Day view.

## Dialogs

### Entry

| Field | Control | Notes |
| :--- | :--- | :--- |
| Title | text | required (OK refuses an empty one with a toast) |
| Kind | choice: Timed / All day | switches the next rows |
| Date | date | timed: start date; all-day: first day |
| Time | time | timed only, 5-min steps with Left/Right, digits typed |
| Duration | choice: 15m 30m 45m 1h 1h30 2h 3h Custom… | timed |
| Days | number 1–60 | all-day |
| Repeat | choice: None · Daily · Weekdays · Weekly · Every 2 weeks · Monthly (day) · Monthly (nth weekday) · Yearly · **Custom** | Custom appears only for a rule no preset expresses; while it stays selected the rule is **left untouched** (LESSONS H46) |
| Until | date or "Forever" | when repeating |
| Remind | choice: None · At start · 5 · 10 · 15 · 30 min · 1 h · 2 h · 1 day before (09:00) | all-day: None · same day 09:00 · 1 day before 18:00 |
| Location | text | |
| Note | text | |
| Memos | one row per attached memo (`files`): Enter / tap plays it in Record; *Remove a memo…* unlinks one (the file stays) | not on a new entry |
| Record memo | action: saves the dialog, then records a memo attached to this item (Alt+M stops) | not on a new entry; to-dos too (DECISIONS 2026-12-20) |

An entry's memos belong to the whole entry (every occurrence of a repeating
one). The to-do dialog has the same Memos rows and Record memo action.

- New timed entries get the **home zone** as their zone; an existing entry
  keeps its zone, and the dialog shows it when it differs from home
  ("09:00 Istanbul time").
- **A repeating entry edited from one occurrence** asks first: *This one* (an
  exception: moved start, title, minutes, remind) or *All* (the rule itself).
  Delete asks the same (*This one* = a `cancel` exception).
- **The dialog edits a draft;** OK applies it to the store in one mutation,
  Esc discards it. (The "fields apply as they change" rule is for settings.)
- Buttons: `[Esc] Cancel` `[Enter] OK`, and for an existing entry
  `[Ctrl+X] Delete` (asks to confirm).

### Go to

A date field (opens on the focus date) → that date in the current view.

## Menu bar (Ctrl+Space)

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| File | New entry / item | Ctrl+N |
| | Edit | Enter |
| | Delete | Ctrl+X |
| View | Week | Ctrl+W |
| | Day | Ctrl+D |
| | Month | Ctrl+M |
| | Lists | Ctrl+J |
| | Show done items | Ctrl+. |
| | Toolbar on/off | Ctrl+T |
| | Zoom in / out | Ctrl+= / Ctrl+- |
| Go | Today | Ctrl+Y |
| | Go to date… | Ctrl+G |
| | Previous / next week (day, month) | Ctrl+Left / Ctrl+Right |
| Edit | Tick an item | Space |
| | Clear done items of this list | Ctrl+E |

Ctrl/Alt only (HARDWARE.md §3); Ctrl+K (pin) and Alt+1…9 are the shell's.

## Files

`agenda/entries.json` as in `time-engine.md` (to-dos: `lists.md`, habits:
`habits.md`); new:

`agenda/notes.json` (dashboard notes — `dashboard.md`)

```json
{ "schema": 1,
  "notes": [ { "id": "n1", "text": "Bring the charger", "pinned": true,
               "created": "2026-10-17T08:12:00Z" } ] }
```

Same rules as every schedule file: `schema`, unknown fields kept, malformed →
quarantined, newer → read-only, atomic write by the daemon's flush.

## Edge cases

- **No card**: everything works in memory; the toolbar title shows
  "Agenda — not saved" and a toast says why on the first change.
- **Read-only file** (newer schema): views show it; New/Edit/Delete toast
  "This diary was written by a newer firmware — read-only".
- **Untrusted clock**: views draw (dates come from the clock as it is), the
  "Today" mark is drawn faint; nothing rings (engine rule).
- **Custom repeat**: shown on its first occurrence only, marked "(custom
  repeat)"; the entry dialog shows *Custom* and saves the rule untouched.
- **Inert record** (understood neither as timed nor all-day): not shown;
  counted in the store status (`sched`).
- Entry in a zone the firmware does not know: computed as home, shown with a
  "?" zone note.
- Zone change (International or GPS): every view refreshes from the store
  notification; timed entries move on screen, all-day ones do not.
- 400+ entries: a week query expands only that week's occurrences; measured
  ≤ 20 ms for the Week view build (logged on the device).

## Tests

- **Host**: week/day/month queries across DST weeks (Berlin, New York, Lord
  Howe), multi-day all-day entries over month ends, moved and cancelled
  occurrences, week start Mon/Sun/Sat; drafts round-trip (unknown fields
  kept; Custom repeat byte-for-byte after an edit of the title; "This one"
  edit creates the right exception); preset ↔ rule mapping both ways; to-do
  sort; habit streaks (non-due days, today not yet done, gap); notes JSON.
- **Hardware**: each view captured (`tab5d capture`) in Backlit and
  Daylight; key and touch paths for new/edit/delete; an entry made in the UI
  rings; reboot keeps it; no card: "not saved"; week build time in the log.
