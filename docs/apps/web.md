# Web access — spec (after M11)

A small web server the user starts from the Control panel, so a browser on
the same network can put files on the card and manage them. Settings and
features over the web come later (D5).

| | |
| :--- | :--- |
| **Status** | Built 2026-12-21 — ran on hardware; not yet used by a person. The same server also runs [Web desk](web-apps.md), a separate mode |
| **Code** | `components/hb_web/` (service), page in `components/hb_app_system/src/pages_web.cpp` |
| **Logic (pure, host-tested)** | `hb_web_rules.h` (paths, query, cookie, code tries) |
| **Tests** | `tests/test_web.cpp` |
| **Decisions** | DECISIONS 2026-12-21 "Web access: a file server on the home Wi-Fi" |

## 1. Purpose

Copying the Garmin maps (496 MB + 49 MB) over USB with `tab5d put` runs at
about 60 KB/s, two and a half hours. Web access lets the user drop large
files, documents and pictures into `/sd/Home` from a PC or phone browser,
and see, download, rename-free replace and delete what is there. It
serves *thinking* and *commitments* only indirectly: it is a way to get the
user's own material onto the card.

It deliberately does **not**: run all the time, reach anything outside
`/sd/Home`, edit the Agenda or other stores (`/sd/5herbet` is app data), show
up on the internet (LAN only, no port forwarding, no cloud), or offer HTTPS.

## 2. Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| Path safety, query decoding, cookie, code tries | `hb_web` `hb_web_rules.h` | yes |
| HTTP server (IDF `esp_http_server`), handlers, the page | `hb_web` `web.cpp`, `web_page.html` (embedded) | platform |
| Streaming file write (`.tmp`, then rename) | `hb_store` `openWrite` / `writeChunk` / `commitWrite` / `abortWrite` | platform |
| The Web access page | `hb_app_system` | UI |

`hb_web` is a machine service beside `hb_net`: it reads `hb::net::status()`
for the address, writes files only through `hb_store`, keeps its code in
NVS through `hb_settings` blobs. It includes no app or domain header.

## 3. Views

**Control panel → Web access** (a dialog, 860 wide, like Wi-Fi):

```
 Web access
 ----------------------------------------------------------
  Server          [ Start ]                      <- Enter
  Status          Running - 1 browser, idle 2 min
  Address         http://192.168.1.42/
  Code            482 913                         [New code]
  Transfer        gmapsupp.img  212 of 496 MB, 1.1 MB/s
  Runs until Stop is pressed
 ----------------------------------------------------------
                                         [Esc] Close
```

- Stopped: *Server [Start]*, status "Stopped". With no network: "Not
  connected to Wi-Fi" and no address; *Start* still works (R7). With no
  card: "No card - nothing to serve".
- Running: *Start* becomes *Stop*. The page refreshes every 400 ms from a
  copy of the service's state (no I/O on the UI task).
- While it runs the status line shows a small `WEB` mark (like `REC`), so the
  user knows the device is open on the network.

**The browser page** (served at `/`, one HTML file with inline CSS and JS, no
external resources):

- A code prompt until the code is accepted.
- *Files*: a folder list of `/sd/Home` (name, size, date), breadcrumbs,
  *Upload* (file picker and drag-and-drop, several files, one at a time, a
  progress bar with MB/s), *New folder*, *Download*, and per decision D4
  *Replace* and *Delete*, each confirmed in the browser.
- A line with the free space on the card.
- *Settings* and *Device* come later (D5).

## 4. Keys and touch

| Where | Command | Key | Touch |
| :--- | :--- | :--- | :--- |
| System menu Tools | Web access ... | `Ctrl+W` (free in System; SHORTCUTS.md §3) | menu, or the Control panel icon |
| Web access page | Start / Stop | `Enter` on the first row (it has focus) | tap |
| Web access page | New code | `Enter` on that row | tap |
| Web access page | Close | `Esc` | tap outside |

## 5. Dialogs

- *Web access* (above).
- *New code*: "Browsers that are signed in now must enter the new code."
  `[Enter] New code` / `[Esc] Cancel`.

## 6. Data

| What | Where | Written by |
| :--- | :--- | :--- |
| Access code (6 digits, D2) | NVS blob `web_code` | the page (New code), first start |
| Uploaded files | `/sd/Home/<path>`, written as `<path>.tmp` then renamed | `hb_store` on the server task |

No new file on the card. A power cut during an upload leaves a hidden
`<name>.tmp` (Files and `listDir` hide `*.tmp`); the next upload of the same
name truncates it. The boot recovery pass does not run in `/sd/Home`, so a
partial upload is never promoted to a whole file.

No card: every file request answers "No card" (503) and the page says so.

## 7. Rules

- R1. A path from the browser is relative to `/sd/Home`. After
  percent-decoding it is refused if it is empty where a file is needed,
  contains `..` as a component, a backslash, a control character, `:`, a
  component that starts with `.` , is longer than 159 bytes in full, or ends
  in `.tmp`. Repeated `/` collapse; a leading `/` is allowed.
- R2. Nothing outside `/sd/Home` is listed, read or written.
- R3. An upload streams: the body is received in 32 KB pieces into a PSRAM
  buffer and written to `<path>.tmp`; the body is never held whole. The
  file becomes `<path>` only when the received length equals
  `Content-Length` and fsync succeeded; otherwise the `.tmp` is removed.
- R4. An upload whose `Content-Length` exceeds the card's free space less
  1 MB is refused before a byte is written (507).
- R5. Without the code, every request except `/` and `/login` answers 401.
  The code is checked once; the browser then carries a random 128-bit token
  in a cookie. The token is new each time the server starts.
- R5a. A request that changes something also needs the header `X-HB: 1`,
  which only our page sends (403 without): another website open in the same
  browser cannot make a change. A script with the cookie must send it too.
- R6. Three wrong codes in a row → 30 s in which every login is refused
  (the PIN lock's rule, CURRENT.md §4). A right code resets the count.
- R7. (D3) The server runs from Start to Stop and never stops itself. When
  Wi-Fi drops it keeps listening and answers again once the device has an
  address; the page shows the current address. A reboot leaves it stopped.
- R8. (D4) Overwrite and delete follow the Files app's rules: a replace or a
  delete asks in the browser; folders are deleted only when empty; the home
  folders themselves (Documents, Maps, …) cannot be deleted.
- R9. One request at a time: `esp_http_server` runs every handler on its
  one task, so during an upload other requests wait, and a second upload
  queues behind the first. The page uploads one file at a time.

## 8. Edge cases

- No card: §6. Card removed mid-upload: the write fails, the `.tmp` is gone
  with the card, the browser sees an error; the server keeps running.
- No network: *Start* still works; the page says "Not connected to Wi-Fi"
  and shows no address until there is one.
- No keyboard: every command is a tap.
- Clock not set: dates in the list come from the card; new files get the
  FAT default date. Nothing depends on the clock except the idle timer
  (monotonic) — there is none (R7).
- Very large: 496 MB upload (FAT32 limit 4 GB − 1; refused above with 413).
- The Map app has a map open while the user replaces or deletes it: FATFS
  here has no file lock (`FATFS_FS_LOCK=0`), so the replace goes through and
  the map's open handle reads stale clusters until the map is reopened. Not
  guarded in this version; replace maps with the Map app closed.
- The screen sleeps during an upload: the server keeps running (nothing in
  the sleep path touches Wi-Fi).
- An upload is refused before a byte is read when the name is taken without
  *replace*, the folder is missing or space is short; the server then closes
  the connection rather than read the whole body, so a browser may report a
  broken connection instead of the message. The page checks names and space
  first, so this is the rare case.

## 9. Decisions (answered by the user, 2026-12-21)

| # | Question | Answer |
| :-: | :--- | :--- |
| D0 | Add IDF's `esp_http_server` to the stack (PROJECT.md §3)? | **Yes** |
| D1 | Network mode | **Station on the home Wi-Fi** (`hb_net`'s connection). An access point may come later. |
| D2 | Access control | **6-digit code**, made once at random, kept in NVS (`web_code`), *New code* replaces it; a cookie token new at each start; R6 |
| D3 | Stops by itself? | **No: started and stopped by hand** (R7) |
| D4 | Delete / overwrite from the web | **Replace and delete**, each confirmed in the browser, the Files app's rules (R8) |
| D5 | Settings and features over the web (features: [web-apps.md](web-apps.md), spec only) | **Later.** The file browser first; when settings come, they reuse the `hb_settings` table (labels added there, not a second list) |

## 10. Tests

Host (`tests/test_web.cpp`):

- `web_path_*` — R1: `..` in every position, `%2e%2e`, `%2f`, backslash,
  `:`, control bytes, dot files, `.tmp`, too long, empty, repeated slashes,
  UTF-8 names kept; the result always starts with `/sd/Home`.
- `web_query_*` — percent and `+` decoding, missing key, empty value,
  truncated `%` escape, buffer too small.
- `web_cookie_*` — the token found among other cookies, absent, wrong length.
- `web_tries_*` — R6: 3 wrong then refused for 30 s, then allowed; a right
  code resets.

On hardware, in order:

1. Start from the page; capture it; the log shows the address and the task
   stack. Open the address in a browser; wrong code ×3 → refused 30 s.
2. Upload `tools/mapdata/gmapbmap.img` (49 MB), then `gmapsupp.img`
   (496 MB) to `Maps`: read MB/s from the log; `tab5d get` is too slow to
   check 496 MB, so the device logs the CRC32 of what it wrote and the PC
   compares it (`crc32` / Python) — size and checksum match.
3. Replace a file and delete it from the browser; a home folder refuses.
4. 20 start/stop cycles by the console (`web start` / `web stop`); `mem`
   before and after: internal free and largest block flat.
5. The whole log read: no `E (`, `task_wdt`, stack overflow.

### Measured (2026-12-21, Tab5 on the home Wi-Fi, PC on wired LAN)

| What | Result |
| :--- | :--- |
| `gmapsupp.img` 496,017,408 B to Maps | CRC32 `f102de3b`, the PC's too; 422 s at 1174 KB/s with a 32 KB TCP window (72 esp-hosted RX drops, see DECISIONS) |
| 50 MB / 10 MB test files, 16 KB window (as built) | 817 / 894 KB/s, the card 25 % of the time, no drops |
| `gmapbmap.img` 48,775,168 B (default 5.7 KB window) | CRC32 `6e4c0b34`, the PC's too; 497 KB/s |
| 40 start / stop cycles with a request each | internal free 251 KB, largest block 144 KB, before and after |
| Server task stack | 2852 B used after every handler → 4 KB |
| Internal SRAM low-water during an upload | 195 KB (16 KB window) |

## 11. Build order

| Step | What | Ends in |
| :-: | :--- | :--- |
| 1 | Decisions recorded; `esp_http_server` in PROJECT.md §3 | commit (docs) |
| 2 | Pure rules + tests (`hb_web_rules`) | host-tested |
| 3 | `hb_store` streaming write; `hb_web` server: login, list, upload, download, mkdir, delete | ran on hardware: 496 MB upload checked |
| 4 | The Web access page, `Ctrl+W`, status mark; soak 20 cycles | ran on hardware; README, DECISIONS, commits |
