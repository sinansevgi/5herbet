# USB drives — spec (M12)

A USB flash drive in the Tab5's USB-A port appears in Files as a place
beside the card; files are copied both ways, then the drive is ejected.

| | |
| :--- | :--- |
| **Status** | Built 2026-12-24 — ran on hardware with a 128 GB FAT32 stick; pulled out mid-copy cleanly, copies byte-exact; not yet: an exFAT stick. §9: the recommended answers. Differences: §12 |
| **Code** | `components/hb_usb/` (new machine service: the USB host and the drive); Files (`hb_app_files`) gains the place, Copy and Eject |
| **Logic (pure, host-tested)** | `hb_copy_plan.h` (what a copy does: files, folders, name clashes, space check, progress) |
| **Tests** | `tests/test_copy_plan.cpp` |
| **Decisions** | DECISIONS 2026-12-21 "Comms becomes Messages and SSH; USB drives" |

## 1. Purpose

Moving files without a network or a PC: maps, books, music, pictures from a
stick onto the card; documents, tracks and recordings from the card onto a
stick for someone else. It complements Web access (fast over Wi-Fi) and is
the way when there is no Wi-Fi (principle 6).

It deliberately does **not**: format drives, read exFAT or NTFS (§2 —
FAT32 / FAT16 only), open files directly from the drive in apps (copy them
to the card first; D3), sync folders, or use the drive as storage for the
stores.

## 2. Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| Copy plan: the list of files and folders to copy, clash rule (D4), free-space check, total bytes, progress by bytes | `hb_copy_plan.h` (pure) | yes |
| USB host: VBUS on (`USB5V_EN` on the second IO expander, `bsp_usb_host_start`, 500 mA limit), the IDF USB host library, attach / detach | `hb_usb` (the only owner of the USB host) | platform |
| Mass storage: Espressif's `usb_host_msc` class driver (D1), mounted by IDF's FATFS VFS at `/usb` | `hb_usb` | platform |
| Copying: a worker at idle priority reads `/usb`, writes through `hb_store`'s streaming writes (`.tmp`, then rename — as Web access's uploads) | `hb_usb` + `hb_store` | platform |
| The place, Copy, Eject, the progress | `hb_app_files` | UI |

**ESP-IDF first** (AGENTS §3): IDF v5.5.6 ships the USB host library
(`components/usb`) and an MSC host example
(`examples/peripherals/usb/host/msc`) whose only extra dependency is
Espressif's `usb_host_msc` (^1.1.1, the component registry). IDF's FATFS has
exFAT switched off (`FF_FS_EXFAT 0` in its `ffconf.h`), so a drive must be
FAT32 or FAT16 — most sticks over 32 GB come as exFAT and need reformatting
as FAT32 on a PC. Board (M5Stack schematic): USB-A is a host port powered
from `SYS_USB5V`, switched by `USB5V_EN`.

**One owner:** `hb_usb` owns the USB host; if Mesh later needs the C6L
over USB (mesh.md D2 b), it goes through `hb_usb` too. The writes onto
the card go through `hb_store` only; writes onto the drive are `hb_usb`'s
(the drive is not the store's).

## 3. Views

Files, with a drive plugged in:

```
┌─────────────┬────────────────────────────────────────────────────────┐
│ Home        │ USB drive (SANDISK, 14.2 GB free of 15.9 GB)           │
│ Documents   │ Name                         Date          Size        │
│ …           │ ▸ Maps                       12 Dec        —           │
│ Card        │   velomaps-2027.img          12 Dec        496 MB      │
│ USB drive ⏏ │   notes.txt                  20 Dec        2 KB        │
└─────────────┴────────────────────────────────────────────────────────┘
 Copying velomaps-2027.img to Home/Maps — 214 of 496 MB, 1 min left
```

- **USB drive** appears in the places pane when one is mounted, with ⏏;
  it goes when the drive is ejected or pulled. A toast on plug-in: "USB
  drive SANDISK — in Files".
- **Copy** (`Ctrl+C`… final key when built): on the drive, "Copy to the
  card…" asks a folder (Home's folders, default by type: `.img` → Maps,
  `.jpg` → Pictures…); on the card, "Copy to the USB drive…" asks a folder
  on the drive. Several marked files and whole folders copy too.
- **Progress** in the status line; Esc on the toast or **Stop copying**
  cancels (the current file's `.tmp` removed, the finished ones kept).
- **Eject** (`Ctrl+J`… final key): waits for a copy to finish or stop,
  unmounts, switches VBUS off, says "Safe to remove".
- Drive not readable: "This drive is exFAT / NTFS — reformat it as FAT32
  to use it here" (no partition we can read), or "not a storage device".

## 4. Keys and touch

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| File | Copy to the card / to the USB drive | `Ctrl+C` |
| File | Mark / unmark (several files) | `Space` |
| File | Stop copying | `Esc` on the progress |
| Places | USB drive | `Ctrl+U` |
| Places | Eject | `Ctrl+J` |

Touch: the places pane, ⏏ to eject; long-press a file for Copy. Final keys
checked against SHORTCUTS.md and Files' table when built.

## 5. Dialogs

- **Copy to…**: the destination folder (folder picker, as Move); a line
  "496 MB — 14.2 GB free there".
- **A file with that name exists**: Replace · Keep both ("name (2).ext") ·
  Skip · (the same for all) — D4.
- **Pulled out while copying**: toast "USB drive removed — the copy
  stopped; velomaps-2027.img not copied" (the `.tmp` removed).

## 6. Data

No settings (the drive is found by plugging it in). Nothing about the drive
is kept. Files copied onto the card land under `/sd/Home/...` through
`hb_store` and are atomic (a half file never has the real name).

## 7. Rules

- R1. A drive appears only when a FAT partition mounts; the place carries
  the drive's label or vendor name.
- R2. A copy checks the free space first; not enough → refused with both
  sizes.
- R3. Copies onto the card go `.tmp` → rename; a stopped or failed copy
  leaves no partial file and no `.tmp`.
- R4. Name clashes follow D4; never a silent overwrite.
- R5. Pulling the drive mid-copy stops cleanly (R3), the place goes, no
  task waits forever.
- R6. The copy worker runs at idle priority (AGENTS §5, LESSONS 56) with a
  PSRAM buffer of 64 KB; the UI only reads its progress.
- R7. `/sd/5herbet` (app data) can be copied *from* (a backup) but never
  written *to* from a drive.
- R8. Eject flushes and unmounts before VBUS goes off.

## 8. Edge cases

No card (nothing to copy to or from: "No card"; the drive is still listed) · an exFAT or
NTFS drive (§3 sentence) · a hub or several drives (the first FAT volume
only, D5) · a drive drawing over 500 mA (VBUS limited: "The drive needs
more power than the port gives") · a big file (496 MB: the speed measured in
step 2) · a read-only (locked) stick: copying onto it refused with a
sentence · sleep while copying (the device stays awake until the copy ends,
as recording does).

## 9. Open decisions

| # | Question | Options | Recommendation | Needed by |
| :-: | :--- | :--- | :--- | :-: |
| D1 | **New dependency** (AGENTS §3): Espressif's `usb_host_msc` from the component registry | (a) add it (PROJECT.md §3 updated) · (b) no USB drives | (a): Espressif's own class driver, the one IDF's own example uses | step 1 |
| D2 | Which way | (a) both ways · (b) only from the drive to the card | (a) | step 3 |
| D3 | Opening files straight from the drive | (a) no — copy first · (b) read-only opening in Pictures / Word / Listen | (a) for v1: the apps all read `/sd` through `hb_store` | — |
| D4 | Name clash | (a) ask (Replace / Keep both / Skip, "for all") · (b) always keep both | (a) | step 3 |
| D5 | Several drives / a hub | (a) the first drive only · (b) each as its own place | (a) | — |
| D6 | Where it lives | (a) in Files (a place, Copy, Eject) · (b) a separate "USB" app | (a) | step 3 |

## 10. Tests

Host: `copy_plan_files_and_folders`, `copy_plan_space_check` (R2),
`copy_plan_clash_rules` (R4, D4), `copy_plan_progress`,
`copy_plan_refuses_app_data_target` (R7).

Hardware: a FAT32 stick — mounted, listed, a 496 MB map copied to Maps
(time and MB/s recorded), opened by the Map; a document copied to the
stick and read on the PC; pulled mid-copy (R5: no `.tmp`, log clean); an
exFAT stick refused with the sentence; 20 plug / eject cycles flat;
worker stack measured.

## 11. Build order

| Step | Ends in |
| :-: | :--- |
| 1 | `hb_usb`: VBUS, host library, `usb_host_msc` (after D1's yes), mount at `/usb`; console `usb` lists the root; HARDWARE.md |
| 2 | Copy worker + `hb_copy_plan` + tests; console copy; speed measured |
| 3 | Files: the place, Copy, progress, Eject; on hardware |
| 4 | Clashes, marked files, folders, pull-out; soak; record |

## 12. As built (2026-12-24)

- **The place is always listed.** The port has power only after someone opens
  *USB drive* (`Ctrl+U`): the host costs 9 KB of internal memory and the port
  battery, so it is not on all day waiting. A drive is therefore found on
  opening the place, not on plugging it in, and there is no plug-in toast.
- **Keys**: `Ctrl+U` shows the drive, `Ctrl+C` copies either way, `Space`
  marks, `Ctrl+J` ejects, `Ctrl+E` stops a copy (`Esc` stays *Back*).
- A drive that cannot be read is never formatted
  (`format_if_mount_failed = false`).
- The Tab5 does not power itself off while a copy runs.
- **Measured**: host on: 233 KB internal free, largest block 128 KB (242 / 136
  with it off).
- **With a drive in** (Sandisk 3.2Gen1): mounted in 18 ms; 36 MB to the stick
  893 KB/s, to the card 1997 KB/s; a stop at 10 of 47 MB left no half file;
  20 mount / eject cycles, internal memory 219 KB before and after. The
  worker's least free stack 4524 B.
- **Known**: `HUB: Root port reset failed` was logged twice when the port was
  switched on again within a second of an eject; the drive then mounted.
- **Power**: the port is off at boot (HARDWARE.md §2). Until 2026-12-24
  M5Stack's start-up code switched it on.
- **Pulled out by the user 29 MB into a 1 GB copy to the card** (R5): the toast
  names the file, no half file and no `.tmp` on the card, no `E (` line; the
  Tab5 kept running. Pulled while writing *to* the stick is not tried.
- **Byte for byte**: 5,000,003 random bytes, card to stick to card, identical.
- **1 GB**: to the stick in 493 s (2234 KB/s), to the card in 557 s (1978 KB/s).
- **To do**: an exFAT stick, a stick left in over a restart, a stick together
  with the C6L.
