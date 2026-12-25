# 5herbet

A Psion-spirited PDA firmware for the **M5Stack Tab5** with the official Tab5
Keyboard: agenda, alarms, notes, spreadsheet, calculator, files, books, feeds,
music, voice memos, SSH and IRC. It needs no add-on hardware.

**Not released yet.** What works today:

| | |
| :--- | :--- |
| This version (no GPS, maps, mesh radio or Grove units) | compiles; not yet run on a Tab5 |
| Screens | ST7121 only; ILI9881C and ST7123 are still to do |
| Storage | an SD card, or the Tab5's own memory without one (docs/STORAGE.md); compiles, not yet tried |

## Build

ESP-IDF 5.5.6, chip ESP32-P4 before rev 3.

```bash
idf.py build
idf.py -p /dev/ttyACM0 flash
tests/run.sh
```

Comments that cite `DECISIONS`, `PROJECT`, or a document that is not here refer
to the author's own working notes.
