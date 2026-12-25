# Lessons carried forward

The full list, from the firmware this edition comes from; a few are about add-on
hardware or maps that this edition does not have.

The previous Tab5 firmware (Sept 2026) spent real debugging time on everything below. The
fresh start keeps **none of its code** and **all of these facts**. Each entry:
what happens, and what to do. Where the old log has the full story, the date is
given so it can be looked up in the archive.

Read the whole file before the first line of code. Most entries are one-way
doors: discovered once, at great cost, and invisible until they bite.

**Using this file.** Entries are numbered once and never renumbered; other
documents cite them as "LESSONS 17" or by section letter and number ("C17").
A new lesson gets the next number and goes at the end of the section it
belongs to (so numbers within a section are not always consecutive). Write
it as: **what happens**, then **what to do**, with the date or the commit
where it was found. A lesson whose remedy was later replaced keeps its text
and gains a note in *italics* naming the DECISIONS entry.

---

## A. Chip, toolchain, configuration

1. **This P4 is rev v1.3, not v3.x.** IDF 5.5 defaults to rev ≥ 3.1 and the two
   families are mutually exclusive. Without `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y`
   + `CONFIG_ESP32P4_REV_MIN_100=y` the ROM rejects the image, or the second-stage
   bootloader executes an illegal instruction and watchdog-loops with **no log at
   all**. CPU must be **360 MHz** (`CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_360=y`); 400 MHz
   is a rev-3 figure. (2026-09-03; M5TabOS `sdkconfig.defaults.chip_v1`.)
2. **The bootloader outgrew the default partition offset.** IDF 5.5's P4
   bootloader runs from 0x2000 to ~0x80C0, past 0x8000. Set
   `CONFIG_PARTITION_TABLE_OFFSET=0xA000`; NVS at 0xB000, phy at 0xF000, app on the
   required 64 K boundary at 0x10000.
3. **Kconfig fails silently.** A misspelled symbol, or a *derived* symbol that
   cannot be set directly, in `sdkconfig.defaults` is ignored without a word.
   Examples that slipped through: `LV_USE_OS_FREERTOS` (real: `LV_OS_FREERTOS`),
   `IDF_SLAVE_TARGET`, `PIN_D1`. **Build a checker on day one** that reads
   `sdkconfig.defaults` and asserts each symbol landed in `sdkconfig` with the
   given value (the old `tools/check-config.py`, ~60 lines, is in the archive).
4. **A component `main` does not REQUIRE is not built** — and `idf.py build`
   reports success. Add every first-party component to `main`'s `REQUIRES` the
   moment it exists; confirm objects exist under `build/esp-idf/<name>/` before
   saying it compiles.
5. **`SRC_DIRS` globs at configure time.** A new source file is invisible until
   CMake re-runs: touch the component's `CMakeLists.txt`.
6. **`-Werror=format` fires only on the device build.** `uint32_t` is
   `unsigned int` on a 64-bit host and `long unsigned int` on riscv32. Cast at
   every `printf` of a fixed-width integer. Green host tests ≠ firmware compiles.
7. **`esp_audio_codec` 2.6+ refuses P4 rev < 3** (its CMake checks
   `CONFIG_ESP32P4_REV_MIN_FULL >= 300`; its prebuilt libs use instructions v1.3
   lacks). Pin `~2.5.0`. Tab5-Media-Player pins `<2.6.0` for the same reason.
8. **IDF version:** the old firmware was verified on **v5.5.5**; IDF 6.x also
   builds for rev < 3 (Tab5-Media-Player is on 6.1), but the BSP, `esp_lvgl_port`
   PPA path and `esp_codec_dev` were only proven on 5.5.5.

## B. Wi-Fi co-processor (ESP32-C6 over SDIO)

9. **Host esp_hosted must match the C6's version.** The C6 runs **2.12.6**; a 1.x
   host against it boot-loops on `assert failed: netif_add … (netif already
   added)` at the first scan. Use `espressif/esp_hosted ~2.12.6` +
   `espressif/esp_wifi_remote ^1.6.0` (which pulls `eppp_link` and
   `wifi_remote_over_eppp`; unused on SDIO but not optional). 3.x means
   reflashing the C6 to 3.x first. (2026-09-04)
10. **Use the built-in Tab5 profile:** `CONFIG_ESP32P4_TAB5_C6_BOARD=y`, gated by
    `CONFIG_SLAVE_IDF_TARGET_ESP32C6=y`. It owns every SDIO pin (CMD 13, CLK 12,
    D0–D3 11/10/9/8, reset 15 active-low, slot 1). **Never hand-set**
    `CONFIG_ESP_HOSTED_SDIO_PIN_*`.
11. **esp_hosted 2.x starts from a global constructor, before `app_main`**, and by
    default puts its mempool and ~7 task stacks in internal RAM — starving it so
    the main task cannot be created (`app_startup.c:86 (res == pdTRUE)`). Set
    `CONFIG_ESP_HOSTED_MEMPOOL_PREFER_SPIRAM=y` and
    `CONFIG_ESP_HOSTED_DFLT_TASK_FROM_SPIRAM=y`.
12. **Don't reset the C6 on every boot.** The default reset pulse left its SDIO
    unresponsive (`sdmmc_card_init failed` ×15, boot loop). Use
    `CONFIG_ESP_HOSTED_SLAVE_RESET_ONLY_IF_NECESSARY=y`.
13. **`esp_wifi_*` calls are RPCs across a bus.** Scans and connects take
    hundreds of ms to seconds — never on the UI task. Initialise Wi-Fi on a worker
    after the UI is up.
14. **The C6's Wi-Fi init config is sent by the P4** (M5TabOS `RADIO_C6.md`): the
    C6's own sdkconfig does not decide buffer counts, CSI, AMPDU — the P4's does.
74. **Wi-Fi data needs PSRAM buffers aligned to the L2 cache line.** esp-hosted
    (2.12.13) sends station packets in SDIO block mode from its PSRAM mempool,
    aligned to 64 bytes; `sdmmc_io_write_blocks` silently returns
    `ESP_ERR_INVALID_ARG` (258) for a PSRAM buffer not aligned to the L2 line,
    with no bounce buffer (byte mode has one). With 128 B lines every TCP
    connection killed the link ("Failed to send data: 258 … Unrecoverable host
    sdio state", host restart); control RPCs and most SNTP packets got through,
    so Wi-Fi looked fine for two months. A brownout at the scan the same
    afternoon was a separate, power-side event (2026-12-20).

## C. Storage

15. **Do not let the BSP acquire the on-chip SD LDO.** `bsp_sdcard_init()` assumes
    Espressif's dev board, where the card rail comes from on-chip LDO VO4. The
    Tab5 has a board regulator; acquiring the channel drives VO4 to **0 V** and
    every `ACMD41` times out, exactly like an absent card. Mount with
    `pwr_ctrl_handle = NULL`. The *ordering* is the fix: creating the handle
    early, even without passing it, already kills the rail. Result: mounts first
    try, 4-bit, 40 MHz. (2026-09-03)
16. **SDMMC is shared: SD on slot 0, the C6 on slot 1.** Probing slot 1 from the
    storage path half-tears-down the driver and esp_hosted asserts on a NULL
    queue. Storage touches slot 0 only; keep retry ladders short.
17. **FATFS `rename()` cannot replace an existing file**, so "write `.tmp`,
    fsync, rename" becomes remove-then-rename, and a power cut between them leaves
    only `<name>.tmp`. Every store that writes this way needs a **boot-time
    recovery pass**: a `.tmp` whose target is missing is promoted; one whose
    target exists is deleted. Fsync the directory after the rename. (2026-09-13)
18. **Two flushes of one store collide on the same `.tmp`.** Serialise each
    store's flush with its own mutex, clear the dirty mark when *snapshotting*
    (not after writing), and put it back on failure. Store `init()` must take the
    same mutex. Lock order: flush-then-data, everywhere. Neither bug is reachable
    from a host test — two tasks and a real card found them. (2026-09-13)
19. **On-device self-tests destroyed real user data** — a cleanup that iterated
    "every note in the index" instead of "the ids this test made". Self-tests
    **refuse to run on a non-empty store**, and say why. An assertion followed by
    destruction is a comment, not a precondition. (2026-09-14)
20. **Read the log, not the tally.** A self-test passed 90/90 with
    `E notes: rename failed` in the log. A logged error no assertion covers is a
    passing test lying.
73. **Two FatFs volumes on one card need one card lock.** The SDMMC host
    serialises single commands, not IDF's write-then-poll-status sequence, so
    a read from the other partition hit a card still programming:
    `0x107`, status `0x400e00`, "read failed" in a playing memo. It looked
    like trim, but `sdmmc_can_trim()` is MMC-only. An overlap probe in the
    disk driver proved the race in one try. (2026-12-20)

## D. Display and UI performance

21. **The panel is 720×1280 portrait mounted sideways.** Every frame is rotated.
    Software rotation: **758 ms/frame (1.3 fps)**. With LVGL ≥ 9.3,
    `esp_lvgl_port` ≥ 2.9 and `CONFIG_LVGL_PORT_ENABLE_PPA=y` (the P4's Pixel
    Processing Accelerator): **77–81 ms full screen (13 fps)**. (2026-09-03)
22. **Partial redraws are cheap, full ones are not.** Measured: full 1280×720
    76.8 ms; half 43.2 ms; a 1240×64 list row 6.8 ms (148 fps); a 1280×56 bar
    6.4 ms. **Never animate full-screen transitions** (`lv_screen_load`, not
    `_anim`); design so updates touch small regions — a ticking clock should
    invalidate its own rectangle, not the screen.
23. **LVGL's builtin allocator is one static array in internal RAM** and a
    1280×720 UI cannot afford it. `CONFIG_LV_USE_CLIB_MALLOC=y` (or a custom
    PSRAM malloc; measure render latency if so).
24. **Three panel variants exist** (ILI9881C+GT911, ST7123, ST7121); this unit is
    ST7121. The vendor BSP autodetects. Keep that.
    *Superseded: this firmware supports the ST7121 only (DECISIONS 2026-10-16
    "ST7121 panel only").*
25. **`ledc: GPIO 22 is not usable`** at every boot is harmless (factory firmware
    does it too).

## E. Memory and tasks

26. **Two budgets, three orders of magnitude apart.** After full boot: internal
    SRAM ~245 KB free, **128 KB largest block**; PSRAM ~23.5 MB free. PSRAM is
    abundant — don't design around its size. **Internal SRAM is the budget.**
27. **`malloc` puts everything ≤ 16 KB in internal SRAM by default**, and small
    allocations are what actually exhaust it. Anything that scales with user
    data uses PSRAM-backed containers (a `psram_allocator<T>` + typedefs for
    vector/string/map/deque).
28. **ArduinoJson 7 makes one small allocation per value** → internal SRAM,
    gradually, the worst way to run out. Give every `JsonDocument` a PSRAM
    allocator; a bare `JsonDocument doc;` is a bug.
    *Now: JSON is IDF's cJSON with PSRAM hooks set once at boot
    (`hb::json::initPsram()`, DECISIONS 2026-10-17). The lesson stands for
    any library that allocates per value.*
29. **Every task is an internal-SRAM purchase** (24 tasks at boot; most of the
    internal usage is stacks). Share workers; use timers. Size stacks from a
    measured headroom report (`uxTaskGetStackHighWaterMark` for every task,
    printed at boot) — `used + 1 KB`, never a guess. No big buffers on stacks.

## F. Audio

30. **The codec cannot be reclocked on this BSP.** `codec_reconfig_fn` and the
    I2S reconfig both **return `ESP_OK` and change nothing** — capture and
    playback share a clock, the BSP opens the 4-channel TDM mic path at 48 kHz at
    bring-up, and nothing closes it. Run output at **48 kHz always and
    resample** (44.1 → 48 is the common case). The symptom if you don't: audio
    8.8 % sharp, which looks like a decoder bug. (2026-09-14)
31. **A ring buffer between decoder and I2S needs two tasks** (producer and
    consumer) or it is not a cushion. Simple polls (10 ms full / 4 ms empty) beat
    a hand-rolled semaphore handshake that can lose a wakeup. Create the tasks on
    play, delete them ~10 s after stop. (2026-09-15)
32. **Mix alert tones into the stream** rather than opening a second writer.
33. Codec ICs: **ES8388** (DAC/out), **ES7210** (4-ch mic ADC), amp **NS4150**
    behind the `SPK_EN` IO-expander bit. `esp_codec_dev` ≥ 1.4 fixed an
    `ES7120_`/`ES7210_` typo the vendor BSP still had.

## G. Board peripherals

34. **The battery is 2S** (~7.8 V at the INA226), not the single cell "5000 mAh"
    suggests. Detect cell count from the first reading. INA226 shunt 0.005 Ω.
35. **RTC (RX8130):** store **UTC**; derive local time via `TZ`, so changing
    timezone never rewrites the RTC. The vendor driver writes month 0–11 where
    the chip wants 1–12 (month 0 is invalid BCD and breaks rollover) and weekday
    as a number where the chip wants one-hot. The factory firmware stored local
    time, so the first NTP sync on a factory unit appears to shift the clock.
36. **Keyboard bus:** see HARDWARE.md §2–3. The keyboard's I²C driver callback
    runs on the driver's task — queue to the UI task.
    *As built: our own reader task `kbd` posts to `hb_input`'s queue.*
37. **The LVGL keypad input device must always exist**, keyboard or not —
    otherwise injected keys, global bindings and focus groups silently don't
    work on a keyboard-less device, and a keyboard plugged in later has nothing to
    attach to. A **global key handler before LVGL** is the only way to do
    Escape-to-back and wake-on-key: LVGL delivers keys only to the focused widget.
38. **Camera skipped** — four extra components (`esp_video`, `esp_cam_sensor`,
    `esp_ipa`, `esp_sccb_intf`) for no PDA use.

## H. Time and scheduling — the hard part, and hardware-independent

39. **UTC `time_t` for anything with a time; bare civil `LocalDate` for all-day.**
    Never store local timestamps. All local↔UTC conversion in **one** module.
40. **Don't use `mktime` for local→UTC.** Its behaviour on a skipped hour (spring
    forward) is implementation-defined and on a repeated hour unspecified —
    exactly the cases a scheduler must get right. Invert the offset function:
    sample the UTC offset a day either side, build both candidates, keep the one
    that renders back to the requested wall clock. Repeated hour → **first**
    occurrence. Skipped hour → **the transition instant** (02:30 in a 02→03 jump
    fires at 03:00, not never, not 03:30). Test zones: Berlin, New York, Sydney,
    Istanbul, Kolkata (half-hour offset), **Lord Howe** (half-hour *DST shift* —
    breaks any hard-coded 3600). (2026-09-06)
41. **`lastFiredUtc` per reminder, not `bool fired`.** A reminder fires only when
    its due instant is strictly greater than the last one fired. One field
    handles recurrence, reboots, clock corrections and DST with no midnight
    housekeeping, and losing the daemon's high-water mark can't cause a double
    fire.
42. **Nothing fires while the clock is not trusted.** Trust order: NTP → persisted
    epoch → user-set. A device booting at 1970 must not dump a day of reminders;
    after a large forward jump, **summarise** ("4 reminders while you were
    away"), don't burst.
    *Trust order now: NTP = GPS > RTC > set by hand > none (DECISIONS
    2026-10-17).*
43. **The reminder daemon gets its own task** — the one deliberate purchase.
    Reminders must fire regardless of foreground app (the bug that made the oldest
    firmware's alarms work only while one app was open). It ticks every 30 s, is
    woken early on edits/clock changes, and posts notifications **with copied
    titles**, never pointers into the store (use-after-free when the user deletes
    the event in between).
44. **Store mutations mark dirty; the daemon tick writes.** A checkbox tap must
    not block the UI on SD I/O. Other domains' background flushes ride the same
    tick via a **function-pointer** hook list, not their own tasks. A failed write
    keeps its dirty bit; with no card, bits clear and the UI says "not saved".
45. **System services notify domains through hooks** (SNTP → clock via
    `onTimeSync`), never by including a domain header. Dependencies point down.
46. **Recurrence: a small subset, expanded on demand**, never materialised:
    daily/weekly/monthly/yearly, interval, weekday mask, month-day or nth-weekday,
    until/count; month-end clamping without drift; exceptions as records. Tasks
    regenerate from the **completion** date. Offer presets in the UI; a stored rule
    no preset can express shows as "Custom" and **a save with Custom leaves the
    rule untouched** — otherwise opening and saving silently destroys it.
47. **Per-screen refresh via an LVGL event**, not one global callback slot — a
    single slot cannot express a navigation stack (pushing a screen overwrote it,
    popping back left the old screen stale).
48. **Pure / platform split, and host tests for the pure half.** Recurrence, DST
    and the daemon's decision function compiled on the laptop under
    `-fsanitize=address,undefined` caught the bugs in milliseconds instead of a
    flash-and-wait-until-Sunday. The old suite had 319 cases across time, notes,
    media and the RSS parser. Do this again from day one.

## I. Media and feeds (when they come)

49. **Download, then play** — no streaming. Build an **MP3 frame index while the
    file downloads** (a streaming scanner, not a file reader) so seeking and
    resume are exact. AAC/M4A second; mono handled from the start.
50. Follow HTTP redirects by hand; `esp_http_client_perform()` wants the whole
    body. Detect early-ended downloads two ways (short read *and* length mismatch).
51. One RSS/Atom parser shared below the domains, all-or-nothing, with unknown
    inline tags dropped but their **text kept** (`<title>Plain <b>bold</b>
    tail</title>` must not lose "bold"). Entity decoding case-sensitive except the
    five XML predefined names.
52. Progress sync (gpodder API: oPodSync/Nextcloud) syncs played state and
    position only; FreshRSS (GReader API) syncs read state only — content comes
    from the publishers. Sync credentials in NVS.

## J. Process

53. **Write the decision down when it is made** — dated, with "Decided / Why /
    Constrains". The old log saved the project's knowledge even when its code
    was lost.
54. **Use git from the first hour, and push it somewhere off the machine.** The
    previous firmware was lost to a partial copy between machines with no
    repository.
55. **Be honest about verification levels:** compiles · host-tested · ran on
    hardware · used by a person. They are four different claims. The old README
    marked each feature with exactly one, and that honesty is why the gaps were
    known.
56. **A CPU-bound worker above idle priority starves the idle task of its core**
    and the task watchdog fires after 5 s (`task_wdt: IDLE1 … CPU 1: imgdec`,
    seen with a software JPEG decode at priority 2). Run such a worker at
    `tskIDLE_PRIORITY`: it time-slices with the idle task and still gets
    nearly the whole core.
57. **Several copies of a project are several projects.** Four trees by two
    agents diverged in a week: two audio stacks, two app models, rules edited
    per copy, and a checker relaxed in one of them so its config would pass.
    One tree, one rulebook (AGENTS.md), experiments on branches.
58. **Grove Port A UART (GPIO53/54): set the pins once, change speed with
    `uart_set_baudrate()`.** A second `uart_set_pin()` logs `GPIO 53 is not
    usable, maybe used by others` on IDF 5.5 (found by the Gemini tree,
    switching 31250 ↔ 9600 baud).
59. **Built-in Montserrat has no `·`, `●`, `▶` or `❚❚`.** They draw as boxes;
    use ASCII or `LV_SYMBOL_*` (found by the Gemini tree).
60. **The host's tzdata moves under the tests.** A distro update changed Cuba's
    rules and the zone test went red with no code change. Red there means:
    re-run `tools/gen-zones.py`; if POSIX cannot express the change, the device
    is wrong for that zone and the user is told (DECISIONS 2026-11-10).
61. **A plan that is re-evaluated as time passes must not cancel itself.**
    The RTC wake plan refused to arm an alarm less than 30 s away — and so
    disarmed its own, already armed alarm 19 s before it fired. A "too close
    to start" rule applies to starting, not to what is already under way; pass
    the current state into the pure function and test "closing in"
    (2026-11-11, found on hardware). Here cancelling turned out to be right
    for another reason: lesson 81.
62. **Module switch labels are classic M5 Core GPIO numbers, not Tab5 pins.**
    The same M5-Bus position is a different GPIO on the Tab5, and bus pin 24
    is the P4's boot strap (G35). Translate through HARDWARE.md §4 before
    setting a module's switches or writing a pin number (2026-11-11, Module
    GNSS).
63. **Do not inject keys into a screen you have not looked at.** An Enter
    sent by a test went into the PIN prompt ("wrong PIN") while the user was
    using the device; earlier one edited a user's file. Capture first, or use
    a console command that names its target (2026-11-11; DECISIONS
    2026-10-18).
64. **`pyserial` `dtr = False; rts = False` on Linux `/dev/ttyACM0` resets
    ESP32-P4 into download mode.** Linux `cdc_acm` raises `DTR=1, RTS=1` inside
    `os.open()`, and `Serial.open()` applies DTR before RTS (`(1,1) → (0,1) →
    (0,0)`), which is the USB-Serial-JTAG ROM-download sequence (`rst:0x17`,
    `boot:0x307`). Keep `s.dtr = s.rts = True` on `ttyACM*` and `False` on
    `ttyUSB*` (2026-11-11, `tools/tab5d.py`).
65. **On a native Linux host, plain `idf.py -p /dev/ttyACM0 flash` works and
    boots the firmware; `tools/flash.py` does not.** esptool's own
    `--after hard_reset` ("Hard resetting via RTS pin") starts the app.
    `flash.py`'s stub `watchdog_reset()` (written for the VM, DECISIONS
    2026-10-16/17) leaves the P4 in the ROM loader ("waiting for download")
    with the force-download bit already clear; only the reset button got it
    out (2026-12-10, Fedora 45, IDF v5.5.6).
66. **A task-watchdog report bypasses `esp_log_level_set("*", NONE)`.** Its
    `Core 1 register dump` is printed by the ROM straight to the console, so
    it lands inside a binary reply. A `capture` that busy-waits on the LVGL
    task for ~10 s starves `IDLE1`, the watchdog fires after 5 s, and the
    frame arrives ~940 bytes long with a bad checksum, every time
    (2026-12-10). Binary replies go out from the idle-priority `reply` task
    (`main/dev_put.cpp`).
67. **`esp_audio_codec` allocates with plain `malloc`, so its blocks under
    `SPIRAM_MALLOC_ALWAYSINTERNAL` (16 KB) land in internal SRAM** — 28 KB for
    one MP3 decoder, taken on the first decode call, not at open. Its
    `media_lib_module_malloc/calloc/realloc` and `media_lib_free` are weak:
    `hb_audio` defines them to prefer PSRAM (args `(module, size)`,
    `(module, n, size)`, `(module, ptr, size)`, `(ptr)`, read from the
    disassembly). The decoder then costs 72 B internal and 1.4 ms a frame
    (2026-12-19).
68. **`fread` reads the SD card at ~1.5 MB/s, `read()` at ~4.7 MB/s** (32 KB
    chunks into PSRAM, 40 MHz 4-bit), and every extra simultaneously open
    `FILE` can make newlib allocate a block of FILE structs it never frees,
    which split internal SRAM's largest block 152 → 144 KB. Bulk reads and
    second handles use POSIX `open`/`read` (2026-12-19).
69. **A second FAT volume can be mounted *inside* the first** (`/sd/Home` under
    `/sd`): ESP-IDF's VFS picks the longest matching prefix. Register the card
    again as another FatFs physical drive and set `VolToPart[pdrv] = {pdrv, 2}`.
    A FatFs `FIL` here carries a 4 KB sector buffer (4096-byte sectors) — keep
    it off small task stacks. A FatFs copy does not keep dates: `f_utime`
    (2026-12-19).
70. **A unit's "RX / TX" in M5's examples is the unit's side.** The
    AudioPlayer example's `begin(&Serial1, port_a_pin1 /*RX*/, port_a_pin2
    /*TX*/)` read as the Tab5's pins is backwards: the Tab5 sends on **G53**
    and receives on **G54**. When a UART unit is silent, try the pins the other
    way first — and once with nothing else on the Grove hub (a second unit on
    the hub stopped every reply) (2026-12-19).
71. **A protocol table that lists reply codes is not the command table.** The
    AudioPlayer's time commands are sent as `05 FA` and answered `0A F5`; a
    summary showing only `0A …` made us send the reply code, and the unit
    stayed silent. When a command gets no answer, check the full protocol
    document before concluding the device lacks it (2026-12-20).
72. **A valid checksum is not proof of a device.** With the Unit Synth on
    Port A, noise framed as `00 FF 00 FF` (sum correct) and made the
    AudioPlayer "appear" every few seconds. Presence must need a reply the
    device really sends, not any frame that parses (2026-12-20).
75. **The BMI270 asleep (PWR_CONF 0x7C = 3, advanced power save) drops
    writes that come quicker than 450 µs apart.** The second wake found "no
    compass": the aux setup writes were lost. Write 0x7C = 0, wait ~1 ms,
    then the rest (2026-12-21).
76. **Garmin IMG line data has two traps the format notes skip.** A delta
    equal to the sign bit alone (`1 << (n-1)`) is an escape: add `2^(n-1) - 1`
    and read the next chunk; reading it as the most negative value bent roads
    straight across the map. Extended types (`0x1xxxx`) carry one more bit
    after the sign bits (set: both widths + 1); without it the sea came out
    in vertical bands. Found by drawing Gelibolu and comparing with OSM: road
    ends joining other roads went from 75 % to 88 % (2026-12-21).
77. **Small blocks go to internal RAM, even with PSRAM malloc on.** With
    `SPIRAM_MALLOC_ALWAYSINTERNAL=16384`, every allocation under 16 KB comes
    from internal SRAM. The Garmin cache was thousands of small vectors:
    internal free fell from 250 KB to 13 KB, and then the SD driver could not
    get its DMA buffer and reads failed, which showed only as an empty map.
    Code that allocates per item must use an explicit PSRAM allocator. Also,
    the P4 has a single-precision FPU only: double `log`/`tan` per point cost
    a second a screen (2026-12-21).
78. **Measure a sensor's axes on this board; a module made for another host
    is mounted turned.** Module GNSS is designed for the back of a CoreS3: on
    the Tab5 its IMU's x and z are reversed, and its BMM150 is turned again
    relative to the BMI270. Axes taken unchanged look right lying flat and
    break as soon as the device tilts. Hold it still in three known positions
    and fit; the magnetometer is found by keeping the downward field constant,
    and its dip must match the place's (2026-12-21).
79. **Garmin RGN's extended tables are 0x1C apart, not 8.** mkgmap's RGN
    header (0x7D bytes) has the extended areas at 0x1D, lines at 0x39 and
    points at 0x55, each (offset, size) followed by 20 bytes. Read at 0x25 /
    0x2D they were zero in velomaps, so its 2 MB of extended lines and its
    extended points were never drawn, and nothing looked wrong; the Python
    prototype had the same slip, so the test that "matched the prototype"
    pinned the bug. Found only when a second map's offsets came out as
    garbage. A file format read from one sample needs a second sample
    (2026-12-21).
80. **M5Stack's start-up code powers USB-A at every boot** (expander `0x44` bit
    3). A stick left in, a radio on Port A and the GNSS module together pulled
    the supply down as Wi-Fi started: `E BOD: Brownout detector was triggered`,
    46 resets in a row, always just after "wifi station started". An "ejected"
    stick was powered again by the next boot. Without the stick
    about half the boots still did it. Cured by powering Port A and the M5-Bus
    only after Wi-Fi has joined (16 clean restarts) - until Messages held Port A
    from boot: 5 brownouts in 12 starts, its UART open 6 s before the unit had
    5 V. The port's pins are now driven only after its power is on
    (`porta::powered()`): 6 restarts clean, too few to be sure. Switch every external 5 V on only
    when it is used, and count the units on one supply (2026-12-24).
81. **The RTC alarm restarts a Tab5 that is on.** `E_TRIG` does not only
    switch a powered-off device on: an alarm that fires while it runs restarts
    it within 2 s. A ring on time hides it; the log shows a run that began
    2 s after the alarm. Take the alarm back before it fires while the device
    is on (`kWakeStandDownS`). An open question about hardware ("does a low
    `E_TRIG` do anything while it is on?") left in a list for six weeks was a
    bug all that time (2026-12-24).
