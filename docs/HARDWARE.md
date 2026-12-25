# Hardware reference — M5Stack Tab5 + Tab5 Keyboard

The board facts the firmware depends on, in one place, with the source of each.
Sections: §1 the unit · §2 buses, pins, expanders, audio, SD, RTC, power ·
§3 the keyboard · §4 the M5-Bus and add-on modules · §5 the dev UART adapter (removed 2026-12-10).

**How to add a fact:** put it in the section that owns it, name its source
(a datasheet section, a vendor file, or "measured" with the date), and mark
anything not yet seen on this unit as *not yet measured*. A measurement beats
a vendor document.

"Measured" without a date means measured on **this** unit by the previous Tab5 firmware
(Sept 2026). Where a fact
comes from a vendor repo it names the repo. If a measurement and a repo ever
disagree, the measurement wins and the disagreement goes in `docs/DECISIONS.md`.

Vendor and community repos used as references (2026-10-16):

| Repo | What it is good for here |
| :--- | :--- |
| `M5Tab5-UserDemo` | The factory firmware. Its `platforms/tab5/components/m5stack_tab5` is the upstream of our vendored BSP, including the **display-variant autodetect** (ILI9881C+GT911 / ST7123 / ST7121). |
| `M5Tab5-Keyboard-UserDemo` | The official keyboard's ESP-IDF driver (`components/m5_tab5_keyboard_component`) and a reference hot-plug monitor (`main/ui_app.cpp`). Also a newer, restructured Tab5 board component (`m5_tab5_component`, with a variant registry). |
| `M5Tab5-Keyboard-Internal-FW` | The keyboard's own STM32F030 firmware and — the useful part — the **I²C protocol PDF** in `protocol/`. |
| `M5Unified` | Arduino-style board library. **Not a dependency.** Read it as a truth table: Tab5 board detection, IO-expander bit maps, INA226 config, pin tables (`src/M5Unified.inl`, `src/utility/Power_Class.inl`). |
| `M5GFX` | Display library. **Not a dependency.** Panel init sequences and Tab5 board entries, for when a panel misbehaves. |

Community Tab5 projects, cloned beside them on 2026-10-16 — **ideas and
cross-checks, never code to copy without reading the licence** (all three are MIT):

| Repo | Stack | What is worth taking from it |
| :--- | :--- | :--- |
| `M5TabOS-sistema` (cparadaa) | IDF **5.5.5**, M5GFX, **esp_hosted 3.0.9 on both sides** with its own C6 firmware (`c6/`) | `sdkconfig.defaults.chip_v1` vs `chip_v3`: one firmware for both P4 revisions. `RADIO_C6.md`: the C6's `wifi_init_config_t` is **sent by the P4** — the C6's own sdkconfig does not decide Wi-Fi buffer counts. Single SD writer task for all apps; per-app power profiles; task-owner registry. Docs in Portuguese. |
| `Tab5-Media-Player` (Hiroki-Kawakami) | IDF **6.1**, LVGL, own `esp-devkit` | Proof that **IDF 6.x builds for P4 rev < 3** (`REV_LESS_V3` + `REV_MIN_100`). Pins `esp_audio_codec <2.6.0` for the same reason we do. A host **SDL simulator** and a scripted **UI harness** that injects touches and captures the panel to JPEG, on simulator *or* board — the strongest idea here for verifying screens without a finger. Format list (MP3/AAC/WAV/M4A/Opus) and in-house PIE-accelerated decoders. |
| `tab5-web-display` (yejun) | Arduino (`.ino`) — not our stack | The P4's **hardware JPEG decoder** for drawing, 16×16 dirty-tile updates, and **screenshots read back from the frame buffer** — a cheap way to get a screen capture over serial or Wi-Fi for docs and bug reports. |

**Why M5Unified / M5GFX are reference only:** the display path is LVGL 9 +
`esp_lvgl_port` with PPA rotation (measured 81 ms vs 758 ms per full frame —
LESSONS.md). M5GFX would be a second owner of the same MIPI-DSI panel,
and M5Unified's Arduino-shaped API (`M5.begin()`, global singletons, its own I²C
ownership) contradicts the layering in PROJECT.md §4. Copy
facts out of them; do not link them.

---

## 1. The unit on the desk

| Item | Value | Source |
| :--- | :--- | :--- |
| SoC | **ESP32-P4 rev v1.3** (not v3.x) | measured; LESSONS.md |
| Consequence | `CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y`, `CONFIG_ESP32P4_REV_MIN_100=y`; a v3.x build is rejected by the ROM | measured |
| Consequence | `espressif/esp_audio_codec` pinned **~2.5.0**; 2.6+ refuses rev < 3.0 | LESSONS.md |
| Consequence | CPU at **360 MHz** (`CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_360`). IDF's 400 MHz default is for rev ≥ 3; on a v1.x chip without the rev-less-than-3 keys the second-stage bootloader never runs (M5TabOS `sdkconfig.defaults.chip_v1`) | sdkconfig; M5TabOS |
| M5Unified's name for it | `board_M5Tab5` (rev ≥ 3.0 would be `board_M5Tab5X`) | `M5Unified.inl` board detect: G32 high ⇒ Tab5 |
| Flash / PSRAM | 16 MB / 32 MB (≈23.5 MB free after boot) | measured |
| Wi-Fi | ESP32-C6 over SDIO slot 1, esp-hosted **2.12.6** on the slave (flashed with M5's "Tab5 ESP-Hosted Firmware Upgrade" app). The host-side `esp_hosted` must be **2.12.x** to match; a mismatched host boot-loops on `netif already added` | measured |
| Panel | **ST7121**, 720×1280 portrait mounted sideways → 1280×720 landscape | measured (BSP autodetect) |
| Touch | ST7123-family controller, 10-point | measured |
| Battery | **2S** pack, ~7.8 V at the INA226 | measured |
| USB serial (this Linux host) | `/dev/ttyACM0`, `303a:1001` USB JTAG/serial | measured 2026-10-15 |

Other Tab5 units ship with **ILI9881C + GT911** or **ST7123** panels.
**This firmware supports the ST7121 only** (DECISIONS 2026-10-16 "ST7121 panel
only"): the vendored BSP is trimmed to it, touch is read by `hb_board`, and the
panel is identified from the touch firmware version (1 = ST7121) after the
panel is up; another value is logged as an error. Supporting another unit
means restoring those paths from upstream and three dependencies — ask first.

## 2. Buses and pins

### I²C

| Bus | Controller | SDA | SCL | Owner in the firmware | Devices |
| :--- | :--- | :-: | :-: | :--- | :--- |
| System | HP I²C 0 | 31 | 32 | `hb_board` (only) | see the address table below; also on M5-Bus pins 17 / 18 |
| Keyboard connector | **LP I²C** | **0** | **1** | `hb_input` (only) | Official Tab5 Keyboard **0x6D**, INT **GPIO50** |
| Grove / Port A | `UART_NUM_2` (TX 53, RX 54) | 53 | 54 | `hb_audio`, which lends it: Unit AudioPlayer 9600, Unit Synth 31250, the C6L mesh radio 115200 | one unit at a time; its 5 V is the `EXT5V_EN` rail (on since boot) |

The keyboard runs on the **LP I²C controller** at 400 kHz (measured working,
DECISIONS 2026-10-16), which leaves HP I²C 1 free for Grove. The reader keeps
LP I²C even when no keyboard answers at boot; it falls back to HP I²C 1 only
if the keyboard answers there and not on LP, and logs it.

**System bus addresses** (boot log line `board: system I2C: …`):

| Addr | Device | Notes |
| :-: | :--- | :--- |
| 0x10 | ES8388 codec (DAC) | |
| 0x32 | RX8130 RTC | |
| 0x40 | ES7210 mic ADC | |
| 0x41 | INA226 power monitor | |
| 0x43 | PI4IOE5V6408 #1 | rails and resets |
| 0x44 | PI4IOE5V6408 #2 | power, charger, Wi-Fi |
| 0x55 | touch (ST7121 family) | present after the panel is initialised; missing from one scan in four on 2026-11-11 when probed early |
| 0x68 | BMI270 IMU (the Tab5's own) | |
| 0x69 | BMI270 on **Module GNSS** | only with the module fitted (§4) |
| 0x76 | BMP280 on **Module GNSS** | only with the module fitted (§4) |
| 0x28, 0x36 | **not identified** | seen 2026-11-11. To do: scan with the module removed; 0x36 is the address of the SC202CS camera sensor in vendor code |

A new device's address is checked against this table first. Anything a
module puts on M5-Bus pins 17 / 18 lands on this bus.

Other port pins (M5Unified pin tables, M5 documents): Port B `17 / 52`
(M5-Bus pins 4 / 10), Port C `7 / 6` (M5-Bus pins 15 / 16).

### IO expanders (PI4IOE5V6408) — bit maps from M5Unified `Power_Class.inl`

`0x43` (bit 7 → 0): `HP_DET`, `CAM_RST`, `TP_RST`, `LCD_RST`, NC, `EXT5V_EN`,
`SPK_EN`, `RF_PTH` (antenna: L = internal, H = external).
Port A 5 V is driven from bit **2** here in M5Unified's `setExtOutput`.
`USB5V_EN` is **low at boot** (our change to the BSP, 2026-12-24): with a stick
in USB-A, a C6L on Port A and the GNSS module, the Wi-Fi start browned the Tab5
out 46 times in a row. The stick made it worse, but was not the only cause:
with the C6L and the GNSS module alone about half the boots still browned out
(5 of about 11). `EXT5V_EN` is therefore **low at boot** too, and `main` raises
it half a second after Wi-Fi has joined, or after 10 s without it: 16 restarts
in a row without a brownout. Units have no power for the first ~12 s. Not
tried: a stick in USB-A as well.

`0x44` (bit 7 → 0): `CHG_EN`, `CHG_STAT`, `nCHG_QC_EN`, `PWROFF_PULSE`,
`USB5V_EN`, NC, NC, `WLAN_PWR_EN`.

Factory init writes (OUT_SET / IO_DIR / OUT_H_IM / PULL_SEL / PULL_EN):
`0x43`: `0x70 / 0x63 / 0x08 / 0x14 / 0x14`; `0x44`: `0x81 / 0xB1 / 0x06 / 0x08 / 0x08`.

### Audio (BSP pins)

I²S: MCLK 30, BCLK 27, LRCK 29, DOUT 26 (→ ES8388 DAC), DIN 28 (← ES7210 ADC).
Speaker amp NS4150, enabled by `SPK_EN` on 0x43. **Codec rate reconfiguration
silently fails on this BSP**; the player runs the codec at 48 kHz and resamples
(LESSONS.md).

**ES7210 TDM slots** (measured 2026-10-26 with the `mic` console command, a
1 kHz tone from the speaker; the schematic puts the mics on MIC1 / MIC2):

| Slot | Carries | Quiet room, 30 dB | With the tone |
| :--- | :--- | :--- | :--- |
| 0 (ch1) | microphone | −57.5 dBFS | −32.9 |
| 1 (ch2) | the **speaker's own signal** (a loopback reference, for echo cancelling) | −82 | −19.6 |
| 2 (ch3) | microphone | −57.5 | −31.0 |
| 3 (ch4) | nothing connected (noise rises with the gain) | −65.5 | −65.4 |

The input gain (`set_in_gain`, dB) applies to every slot. Memos use slots 0
and 2 averaged, at 30 dB (`hb::board::kMicGainDb`); slot 1 is a cheap way to
check that sound really reached the speaker.

### SD (SDMMC slot 0, 4-bit)

CLK 43, CMD 44, D0–D3 39–42. **SDMMC is shared with the C6 on slot 1** — never
probe slot 1 from the storage path. **Do not let the BSP acquire the on-chip SD
LDO** (`pwr_ctrl_handle = NULL`) — it drives the card rail to 0 V.

### Display / misc

Backlight GPIO22 (LEDC; `ledc: GPIO 22 is not usable` at boot is harmless and
appears in the factory firmware too). C6 SDIO: CMD 13, CLK 12, D0–D3 11/10/9/8,
reset 15 active-low — owned by esp-hosted's `CONFIG_ESP32P4_TAB5_C6_BOARD`
profile, never hand-set.

### Power monitor

INA226: shunt **0.005 Ω**, max expected 2 A, 16-sample average, 1.1 ms bus and
shunt conversion (M5Unified's config). Cell count is detected from the first
reading, not assumed.

### RTC

RX8130, stored as **UTC**. The vendored driver writes month 0–11 where the chip
wants 1–12 and a plain weekday where it wants one-hot; wrap it and correct the
month. The factory firmware stored *local* time, so the first NTP sync on a
factory unit appears to shift the clock.

### Power on and off

A PMS150G (U28, on the standby rail) owns the power: the side button (one
click on, double click off — a hard cut the firmware is not told about; a
long press enters download mode), `PWROFF_PULSE` on expander 0x44 (the
firmware's own power-off; **it switches the Tab5 off on USB power too** —
measured 2026-12-10, the USB port vanished; an earlier note said it did
nothing on USB), and **`E_TRIG`**,
which the RX8130's nIRQ and the BMI270's INT pull to switch a powered-off
Tab5 on (M5 docs, Tab5 pin map "interrupt wake"; schematic page 5). The
keyboard cannot wake it: its INT is GPIO50, not an LP pin, and off is off.

RX8130 alarm (Epson manual §14.3): 0x17 minute, 0x18 hour, 0x19 day — bit 7
of each is AE, **1 = not compared**; extension 0x1C bit 3 WADA = 1 for day of
month; flag 0x1D bit 3 AF, cleared by writing 0, and nIRQ stays low until
then; control 0x1E bit 3 AIE. The factory firmware arms it with all three AE
set (an alarm every minute) and clears flags by writing 0 to the whole flag
register — which also clears VLF; `hb_board` clears AF alone.
**Measured (2026-12-10, the user):** the alarm switches a powered-off device
on and it rings. **Measured (2026-12-24):** the alarm also restarts a
*running* Tab5. Both alarms known to have fired while it was on did so: the
new run began 2 s after the alarm's minute (2026-12-21 07:59, 2026-12-24
19:20), on USB power, and the boot finds AF set. **Reported (2026-12-24, the
user):** after the side button's double click the alarm does not switch the
Tab5 on; after a power-off from the firmware it does. Cause not known.

---

## 3. The official Tab5 Keyboard (SKU A164)

70 keys in a 14 × 5 matrix, an **STM32F030C8T6** scanning it, 2× WS2812E RGB
LEDs, I²C slave at **0x6D** (changeable, persisted in its flash), interrupt line
to the Tab5 on **GPIO50**. Protocol: `M5Tab5-Keyboard-Internal-FW/protocol/
Tab5_Keyboard-I2C-Protocol-EN-V1.0.pdf` (dated 2026-05-06). Firmware shipped in
that repo: `A164-…-TAO-V1-39aabc6a-20260506`.

### Register map

| Reg | R/W | Name | Meaning |
| :--- | :--- | :--- | :--- |
| `0x00` | R/W | `INT_CFG` | bit0 normal, bit1 HID, bit2 char-mode interrupt enable. Default `0x07` |
| `0x01` | R/W | `INT_STA` | same bits as flags. **Write 0** clears and releases the INT line |
| `0x02` | R/W | `EVENT_NUM` | queue length in the current mode, 0–32; auto-decrements per event read. **Write 0** clears the queue |
| `0x03` | R/W | Brightness | RGB brightness 0–100, default 20 |
| `0x10` | R/W | Keyboard mode | 0 normal (matrix), 1 **HID**, 2 character. Switching clears the old mode's queue |
| `0x11` | R/W | RGB mode | 0 bound to keyboard state, 1 custom (host sets colours) |
| `0x20` | R | KEY_EVENT | normal mode, 1 byte: bit7 pressed, bits6:4 row 0–4, bits3:0 col 0–13. `0xFF` = empty |
| `0x30` | R | HID_EVENT | 2 bytes: modifier, HID usage code. `0xFF` = empty |
| `0x40` | R | CHAR_EVENT_LEN | length of the string at the queue head; 0 = empty |
| `0x50` | R | CHAR_EVENT | modifier (bit0 Ctrl, bit2 Alt) + up to 9 chars; read `len + 1` bytes |
| `0x60–0x66` | R/W | RGB colour | RGB1 B,G,R, (gap), RGB2 B,G,R — custom mode only |
| `0xFE` | R | Version | firmware version (the PDF's table says 0xF0/E; the driver uses **0xFE** — trust the driver) |
| `0xFF` | R/W | I²C address | 0x08–0x77, persisted to flash (~20 ms erase; don't write it often) |

### The key layout (the user's photo, 2026-12-20)

Five rows of 14 keys. A key's main legend is typed directly; the small blue
legend (in brackets) needs **Sym** held. **Check every new shortcut against
this table:** a key that needs Sym is a two-handed chord with Ctrl or Alt.

| Row | Keys, left to right |
| :-: | :--- |
| 1 | `esc` `1` `2` `3` `4` `5` `6` `7` `8` `9` `0` `-` `+` `del` |
| 2 | `` ` `` (`~`) · `!` (`?`) · `@` · `#` · `$` · `%` · `^` · `&` · `*` (`/`) · `(` (`<`) · `)` (`>`) · `[` (`{`) · `]` (`}`) · `\` (`\|`) |
| 3 | `tab` `Q` `W` `E` `R` `T` `Y` `U` `I` `O` `P` `;` (`:`) `'` (`"`) backspace |
| 4 | `sym` `Aa` `A` `S` `D` `F` `G` `H` `J` `K` `L` ▲ `_` (`=`) `ok` (Enter) |
| 5 | `ctrl` `alt` `Z` `X` `C` `V` `B` `N` `M` `.` (`,`) ◀ ▼ ▶ space |

- **Direct:** letters, digits, `- + ` ` ! @ # $ % ^ & * ( ) [ ] \ ; ' _ .`,
  the four arrows, esc, del, backspace, tab, Enter, space.
- **Sym only:** `~ ? / < > { } | : " = ,`.
- **Not on the keyboard at all:** PgUp, PgDn, Home, End, Shift, F-keys. A
  command on one of those needs another key here (a USB keyboard still has
  them).
- **Sym + an arrow sends the plain arrow** (modifier 0x00, measured 2026-12-20):
  Sym cannot stand in for a Fn key. Ctrl+Alt+arrow arrives with both bits
  and works (Word's line / page moves).
- `+` arrives as Shift + usage 0x2E, i.e. the character `+` (the `=` key's
  shifted legend on a US board); `=` arrives only with Sym.

### Which mode we use

**HID mode (1).** From the user manual
(`protocol/Tab5_Keyboard_User_Manual_EN.pdf`, read 2026-10-16):

- A press reports `modifier + keycode`; a **release reports `modifier + 0`**.
  So key-up exists, and key-repeat is the firmware's job (a timer on the last
  pressed key until its release).
- **Sym, Aa, Ctrl and Alt are "special": pressing or releasing one alone
  generates no event.** Ctrl/Alt appear only as modifier bits on the next real
  key. **A lone modifier can never be a command** (no "tap Alt for the menu").
- **There is no Shift key.** `Aa` is handled inside the keyboard: click = next
  letter upper-case, hold = upper-case while held, double-click = Caps Lock.
  Sym selects the upper-right legend of a dual-legend key, also inside the
  keyboard. So **shortcuts are `Ctrl+key` and `Alt+key` only** — Psion-style
  `Shift+Ctrl+X` cannot be typed. Measured: an upper-case letter arrives with
  the Shift bit (0x02) set in the modifier byte (see "Driver").
- In **RGB binding mode** the left LED shows Caps state (blinking = one-shot or
  held, solid = locked) and the right LED the mode (green = HID). Switching to
  **custom** mode gives us both LEDs but **loses the built-in Caps indicator**,
  and the host cannot otherwise see Aa state — keep binding mode unless the LED
  plan accounts for that.
- Interrupt: INT goes low while the current mode's queue is non-empty; read
  `0x01`, `0x02`, the events, then **write 0 to `0x01`**; if events remain it
  re-asserts.

It delivers USB HID usage codes and modifier bytes, which
is exactly what the USB-A HID path already produces — so one keymap
(`usage → LVGL key / UTF-8`) serves both keyboards. Normal (matrix) mode would
need a second, layout-specific map; character mode loses key-up and most
modifiers. Measured: HID mode reports releases ("modifier + 0"), so key
repeat is ours (LVGL's keypad repeat).

### Driver

Our own reader, `components/hb_input/src/keyboard.cpp` (about 250 lines over
IDF's `i2c_master`; DECISIONS 2026-10-16 "The Tab5 Keyboard"). M5Stack's
`m5_tab5_keyboard_component` is **not** used: it cannot read a two-byte HID
event in one transaction and brings `espressif/i2c_bus` and a second task.

- One task, `kbd` (3 KB stack): it waits on the GPIO50 interrupt with a 1 s
  timeout. An interrupt drains the HID queue; a timeout is the hot-plug check.
- Hot-plug: 3 failed reads = disconnected; reconnect tried every 2 s; not
  probed while a key is held or the interrupt line is low. Measured: unplug
  noticed in ~3 s, replug in ≤ 2 s, no reboot.
- On connect the queue is read out and dropped (stale keys typed before boot
  were replayed otherwise; writing 0 to `EVENT_NUM` alone did not clear them).
- Events are posted to `hb_input`'s queue; the LVGL keypad read callback
  drains it on the LVGL task. Key repeat is LVGL's (500 ms, then 100 ms).

**Measured with the user typing (2026-10-16):** `Ctrl` = modifier bit 0x01,
`Alt` = 0x04; `Aa` sends the Shift bit 0x02 with the letter; `Sym` symbols
arrive as Shift + the US key (`!` = 0x02 + usage 0x1E); a release is
"modifier + 0". The keymap (`hb_keymap`, pure, US layout) turns HID usages
into LVGL key codes and Unicode, and a USB keyboard would share it.

### The LEDs are free UI

Two RGB LEDs under host control (custom mode) are an ambient-awareness channel
the PDA can use: a reminder pending, Caps Lock, recording. Not designed yet;
noted so nobody spends them on decoration first.

## 4. M5-Bus and add-on modules

The 30-pin M5-Bus on the back. **Tab5's pins differ from the classic M5 Core
pins printed on modules and their switch labels** — translate through this
table (both columns from M5's documents, read 2026-11-11).

| Pin | Tab5 | Classic Core | Pin | Tab5 | Classic Core |
| :-: | :--- | :--- | :-: | :--- | :--- |
| 1 | GND | GND | 2 | **G16** | G35 |
| 3 | GND | GND | 4 | **G17** (Port B in) | G36 |
| 5 | GND | GND | 6 | RST (EN) | RST |
| 7 | G18 MOSI | G23 | 8 | **G45** | G25 |
| 9 | G19 MISO | G19 | 10 | **G52** (Port B out) | G26 |
| 11 | G5 SCK | G18 | 12 | 3V3 | 3V3 |
| 13 | **G38** RXD0 | G3 | 14 | **G37** TXD0 | G1 |
| 15 | **G7** Port C RX | G16 | 16 | **G6** Port C TX | G17 |
| 17 | **G31** system SDA | G21 | 18 | **G32** system SCL | G22 |
| 19 | G3 | G2 | 20 | G4 | G5 |
| 21 | G2 | G12 | 22 | G48 | G13 |
| 23 | G47 | G15 | 24 | **G35 — boot strap** | G0 |
| 25 | HVIN | HPWR | 26 | G51 | G34 |
| 27 | HVIN | HPWR | 28 | 5V | 5V |
| 29 | HVIN | HPWR | 30 | BAT | BAT |

Rules for anything on the bus:

- Pins 17 / 18 are the **system I²C bus**: a module's I²C parts appear there
  (address table in §2) and only `hb_board` may talk to them.
- Pins 13 / 14 are UART0 (G38 RXD0 / G37 TXD0). Unused by the firmware since 2026-12-10; the ROM still prints its boot banner on G37 at 115200 (§5).
- **Pin 24 is G35, the P4's boot-mode strap** (also the download jumper for
  `flash.py --hard`). Never route a module's output to it.
- The 5 V on pin 28 (and Port A, and the side header) is the `EXT5V_EN` rail
  (expander 0x43 bit 2), on at boot.

### Module GNSS (M135)

NEO-M9N GNSS receiver on a UART (38400 8N1) with a BMI270 (0x69), BMP280
(0x76) and a BMM150 behind the BMI270. Switches on the module choose the
bus pins for the receiver's TXD, RXD and PPS, labelled with classic Core
GPIO numbers. For this firmware: **TXD switch at `G16` (bus 15 → Tab5 G7),
RXD switch at `G17` (bus 16 → Tab5 G6), PPS switch not at `G0`.** Full
facts, design and test plan: [units/module-gnss.md](units/module-gnss.md).
**Measured 2026-11-11:** NMEA 0183 (`$GNRMC`, `$GNGGA`, GSV/GSA/GLL/VTG at
1 Hz) arrives cleanly on **GPIO 7** (`UART_NUM_1`, 38400 8N1) with TXD=`G16`,
RXD=`G17` (`good 407, bad 0` across 12 sample windows; 11–12 satellites, HDOP
0.8–1.2, warm fix + clock set at 5.4 s into boot). On USB power (`8.199 V`,
pack full) INA226 reads `+0 mA` through the shunt. *Not yet measured:* battery
discharge current delta with USB unplugged (D5); the system I²C scan with the
module removed.

## 5. Dev adapter on UART0 (DECISIONS 2026-10-17) — removed 2026-12-10

> **Not in use.** The Tab5 is on the dev machine's USB directly, the M5-Bus
> carries the GPS module, and the firmware's UART0 console mirror,
> `tools/reset.py` and the adapter paths in the tools were removed
> (DECISIONS 2026-12-10). The wiring below is kept as a fact, for an
> emergency.

| Adapter (CP2102) | M5-Bus pin | Signal |
| :--- | :--- | :--- |
| GND | 1 | GND |
| TXD | 13 | G38 = RXD0 |
| RXD | 14 | G37 = TXD0 |
| RTS (through 1 kΩ) | 6 | RST / EN — asserted resets the chip |
| 3.3 V / 5 V | — | **not connected** (it back-powers the board) |

Emergency download mode: G35 (pin 24) to GND while RST is pulsed. The ROM
prints at 115200 on UART0; the firmware's console mirror runs at 921600.
