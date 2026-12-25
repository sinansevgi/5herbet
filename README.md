# 5herbet

A pocket-computer firmware for the **M5Stack Tab5**, in the spirit of the
Psion Series 5: agenda, alarms, notes, spreadsheet, books, feeds, music, SSH
and IRC, made for a keyboard and usable by touch. It works offline, and your
files stay plain files on an SD card.

The name comes from *reyhan şerbeti*, a cold drink made with red basil.

| ![A Tab5 with its keyboard, showing the world clock](docs/images/tab5-world-clock.jpg) | ![A Tab5 with its keyboard, showing the dashboard](docs/images/tab5-dashboard.jpg) |
| :---: | :---: |

The author's own Tab5. Its firmware also has Mesh and Map on the bar, for add-on
hardware; this edition does not. The screens in the photos were replaced by
clean captures with example content.

## Screens

| | |
| :---: | :---: |
| ![The dashboard: today, calendar, to-dos, habits, clocks, headlines](docs/images/dashboard.png) | ![The world clock with its day and night map](docs/images/world-clock.png) |
| Dashboard | World clock |
| ![IRC: servers, a conversation and the people in the channel](docs/images/irc.png) | ![Books: a page of an EPUB](docs/images/books.png) |
| IRC | Books |
| ![Word: a quoted passage in the journal](docs/images/word.png) | ![Calc: the paper tape](docs/images/calc.png) |
| Word | Calc |
| ![Books in the Slate theme](docs/images/books-slate.png) | ![Four of the eight themes: Reyhan, Pastel, Slate, Contrast](docs/images/themes.png) |
| Slate, one of the dark themes | Reyhan, Pastel, Slate and Contrast |

Captured on a Tab5 running the firmware this edition comes from, with made-up
content. Edited afterwards: the app bar is cut off, because it differs here;
example names, headlines and Istanbul's sun times replace personal ones; the
colours are shown as designed.

> **Alpha.** The firmware this one comes from runs daily on one Tab5. **This
> edition compiles and passes its host tests, but has not yet been started on
> a Tab5.** Do not trust it with a reminder that matters yet.

## Will it run on my Tab5?

M5Stack has sold the Tab5 with three different screens.

| Screen | Sold from about | Works |
| :--- | :--- | :--- |
| ST7121 | 28 April 2026 | yes, this is the one it is written for |
| ST7123 | 14 October 2025 | **no**, not yet |
| ILI9881C + GT911 | 9 May 2025 | **no**, not yet |

**Testers wanted.** I do not have a Tab5 with the ST7123 or the ILI9881C
screen, so I cannot test those. If you have one and want to help, contact me:
[open an issue](../../issues/new) that says which screen yours has. There is
nothing to install for them yet; please do not flash the current release.

It also needs an ESP32-P4 **older than revision 3**; `esptool` prints the
revision when it connects. The official Tab5 Keyboard is recommended, not
required. No other hardware is needed.

### Colours look wrong on yours?

The colours on my Tab5 were far from what I wanted: too blue and too light. So
I photographed the same colour chart on the Tab5 and on a reference display, and
fitted a correction with a script. It is **on by default**, and it is only a
setting: if colours look wrong on yours, turn it off in **Control panel >
Screen > Match the panel**, *Correction*: *Raw (off)*. The sliders there tune
it instead.

To measure your own: [`tools/colour-chart.py`](tools/colour-chart.py) makes the
chart for the reference display, the console command `pattern` shows it on the
Tab5, and [`tools/colour-fit.py`](tools/colour-fit.py) computes the values from
the two photos.

## What is in it

| App | For |
| :--- | :--- |
| Dashboard | what is next, what is due, what is running |
| Agenda | week, day and month; to-do lists; repeating entries and reminders |
| Time | world clock, alarms, timers |
| Word | documents and a daily journal, saved as Markdown |
| Files | the card and USB sticks |
| Habits | small things to do every day |
| Sheet, Calc | a CSV spreadsheet; a calculator with a paper tape |
| Books | EPUB reader with bookmarks and quotes |
| Feeds | RSS and Atom, or a FreshRSS server |
| Listen, Record | music on the speaker; voice memos |
| Pictures | view, zoom, rotate, animated GIF |
| SSH | a terminal to your own machines |
| IRC | servers, channel list, people, accounts, TLS |

A browser on the same network can manage the files (**Web access**) or edit
the agenda, notes and sheets (**Web desk**).

## Install

Download the `-full.bin` file from the
[latest release](../../releases) and follow the
[user guide](docs/USER-GUIDE.md#1-install). It says how to go back to M5Stack's
own firmware too.

## Switch it off from the dashboard, not with the button

**Switched off with the power button, the Tab5 does not wake for alarms and
reminders.** Unfortunately the button cuts the power without telling the
firmware, and the Tab5 then stays off until you switch it on yourself.

Use **Power off** on the System dashboard instead (`Ctrl+O`). The clock then
switches the Tab5 on again shortly before the next alarm or reminder, and it
rings. If one is due within the next two minutes, wait for it first. Sleep and
the bag lock (`Ctrl+L`) are fine too.

## Build it yourself

Needs [ESP-IDF v5.5.6](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32p4/get-started/index.html).

```bash
idf.py build                       # libraries are downloaded on the first build
idf.py -p /dev/ttyACM0 flash
tests/run.sh                       # tests on the PC: CMake, g++, zlib, sanitizers, ESP-IDF's cJSON
python3 tools/check-config.py      # settings that fail silently
```

Every push is built and tested by [GitHub Actions](.github/workflows/build.yml).
A tag that starts with `v` also makes a release.

## Documents

| | |
| :--- | :--- |
| [User guide](docs/USER-GUIDE.md) | install, first start, each app, backup, problems |
| [Keyboard shortcuts](docs/SHORTCUTS.md) | all of them |
| [Storage](docs/STORAGE.md) | with a card and without one |
| [Architecture](docs/ARCHITECTURE.md) | how the firmware is put together |
| [Hardware](docs/HARDWARE.md) | pins, buses and chips of the Tab5 |
| [Lessons](docs/LESSONS.md) | facts about this board that each cost days |
| [Design](docs/DESIGN.md) | the look, the themes, the type |
| [App notes](docs/apps) | the design notes of each app |
| [References](docs/REFERENCES.md) | what it is built on and learned from |

The app notes were written while building. Where they cite `DECISIONS`,
`PROJECT` or `GUIDE.md`, they mean working notes that are not published.

## Security, plainly

- Wi-Fi, IRC and SSH secrets are stored in the Tab5's flash **unencrypted**.
  Someone who holds the device can read them. The PIN lock keeps people off
  the screen; it encrypts nothing.
- The USB port offers a developer console that can read and write files.
- Web access and Web desk use plain HTTP with a code. Use them on a network
  you trust, and stop them afterwards.

## Licence

The code is under the [MIT licence](LICENSE). Libraries, drivers and fonts
keep their own: see [THIRD-PARTY.md](THIRD-PARTY.md). Not affiliated with
M5Stack, Espressif or Psion.
