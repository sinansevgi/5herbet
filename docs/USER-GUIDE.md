# User guide

Pictures: captured on a Tab5 running the firmware this edition comes from, with made-up
content. Edited afterwards: the app bar is cut off, because it differs here;
example names, headlines and Istanbul's sun times replace personal ones; the
colours are shown as designed.
The other apps' pictures come once
this edition has run on a Tab5.

![A Tab5 with its keyboard](images/tab5-world-clock.jpg)

## 1. Install

**Check first.** Only a Tab5 with the **ST7121** screen works (sold from about
28 April 2026). On the others the screen will most likely stay dark.

**Installing replaces the firmware on the Tab5 and everything stored in its
memory.** Files on an SD card are not touched.

### Keep a copy of what is there

Optional, but it is the surest way back. With [Python](https://www.python.org/):

```bash
pip install esptool
```

```bash
esptool --chip esp32p4 read-flash 0 0x1000000 tab5-backup.bin
```

The copy holds your Wi-Fi password: keep it private. M5Stack also explains how
to [restore the factory firmware](https://docs.m5stack.com/en/guide/restore_factory/m5tab5).

### From a browser

1. Download `5herbet-…-full.bin` from the release page.
2. Connect the Tab5 to the computer with a USB-C **data** cable.
3. In Chrome or Edge, open [esptool-js](https://espressif.github.io/esptool-js/),
   choose **Connect** and pick the Tab5.
4. Set the flash address to `0x0`, choose the file, then **Program**.
5. Disconnect. If the Tab5 does not start by itself, press the power button
   twice quickly to turn it off, then once to turn it on.

### From a terminal

```bash
esptool --chip esp32p4 write-flash 0x0 5herbet-VERSION-full.bin
```

### If the Tab5 is not found

Put it in download mode: hold the power button until the green light blinks,
then let go and try again.

### Updating later

Use `5herbet-…-update.bin` at address **`0x10000`**. It keeps your settings and
the files in the Tab5's memory. The `-full.bin` file erases your settings.

```bash
esptool --chip esp32p4 write-flash 0x10000 5herbet-VERSION-update.bin
```

Read the release notes first: they say if an update needs the full file.

## 2. First start

The Tab5 opens on the dashboard. There is no setup assistant yet, so do this
once, in **Control panel** (`Ctrl+P` on the dashboard):

1. **International:** set your home zone, 12 or 24 hour clock, date order and
   first day of the week. **The zone starts as Istanbul: alarms ring at the
   wrong time until you set yours.**
2. **Wi-Fi:** scan, choose your network, type the password. The clock then sets
   itself. Without Wi-Fi, set it in **Time & date**. No reminder rings until
   the clock is set.
3. **Storage:** see where your files are kept.
4. **Screen:** brightness, sleep and one of eight themes. **Match the panel**
   corrects the colours.

![Four of the eight themes: Reyhan, Pastel, Slate, Contrast](images/themes.png)

Wi-Fi goes through a second chip with its own firmware, which must be version
**2.12.x**. If Wi-Fi never starts, update that chip with M5Stack's *Tab5
ESP-Hosted Firmware Upgrade*, then install 5herbet again.

![The dashboard](images/dashboard.png)

## 3. The card

| Card | What happens |
| :--- | :--- |
| Up to 32 GB, as bought | normally works as it is (FAT32) |
| Over 32 GB | sold as exFAT, which the Tab5 cannot read. **Storage > Prepare card** formats it, or format it as FAT32 on a computer |
| None | files go to 8 MB of the Tab5's own memory: enough for agenda, notes and alarms, not for music or books |

**Prepare card erases the card.** It asks first, and only offers this when the
card cannot be read. Put a card in with the Tab5 off. If you add one later, the
Tab5 offers to copy its own files over and skips any that are already there.

Your files are in `Home` on the card: `Documents`, `Journal`, `Pictures`,
`Music`, `Books`, `Downloads`, `Recordings`, `Sheets`. The agenda and app data
are in `5herbet`, as JSON.

## 4. Getting around

| Key | Does |
| :--- | :--- |
| `Alt+1` … `Alt+9` | the apps on the bar; the last cell is Extras, with the rest |
| `Ctrl+Space` | the menus, each command with its shortcut |
| `Esc` | back, cancel, close |
| `Alt+H` | every shortcut of the app you are in |
| `Ctrl+K` | put this app on the bar, or take it off |
| `Ctrl+Q` | write in today's journal, from anywhere |
| `Alt+M` | start a voice memo, and again to stop |
| `Alt+P` | pause or go on with what is playing |
| `Ctrl+L` | lock keys and screen for the bag; `Ctrl+U` twice unlocks |
| `Alt++`, `Alt+-` | brightness |
| `Ctrl++`, `Ctrl+-` | larger or smaller text |

All of them are in [SHORTCUTS.md](SHORTCUTS.md). Everything also works by
touch, with a keyboard on the screen when none is attached.

### Switching it off

| How | Alarms and reminders |
| :--- | :--- |
| **Power off** on the System dashboard (`Ctrl+O`) | ring: the clock switches the Tab5 on shortly before the next one, locked |
| The power button (double click) | **do not ring.** The Tab5 stays off until you switch it on |

The power button cuts the power without telling the firmware; why the clock
cannot switch the Tab5 on after that is not known. The Power off window names
the alarm or reminder it will wake for. If one is due within the next two
minutes, wait for it before you power off.

## 5. The apps

**Agenda.** `Ctrl+N` makes an entry; `Ctrl+W`, `Ctrl+D`, `Ctrl+M` and `Ctrl+J`
show week, day, month and lists. `Space` ticks a to-do.

**Time.** World clock with a map, alarms and timers. Type a letter on the map
to find a city.

![The world clock](images/world-clock.png)

**Word.** Documents and the journal, saved as Markdown, so any computer can
open them. It has headings, lists, tables, checkboxes and find.

![Word, with a quoted passage in the journal](images/word.png)

**Files.** Browse, rename, move, delete. A USB stick shows up as a place of its
own (`Ctrl+U`); `Ctrl+C` copies and `Ctrl+J` ejects. Eject before pulling it out.

**Sheet and Calc.** Sheet opens and saves CSV; start a formula with `=` or `+`.
Calc keeps a tape of your sums, and `Enter` works one out.

![Calc and its tape](images/calc.png)

**Books.** Put EPUB files without copy protection in `Home/Books`. `Ctrl+D`
bookmarks and `Ctrl+E` quotes a passage into your journal.

![A page in Books](images/books.png)

**Feeds.** `Ctrl+N` subscribes and `Ctrl+U` updates. It never updates by itself.

**Listen and Record.** Music from `Home/Music`, on the speaker. Voice memos go
to `Home/Recordings`.

**Pictures.** Opens from Files. `+` and `-` zoom, `R` and `L` rotate.

**SSH.** Save a host with `Ctrl+N`. The first time, compare the fingerprint it
shows with your server's. In a session all `Ctrl` keys but `Ctrl+L` go to the
server; `Alt+O` goes back to the list.

**IRC.** Choose **Servers** (`Ctrl+Alt+S`), add a server and a nick. New
servers use an encrypted connection (TLS, port 6697). `Ctrl+N` joins a channel,
`Ctrl+F` lists them, `Tab` finishes a name. `Ctrl+R` registers your nick;
that needs encryption, and it has not been tried on a real network yet.

![A channel in IRC](images/irc.png)

![The channel list](images/irc-channels.png)

## 6. From a browser

| | Web access | Web desk |
| :--- | :--- | :--- |
| For | moving files to and from the card | editing agenda, notes, habits, documents and sheets |
| Start | Control panel, or `Ctrl+W` on the dashboard | Control panel, or `Ctrl+R` on the dashboard |
| The Tab5 meanwhile | works as usual | shows only that Web desk is running |

Open the address on the Tab5's screen and type the code shown there. The
connection is not encrypted, so use a network you trust.

## 7. Backup

Copy the whole card to a computer, or use **Backup** in Web desk. **Without a
card, a lost or erased Tab5 takes your files with it.** Saved networks'
passwords are part of the card's `5herbet` folder.

## 8. Problems

| What you see | Try |
| :--- | :--- |
| Dark screen after installing | probably another screen version; go back (section 1) |
| Reminders do not ring | check that the clock is set, then the zone and the volume. Switched off with the power button, the Tab5 cannot ring (section 4) |
| Wrong time, right minutes | the home zone. Known: Havana is one hour off until 14 March 2027 |
| No Wi-Fi at all | the Wi-Fi chip's firmware (section 2) |
| "The Tab5 cannot read it" | the card is probably exFAT (section 3) |
| Colours look wrong | **Control panel > Screen > Match the panel**: set *Correction* to *Raw (off)*, or use the sliders. It was measured on one Tab5 |
| Keyboard does nothing | reseat it; `Ctrl+U` twice if the bag lock is on |
| It restarts by itself | another cable or a stronger USB supply |

To report a problem, open an issue with the version from **Control panel >
About**, your screen type and what you did. Leave out passwords and private
files.
