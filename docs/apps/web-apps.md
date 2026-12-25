# Web desk — spec (after M12)

The Agenda, to-dos, notes, habits, documents and sheets in a browser, for a
big screen and a real keyboard. A mode of its own: while it runs, the Tab5
shows only that it runs.

| | |
| :--- | :--- |
| **Status** | Built 2026-12-24 - the mode, its server and the hotspot ran on hardware; the requests, page and backup are checked on a PC only. Not yet: signed-in requests on the Tab5, a reminder ringing in the mode, the PIN after Stop, a phone or PC joining the hotspot, a restore on the real card (§12) |
| **Code** | `components/hb_web/` (server, sign-in, routes), new `components/hb_web_apps/` (the page and its API), `hb_app_system` (the mode's screen), wired in `main` |
| **Logic (pure, host-tested)** | `hb_web_api.h` (JSON to drafts and back, rows, sheets), `hb_tar.h` (the backup archive) |
| **Tests** | `tests/test_web_api.cpp`, `tests/test_tar.cpp` |
| **Decisions** | DECISIONS 2026-12-24 "Web desk: a mode of its own" |

## 1. Purpose

Planning a month, tidying a list or writing a long note is quicker on a PC.
The data stays on the Tab5's card and reminders ring on the Tab5; the browser
is its screen and keyboard for a while.

**Not the same as Web access** ([web.md](web.md)). Web access moves files and
leaves the Tab5 usable. Nobody needs Web desk to transfer a file.

| | Web access | Web desk |
| :--- | :--- | :--- |
| For | files in Home | calendar, to-dos, notes, habits, documents, sheets, backup; files too |
| The Tab5 meanwhile | usable | shows only the mode; no app can be used |
| `/api/` beyond files | refused | answered |

It deliberately does **not**: sync with a calendar service, work over the
internet, keep a copy in the browser, ring in the browser, or show Map,
Listen, Feeds, Mesh, IRC, SSH, Calc or Synth: those make sense on the device.

## 2. Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| Fields checked, JSON to draft, record to JSON, a sheet's cells | `hb_web_api.h` | yes |
| Writing and reading the archive, which names it may hold | `hb_tar.h` | yes |
| `addRoute(uri, method, handler)`: sign-in, the change header and the body's size are checked in `hb_web` before any handler runs | `hb_web` | platform |
| Handlers: they call the stores' own functions | `hb_web_apps` | platform |
| The page: HTML, CSS and JS in one file, gzip-compressed by the build, sent from flash as it is | `hb_web_apps` | - |
| The mode's screen | `hb_app_system` | UI |

One server serves one of the two at a time. `hb_web` is a machine service and
includes no domain header; `hb_web_apps` sits beside the apps.

**Gzip, not base64.** Measured on the file page: plain 10,847 bytes, base64
14,464, gzip and base64 5,336, gzip 4,000. The browser unpacks it; the Tab5
never holds an unpacked copy.

## 3. Views

**On the Tab5** (the whole screen):

```
                     Web desk

  Server       [ Stop ]                          <- Enter
  Address      http://192.168.1.42/
  Code         482 913
  Browser      Signed in
  Network      Home Wi-Fi
  [ Use the Tab5's own hotspot ]
  The Tab5 is used from the browser until Stop.
  Reminders and alarms still ring here.
```

**In the browser**, a top row: *Calendar, To-dos, Notes, Habits, Documents,
Sheets, Files, Backup*, and *Lock*.

- **Calendar**: month and week; a click on a day makes an entry, on an entry
  edits it. A repeating one asks "Only this one / All of them".
- **To-dos** by list; **Notes** (the Agenda's); **Habits**: the last days,
  ticked by a click.
- **Documents**: Markdown and text in Documents and Journal, an editor with a
  preview. **Sheets**: the `.csv` files, a grid; the Tab5 works out formulas.
- **Files** is Web access's page.
- **Backup**: *Download* and *Restore*.

## 4. Keys and touch

| Where | Command | Key |
| :--- | :--- | :--- |
| System menu Tools, Control panel | Web desk... | `Ctrl+R` |
| The mode's screen | Stop | `Enter` |
| Browser | save the open form or document | `Ctrl+S` |
| Browser | close a form | `Esc` |

## 5. Dialogs

On the Tab5: *Web desk* (starts the mode). Restore is confirmed in the
browser, naming what it replaces.

## 6. Data

No new store. A document goes through `hb_store`, everything else through the
stores' functions (`hb_schedule_store.h`), which already lock and check.

| Request | Does |
| :--- | :--- |
| `GET /api/meta` | today, first weekday, preset names, card state |
| `GET /api/days?from=&to=` | occurrences and due to-dos of up to 42 days, worked out by the device |
| `GET /api/item?kind=&id=[&on=]` | one record's fields |
| `POST /api/item` | new, edit, this one only, delete, tick |
| `GET /api/items?kind=` | all to-dos, notes or habits |
| `GET /api/sheet?path=`, `POST /api/sheet` | cells and results; changed cells |
| `GET /api/file`, `PUT /api/file` | documents (web.md) |
| `GET /api/backup`, `PUT /api/restore` | the archive |

**The archive** is a plain `.tar` any computer opens: `5herbet/` (app data,
without the saved Wi-Fi networks and their passwords; the SSH, IRC and Feeds
logins are in the Tab5's flash, so not on the card at all) and `Home/` Documents,
Journal, Sheets and Tracks. Maps, music, pictures and recordings are large and
are copied with Files.

## 7. Rules

- R1. Every `/api/` request needs the signed-in cookie; one that changes
  something also needs a header only our page sends, so another website open
  in the same browser cannot make a change.
- R2. Every field is checked on the device: lengths, dates, ranges, known
  values. A bad one is refused with a sentence and changes nothing.
- R3. The Tab5's own apps cannot be used meanwhile: starting the mode saves
  and closes the document open in Word, and Sheet lets go of its file. Two
  browsers: the last save wins.
- R4. Text from records is put on the page as text, never as HTML.
- R5. The mode runs until Stop. The Tab5 does not ask for its PIN while it
  runs; the screen may go dark, and any key brings the mode back. If the PIN
  would have been asked in that time, it is asked after Stop.
- R6. The browser asks for the code. *Lock* signs every browser out. There is
  no sign-out after a time.
- R7. Reminders and alarms ring on the Tab5 and can be answered there.
- R8. A restore: the archive is unpacked beside the data as it arrives, every
  name in it checked. Only when all of it is there does the Tab5 restart, and
  before any store opens the old folders are renamed to "... before restore"
  and the new ones take their place. A power cut on the way is finished at the
  next start; a cut or damaged archive changes nothing. Nothing is deleted. A
  folder the archive does not hold stays as it is.
- R9. A custom repeat or reminder is shown as "Custom" and left as it is.

## 8. Edge cases

No card: the page says so. A store written by newer firmware: shown, changes
refused. Wi-Fi lost while saving: the form stays open with what was typed.
No Wi-Fi at all: the hotspot.

**Not encrypted.** Plain HTTP: someone else on the same Wi-Fi could read what
passes. Right for a home network; elsewhere, use the hotspot, which has its
own password.

## 9. Decisions (answered by the user, 2026-12-24)

| # | Question | Answer |
| :-: | :--- | :--- |
| D1 | The Tab5 meanwhile | **Not usable**: faster, and no double edits |
| D2 | What is in it | What makes sense in a browser: calendar, agenda, notes, sheets and the like |
| D3 | The PIN | The Tab5 **does not lock** while the mode runs; the **browser** has the code and can be locked |
| D4 | Backup | **Copy and replace**, made easy: download and restore |
| D5 | Encryption | Plain HTTP, on the home Wi-Fi **or the Tab5's own hotspot** |
| D6 | Signed out after 30 minutes | **No** |
| D7 | Page storage | **Gzip only** |
| D8 | File transfer | **Stays separate** (Web access): no need for this mode |

## 10. Tests

Host: fields at and past their limits, record to JSON to draft unchanged,
quotes and `<script>` in titles, archive names that try to leave their folder,
a cut or damaged archive.

Hardware: a month's time and memory; an entry from the browser rings; a change
without the header refused; the extra requests refused in Web access; 20 start
and stop cycles flat; the server task's stack; a restore (on the user's yes).

## 11. Build order

1. The mode, routes, gzip. 2. The API and tests; calendar and to-dos. 3. Notes,
habits, documents, sheets. 4. Backup and restore. 5. The hotspot. 6. Soak, record.

## 12. As built (2026-12-24)

- **The hotspot**: network `5herbet`, WPA2, a random password made once (NVS
  `ap_pass`), 192.168.4.1. Home Wi-Fi is off meanwhile and joined again after.
- **A sheet's decimals** are shown and typed as International says.
- **On the Tab5**: 40 start and stop cycles, internal RAM 211 KB free before
  and after, largest block 96-108 KB; without signing in every `/api/`
  request is refused; apps and menus cannot be reached; the page is served
  with the screen dark and under the bag lock; Stop from the hotspot rejoins
  the home Wi-Fi in 5 s. Pages: 38,080 bytes, 12,054 stored.
- **On a PC**, the same handler, store and archive code behind a small test
  server: 55 requests (repeats, one occurrence moved and moved again, bad
  fields, sheets, backup, restore) and the forms in a browser. The restore was
  cut off at each of 21 writes and renames and finished or left everything
  unchanged; `tar` and Python read the archive.
- **Signed in, on the Tab5** (reads only, the user's own data): six weeks of
  the calendar in 53-113 ms (few entries in them), lists in about 60 ms, a
  48 KB sheet answer in 0.34 s; a save without the page's header gets 403. A
  backup: 166 files, 1.7 MB in 7.4 s, every checksum right, every JSON file
  readable, no `net/` and no `.tmp`. Internal RAM 197 KB free after it.
- **The server task's stack**: 1,948 of 8,192 bytes free after those reads and
  the backup. A restore kept 1.7 KB of state on it and could have run close to
  the end; that state is in PSRAM now (its frame 2,000 -> 144 bytes; built and
  tested on the PC; run on the Tab5 below).
- **Saving, on the Tab5**: an entry added, edited and deleted from the browser;
  its reminder rang over the mode 0 s late and the page was still served. A
  first try ended in a restart by the RTC alarm, fixed the same day
  (DECISIONS 2026-12-24). After it the server's stack had 4,708 bytes free, and
  the same after a backup and a whole unpacking, so the 1,948 above came from
  the sheets; the alert daemon's had 1,036 free; internal RAM 197 KB.
- **A restore on the real card** (2026-12-24): a backup of 166 files, 1.7 MB,
  restored through the page's own button. First with its end cut off: refused,
  every file as before. Then whole: put in place 0.3 s into the start, the old
  folders kept as "before restore", Wi-Fi joined by itself, and a new backup
  has all 166 files byte for byte the same. Sending took 1.5 to 2 min over a
  weak link (-85 dBm, up to 55 % loss); not measured on a good one.
- **Not run**: a sheet, document, note, to-do or habit saved from the browser
  on the Tab5, the PIN after Stop, a phone or PC joining the
  hotspot.
