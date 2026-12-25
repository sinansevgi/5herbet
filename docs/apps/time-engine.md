# Time engine — spec (M5)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware. The engine under Agenda, Time, Habits and the dashboard. |
| **Code** | `components/hb_time/` (platform: `clock.cpp`, `schedule_store.cpp`), `components/hb_alerts/`, `main/schedule_wiring.cpp` |
| **Logic (pure, host-tested)** | `hb_tz.h`, `hb_zone_convert.h`, `hb_calendar.h`, `hb_recur.h`, `hb_schedule.h`, `hb_remind.h`, `hb_timers.h`, `hb_clock_trust.h`, `hb_power_plan.h` |
| **Tests** | `tests/test_tz.cpp`, `test_zone_convert.cpp`, `test_calendar.cpp`, `test_recur.cpp`, `test_schedule.cpp`, `test_remind.cpp`, `test_timers.cpp`, `test_clock.cpp`, `test_power.cpp` |
| **Decisions** | DECISIONS 2026-10-17 "M5 decisions", "M5 as built"; 2026-11-11 (RTC wake) |

Not an app: the engine that Agenda and Time (M6) sit on (PROJECT.md §8, §11
M5; LESSONS §C, §E, §H). Every rule below is pure and host-tested unless it
says *platform*.

## Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| POSIX TZ rules: offset of any zone at any instant | `hb_time` `hb_tz.h` | yes |
| Local wall clock → UTC (existing, now for any zone) | `hb_time` `hb_zone_convert.h` | yes |
| Calendar: `LocalDate`, weekday, month length, add months with clamp, nth weekday | `hb_time` `hb_calendar.h` | yes |
| Recurrence: rule, expansion into a window, exceptions | `hb_time` `hb_recur.h` | yes |
| Schedule model: entries, to-dos, alarms; JSON in/out | `hb_time` `hb_schedule.h` | yes |
| Reminder decision: what is due, what rings, what is summarised | `hb_time` `hb_remind.h` | yes |
| Schedule store: load, dirty marks, flush, recovery | `hb_time` `schedule_store.cpp` | platform |
| Daemon task: 30 s tick, wake, tick hooks, flush hooks | `hb_alerts` (service) | platform |
| Alert dialog + tone | `hb_shell` (via a hook set in `main`) | platform |

`hb_alerts` is a service below the domains: it knows nothing of entries. It
runs registered **tick hooks** (`fn(now, trusted)`) and **flush hooks**
(`fn()`), and `wake()` runs them early. `hb_time` registers its reminder tick
and its store flush; `main` connects `hb_time`'s notifications to the shell's
alert dialog. Dependencies only point down.

## Zones (DECISIONS 2026-10-17, M5 decisions)

- A **timed entry keeps the zone it was made in** (IANA name). Its recurrence
  expands in that zone — a weekly 09:00 stays 09:00 there across DST. It is
  shown in the current home zone (09:00 Istanbul shows 08:00 in Berlin; and
  when GPS sets the home zone later, events show in local time wherever the
  device is).
- **All-day entries, to-dos and clock alarms float**: civil dates / wall-clock
  times in whatever the home zone is now. A 07:00 alarm is 07:00 wherever you
  are.
- A zone name this firmware does not know is kept in the file untouched and
  computed as the home zone, with a log line.
- Any zone's offset comes from its POSIX string by a pure evaluator — never by
  switching `TZ` (not thread-safe; the home zone is the only `TZ`).

## Files (PROJECT.md §7)

All on `/sd/5herbet/`, pretty-printed, edited by people too. Every file carries
`"schema": 1`; newer is refused and left untouched; malformed is quarantined
(`.bad-<utc>`) and that one file starts empty. Fields the firmware does not
know are **kept** and written back. Dates are `"YYYY-MM-DD"`, wall times
`"HH:MM"` or `"YYYY-MM-DDTHH:MM"`, instants `"YYYY-MM-DDTHH:MM:SSZ"` (UTC).

`agenda/entries.json`

```json
{
  "schema": 1,
  "entries": [
    { "id": "e3f9a1c2", "title": "Dentist",
      "start": "2026-10-20T09:00", "zone": "Europe/Istanbul", "minutes": 45,
      "remind": { "before": 15 }, "location": "", "note": "",
      "lastFired": "2026-10-20T05:45:00Z" },
    { "id": "a01b77d0", "title": "Holiday", "date": "2026-10-29", "days": 3,
      "remind": { "daysBefore": 1, "at": "18:00" } },
    { "id": "5c2d0e11", "title": "Standup", "start": "2026-10-19T09:30",
      "zone": "Europe/Istanbul", "minutes": 15, "remind": { "before": 5 },
      "repeat": { "freq": "weekly", "interval": 1, "days": ["mo", "we", "fr"],
                  "until": "2026-12-31" },
      "exceptions": [
        { "date": "2026-10-21", "cancel": true },
        { "date": "2026-10-23", "start": "2026-10-23T11:00", "title": "Standup (late)" } ] }
  ]
}
```

- Timed: `start` (wall clock) + `zone` + `minutes`. All-day: `date` + `days`
  (default 1). Exactly one of the two shapes; otherwise the entry is kept but
  inert (logged).
- In the file a time is wall clock + zone (refines LESSONS H39: never a local
  time *without* its zone). In memory and at every API, instants are UTC.

`agenda/todos.json`

```json
{ "schema": 1,
  "todos": [
    { "id": "t81c", "title": "Pay rent", "list": "Home", "due": "2026-11-01",
      "priority": 1, "remind": { "daysBefore": 0, "at": "09:00" },
      "repeat": { "freq": "monthly", "interval": 1, "from": "completion" },
      "done": null, "lastDone": "2026-10-01" } ] }
```

- `priority` 1 (high) – 3 (low), default 2. `due` optional (no due → no
  reminder).
- **A repeating to-do regenerates from completion** (LESSONS H46): ticking it
  sets `lastDone` and moves `due` to the next occurrence counted from the
  completion date (`"from": "completion"`, the default for to-dos) or from the
  old due date (`"from": "due"`). One record, no copies.

`time/alarms.json`

```json
{ "schema": 1,
  "alarms": [
    { "id": "w1", "label": "Wake up", "time": "07:00",
      "days": ["mo", "tu", "we", "th", "fr"], "enabled": true,
      "tone": "chime", "snooze": 5 },
    { "id": "w2", "label": "Taxi", "time": "05:40", "date": "2026-10-22",
      "enabled": true } ] }
```

- `days` → repeats on those weekdays; otherwise `date` → once. Floating (home
  zone). A once-alarm that has fired is disabled, not deleted.

Each reminder-bearing record has `lastFired` (UTC) and may have `snoozeUntil`
(UTC).

## Recurrence (LESSONS H46)

`repeat`: `freq` daily | weekly | monthly | yearly; `interval` ≥ 1 (default
1); weekly `days` (default: the start's weekday); monthly either the start's
month-day (default) or `"nth": 2, "weekday": "tu"` (`-1` = last); `until`
(date, inclusive) or `count` (occurrences including the first, cancelled ones
counted); to-dos also `from`.

- Expansion is on **civil dates** from the anchor (the first date), then the
  wall time is converted in the entry's zone (skipped hour → transition
  instant; repeated → first). Never `start + n × 86400`.
- **Month-end clamping without drift**: every occurrence is computed from the
  anchor, not the previous one — Jan 31 monthly gives Feb 28, Mar 31, Apr 30.
  Feb 29 yearly gives Feb 28 in other years.
- Weekly intervals count weeks from the anchor's Monday.
- Expanded on demand into the window a caller asks for; never materialised.
- **Exceptions** live inside the entry: by original occurrence `date`, either
  `"cancel": true` or overrides — moved (`start` for timed, `moveTo` for
  all-day), `title`, `minutes`, `remind`. A moved occurrence appears where it
  moved to.
- A `repeat` with a key or value the firmware does not understand is
  **Custom**: kept byte-for-byte on save, and only the first occurrence is
  shown (logged). M6's editor shows it as "Custom" and leaves it untouched.

## Reminders (LESSONS H41–H44)

Per record, its reminder instants are occurrence − lead (timed:
`before` minutes; all-day / to-do: `daysBefore` days at `at` wall time in the
home zone; alarm: the alarm time), plus `snoozeUntil` if set.

Each tick, for each record, the engine finds the **latest** reminder instant
`d` with `lastFired < d ≤ now`:

- `d` rings if it is **at most 10 minutes late**, or (entries) its event has
  not started yet. Otherwise it is **missed**.
- Either way `lastFired = d`. Several missed occurrences of one record count
  once. Nothing earlier than `lastFired` ever rings again — reboots, clock
  corrections and DST cannot double-fire.
- A record with no `lastFired` (new, or written on a PC) gets the current time
  on the first trusted tick, without ringing.
- **Nothing is decided while the clock is untrusted.**
- Misses are **summarised** in one alert: "3 reminders while you were away",
  with their titles. Rings come one alert each, newest last.
- Notifications carry **copied** titles and ids, never pointers into a store.
- A clock jump backwards: `lastFired` stays ahead of `now`, nothing rings until
  time passes it again.
- Search window is bounded: `max(lastFired, now − 400 days)`.

## Daemon (`hb_alerts`, platform)

- One task, the one PROJECT.md §4.3 allows; 4 KB stack (`used + 1 KB`,
  measured). Ticks every 30 s, and exactly on the next due second within that
  (`wakeAt`, a hint from the schedule); `wake()` (store edit, clock set, zone
  change) runs a tick at once.
- Each tick: tick hooks (reminders), then flush hooks (every store writes its
  dirty files). Stores never write on the UI task (LESSONS H44).
- Snooze and dismiss arrive from the alert dialog as requests; the store marks
  dirty and wakes the daemon.

## Stores (platform; LESSONS C17–C19)

- Load at boot after `prepareDir()` (which runs the `.tmp` recovery pass).
- Mutations take the data lock, change memory, mark the file dirty, `wake()`.
- Flush: flush mutex, then data lock (that order everywhere); snapshot to JSON
  and **clear the dirty mark at the snapshot**; write atomically; on failure
  put the mark back. With no card, marks clear and the store reports "not
  saved".
- A newer-schema or unreadable file: used read-only, never overwritten.
- Data in PSRAM (`psram` containers); cJSON already allocates there.

## Alert (platform, M5's minimum)

Over any app, any dialog and the PIN lock: its own panel (`hb_alert`) with the
title and time in the home zone, `[Enter] Dismiss` and `[Ctrl+S] Snooze 5 min`
(summaries: Dismiss only), and a two-note chime at 48 kHz. It wakes the screen
and keeps it lit; a tap outside does nothing. M6 dresses it and adds per-alarm
tones and repeated ringing.

## Self-test (`/sd/5herbet/SELFTEST`)

Refuses unless `agenda/` and `time/` stores are empty, and says why (LESSONS
C19). Writes entries/to-dos/alarms, reloads them, compares; exercises
recovery (`.tmp` with and without target); removes only the ids it made.
The log is read, not the tally.

## Console (checks only)

`sched` (counts, next 5 reminders), `sched add <minutes-from-now> <title>`,
`sched alarm <HH:MM> [mo,we,…] <label>`, `sched list`, `sched del <id>`,
`sched tick`, `sched selftest` (no marker needed; still refuses on a non-empty
schedule). `mem`: heaps and every task's stack headroom.

## Exit (PROJECT.md §11 M5)

Host tests for tz, calendar, recurrence, schedule JSON and reminders,
including every LESSONS H40 zone (Berlin, New York, Sydney, Istanbul,
Kolkata, Lord Howe); stores with atomic write + recovery on the card; daemon
task ringing a console-made reminder over any app; self-test passing with a
clean log.
