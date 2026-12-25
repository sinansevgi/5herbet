# Architecture — the system as built

A reference to the firmware as it exists in the tree. It describes the
present; the reasons are in [DECISIONS.md](DECISIONS.md) and the rules in
[AGENTS.md](../AGENTS.md). When this page and the code disagree, find out
which is wrong, then make them agree in the same change
([README.md](README.md) §2).

Last checked against the code: 2026-11-11 (branch `module-gnss`).

---

## 1. One picture

```
 main/                 wiring only: boot order, links between peers, console commands
   │
 hb_shell              the frame: app bar, toolbar, menus, dialogs, alerts, PIN lock,
   │                   bag lock, theme, widgets, focus, open-with registry
   │
 hb_app_*              one component per app; LVGL lives here and in hb_shell only
   │
 hb_time  hb_word      domains: all logic, no lv_*, split pure / platform
 hb_image hb_sound
   │
 hb_json               shared pure helpers (cJSON wrapper, PSRAM containers)
   │
 hb_board hb_input hb_store hb_settings     machine services: each owns one
 hb_net   hb_audio hb_imaging hb_alerts     device or resource
 hb_console hb_gnss
   │
 m5stack_tab5, esp_lcd_st7121               vendored drivers (C)
   │
 ESP-IDF v5.5.6, LVGL 9.3, esp_lvgl_port, esp_hosted, esp_codec_dev
```

**Dependencies only point down.** A component may `REQUIRES` components in
lower rows, never its own row or a higher one — with these fixed exceptions,
all visible in the CMake files:

- `hb_shell` uses `hb_time` (date and time fields in dialogs, the toolbar
  clock) and `hb_net` (the Wi-Fi mark in the status line).
- `hb_time`'s platform half uses `hb_alerts`, `hb_board`, `hb_settings` and
  `hb_store` (it rides the daemon tick, reads the RTC, stores its files).
- An app may use a second domain when the link *is* the feature
  (`hb_app_word` creates to-dos through `hb_time`).

**Peers never include each other.** No app includes another app; no domain
includes another domain; no service includes a domain. Where two peers must
talk, `main` connects them with function pointers (§5).

---

## 2. The rules the structure enforces

| Rule | How to check it |
| :--- | :--- |
| Only `hb_shell` and `hb_app_*` contain `lv_` calls (plus `hb_board` for display bring-up, `hb_input` for the keypad device, `hb_console` for its poll timer, `hb_imaging` for LVGL's decoders) | `grep -l "lv_" components/hb_time/src components/hb_word/src …` must be empty |
| Apps never touch hardware or files | an app's `CMakeLists.txt` lists no `esp_driver_*`, `fatfs`, `vfs`; it calls `hb_store`, `hb_audio`, `hb_imaging` |
| Pure code has no `esp_*`, FreeRTOS, LVGL or file I/O and takes `now` as an argument | the file is listed in `tests/CMakeLists.txt` and compiles on the host |
| One owner per device | I2S: `hb_audio` (through `hb_board`'s raw calls). System I²C: `hb_board`. Files: `hb_store`. Keyboard bus: `hb_input`. Wi-Fi: `hb_net`. GNSS UART1: `hb_gnss`. PPA + decoders: `hb_imaging`. NVS: `hb_settings`. |
| Colours come from theme roles | `grep -n "lv_color_hex\|lv_color_make\|lv_color_black\|lv_color_white" components/hb_app_* components/hb_shell/src` shows only `theme.cpp` and developer patterns |
| Every first-party component is in `main/CMakeLists.txt` `REQUIRES` | otherwise it is silently not built (LESSONS 4) |

---

## 3. Components

`P` = pure and host-tested, `PF` = platform (thin, no decisions).
Namespaces follow the component: `hb_time` → `hb::time`, `hb_app_agenda` →
`hb::app::agenda`.

### 3.1 Machine services

| Component | Owns | Public header(s) | Notes |
| :--- | :--- | :--- | :--- |
| `hb_board` | System I²C bus and everything on it (IO expanders, RTC, INA226, IMU, codecs), display + touch + backlight, SD mount, raw audio read/write, power-off | `hb_board.h` | Brings up the vendored BSP. Touch is read by its own code (`touch.cpp`). `refreshPower()` does the I²C read on the daemon tick; `readPower()` returns the copy for the UI. RTC: `rtcRead/rtcWrite/rtcAlarmSet/rtcAlarmTake`. LVGL's allocator (`lvgl_mem.c`) puts LVGL's heap in PSRAM. |
| `hb_input` | The LVGL keypad device, the key queue, the Tab5 Keyboard reader (LP I²C on GPIO0/1, INT GPIO50) | `hb_input.h`, `hb_keymap.h` (P), `hb_unlock.h` (P) | Every key passes `filter()` before LVGL: bag lock → asleep (wake and swallow) → the shell's global handler → unbound chords are dropped. One task, `kbd`. |
| `hb_store` | Every file read and write on the card | `hb_store.h`, `hb_store_recovery.h` (P), `hb_store_names.h` (P) | `writeAtomic` = `.tmp`, fsync, remove, rename; `prepareDir` runs the recovery pass. `openWrite` / `writeChunk` / `commitWrite` stream a large file to `.tmp` and rename it whole (the mutex is held for the commit only). One mutex for all writes. Never called from the UI task for a write. `hb_store_names.h` holds the paths, the home folders and the name rule every app uses. |
| `hb_settings` | NVS namespace `5herbet` | `hb_settings.h`, `settings_keys.h`, `settings_table.h` (P), `hb_pin_policy.h` (P: 3 wrong → 30 s, used by the PIN lock and Web access) | Integer keys with default, min, max (the pure table); `get` returns the default when missing, `set` clamps and writes through. Blobs for strings (`getBlob/setBlob`). NVS is never erased by the firmware. |
| `hb_alerts` | The reminder daemon's task | `hb_alerts.h` | A 30 s tick (or sooner: `wake()`, `wakeAt(utc)`) runs the tick hooks, then the flush hooks. It knows nothing of what the hooks do. This is where background work goes instead of a new task. |
| `hb_net` | Wi-Fi through the C6 (esp-hosted), SNTP | `hb_net.h`, `hb_wifi_list.h` (P) | One worker task `net`. Readers (`status()`) are safe before `start()`. Time reaches the clock through `setTimeHook`, set by `main`. Saved networks in `/sd/5herbet/net/wifi.json`, the last one in NVS. |
| `hb_audio` | The speaker stream and the microphones | `hb_audio.h` | One writer to I2S: `playTone` (mixed over a stream when one plays), `playWav`, `recordStart/Stop`. Tasks exist only while playing or recording. |
| `hb_imaging` | Picture decoding and the PPA for views | `hb_imaging.h` | Hardware JPEG, tjpgd (scaled), lodepng, BMP (pure, in `hb_image`), gifdec. A decode runs on a task created for it at idle priority. |
| `hb_console` | The developer console on USB-Serial-JTAG | `hb_console.h` | No task: an LVGL timer polls. **Handlers run on the LVGL task with the lock held** — they must not block or do I/O; hand work to the daemon (`hb::alerts::wake()`). |
| `hb_web` | An HTTP server (IDF `esp_http_server`) in one of two modes, started and stopped by the user: Web access (`/sd/Home`), or Web desk, which also answers the routes others add (`addRoute`; sign-in and size checked first) | `hb_web.h`, `hb_web_call.h`, `hb_web_rules.h` (P) | Start / stop on the `hb_alerts` tick; the server task `httpd` exists only while it runs. Files only through `hb_store` (streamed uploads), its code in NVS (`web_code`), the address from `hb_net`. [apps/web.md](apps/web.md). |
| `hb_web_apps` | Web desk's page and its requests, beside the apps: calls the stores' own functions; backup and restore | `hb_web_apps.h`, `hb_web_api.h` (P), `hb_tar.h` (P) | Runs on `httpd`. `finishRestore()` runs at boot before any store opens. [apps/web-apps.md](apps/web-apps.md). |
| `hb_usb` | The USB-A host and a drive at `/usb` | `hb_usb.h`, `hb_copy_plan.h` (P) | Off until the user opens *USB drive*. One worker, idle priority, stack in PSRAM: mounts, lists, copies. Writes to the card only through `hb_store`. |
| `hb_ssh` | One SSH session (libssh) | `hb_ssh.h`, `hb_ssh_hosts.h` (P) | The worker exists only during a session, idle priority, stack in PSRAM. The UI reads and writes stream buffers and asks for the state. |

### 3.2 Shared pure helpers

| Component | What | Header |
| :--- | :--- | :--- |
| `hb_json` | RAII wrapper over IDF's cJSON with typed getters; cJSON allocates from PSRAM after `initPsram()` (called first thing in `app_main`); `hb::json::Vec<T>` is a `std::vector` in PSRAM — use it for anything that scales with user data | `hb_json.h` |
| `hb_expr` | One expression evaluator (precedence, percent, functions, names by callback) and number formatting; no recursion, no allocation. Calc and Sheet use it (Sheet with a spreadsheet's percent and powers) | `hb_expr.h` |
| `hb_sheet` | The spreadsheet: cells, references, recalculation in order, undo, CSV and its side file | `hb_sheet.h` |
| `hb_term` | A terminal: bytes to a grid of cells with scrollback, keys to bytes | `hb_term.h`, `hb_term_keys.h` |
| `hb_book` | An EPUB: zip index, structure, a chapter's text with marks, pages, places and bookmarks | `hb_zip.h`, `hb_epub.h`, `hb_book_text.h`, `hb_book_pages.h`, `hb_book_places.h` |
| `hb_chat` | Conversations: messages kept, unread, delivery, log lines, who is near | `hb_chat.h` |

### 3.3 Domains

| Component | Pure half (host-tested) | Platform half |
| :--- | :--- | :--- |
| `hb_time` | zones and the POSIX TZ evaluator (`hb_zones`, `hb_tz`, `hb_zone_convert`), calendar, recurrence (`hb_recur`), the schedule model (`hb_schedule`), drafts (`hb_draft`), the reminder decision (`hb_remind`), timers (`hb_timers`), habits, agenda queries, cities and geo, formats, clock trust (`hb_clock_trust`), power planning (`hb_power_plan`) | `clock.cpp` (system clock, RTC, listeners), `schedule_store.cpp` (the five JSON books + `state.json`, one data lock, one flush lock, the tick hook) |
| `hb_word` | text buffer with selection and undo (`hb_text`), Markdown classification (`hb_markdown`), syntax colouring (`hb_syntax`), task extraction (`hb_tasks`) | none (the app does its own file calls through `hb_store`) |
| `hb_image` | format sniffing, headers, EXIF orientation, decode plan and limits, BMP decoder, view maths | none (`hb_imaging` is the service) |
| `hb_sound` | WAV header / parse / repair, FIR filters, resampler, mic mix, levels, SPSC ring | none (`hb_audio` is the service) |

### 3.4 Shell

`hb_shell` — everything the apps share on screen.

| Header | What it gives |
| :--- | :--- |
| `hb_shell.h` | `App`, `Tool`, `Menu`, `MenuItem`; `registerApp`, `setSystemApp`, `start`; `switchTo`, `switchToApp`; `toast`; `setGlobalShortcut`; screen sleep (`sleepNow`, `wakeScreen`); the bag lock (`bagLock`, `bagLocked`, `bagLockedSeconds`); geometry constants |
| `hb_dialog.h` | One dialog at a time: `open`, `close`, field builders (`addText`, `addChoice`, `addSlider`, `addDate`, `addTime`, `addNumber`, `addWeekdays`, `addInfo`, `addAction`, `addPin`), `addButton` |
| `hb_alert.h` | The alert panel above everything (`post` from any task) and how it is answered |
| `hb_lock.h`, `hb_pin_policy.h` (P) | The optional PIN lock |
| `hb_theme.h`, `hb_palette.h` (P) | Colour roles, the eight themes, the panel correction, the type scale, shared styles |
| `hb_widgets.h`, `hb_focus.h` | List, icon grid, clocks, binder spread, checkbox; keyboard focus for 2-D views |
| `hb_bar_model.h` (P) | The pinned app bar |
| `hb_row_list.h` | A list that draws only its visible rows (Books, IRC) |
| `hb_open.h` (P) | File kinds by extension, size limits per kind, the open-with handler registry |
| `hb_icons.h` | The app icon glyphs |
| `hb_clipboard.h` | The one text every app copies and pastes (Word, Calc, Sheet) |

### 3.5 Apps

| Component | App id | Spec | Data |
| :--- | :--- | :--- | :--- |
| `hb_app_system` | `system` (always cell 1) | `apps/system.md`, `apps/dashboard.md` | NVS settings; reads `hb_time` for the dashboard |
| `hb_app_agenda` | `agenda` | `apps/agenda.md` | `hb_time` schedule store |
| `hb_app_time` | `time` | `apps/time.md` | `hb_time` schedule store (`alarms.json`, `state.json`) |
| `hb_app_word` | `word` | `apps/word.md` | `/sd/Home/Documents`, `/sd/Home/Journal` |
| `hb_app_files` | `files` | `apps/files.md` | the whole card through `hb_store` |
| `hb_app_habits` | `habits` | `apps/habits.md` | `hb_time` schedule store (`habits.json`) |
| `hb_app_pictures` | `pictures` | `apps/pictures.md` | reads what Files hands it |
| `hb_app_record` | `record` | `apps/record.md` | `/sd/Home/Recordings` |
| `hb_app_calc` | `calc` | `apps/calc.md` | `/sd/5herbet/calc/tape.json` |
| `hb_app_ssh` | `ssh` | `apps/ssh.md` | NVS `ssh_hosts`, `ssh_key`; `/sd/Home/SSH/tab5.pub` |
| `hb_app_irc` | `irc` | `apps/irc.md` | `/sd/Home/Messages/<server>`; NVS `irc_servers`, `irc_prefs` |
| `hb_app_books` | `books` | `apps/books.md` | reads `/sd/Home/Books`; `/sd/5herbet/books/books.json` |
| `hb_app_sheet` | `sheet` | `apps/sheet.md` | `/sd/Home/Sheets`, `/sd/5herbet/sheet/draft.json` |

### 3.6 `main/`

| File | What it wires |
| :--- | :--- |
| `main.cpp` | `app_main`: the boot order (§7), app registration, open-with handlers, cross-app links, every console command, the 10 s heartbeat log line |
| `schedule_wiring.*` | reminders → alert panel and tones; answers → the store; the ringer; `sched` console command |
| `power_wiring.*` | the RTC alarm kept armed for the next reminder; power-off while bag-locked; `power` console command |
| `gnss_wiring.*` | Module GNSS (`hb_gnss`) → clock (`Source::Gps`), home zone (auto-switch), and last fix (`gps_fix` in NVS); `gps` console command |
| `home_wiring.*` | `/sd/Home` folders at boot |
| `sysreport.*` | chip, memory and per-task stack report (`mem` console command) |
| `dev_put.*`, `dev_testimg.*` | developer tools: file transfer to and from the card, test pictures |
| `stubs.*` | placeholder apps |

---

## 4. The app model

An app is one `static const hb::shell::App` (see `hb_shell.h`):

```cpp
struct App {
    const char *id;      // stable, saved in the pinned bar: "agenda"
    const char *name;    // toolbar title and bar label
    const char *symbol;  // bar icon (hb_icons.h or LV_SYMBOL_*)
    const Tool *tools;   // up to 4 toolbar commands, each with its shortcut text
    int toolCount;
    const Menu *menus;   // every command, with its shortcut
    int menuCount;
    void (*create)(lv_obj_t *content);             // once, on first show
    void (*onShow)();                              // each time it comes to the front
    void (*onHide)();
    bool (*onKey)(const hb::input::KeyEvent &ev);  // before LVGL focus; true = consumed
    lv_group_t *(*group)();                        // focus group, or nullptr
    void (*onZoom)(int level);                     // 0..3
};
```

- **Resident.** `create` runs once; the content container is kept. Switching
  apps hides one container and shows another. State survives; nothing is
  rebuilt on a switch.
- **No Save.** A store mutation marks its book dirty; the daemon's flush hook
  writes it. The app calls its `requestRebuild()` right after a mutation the
  user made (not the 400 ms poll, which is for changes from other tasks).
- **Views inside an app** are a small stack owned by the app. `Esc` pops; at
  the root it does nothing.
- **Key order** for a pressed key (all on the LVGL task):
  1. `hb_input` filter: bag lock (everything swallowed except the unlock
     sequence) → asleep (wake, swallow) →
  2. `hb_shell` global handler: `Ctrl+L` (bag lock) → an open alert → the PIN
     lock → `Alt+1…9` → `Ctrl+Space` (menu) → an open menu → an open dialog →
     shell shortcuts (`Ctrl+T`, `Ctrl+=`, `Ctrl+-`, `Ctrl+K`) → global
     shortcuts wired by `main` (`Ctrl+Q`) → the current app's menu shortcuts →
     the app's `onKey` →
  3. an unhandled `Ctrl`/`Alt` chord is dropped (it never becomes text) →
  4. LVGL delivers the key to the focused widget.
- **Touch** goes straight to LVGL objects. While the screen sleeps a
  transparent shield on `lv_layer_sys()` takes the first touch.

Layers, bottom to top: the active screen (content, toolbar, app bar) →
`lv_layer_top()` (dialogs, menus, the alert panel) → `lv_layer_sys()` (sleep
shield, bag-lock panel).

---

## 5. Links made in `main`

Peers are connected by function pointers set at boot. To find a link, search
`main/` for the setter.

| From → to | Setter | Why |
| :--- | :--- | :--- |
| `hb_net` (SNTP) → clock | `hb::net::setTimeHook` | a service may not include a domain |
| schedule tick → alert panel + tones | `hb::time::setAlertSink` → `hb::alert::post`, `hb::audio::playTone` | domain → shell |
| alert answer → schedule store | `hb::alert::setAnswer` | shell → domain |
| dashboard tiles → Agenda, Habits, Time | `hb::app::system::setLinks` | app → app |
| Agenda's Day page ↔ Word's journal | `hb::app::agenda::setJournalLinks` | app → app |
| Record → Word's journal (attach) | `hb::app::record::setAttachLinks` | app → app |
| Books → Word's journal (a quoted passage) | `hb::app::books::setJournal` | app → app |
| Time's alarm dialog → tone sample | `hb::app::time::setTonePreview` | app → daemon |
| Time's Home sunrise/sunset → last GPS fix | `hb::app::time::setHereSource` | app → GNSS wiring (`gps_fix` RAM copy) |
| Files → the app for a file type | `hb::open::registerHandler` | app → app |
| any app → Word's capture (`Ctrl+Q`) | `hb::shell::setGlobalShortcut` | shell does not know Word |
| Web desk start / stop → Word lets go of its document, Sheet reloads its file | `hb::app::system::setDeskHooks` | app → app |
| status line ← Web access, Map's track | `hb::shell::setStatusMark` (WEB first, else TRK) | shell knows neither |
| schedule / clock change → RTC alarm plan | `onScheduleChange`, `onClockChange` in `power_wiring.cpp` | domain → board |

---

## 6. Data

| Where | What | Written by |
| :--- | :--- | :--- |
| NVS `5herbet` | settings (`settings_keys.h`), blobs: `bar`, `dash_w`, `pin_salt`, `pin_hash`, `wifi_last`, `gps_fix`, the home zone, the persisted clock epoch | `hb_settings` |
| `/sd/5herbet/agenda/` | `entries.json`, `todos.json`, `habits.json`, `notes.json` | `hb_time` schedule store |
| `/sd/5herbet/time/` | `alarms.json`, `state.json` (world prefs, countdown, pomodoro, stopwatch) | `hb_time` schedule store |
| `/sd/5herbet/net/wifi.json` | saved networks | `hb_net` |
| `/sd/5herbet/books/books.json` | books read: place, bookmarks | `hb_app_books` |
| `/sd/Home/…` | the user's files: `Documents`, `Journal`, `Pictures`, `Music`, `Books`, `Downloads`, `Recordings`, `Sheets` | Word, Record, Sheet, Files |

Rules for any store (LESSONS §C, `apps/time-engine.md` "Store"):

- Every JSON file has an integer `schema`. A newer schema than the firmware
  knows is refused and the file left untouched (read-only). A malformed file
  loads empty and is renamed `.bad-<utc>`.
- Unknown fields are kept byte for byte on save.
- A write is `hb::store::writeAtomic`; the directory was passed to
  `prepareDir` at boot so the `.tmp` recovery pass has run.
- A mutation marks dirty; the flush hook on the daemon writes. The dirty mark
  is cleared when the snapshot is taken and put back if the write fails.
- Lock order is flush-then-data, everywhere.
- No card is a normal state: mutations work in RAM and the UI says "not
  saved".

**How a reminder rings** (the path every new "something is due" feature must
join):

1. `hb_alerts` tick → `hb_time`'s tick hook (`schedule_store.cpp`).
2. Under the data lock: `remindTick()` and `timerTick()` (pure) decide what
   rings and what was missed, and set each record's `lastFired`.
3. The hook hands `hb_alerts` the next due instant within 30 s (`wakeAt`), so
   the next tick lands on the second.
4. The alert sink (`main/schedule_wiring.cpp`) copies each `Fired`, posts an
   alert to the shell and plays the tone on the daemon task.
5. `power_wiring.cpp` re-plans the RTC alarm from
   `hb::time::scheduleNextDue()`.

Nothing rings while the clock source is `None`.

---

## 7. Boot order (`main/main.cpp`)

1. Chip report; cJSON → PSRAM; `hb::settings::init()`.
2. `hb::board::initBus()` — system I²C, expanders, charger; I²C scan and
   battery logged.
3. `hb::time::clockInit()` — zone, then the RTC as a clock source.
   `wiring::powerBoot()` — if the RTC alarm switched the device on, it starts
   bag-locked.
4. Display, LVGL, touch; `hb::input::start()` (the keypad device always
   exists).
5. Apps registered, open-with handlers, cross-app links; `hb::shell::start()`;
   console commands; `hb::console::start()`.
6. `hb::board::mountSd()`; `/sd/Home` folders.
7. Codec and `hb::audio::start()`.
8. `hb::time::scheduleStart()` (recovery pass, load); alert, power and GNSS
   wiring; self-test only if `/sd/5herbet/SELFTEST` exists; `hb::alerts::start()`.
9. `hb::input::startTab5Keyboard()`.
10. `hb::net::start()` (Wi-Fi on its worker; SNTP reaches the clock by hook).
11. Memory and stack report; then a heartbeat log line every 10 s.

Measured (2026-11-11): RTC time at 1.3 s, shell up at 2.6 s, card mounted at
2.9 s, schedule loaded at 3.0 s, warm GPS fix + clock set at 5.4 s.

Every service's readers are safe to call before its `start()` (DECISIONS
2026-10-17 "A service is callable before its start()").

---

## 8. Tasks

Each task costs internal SRAM for its stack. A new task needs a reason that a
tick hook or an LVGL timer cannot meet, a measured stack, and a DECISIONS
entry.

| Task | Stack | Prio | Lives | Owner |
| :--- | ---: | ---: | :--- | :--- |
| `taskLVGL` | 12 KB | 4 | always | `esp_lvgl_port` (set in `hb_board`) |
| `swdraw` ×2 | — | 3 | always | LVGL draw units |
| `alerts` | 4 KB | 3 | always | `hb_alerts` |
| `kbd` | 3 KB | 5 | always | `hb_input` |
| `net` | 7 KB | 4 | always | `hb_net` |
| `sdio_*`, `rpc_*` ×6 | PSRAM | 23 | always | esp-hosted |
| `aud_out`, `aud_src` | 4 KB each | 7, 5 | while playing | `hb_audio` |
| `rec_in`, `rec_out` | 3 KB, 4 KB | 7, 3 | while recording | `hb_audio` |
| `imgdec` | 6 KB | idle | one decode | `hb_imaging` |
| `put`, `tone` | 4 KB | 3–4 | one developer command | `main` |
| `reply` | 3 KB | idle | one `capture` / `get` reply | `main` |
| `httpd` | 4 KB (Web desk: 8 KB) | 3 | while Web access or Web desk runs | `hb_web` (`esp_http_server`) |

Thread rules (AGENTS.md §5) in one line each:

- The LVGL task does no I/O and never waits.
- Other tasks never call `lv_*`; they publish state and the UI reads it, or
  they take `lvgl_port_lock` in the one place a service already does
  (`hb::alert::post`).
- A CPU-bound worker runs at `tskIDLE_PRIORITY`.
- A failed peripheral returns an error; nothing aborts.

---

## 9. Memory

- **Internal SRAM is the budget.** After boot: about 279 KB free, largest
  block 160 KB (2026-11-11). Stacks, DMA buffers and small IDF allocations
  live here.
- **PSRAM is plentiful** (about 23 MB free). LVGL's heap, cJSON, every
  `hb::json::Vec`, picture buffers and esp-hosted's pools are in PSRAM.
- Anything that grows with the user's data goes to PSRAM.
- After a change that allocates: 20 open/close cycles, then `mem`; internal
  free and largest block must return to where they started (GUIDE.md §7).

## 10. Flash

`partitions.csv` (table at 0xA000; do not change without the user's yes):
`nvs` 16 KB at 0xB000, `phy_init` at 0xF000, `factory` app 12 MB at 0x10000,
`assets` 1 MB (unused). The app image is about 2.3 MB.
