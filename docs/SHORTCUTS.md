# Keyboard shortcuts — the registry

Every shortcut in the firmware. **Check this page before binding a key, and
update it in the same commit.** The menu tables in the code are the source
(`kMenus` in each app, `globalKey` in `hb_shell/src/shell.cpp`); this page
must match them.

## 0. What a shortcut can be

The official Tab5 Keyboard ([HARDWARE.md](HARDWARE.md) §3) has no Shift key
and no Fn layer the host can see, and Ctrl, Alt, Sym and Aa send nothing on
their own. Therefore:

- A shortcut is **`Ctrl+key`** or **`Alt+key`**, or a plain key in a view
  that is not a text field (`Space`, `Enter`, `Esc`, arrows, `Del`).
- Never `Shift+…`, never a lone modifier, never a function key.
- A chord that nothing handles is dropped; it never becomes text.
- Every command is in a menu with its shortcut printed, and reachable by
  touch.

## 1. Global — work in every app

The shell handles these **before** the app sees the key, so an app that binds
one of them will never receive it. In dispatch order:

| Key | Does | Where handled |
| :--- | :--- | :--- |
| *(while bag-locked)* `Ctrl+U`, `Ctrl+U` within 1 s | unlock; every other key is swallowed | `hb_input` (`hb_unlock.h`) |
| *(while asleep)* any key | wakes the screen; the key is swallowed | `hb_input` |
| `Ctrl+L` | bag lock: screen off, keys and touch ignored | shell |
| *(alert open)* `Enter` / `Esc` | dismiss | `hb_alert` |
| *(alert open)* `Ctrl+S` | snooze | `hb_alert` |
| `Alt+1` … `Alt+9` | switch to the app in that bar cell | shell |
| `Ctrl+Space` | open / close the menu bar | shell |
| `Esc` | back / cancel / close the menu or dialog | shell, dialog, app |
| `Ctrl+T` | toolbar on / off | shell |
| `Ctrl++` , `Ctrl+-` | zoom in / out | shell |
| `Alt++` , `Alt+-` | screen brightness up / down by 10 % (5–100 %), shown in a toast; saved after a second's rest — over a menu or dialog too | shell |
| `Ctrl+K` | pin the current app to the bar / move it to Extras | shell |
| `Alt+H` | the keyboard shortcut list: this app first, then everywhere, then every app — generated from the menus; also written to `Home/Documents/Keyboard shortcuts.md` at boot | shell |
| `Alt+P` | pause / resume whatever plays (Listen, a memo), with a toast | shell |
| `Alt+M` | quick voice memo: start, then stop and save (Record lists it); REC in the status line | wired by `main` (`setGlobalShortcut`, 2 of 4 used) |
| `Ctrl+Q` | capture: today's journal in Word, under a new time heading | wired by `main` (`setGlobalShortcut`) |

**Reserved, do not bind in an app:** `Ctrl+L`, `Ctrl+K`, `Ctrl+Q`, `Ctrl+T`,
`Ctrl++`, `Ctrl+-`, `Ctrl+Space`, `Alt+1`–`Alt+9`, `Alt++`, `Alt+-`, `Alt+H`, `Alt+P`, `Alt+M`. `Ctrl+U` may be bound in an
app (it only unlocks while locked).

**The exception:** with an SSH session on the screen every `Ctrl+letter` but
`Ctrl+L` goes to the host.

**Conventions an app should keep** (so the same key means the same thing):

| Key | Meaning everywhere it is used |
| :--- | :--- |
| `Ctrl+N` | new item |
| `Ctrl+X` | delete (asks when it destroys user data) — in Word: cut |
| `Enter` | open / edit the focused item |
| `Space` | tick / toggle / play-pause |
| `Ctrl+F` | find |
| `Ctrl+S` | save now (Word), sort (Files), sleep (System) |
| `Ctrl+.` | show / hide the secondary items (done items, hidden files) |
| `Tab` | move focus between panes |

## 2. Inside a dialog

| Key | Does |
| :--- | :--- |
| `Enter` | the default button (OK), or the focused action |
| `Esc` | cancel / close |
| `Tab`, `Up`, `Down` | next / previous field or action |
| `Left`, `Right` | step a choice, slider, date or time field |
| digits | the PIN field |

## 3. Per app

Plain keys are listed only where they are commands. `—` = menu or touch only.

### System (dashboard, Documents, Control panel)

| Command | Key |
| :--- | :--- |
| New note | `Ctrl+N` |
| Delete note | `Ctrl+X` |
| Documents | `Ctrl+D` |
| Browse files | `Ctrl+B` |
| Dashboard widgets | `Ctrl+E` |
| Control panel | `Ctrl+P` |
| Web access (Control panel page: Start / Stop, New code) | `Ctrl+W` |
| Web desk (the browser takes over until Stop) | `Ctrl+R` |
| Lock keys and screen | `Ctrl+L` (global) |
| Sleep (screen off) | `Ctrl+S` |
| Power off | `Ctrl+O` |
| Keyboard shortcuts | `Ctrl+H` (opens the same generated list as `Alt+H`) |
| Dashboard: move between widgets and rows | arrows |
| Dashboard: open / tick | `Enter` / `Space` |
| Widgets page: show-hide / move | `Space` / `Ctrl+Up`, `Ctrl+Down` |

### Agenda

| Command | Key |
| :--- | :--- |
| New entry / item | `Ctrl+N` |
| Edit | `Enter` |
| Delete | `Ctrl+X` |
| Tick an item | `Space` |
| Clear done items of this list | `Ctrl+E` |
| Week / Day / Month / Lists | `Ctrl+W` / `Ctrl+D` / `Ctrl+M` / `Ctrl+J` |
| Show done items | `Ctrl+.` |
| Today | `Ctrl+Y` |
| Go to date | `Ctrl+G` |
| Previous / next week, day or month | `Ctrl+Left` / `Ctrl+Right` |

### Time

| Command | Key |
| :--- | :--- |
| World clock / Alarms / Timers | `Ctrl+W` / `Ctrl+A` / `Ctrl+R` |
| Find a city | `Ctrl+F` (or type a letter on the map) |
| Set home city | `Ctrl+O` |
| Pin / unpin the city | `Ctrl+P` |
| Swap home and city | `Ctrl+E` |
| New alarm | `Ctrl+N` |
| Alarm: edit / on-off / delete | `Enter` / `Space` / `Ctrl+X` |
| Timers: start-pause / lap-reset-stop | `Enter` / `Space` |
| Timers: lengths | `Ctrl+O` |
| Map: move the city / leave the map | arrows / `Esc` |

### Word

| Command | Key |
| :--- | :--- |
| New document | `Ctrl+N` |
| Documents (close the document) | `Esc` |
| Save now | `Ctrl+S` |
| Today's journal | `Ctrl+Q` (global) |
| Undo / Redo | `Ctrl+Z` / `Ctrl+Y` |
| Cut / Copy / Paste | `Ctrl+X` / `Ctrl+C` / `Ctrl+V` |
| Select all | `Ctrl+A` |
| Extend the selection | `Alt+arrows` |
| Line start / line end | `Ctrl+Alt+Left` / `Ctrl+Alt+Right` |
| Page up / page down | `Ctrl+Alt+Up` / `Ctrl+Alt+Down` |
| Document start / end | `Ctrl+Up` / `Ctrl+Down` |
| Find / Find next / Replace all | `Ctrl+F` / `Ctrl+G` / `Ctrl+R` |
| Go to line | `Ctrl+J` |
| Body / Heading 1–3 | `Ctrl+0` / `Ctrl+1`–`Ctrl+3` |
| Bullet / Numbered | `Ctrl+8` / `Ctrl+9` |
| Checkbox / tick | `Ctrl+D` |
| Make to-do | `Alt+T` |
| Quote | — |
| Code block | `Alt+C` |
| Style list | `Alt+S` |
| Bold / Italic / Strikethrough / Code | `Ctrl+B` / `Ctrl+I` / `Ctrl+U` / `Ctrl+E` |
| Insert table / Add row / Add column | `Alt+I` / `Alt+R` / `Alt+K` |
| Delete row / Delete column | `Alt+D` / `Alt+X` |
| Next cell (in a table) | `Tab` |
| Outline | `Ctrl+O` |
| Formatting marks | `Ctrl+P` |
| Document / code mode | `Ctrl+M` |
| Word count | `Ctrl+W` |
| Documents list: sort | `Ctrl+S` |

### Files

| Command | Key |
| :--- | :--- |
| Open | `Enter` / `Right` |
| Open with | `Ctrl+O` |
| New folder | `Ctrl+N` |
| Rename | `Ctrl+R` |
| Move to | `Ctrl+M` |
| Delete | `Ctrl+X` |
| Details | `Ctrl+I` |
| Back | `Esc` / `Alt+Left` |
| Up a folder | `Backspace` / `Left` |
| Home | `Ctrl+H` |
| Places / list | `Tab` |
| Sort by name / date / size | `Ctrl+S` |
| Hidden files on / off | `Ctrl+.` |
| USB drive | `Ctrl+U` |
| Copy to / from the USB drive | `Ctrl+C` |
| Mark / unmark | `Space` |
| Stop copying | `Ctrl+E` |
| Eject the drive | `Ctrl+J` |

### Habits

| Command | Key |
| :--- | :--- |
| New habit | `Ctrl+N` |
| Edit | `Enter` |
| Tick today | `Space` |
| Delete | `Ctrl+X` / `Del` |

### Pictures

| Command | Key |
| :--- | :--- |
| Previous / next picture | `Ctrl+Left` / `Ctrl+Right` (also `Left` / `Right` when not zoomed; `PgUp` / `PgDn` on a USB keyboard) |
| Close | `Esc` |
| Zoom in / out / fit | `+` / `-` / `0` |
| Rotate right / left | `R` / `L` |
| Pan | arrows |
| Pause / play (GIF) | `Space` |

### Listen

| Command | Keys |
| :--- | :--- |
| Play / pause | `Space` |
| Open the folder / play the track | `Enter` |
| Back 15 s / forward 30 s | `Left` / `Right` |
| Previous / next track | `Ctrl+Left` / `Ctrl+Right` |
| Up a folder | `Backspace` |
| Go to what is playing | `Ctrl+G` |

### Feeds

| Command | Keys |
| :--- | :--- |
| Update all feeds (the only way they update) | `Ctrl+U` |
| Subscribe… | `Ctrl+N` |
| Feed: rename, unsubscribe… (`Ctrl+X` inside) | `Ctrl+E` |
| Open the item / choose the place | `Enter` |
| Places ↔ items | `Tab` |
| Mark read / unread | `Ctrl+M` |
| Mark all here read (asks) | `Ctrl+A` |
| Star / unstar | `Ctrl+S` |
| Article: scroll / page (at the end: next unread) | `Up` / `Down`, `Space` |
| Article: back / previous / next item / star (also the toolbar) | `Esc` / `Left` / `Right` / `Ctrl+S` (`Ctrl+Up`, `Ctrl+Down` too) |
| Article: back to the list | `Esc` |

### Calc

Digits, letters and signs type into the sum; `\` divides.

| Command | Key |
| :--- | :--- |
| Work it out (on an empty line: the last operation again) | `Enter` (`=`) |
| Change the sign | `Ctrl+S` |
| Clear the entry | `Esc` |
| Copy the answer | `Ctrl+C` |
| Earlier / later sum into the entry | `Ctrl+Up` / `Ctrl+Down` |
| Into the tape and back / put a sum's answer into the entry | `Up`, `Down` / `Enter` |
| Edit the selected sum | `Ctrl+E` |
| Clear the tape | `Ctrl+Del` |
| M+ / M− / M into the sum | `Ctrl+P` / `Ctrl+O` / `Ctrl+R` |
| Memories (in it: `Del` clears one) | `Ctrl+M` |
| Degrees / radians | `Ctrl+D` |
| Keypad on / off | `Ctrl+.` |

### IRC

| Command | Key |
| :--- | :--- |
| Send / a `/` command (`\` too) | `Enter` |
| Finish a nick; with nothing typed: to the people and back | `Tab` |
| A person: private chat, who is, mention, ignore | `Enter` in the people |
| Join a channel or chat with someone | `Ctrl+N` |
| Channel list | `Ctrl+F` |
| People shown / hidden | `Alt+U` |
| Topic | `Ctrl+I` |
| Previous / next conversation, next unread | `Ctrl+Up` / `Ctrl+Down`, `Ctrl+J` |
| A page up / down | `Ctrl+Alt+Up` / `Ctrl+Alt+Down` |
| Leave / close | `Ctrl+W` |
| Paste | `Ctrl+V` |
| Servers | `Ctrl+Alt+S` |
| Register this nick, confirm the code | `Ctrl+R` |
| Settings | `Ctrl+,` |

### Books

| Command | Key |
| :--- | :--- |
| Shelf: open | `Enter` |
| Next / previous page | `Right`, `Down`, `Space` / `Left`, `Up` |
| Next / previous chapter | `Ctrl+Right` / `Ctrl+Left` |
| Contents and bookmarks (in it: `Del` removes a bookmark) | `Ctrl+O` |
| Go to a percentage | `Ctrl+G` |
| Links on this page | `Enter` |
| Back to where I was | `Ctrl+Z` |
| Find / next match | `Ctrl+F` / `Ctrl+J` |
| Bookmark on / off | `Ctrl+D` |
| Quote (`Up` / `Down` choose, `Space` adds the next, `Enter` journal, `Ctrl+C` copy) | `Ctrl+E` |
| About this book | `Ctrl+I` |
| Back to the shelf | `Esc` |

### Sheet

Typing starts a new content for the cell; `=` or `+` starts a formula, `..`
is `:`, `\` divides.

| Command | Key |
| :--- | :--- |
| Edit the cell / done / leave it as it was | `Enter` / `Enter` (down), `Tab` (right) / `Esc` |
| Move / extend the selection / select all | arrows / `Ctrl+arrows` / `Ctrl+A` |
| Clear the cells | `Del` |
| New / open / save / save as | `Ctrl+N` / `Ctrl+O` / `Ctrl+S` / `Ctrl+Alt+S` |
| Cut / copy / paste, undo / redo | `Ctrl+X` / `Ctrl+C` / `Ctrl+V`, `Ctrl+Z` / `Ctrl+Y` |
| Fill down | `Ctrl+D` |
| Sum of the numbers above | `Alt+S` |
| Insert / delete rows | `Ctrl+I` / `Ctrl+Alt+I` |
| Insert / delete columns | `Ctrl+J` / `Ctrl+Alt+J` |
| Sort by this column / last first | `Ctrl+R` / `Ctrl+Alt+R` |
| Number format | `Ctrl+.` |
| Go to a cell | `Ctrl+G` |
| Column wider / narrower | `Alt+Right` / `Alt+Left` |
| Freeze the first row / column | `Ctrl+F` / `Ctrl+Alt+F` |

### Record

| Command | Key |
| :--- | :--- |
| Record / stop | `Ctrl+N` |
| Rename | `Ctrl+R` |
| Attach to the journal or one of today's entries / to-dos | `Ctrl+J` |
| Delete | `Del` |
| Play / pause | `Space` |
| Back / forward 5 s | `Left` / `Right` |
| Stop | `Esc` |

## 4. Free chords

`Ctrl` letters not used by any global: every letter except `K`, `L`, `Q`,
`T`. Per app, see its table. `Alt+letter` is nearly unused (Word: `Alt+T`,
`Alt+C`, `Alt+S`; Files: `Alt+Left`) and is the place to look when an app's
`Ctrl` letters run out.
