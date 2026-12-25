# System — spec (M3)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware. Bag lock ran on hardware; RTC power-on used by a person (2026-12-10); power-off while locked awaits a battery test. |
| **Code** | `components/hb_app_system/` (`system.cpp`, `dashboard.cpp`), shell parts in `components/hb_shell/` |
| **Logic (pure, host-tested)** | `hb_settings` table, `hb_pin_policy.h`, `hb_unlock.h`, `hb_power_plan.h` |
| **Tests** | `tests/test_settings.cpp`, `test_pin.cpp`, `test_power.cpp` |
| **Decisions** | DECISIONS 2026-10-16 "The PIN lock as built"; 2026-10-17 (Wi-Fi, International); 2026-11-11 (bag lock) |

Slot 1 on the app bar. Managing the device and its documents (PROJECT.md §6.9,
inspiration `psion-2-system-launcher`, `psion-3-control-panel`). Tier 4 as an
app, but M3 builds its frame because every other app needs the shell it
exercises.

## Views

1. **Documents** (root): a vertical "Documents" tab on the left; a two-column
   list of recent documents across apps (icon 96×96, bold name, muted app and
   date). Enter / tap opens the document in its app. M3: the list is fed by a
   stub (no stores yet); it shows the apps themselves until documents exist.
2. **Control panel**: a framed dialog over the Documents view holding an
   `IconGrid` (Psion screenshot 3). Each icon opens a settings dialog. Esc
   closes the grid; Esc in a settings dialog returns to the grid.
3. **File browser** (M3: read-only listing of `/sd`, folders first; opening
   files waits for the apps).

## Toolbar (right, 192 px)

*Control panel* · *Sort* · *New folder* · *New file* — with the analog clock and
status line below. M3 wires *Control panel*; the other three show
"not yet" toasts until stores exist.

## Menu bar (Ctrl+Space)

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| File | Open | Enter |
| | Close (back) | Esc |
| | Browse files… | Ctrl+B |
| View | Toolbar on/off | Ctrl+T |
| | Zoom in / out | Ctrl+= / Ctrl+- |
| Tools | Control panel… | Ctrl+P |
| | Lock keys and screen (the bag lock, every app) | Ctrl+L |
| | Power… (sleep, power off) | Ctrl+O |
| Help | Keyboard shortcuts | Ctrl+H |

All shortcuts are Ctrl/Alt only (HARDWARE.md §3). Alt+1…9 switch apps
everywhere and are not listed per app.

## Control panel (M3 scope)

| Icon | Settings | Store |
| :--- | :--- | :--- |
| Screen | brightness (also `Alt+=` / `Alt+-` anywhere), sleep after (1/2/5/10 min, never), **locked: power off** (never, at once, 5 min default, 30 min, 2 h), theme (Backlit default, Daylight, Night, Paper, Reyhan, Pastel, Slate, Contrast) | NVS |
| Sound | volume, key click on/off, system sounds on/off | NVS |
| Keyboard | connected / firmware version, key repeat delay + rate, RGB LED mode (binding default) | NVS |
| Time & date | shows UTC, local time and the RTC raw value; set time and timezone (zone list arrives in M4/M5) | NVS + RTC |
| Lock | PIN on/off, change PIN (4–8 digits), salted SHA-256 in NVS | NVS |
| About | firmware version, chip, memory, battery, CPU temperature, panel | — |

## Control panel (M4 additions — DECISIONS 2026-10-17)

| Icon | Settings | Store |
| :--- | :--- | :--- |
| Wi-Fi | on/off; status (network, IP, signal); **Scan** → list (SSID, signal, lock) → join (password dialog) → saved; saved networks list with *Forget*; antenna internal/external | `/sd/5herbet/net/wifi.json` (all saved), NVS (last connected, on/off, antenna) |
| International | home zone (region → city, from the curated list; default Europe/Istanbul); 24h/12h; date order D.M.Y / M/D/Y / Y-M-D; week starts Mon/Sun/Sat | NVS |
| Time & date | local time, UTC, **clock source** (NTP · GPS · RTC · set by hand · not set) and when last synced; **Set time…** (date + time fields, local) ; **Sync now** (when online) | NVS + RTC |
| GPS | on/off (`gps_on`, default on); state (`Off`, `No GPS module - check the switches: TXD at G16`, `Searching (N satellites) - needs a view of the sky`, `Fix (N satellites)`); GPS UTC + local time and age, "Clock set by GPS at HH:MM"; lat/lon (5 decimals), altitude (m), nearest city + distance; **Use this place's time zone** when nearest city's zone differs from home zone ([units/module-gnss.md](../units/module-gnss.md)) | NVS (`gps_on`, `gps_fix`, `tz`) |

| Web access | Start / Stop (the first row, Enter), status, address, the access code and *New code*, the upload in progress; also `Ctrl+W` in System ([web.md](web.md)) | NVS `web_code` |

Later milestones add Storage and Battery & power (charging, USB/Grove 5 V,
sleep/wake sources).

### M4 behaviour

- Wi-Fi comes up on its own worker after the shell is shown; it never delays
  boot or the UI. With Wi-Fi on, it joins the strongest saved network in range,
  and retries with back-off after a drop.
- No card: no saved list; the page says "No card — saved
  networks live on the card"; the last connected network (NVS) still joins.
- The status line under the toolbar clock shows a Wi-Fi mark when connected.
- The clock source is visible in Time & date; until a source is set the clock
  says *not set* and the toolbar clock is drawn muted.
- Reboot without network: the RTC restores the time (source RTC), the zone and
  formats apply before anything is drawn.

## Data

Settings only, in NVS namespace `5herbet` (keys ≤ 15 chars; full table in
`hb_settings/src/settings_table.cpp`, including `bright`, `sleep_s`, `theme`,
`vol`, `click`, `sysnd`, `kb_rpt_d`, `kb_rpt_r`, `wifi_on`, `ant_ext`,
`gps_on`). A missing key means the default. Nothing is written to the SD card.

## Bag lock (DECISIONS 2026-11-11)

For carrying the device: nothing a bag presses can do anything.

- **Ctrl+L** in every app (over a dialog, a menu or an alert too), or
  Tools → *Lock keys and screen*: the screen goes off; every key and every
  touch is ignored.
- **Unlock:** Ctrl+U twice within a second (a release between, no other key
  between), or touch the screen and drag the slider's knob to the end (a tap
  on the track does nothing). The first Ctrl+U, or a touch, lights the lock
  panel for 6 s with the hint. After unlocking the PIN is asked, when one is
  set.
- **Alarms and reminders still ring** and light the screen for 30 s. They are
  answered after unlocking — Enter or a touch does not dismiss them while
  locked.
- **Power off while locked** (Screen → *Locked: power off*): after that long
  locked — and not while something rings, records or plays, nor within 3 min
  of a reminder — the device writes its files and powers itself off. On USB
  power the Tab5 cannot power off; it stays locked.
- **The RTC switches it back on** after a power-off by the firmware (the lock
  or Power off…): the RTC alarm is armed for the next reminder, alarm,
  countdown or pomodoro phase, 45 s ahead, on the minute. Switched on by the
  RTC it starts locked, rings, and powers off again by the same rule.
- **Not after the side button's double click**: switched off that way, it does
  not come back for an alarm (the user, 2026-12-24; cause not known).
- **While the device is on** the alarm would restart it, so it is taken back
  75 s before it would fire; a power-off by the firmware arms it again.
- **The lock survives a power cycle.** Locked when it went off, it starts
  locked (the panel shows for 6 s): the power button pressed in a bag starts a
  locked device, which powers off again.
- Console: `lock`, `power`, `power off`.

## Edge cases

- No SD card: Documents shows the apps; the file browser says "No card".
- No keyboard: everything works by touch; Keyboard page says "not connected".
- PIN enabled, wake key pressed: the key wakes (swallowed), then the PIN prompt
  appears; three wrong PINs → 30 s wait (no wipe, no lock-out beyond that).
- Theme change redraws the whole screen once (allowed: user-initiated).
- Esc at the Documents root does nothing.

## Tests

- Host: settings defaults and range clamping (pure `settings` model);
  zone table (every POSIX string parses; Istanbul default; unknown IANA name →
  default), clock trust decisions, formats, `wifi.json` parse/serialise
  (malformed → empty + `.bad`, newer schema refused);
  PIN hash/verify (pure, with a fixed salt vector).
- Hardware: each Control-panel page opened by key and by touch, captured over
  serial (`tools/capture.py`) and compared by eye; settings survive a reboot;
  theme contrast passes `tools/check-contrast.py`.

## Themes added 2026-12-25 (compiles, host-tested; not yet on the Tab5)

Added after Paper, so a saved choice keeps its number. All pass the 16
contrast rules (computed on a PC from the rules in `palette.cpp`). Order: Bg,
BgRecessed, BgRaised, Ink, InkMuted, InkFaint, Rule, SelectionBg,
SelectionInk, Accent, AccentInk, Danger, Code1, Code2.

| Theme | For | Values |
| :--- | :--- | :--- |
| Slate | a neutral dark theme | `1B2127 141A1F 262E36 E3E6E8 A9B2BA 7A858F 75808A E3E6E8 14191E E08A3C 1A0D00 FF8F85 9CC7FF F0BD7C` |
| Contrast | bright sun, tired eyes | `FFFFFF F1F1F1 FFFFFF 000000 333333 6B6B6B 000000 000000 FFFFFF FFD400 000000 B00000 0000B0 7A2E00` |
| Pastel | light and colourful: sky field, pink bar, yellow dialogs, mint mark, violet selection | `BDE3FF FFC0DB FFF0A0 221A4A 473A78 6A5CA6 7A45CC 5526B4 FFFFFF 5CE0AE 06281C B00F38 12409C 7E3000` |
| Reyhan | the firmware's name, from reyhan şerbeti, in pastel: basil lilac, sherbet rose, ruby selection, wicker gold, green leaf | `E8D2E4 F4B0BE F8E8EE 34122C 5F3452 875A7B 86507A 8A1238 FFF0F3 E6B45C 2A1600 A01A0C 2C5720 743600` |

The user chose them and agreed to the settings test's new highest theme number
(3 → 7). To be tuned on the panel.

Left out the same day, to keep the list short: Sepia (close to Paper) and
Amber (close to Night). Their values are in git, 8b1b01e.
