# Time — spec (M6)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware. |
| **Code** | `components/hb_app_time/` |
| **Logic (pure, host-tested)** | `hb_time`: `hb_cities.h`, `hb_geo.h`, `hb_timers.h`, `hb_draft.h` |
| **Tests** | `tests/test_cities.cpp`, `test_timers.cpp` |
| **Decisions** | DECISIONS 2026-10-17 "Time app data", "Time app as built", "Once-alarms go when dismissed" |

Bar cell 3. Knowing the time here and elsewhere; alarms; timers (PROJECT.md
§6.2, Tier 1; inspiration `psion-1/5-time-worldmap`; DECISIONS 2026-10-17
"M6 open decisions answered" and "M6 scope"). Tapping the toolbar clock in any
app opens Time.

## Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| City table (Natural Earth → C arrays): name, country, lat/lon, zone index, population rank | `hb_time` `hb_cities.h`, generated `cities_table.cpp` | yes |
| Country table: ISO code, name, dialling code (hand-written) | `hb_time` `countries_table.cpp` | yes |
| World map: 1-bit land bitmap, equirectangular | `hb_time` generated `worldmap_table.cpp` | yes (data) |
| Geo: great-circle distance, nearest city, sunrise/sunset, the day/night terminator | `hb_time` `hb_geo.h` | yes |
| Timers: countdown, pomodoro, stopwatch as instants; their reminder records | `hb_time` `hb_timers.h` | yes |
| Alarm ringing: 1-minute repeat, auto-snooze | `main` wiring + `hb_alerts` wake hints | platform |
| Tones (synthesised, 48 kHz) | `hb_board` `audio.cpp` | platform |
| Views, dialogs, `WorldMap` widget | `hb_app_time` (+ `hb_shell` for the widget) | UI |

A city's zone is the zone.tab zone of its own country nearest to it (exact
for one-zone countries; the simple places file carries no zone). City zones
are real zones: home can be set to one and entries keep it (zone indices span
the curated list and the city zones, `hb_zones.h`).

Generator: `tools/gen-cities.py` reads the Natural Earth files from
`../reference/naturalearth/` (downloaded once, never committed, never built
in) and writes the three generated `.cpp` files, which **are** committed.
Natural Earth is public domain; noted in `docs/DECISIONS.md` and About.

## Views (toolbar: *World · Alarms · Timers · New alarm*)

Each toolbar button is a root view (no stack between them); Esc inside a
view's dialog returns to the view.

### World (root)

```
┌──── 360 ──────────────────┬──────────────────── 720 ───────────────────┐
│ Home ───────────── (◷) │                                             │
│  ☼ 06:58  ☾ 18:21    140  │        equirectangular map 720 × 360        │
│  Sat 17 Oct               │   land: 50 % dither · night: 25 % shade      │
│ ┌ Istanbul ─────────────┐ │   ● home   ◆ city   terminator once a min   │
│ │ Turkey                │ │                                             │
│ └───────────────────────┘ │                                             │
│ City ───────────── (◷) ├─────────────────────────────────────────────┤
│  ☼ 07:40  ☾ 18:12         │ ☎ +49    −1h00m    Distance 1,734 km        │
│  Sat 17 Oct               ├─────────────────────────────────────────────┤
│ ┌ Berlin ───────────────┐ │ pinned: London 15:04 −2h · Tokyo 23:04 +6h · │
│ │ Germany               │ │         New York 10:04 −7h · (up to 4)      │
│ └───────────────────────┘ │                                             │
└───────────────────────────┴─────────────────────────────────────────────┘
```

- **Home** panel: the home city — by default the city matching the home zone
  (Istanbul for Europe/Istanbul); analog clock (140 px, the shell's
  `AnalogClock` given a zone), sunrise/sunset at the last GPS fix when under
  24 h old or else at the home city ([units/module-gnss.md](../units/module-gnss.md) D3),
  weekday + date, the framed city box (name, country).
- **City** panel: the chosen destination, the same fields, its own zone.
- **Facts** under the map: the city's dialling code (Psion showed `00 49 241`;
  we show the country code, `+49`), the offset City − Home (`+1h00m`,
  `−5h30m`; changes with DST on either side), great-circle distance (km, or
  miles per International).
- **Map** (`WorldMap` widget): a 720 × 360 canvas in PSRAM, land in a 50 %
  dither, the night side in a 25 % shade (terminator per column, recomputed
  once a minute, only the canvas invalidated), home and city marked, pinned
  cities as small dots.
- **Pinned clocks**: up to 4 cities, name + time + offset from home; shown
  here and on the dashboard.
- Keys: **type to search** — any letter opens the city finder with that
  letter; Enter on the City box opens the finder too; Ctrl+P pins/unpins the
  current City; Ctrl+E swaps Home and City (Psion's Exchange); arrows move the
  City to the nearest city in that direction on the map. Touch: tap the map →
  nearest city becomes City; tap a box → the finder; tap a pinned clock → it
  becomes City.

### City finder (dialog)

A text field and a live list (name, country, offset) filtered by prefix, then
by substring, larger cities first; Enter picks. *Set as City* (default) or
*Set as Home* (Ctrl+Enter is not available — a second button `[Ctrl+O] Set as
Home`).

**Set as Home** sets the home city (sunrise, distance) **and the home zone**
to that city's zone (the clock service's `setHomeZone`, as International
does); the toast says so ("Home zone is now America/New_York"). The city
table's zones extend the curated list: `zoneByIana` finds a city zone too.

### Alarms

- A list: time (Hero size), label, repeat ("Weekdays", "Once — Thu 22 Oct"),
  tone, an on/off box. A disabled alarm's row is muted.
- Space or a tap on the box toggles it; Enter edits; Ctrl+N (or *New alarm*)
  adds; Ctrl+X deletes (asks).
- The next alarm is shown above the list ("Next: Mon 07:00, in 13 h 56 min")
  and as a bell on the toolbar status line.

### Timers

Three panels side by side (362 px each); the one with focus is framed.

- **Stopwatch**: `00:00:00.0`; Enter start/stop, Space lap (while running) or
  reset (while stopped); laps listed newest first (number, lap, total), up to
  99. The display updates at 10 Hz **only while visible**, invalidating its
  own label.
- **Countdown**: presets 1 · 3 · 5 · 10 · 15 · 30 min · Custom (H:M:S dialog);
  remaining time shown big; Enter start/pause, Space reset. At zero it rings
  as an **alarm** (1-minute ring, Dismiss; no snooze) with the label
  "Countdown 10 min".
- **Pomodoro**: 25 min work · 5 min break · 15 min long break after every
  4th work session (lengths changeable in its dialog, Ctrl+O on the panel).
  Shows phase, remaining, sessions today. Enter start/pause, Space stop. Each
  phase end rings **once** (the reminder chime, an alert "Break — 5 min") and
  the next phase starts on its own; Stop ends the cycle.

Running timers show on the dashboard and as a small hourglass on the status
line.

## Alarm dialog

| Field | Control |
| :--- | :--- |
| Time | time (Left/Right ±5 min, digits typed) |
| Label | text ("Alarm" if empty) |
| Repeat | choice: Once · Every day · Weekdays · Weekends · Pick days… (seven toggles) |
| Date | once only: date, default the next occurrence of the time |
| Tone | choice: Chime · Bell · Beeps · Rising (Left/Right plays a sample) |
| Snooze | choice: 5 · 10 · 15 min |
| On | checkbox |

OK applies a draft; Esc discards (as Agenda's entry dialog).

## Ringing (DECISIONS 2026-10-17, M6 scope)

- **Clock alarms and countdowns**: the alert panel opens and the alarm's tone
  repeats about every 3 s for **1 minute** or until answered. Unanswered, an
  alarm **snoozes itself once** for its snooze time (the panel stays, now
  saying "Snoozed until 07:10"); a countdown just stops ringing (panel stays).
- **Reminders and pomodoro phases**: one chime (M5 behaviour).
- The repeat rides the daemon: while something rings, the ringer asks
  `hb_alerts` to wake every 3 s (`wakeAt`) and plays the tone from the tick —
  no new task (PROJECT.md §4.3), never on the UI task.
- Volume: Sound's volume, never below 30 % for an alarm (a muted device must
  still wake its owner).
- It rings over any app, a dialog and the PIN lock (M5's alert panel), and
  after a reboot (the engine: `lastFired`, 10-minute late limit).

## Tones (`hb_board`)

Synthesised at 48 kHz (LESSONS F30), no files: **Chime** (M5's A5–E6),
**Bell** (decaying 880 Hz with a partial), **Beeps** (4 × 1 kHz 100 ms),
**Rising** (three steps, each louder). Each ≤ 1.2 s; played on the caller's
task (the daemon), mixed later when Listen exists (LESSONS F32).

## Files

`time/alarms.json` as in `time-engine.md`, plus `tone` (`"chime"`, `"bell"`,
`"beeps"`, `"rising"`; unknown → chime, kept).

`time/state.json`

```json
{ "schema": 1,
  "world": { "home": "istanbul-tr", "city": "berlin-de",
             "pinned": ["london-gb", "tokyo-jp", "new-york-us"] },
  "countdown": { "id": "cd", "label": "Countdown 10 min", "length": 600,
                 "end": "2026-10-17T12:10:00Z", "paused": null, "lastFired": null },
  "pomodoro": { "id": "po", "phase": "work", "session": 2, "end": "2026-10-17T12:25:00Z",
                "work": 25, "break": 5, "long": 15, "every": 4,
                "today": 3, "todayDate": "2026-10-17", "lastFired": null },
  "stopwatch": { "startMs": 1792260000000, "ms": 0, "running": true,
                 "laps": [61200, 59800] } }
```

- Cities are saved by a stable **slug** (`name-country`, generated), never by
  table index.
- A countdown or pomodoro is a reminder record: its end instant is its due
  instant, checked by the same engine (`lastFired`, untrusted clock, 10-minute
  late limit: a countdown that ended while the device was off is summarised,
  not rung). Paused = `paused` holds the remaining ms, `end` is null.
- The stopwatch's start is wall time; elapsed survives a reboot. A clock jump
  while it runs is visible in its total (logged, not corrected).

## Edge cases

- **Untrusted clock**: clocks draw faint (as the toolbar's); alarms and
  timers do not ring; the stopwatch runs (it uses the monotonic timer while
  powered, wall time only across reboots).
- **No card**: alarms and timers work in memory; "not saved" as Agenda.
- **Home city not in the table** (an unknown zone): Home shows the zone name,
  no sunrise or distance.
- **Polar day/night**: sunrise/sunset show "no sunset" / "no sunrise".
- **Same city twice**: offset `±0h00m`, distance `0 km`.
- **12 h format**: every time follows International.

## Tests

- **Host**: city table sanity (every zone parses, slugs unique, every curated
  zone has a city, lat/lon in range); nearest city (antimeridian, poles);
  distance (Istanbul–Berlin ≈ 1,734 km, London–New York ≈ 5,570 km);
  sunrise/sunset against NOAA for Istanbul, Tromsø (polar), Sydney, at
  solstices; terminator; offsets across DST on either side (Berlin vs New
  York in the 2-week gap; Lord Howe); timers as reminders (rings once, paused
  never rings, ended-while-off summarised, untrusted no ring); pomodoro phase
  sequence; alarm repeat presets ↔ day masks; state.json round-trip with
  unknown fields kept.
- **Hardware**: World captured with home and city set; map tap picks the
  nearest city; Set as Home changes the zone (toolbar clock follows); an alarm
  made in the dialog rings for 1 min then snoozes itself; a countdown rings;
  pomodoro phase chime; reboot mid-countdown still rings at its end; tones
  heard by the user.
