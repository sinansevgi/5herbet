# Design system — as built

How every screen is put together: geometry, colour, type, the shared widgets,
dialogs, focus, motion. The intent and the Psion references are in
[PROJECT.md §5](PROJECT.md#5-the-design-language--epoc-on-1280720); this page
is what the shell provides today and the rules a new screen must follow.

Code: `components/hb_shell/` (`hb_theme.h`, `hb_palette.h`, `hb_widgets.h`,
`hb_dialog.h`, `hb_focus.h`, `hb_shell.h`). Last checked: 2026-11-11.

---

## 1. Rules for any screen

1. **Colours come from roles.** Use the shared styles (§3.2) or
   `hb::theme::color(Role::…)`. `lv_color_hex()`, `lv_color_make()`,
   `lv_color_black()` and `lv_color_white()` in a screen are bugs.
2. **Fonts come from the type scale** (§4): `hb::theme::font(Font::…)`.
3. **Compose the shell's widgets**; do not restyle LVGL widgets by hand when a
   shared one exists.
4. **Keyboard complete and touch complete.** Every element reachable by touch
   has a key path, and the reverse. Focus is always visible.
5. **Every command shows its shortcut** — on the toolbar button, in the menu.
6. **Calm.** No full-screen animation. No colour for decoration. One accent
   per screen. No blinking.
7. **Small redraws.** An update invalidates its own rectangle. A clock ticks
   in its own rect; a key in Word redraws the changed lines.
8. **Empty is designed.** A view with no data shows one line saying what goes
   here and the key that adds it. No empty boxes.
9. **Normal states are not errors**: no card, no network, no keyboard, clock
   not set — each has a plain sentence, not a warning colour.
10. **ASCII text.** The built-in face has ASCII, `°`, `•` and the `LV_SYMBOL_*`
    glyphs; anything else draws as a box (LESSONS 59).

---

## 2. Geometry (1280 × 720 landscape)

```
┌────────────────────────────────────────────────────┬──────────────┐
│ menu bar overlays here (Ctrl+Space / tap the title) │ app title    │
│                                                     │ view title   │
│                 CONTENT  1088 × 624                 │ 4 commands   │
│                                                     │ clock        │
│                                                     │ status line  │
├─────────────────────────────────────────────────────┴──────────────┤
│ System │ up to 7 pinned apps │ Extras        APP BAR  1280 × 96    │
└────────────────────────────────────────────────────────────────────┘
```

| Constant (`hb_shell.h`) | Value |
| :--- | ---: |
| `kScreenW` × `kScreenH` | 1280 × 720 |
| `kAppBarH` | 96 |
| `kToolbarW` | 192 |
| `kContentW` × `kContentH` | 1088 × 624 (1280 × 624 with the toolbar hidden, `Ctrl+T`) |
| `kSlots` | 9 bar cells |
| `kToolCount` | 4 toolbar commands |

- **App bar:** cell 1 System, cells 2–8 the pinned apps in order, cell 9
  Extras. The current app's cell is the one `Accent` on the screen. `Alt+N`
  is the Nth cell. A long press opens pin / move.
- **Toolbar:** the app's name (tap = menu), the view's name in small type
  (`hb::shell::setViewTitle`), up to four commands each with icon, label and
  shortcut, the clock (tap = Time), and a status line: battery, Wi-Fi mark
  when connected. No separate status bar exists.
- **Content:** the app's own container, created once and kept.
- **Layers:** screen → `lv_layer_top()` (menu, dialog, alert panel) →
  `lv_layer_sys()` (sleep shield, bag-lock panel).
- **Toast:** `hb::shell::toast("…")`, one line at the bottom of the content
  for 3 s. For results and refusals, never for questions.

Minimum touch target: 48 px in the short dimension; list rows are 64 px.

---

## 3. Colour

### 3.1 Roles (`hb::palette::Role`)

| Role | Use |
| :--- | :--- |
| `Bg` | the LCD field: every screen's background |
| `BgRecessed` | wells: text fields, slider tracks, the bar's other cells |
| `BgRaised` | dialogs, menus, toolbar buttons |
| `Ink` | body text, lines, icons |
| `InkMuted` | secondary text: dates, details, hints |
| `InkFaint` | disabled, placeholders; the clock while the time is not trusted |
| `Rule` | frames and separators (2 px) |
| `SelectionBg` / `SelectionInk` | the focused row or item, inverse as on the Psion |
| `Accent` / `AccentInk` | exactly one thing per screen: the current app's bar cell |
| `Danger` | destructive actions, late items, an unwritable store |
| `Code1` / `Code2` | code mode only: keywords and types / strings and numbers |

### 3.2 Shared styles (`hb::theme`) — add with `lv_obj_add_style`

| Style | Gives |
| :--- | :--- |
| `field()` | `Bg` fill, `Ink` text, no border |
| `raised()` | `BgRaised` fill, 2 px `Rule` frame |
| `recessed()` | `BgRecessed` fill |
| `selected()` | `SelectionBg` fill + `SelectionInk` text — attach for `LV_STATE_FOCUSED` / `CHECKED` |
| `selectedInk()` | `SelectionInk` text only (muted text inside a selected row) |
| `accent()` | `Accent` fill, `AccentInk` text |
| `muted()` | `InkMuted` text |
| `rule()` | a 2 px `Rule` line or border |
| `inkFill()` | `Ink` fill (slider indicator and knob, checkbox fill) |
| `focusRing()` | `SelectionBg` outline for a focused control |

A theme change restyles these in place and LVGL refreshes once. A widget that
caches a colour compares `hb::theme::generation()`.

### 3.3 Themes (design values, `hb_shell/src/palette.cpp`)

| Role | Backlit (default) | Daylight | Night | Paper | Reyhan | Pastel | Slate | Contrast |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| Bg | `#3CC39A` | `#A3A58E` | `#06130F` | `#F4EFE4` | `#E8D2E4` | `#BDE3FF` | `#1B2127` | `#FFFFFF` |
| BgRecessed | `#3ABD95` | `#9FA189` | `#030B08` | `#E8E1D2` | `#F4B0BE` | `#FFC0DB` | `#141A1F` | `#F1F1F1` |
| BgRaised | `#55CFA8` | `#B2B49E` | `#09180F` | `#FBF8F1` | `#F8E8EE` | `#FFF0A0` | `#262E36` | `#FFFFFF` |
| Ink | `#021C15` | `#121309` | `#4FC898` | `#1A1814` | `#34122C` | `#221A4A` | `#E3E6E8` | `#000000` |
| InkMuted | `#084534` | `#353727` | `#3A9C78` | `#4E4A42` | `#5F3452` | `#473A78` | `#A9B2BA` | `#333333` |
| InkFaint | `#156048` | `#4C4E3B` | `#2D7D60` | `#857F72` | `#875A7B` | `#6A5CA6` | `#7A858F` | `#6B6B6B` |
| Rule | `#0E5A45` | `#4A4C3A` | `#2D7D60` | `#857E70` | `#86507A` | `#7A45CC` | `#75808A` | `#000000` |
| SelectionBg | `#03211A` | `#16170F` | `#4FC898` | `#1A1814` | `#8A1238` | `#5526B4` | `#E3E6E8` | `#000000` |
| SelectionInk | `#5ED6AE` | `#BFC1AA` | `#010A07` | `#F4EFE4` | `#FFF0F3` | `#FFFFFF` | `#14191E` | `#FFFFFF` |
| Accent | `#F07A2A` | `#A9440F` | `#C8762A` | `#B24A12` | `#E6B45C` | `#5CE0AE` | `#E08A3C` | `#FFD400` |
| AccentInk | `#1A0A00` | `#FFF6EC` | `#02100B` | `#FFFFFF` | `#2A1600` | `#06281C` | `#1A0D00` | `#000000` |
| Danger | `#7A0D0D` | `#6E0A0A` | `#E26A6A` | `#9E1B1B` | `#A01A0C` | `#B00F38` | `#FF8F85` | `#B00000` |
| Code1 | `#0B2470` | `#14215E` | `#8DB6F0` | `#1C3C8C` | `#2C5720` | `#12409C` | `#9CC7FF` | `#0000B0` |
| Code2 | `#5C1800` | `#561800` | `#E0A458` | `#8A3200` | `#743600` | `#7E3000` | `#F0BD7C` | `#7A2E00` |

**Contrast rules** (WCAG ratio; a host test, `tests/test_palette.cpp`, checks
every theme): body `Ink` 7:1 on every field; `InkMuted` 4.5:1; selection 7:1;
`Accent`, `Danger`, `Code1`, `Code2` 4.5:1; `Rule` and `InkFaint` 3:1. A new
role or a changed value must pass; add the pair to the test.

**Panel correction.** The ST7121 shows colours lighter and bluer than the
design values. Every colour passes through `hb::palette::correct()` (gains
R 100 / G 75 / B 63 %, gamma 1.0, saturation 110 %, black lift 4; Screen →
Colour). Contrast is checked on the design values. A screen capture shows the
corrected colours — what the firmware sends, not what the eye sees. Method:
[COLOUR-CORRECTION.md](COLOUR-CORRECTION.md).

---

## 4. Type

Built-in Montserrat, one weight, ASCII. Bold roles differ from regular only
by size. Each size falls back to the icon font of its size.

| `hb::theme::Font` | Size | Use |
| :--- | ---: | :--- |
| `Fine` | 18 | fine print, the status line, shortcut text |
| `Body` | 22 | body text |
| `BodyBold` | 22 | labels on the bar and toolbar |
| `Large` | 28 | zoomed body |
| `Title` | 28 | list titles |
| `Heading` | 36 | headings |
| `Hero` | 48 | the big number (time, countdown) |

- `hb::theme::bodyAtZoom(level)` gives body text at zoom 0–3 (`Ctrl+=`,
  `Ctrl+-`); a text-heavy view implements `onZoom`.
- Icons: `hb::theme::icons()` (28 px) with `LV_SYMBOL_*` and the glyphs in
  `hb_icons.h` (Font Awesome 5 Free Solid). A new icon is added through
  `tools/gen-fonts.sh`, with its licence in `assets/fonts/`.
- Running text (Word, Books) has bold and italic faces at 18, 22, 28 and 36 px
  and a monospace face at 18, 22 and 28 (`hb::theme::bold`, `italic`, `mono`).
- Greek, arrows, mathematics and box drawing come from DejaVu Sans Mono, last
  in every font's fallback (`hb_symbols_*`).

---

## 5. Widgets (`hb::widgets`)

| Widget | Call | Notes |
| :--- | :--- | :--- |
| Label | `label(parent, text, Font, muted)` | muted text turns `SelectionInk` inside a focused row |
| Plain container | `plainBox(parent)` | no style, not scrollable — the layout building block |
| Anything that scrolls | `hb::theme::scrollable(obj)` | a 6 px `InkMuted` bar at the right edge whenever there is more than fits; every scroll container calls it (our objects have LVGL's styles removed, its scrollbar with them) |
| Checkbox | `checkbox(parent, checked, size)` | a to-do / habit box; ink-filled when checked |
| List | `listCreate(parent, group, columns)`, `listAddRow(list, symbol, title, detail, meta, activate, user)`, `listSetZoom` | Psion rows: icon, bold title, muted detail, right-aligned meta. Arrows move, Enter or a tap activates |
| Icon grid | `gridCreate(parent, group, columns, cellW, cellH)`, `gridAdd(grid, symbol, label, activate, user)` | the Control panel and Extras |
| Analog clock | `clockCreate(parent, size)`, `clockSetZone(clock, posix)` | redraws its own rect once a second; faint while the clock is not trusted |
| Digital clock | `digitalClockCreate(parent, w, h)` | redraws once a minute |
| Binder spread | `binderCreate(parent, &left, &right)` | Agenda's two pages with rings in a 32 px gutter |

A widget that several apps would need is added here, not copied into an app.

---

## 6. Focus in 2-D views (`hb::focus::List`)

LVGL's focus groups are linear. Views with rows inside tiles, a week of days,
or a month grid keep their own list of focus stops:

```cpp
static hb::focus::List *s_focus;                 // created once, in PSRAM
s_focus->clear();
s_focus->add(obj, kKindRow, index, data);        // while building the view
s_focus->step(+1);                               // Down; step(dir, kinds) filters by kind
s_focus->activateCurrent();                      // Enter; a tap calls the same Activate
```

- The focused stop is drawn with `selected()`; a large cell (a month day)
  shows focus as a frame instead of a fill so its content stays readable.
- After a rebuild, restore focus with `find(kind, index, data)`; when the
  focused row vanished (a ticked to-do), focus stays in its group.
- `Esc` at the root view does nothing.

---

## 7. Dialogs (`hb::dialog`)

One dialog at a time, centred, framed (`raised()` with a solid offset shadow
in a theme role), a title, label / value rows, buttons at the bottom labelled
with their keys.

| Field | Call |
| :--- | :--- |
| Text / password | `addText(body, label, buf, size, password, …)` — opens the on-screen keyboard without a keyboard attached |
| Choice | `addChoice(body, label, options, count, selected, changed)` — Left / Right step |
| Slider | `addSlider(body, label, min, max, value, changed, step)` |
| Number | `addNumber(body, label, &value, min, max, unit, …)` |
| Date / time | `addDate(body, label, &date, changed)`, `addTime(body, label, &minutes, step, …)` |
| Weekdays | `addWeekdays(body, label, &mask, changed)` |
| Read-only line | `addInfo(body, label, value)` |
| Action row | `addAction(body, label, text, action, user)` |
| PIN | `addPin(body, buf, size)` |
| Bottom button | `addButton(text, action, user)` |

Rules:

- Widths in use: 600 (small question), 760 (settings page).
- `[Enter] OK` / `[Esc] Cancel`; a dialog with nothing to confirm has one
  `[Esc] Close`. A tap outside closes like Esc.
- A destructive action is its own dialog that names what is lost.
- Field storage is static or owned by the app — the dialog does not copy it.
- Clicks count from the touch screen only (an Enter key must not fire an
  action twice).
- No I/O in an action; it marks dirty and returns.

**The alert panel** (`hb::alert`) is not a dialog: it sits above dialogs and
the PIN lock, cannot be closed by a tap outside, wakes the screen, and queues.
`[Enter] Dismiss`, `[Ctrl+S] Snooze N min`. Only reminders, alarms and timers
use it.

**The bag-lock panel** sits on `lv_layer_sys()`: "Locked", one hint line, a
640 × 48 slider that moves only by its knob. It shows for 6 s after a touch or
the first `Ctrl+U`.

---

## 8. Motion and timing budget

| Budget | Value | Source |
| :--- | :--- | :--- |
| Full-screen redraw | ≈ 80 ms (so: never per frame) | measured, DECISIONS 2026-10-18 |
| One 1240 × 64 list row | ≈ 7 ms | measured |
| A key in the editor | ≤ 10 ms | Word spec |
| App switch | one screen swap, no animation | principle 2 |
| Wake to typing | < 2 s (measured 146 ms to the journal) | principle 2 |
| Rebuild of a view on a change | tens of ms; on the next LVGL pass after a user action | AGENTS.md §5 |

Allowed motion: the menu dropping (menu area only), clock hands (clock rect
only). Nothing else moves by itself.

---

## 9. Sound

Short and distinct: a two-note chime for reminders and pomodoro phases; a
repeating tone (bell, beeps, rising) for alarms and countdowns, at no less
than 30 % volume. Tones are mixed into a playing stream, never a second
writer. The speaker is never used for decoration; key click is off by
default.

---

## 10. Checklist for a new screen

- [ ] Uses `field()` on its root and shared styles everywhere; no raw colour.
- [ ] Fonts from the scale; text is ASCII.
- [ ] Every element reachable by key and by touch; focus visible on each.
- [ ] Toolbar: at most four commands, each with its shortcut.
- [ ] Every command in the menu, and in [SHORTCUTS.md](SHORTCUTS.md).
- [ ] Empty state, no-card state, clock-not-set state each have a sentence.
- [ ] Captured in Backlit and one dark theme (Night); nothing clipped, focus
      readable, checkboxes visible inside a focused row.
- [ ] Updates invalidate a small area; nothing redraws the screen on a timer.
- [ ] `mem` before and after 20 open/close cycles is flat.
