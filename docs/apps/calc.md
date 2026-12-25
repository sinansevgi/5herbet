# Calc — spec (M12)

A scientific calculator with a paper tape: type a sum the way it is
written, see the answer, scroll back through what was worked out.

| | |
| :--- | :--- |
| **Status** | Built 2026-12-23; logic host-tested; **ran on hardware** 2026-12-24 |
| **Code** | `components/hb_app_calc/` (`calc.cpp` the app and its file, `calc_tape.cpp` the logic) |
| **Logic (pure, host-tested)** | `hb_expr` `hb_expr.h` (shared with Sheet), `hb_calc_tape.h` |
| **Tests** | `tests/test_expr.cpp`, `tests/test_calc.cpp` |
| **Decisions** | PROJECT.md §6.7; DECISIONS 2026-12-19 "The path after M9", 2026-12-23 "Calc, as built" |

## 1. Purpose

Working something out on the spot: a bill split, a distance, a unit price, a
percentage, a quick trig or log. The tape keeps the last sums so a number can
be picked up again or checked later; it serves *thinking*.

It deliberately does **not**: do algebra, plot graphs, convert currencies
(no network rates), program, or keep more than one tape. Unit conversion and
date arithmetic are open (§9 D4, D5).

## 2. Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| Tokeniser, parser, evaluator, number formatting | `hb_expr` `hb_expr.h` (a shared pure lib, beside `hb_json`) | yes |
| The tape: entries, memories, `ans`, keep rule, file text | `hb_app_calc` `hb_calc_tape.h` | yes |
| The view, the keypad, dialogs | `hb_app_calc` | UI |
| The tape file | through `hb_store` (`/sd/5herbet/calc/tape.json`) | platform |

`hb_expr` has no LVGL, no files, no `esp_*`. It evaluates in `double`
(software on the P4: a sum is microseconds, nothing to optimise). Sheet
(docs/apps/sheet.md) calls the same evaluator with a callback for cell
references, so there is one parser.

## 3. Views

One view, 1088 × 624:

```
┌───────────────────────────────────────────────┬───────────────────────┐
│ tape (scrolls, newest at the bottom)          │ keypad (touch)        │
│   12.5 * 4                        =      50   │  7  8  9  ÷  (  )     │
│   ans * 1.18                      =      59   │  4  5  6  ×  ^  √     │
│   sqrt(2)                         = 1.414214  │  1  2  3  −  %  π     │
│ ─────────────────────────────────────────────  │  0  .  ±  +  ans  =  │
│ > 59 / 3_                                     │ sin cos tan ln log e  │
│   = 19.6666667 (as you type)                  │ M+ M− MR  AC  ⌫  Deg  │
└───────────────────────────────────────────────┴───────────────────────┘
 status: Deg · M = 59 · 14 on the tape
```

- **Entry line** (bottom of the tape): the expression being typed, with the
  answer shown below it as you type ("= 19.6666667"), or the problem in
  `InkMuted` ("needs a closing bracket").
- **Tape**: one row per worked sum, the expression left and the answer right,
  aligned on the `=`. Focusable: Up / Down move into it; Enter on a row puts
  its **answer** into the entry line at the cursor; `Ctrl+E` puts its
  **expression** back to edit.
- **Keypad**: 36 touch keys, `Bg` / `Ink`, the `=` key in `Accent`. Hidden by
  `Ctrl+.` when the user wants a wider tape (decision D6; `Ctrl+K` is the
  shell's pin key).
- **Empty state**: "Type a sum and press Enter — 12.5 * 4, sqrt(2), 15% of 80".
- Toolbar: **Copy answer** (`Ctrl+C`), **Clear tape** (`Ctrl+Del`), **Deg/Rad**
  (`Ctrl+D`), **Memory** (`Ctrl+M`).

## 4. Keys and touch

Typed directly on the Tab5 Keyboard: digits, `. + - * ^ ( ) % !` and letters
for names. `/` and `=` need Sym, so: `\` also divides; Enter evaluates.

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| Edit | Evaluate | `Enter` (or `=` with Sym, or the `=` key) |
| Edit | Divide | `\` (shown as ÷; `/` with Sym also works) |
| Edit | Change the sign of the last number (the ± key) | `Ctrl+S` |
| Edit | Clear the entry | `Esc` (a second Esc with it empty: nothing) |
| Edit | Copy the answer (a shared clipboard, D8) | `Ctrl+C` |
| Edit | Previous / next sum into the entry | `Ctrl+Up` / `Ctrl+Down` |
| Tape | Answer of the focused row into the entry | `Enter` on a row |
| Tape | Expression of the focused row back to edit | `Ctrl+E` |
| Tape | Clear the tape (asks) | `Ctrl+Del` |
| Memory | M+ / M− / M into the sum / Memory dialog | `Ctrl+P` / `Ctrl+O` / `Ctrl+R` / `Ctrl+M` |
| Mode | Degrees / radians | `Ctrl+D` |
| View | Keypad on / off | `Ctrl+.` |

`Ctrl+L` is global (lock): a memory is cleared in the Memory dialog only.
`Ctrl+N` means "new" everywhere, so M− is `Ctrl+O`, beside `P`.

## 5. Dialogs

- **Memory** (`Ctrl+M`): M and the ten stores `m0`–`m9`, each with its value;
  Enter on one puts it into the entry; Del clears it; "Store the answer in…"
  and "Clear one…" (for touch) pick one.
- **Clear the tape?** yes / no.

## 6. Data

`/sd/5herbet/calc/tape.json` (`schema: 1`): the last 200 sums
(`expr`, `value`, `utc`), memories, `ans`, Deg/Rad. Written by the store's
flush hook on the `hb_alerts` task, woken at each change, never on the UI
task. No card: the tape lives for the session and the status line says "Not
kept: no card". A file from newer firmware is left alone, and said so.

## 7. Rules

- R1. Precedence, highest first: postfix `%` and `!`, then `^`
  (right-associative), then unary minus, then `* /` and `mod`, then `+ -`.
  So `-2^2 = -4` and `2^3^2 = 512`.
- R2. Implicit multiplication: `2π`, `3(4+1)`, `2sqrt(9)` = 6, `(1+2)(3+4)`.
- R3. Percent: `x%` alone is x/100; `a + b%` is a·(1 + b/100); `a − b%` is
  a·(1 − b/100); `a * b%` is a·b/100 (as a desk calculator does).
- R4. Functions: `sqrt cbrt abs round floor ceil sin cos tan asin acos atan
  sinh cosh tanh ln log log2 exp` and `n!` (whole n ≤ 170); constants `pi`
  (`π`), `e`, `ans`, `m0`–`m9`.
- R5. Trig in degrees by default; the mode is kept.
- R6. Answers show up to 10 significant digits, trailing zeros dropped;
  scientific form (`1.5e-12`) outside 1e-9 … 1e12; −0 shows as 0.
- R7. Errors are sentences, never "Error": "divide by zero", "needs a
  closing bracket", "unknown name: foo", "not a number (sqrt of −1)",
  "too large". Nothing is added to the tape on an error.
- R8. Enter on an empty entry repeats the last operation on `ans` (as a desk
  calculator's `=`): `ans * 1.18` again.
- R9. A sum starting with an operator uses `ans`: typing `* 2` means
  `ans * 2`.
  The minus key does the same; for a negative number after an answer use
  the ± key (`Ctrl+S`) or a bracket. With no answer yet, `-` is just a minus.
- R10. The tape keeps 200 sums; the oldest go first. The newest 20 are drawn;
  going up draws 20 more at a time.
- R11. `of` multiplies: `15% of 80`. `10%3` is refused with "use mod".
- R12. Implicit multiplication ranks as `*`: `6/2(1+2)` = 9.
- R13. A value put into the sum (a tape row, a memory) goes in brackets when
  negative, and after a `*` when a number stands before it.
- R14. What is only the rounding of a subtraction is 0: `0.1+0.2-0.3`.

## 8. Edge cases

No card (§6) · no keyboard: the keypad is the whole input, so no
on-screen keyboard is needed · very long expressions: the entry line
scrolls; 512 characters at most · huge or tiny numbers: R6, `inf` → "too
large" · the tape file damaged: renamed `.bad`, a new tape, a toast.

## 9. Decisions

The user, 2026-12-23 ("Build Calc", to the recommended answers): every
recommendation below is taken; D6's key became `Ctrl+.`.

| # | Question | Options | Recommendation | Needed by |
| :-: | :--- | :--- | :--- | :-: |
| D1 | Input style | (a) type the whole expression, answer live (as above) · (b) a classic button calculator (each operator applies at once) | (a): it suits the keyboard, and the tape shows what was done | step 1 |
| D2 | What `%` means | (a) percent, desk-calculator style (R3) · (b) modulo | (a); modulo as `mod` | step 1 |
| D3 | Memories | (a) one M (M+ M− MR) plus `m0`–`m9` · (b) only one M · (c) named variables (`rate = 1.18`) | (a); (c) is easy later | step 2 |
| D4 | Unit conversion (km↔mi, °C↔°F, kg↔lb…) | (a) not now · (b) a small "Convert" dialog | (a) | — |
| D5 | Date arithmetic ("days between", "+90 days") | (a) not in Calc · (b) in Calc | (a): it belongs to Agenda / Time | — |
| D6 | The touch keypad | (a) always shown · (b) shown, `Ctrl+K` hides it (kept) · (c) only without the keyboard | (b) | step 3 |
| D7 | Bar placement | (a) stays in Extras · (b) pinned slot | (a) | step 3 |
| D8 | Copying an answer into Word | (a) a shared one-text clipboard in `hb_shell`, which Word's editor also uses (today its clipboard is its own) · (b) no copy | (a): Sheet needs it too | step 4 |

## 10. Tests

Host: `expr_precedence` (R1), `expr_implicit_mult` (R2), `expr_percent` (R3),
`expr_functions_and_deg_rad` (R4, R5), `expr_format` (R6), `expr_errors`
(R7 sentences, nothing thrown), `calc_tape_repeat_and_ans` (R8, R9),
`calc_tape_keep_200` (R10), `calc_tape_file_roundtrip`.

Hardware: open from Extras, type `12.5*4` Enter, `\3` Enter (R9), Enter
(R8), the keypad by taps; capture; reboot → tape kept; 20 open / close cycles
flat; log clean.

## 11. Build order

| Step | Ends in |
| :-: | :--- |
| 1 | `hb_expr` + tests |
| 2 | Tape logic + file, tests |
| 3 | The view, keypad, keys; replaces the stub; on hardware |
| 4 | Memory dialog, copy to clipboard; record |
