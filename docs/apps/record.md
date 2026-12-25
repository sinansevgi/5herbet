# Record — spec (M9, first half)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware, including attaching to Agenda items (DECISIONS 2026-12-20). |
| **Code** | `components/hb_app_record/`, service `components/hb_audio/` |
| **Logic (pure, host-tested)** | `hb_sound` (WAV, filters, resampler, ring) |
| **Tests** | `tests/test_sound.cpp` |
| **Decisions** | DECISIONS 2026-10-26 "M9 decisions", "Record as built" |

Voice memos with the built-in microphones, as the Series 5 had (PROJECT.md
§6.6; DECISIONS 2026-10-26 "M9"). Record, list, play, rename, delete, and
attach a memo to today's journal or an Agenda entry. Lives in Extras;
`/sd/Home/Recordings` is its place in Files. Record is built before Listen:
it brings up the audio pipeline (capture, the output service, tones mixed
into the stream) that Listen then reuses.

## Files

- `/sd/Home/Recordings/YYYY-MM-DD HH-MM.wav` — the local start time (`-`
  for `:`, which FAT refuses); a second memo in the same minute gets
  ` (2)`. Renaming is the user's; Record never relies on the name.
- **WAV, PCM 16-bit, mono, 16 kHz** (32 KB/s, ~1.9 MB a minute). Every
  program reads it; principle 5. IMA-ADPCM only if space ever runs short.
- Written as it is recorded, **not** through `hb_store::writeAtomic`: the
  file is new, it replaces nothing, and an interrupted recording is just a
  shorter one. The header is written first with the sizes at zero; samples
  go to the card in 1 s blocks; the sizes are patched and the file fsynced
  **every 4 s** and on stop, so a power cut loses at most the last 5 s.
  (Measured: a reset 8.6 s in kept 4.1 s with the first design, 2 s blocks
  and a 5 s patch — up to ~6 s lost; changed.)
- **Repair on open:** a WAV whose RIFF / data sizes disagree with the file's
  length (a cut during recording) is fixed in place when the list is built
  (sizes from the length, rounded down to whole samples), logged once.
- Opening `.wav` from Files plays it in Record (`hb_open` registry): PCM
  16-bit, mono or stereo, 8–48 kHz, resampled to the output. Anything else:
  "This WAV is compressed — not played here".

## Capture (LESSONS F30, F31)

- The codec stays at **48 kHz**, the ES7210's 4-slot TDM stream as the BSP
  opens it. The two microphones are the ES7210's MIC1 / MIC2 (schematic,
  M5Stack); which TDM slots carry them is **measured** before building on
  it (M1 measured a quiet room at ch1 −65…−73, ch2 −58, ch3 −63…−71, ch4
  silent) and recorded in HARDWARE.md.
- The two mic slots are **averaged** (uncorrelated noise drops ~3 dB), then
  **decimated 48 → 16 kHz** with a low-pass FIR (pure, host-tested: the
  pass band flat to 6 kHz, 8 kHz and above down ≥ 60 dB).
- Input gain: one fixed setting chosen by measurement (normal speech at
  arm's length peaks near −12 dBFS); no AGC in M9.
- **Two tasks while recording, none otherwise** (F31): a *capture* task
  reads 20 ms chunks from I2S, filters, and appends to a PSRAM ring (8 s);
  a *writer* task drains the ring to the card in 1 s (32 KB) blocks. An SD stall
  of seconds is absorbed by the ring; an overrun is counted and logged,
  never silent. Both are created on Record and deleted on Stop.
- Recording continues with the screen off and across app switches. Memory
  stays flat: the ring is the only per-recording buffer.
- **Limits:** 2 h per memo; refuses to start with < 64 MB free on the card
  and stops (saving) at 16 MB free; "No card" when there is none
  (principle 6).

## Playback and the output service

- A new machine service, **`hb_audio`**, owns the output from now on: one
  **stream** (a memo here, an episode in Listen) and **tones mixed into
  it** (F32). Alerts and alarms call `hb_audio` instead of writing to I2S
  themselves, so an alarm over a playing memo is heard, ducking it, and
  never fights a second writer. With nothing playing, a tone plays the way
  it does today.
- Output task only while something plays; deleted ~10 s after the last
  sample (F31). The stream comes through a PSRAM ring fed by its producer
  (Record's file reader, later Listen's decoder).
- Memos play **16 kHz → 48 kHz** (×3 interpolating FIR, pure), mono to both
  channels.
- Playback continues across app switches; Esc in Record stops it.

## The screen

```
┌──────────────────────────────────────────────────────────────┬──────────┐
│ Name                         Date            Length    Size  │ Record   │
│▸ 2026-10-26 10-42            26 Oct 10:42      1:23   2.6 MB │ Ctrl+N   │
│  Shopping ideas              25 Oct 18:05      0:41   1.3 MB │ Play     │
│  …                                                           │ Space    │
│                                                              │ Rename   │
│                                                              │ Ctrl+R   │
├──────────────────────────────────────────────────────────────┤ Attach…  │
│ ● Recording  0:12   ▮▮▮▮▮▮▮▯▯▯▯▯ −18 dB      Stop: Space/Esc  │ Ctrl+J   │
└──────────────────────────────────────────────────────────────┴──────────┘
```

- **List** of `/sd/Home/Recordings`, newest first; Enter / Space plays the
  selected memo, a tap selects, a second tap plays.
- **Record**: Ctrl+N (and the toolbar). The bottom strip shows elapsed time
  and a level bar (10 updates a second — a meter, not an animation).
  Space or Esc stops and saves; the new memo is selected.
- **Playing**: the strip shows position / length; Space pauses, Left /
  Right step 5 s, Esc stops.
- **Rename**: Ctrl+R, the shell's text dialog; refuses an existing name.
- **Delete**: the Delete key, asks (it is the user's file).
- **Attach…**: Ctrl+J — *Today's journal* (appends a line `Voice memo:
  [name, 1:23](<path>)` under a new time heading, through Word's journal
  links) or **one of today's entries or the to-dos due today** (DECISIONS
  2026-12-20: adds the path to the item's `files` array; Agenda's dialog
  lists it with Play). Unknown fields are kept by the schedule store, so
  older firmware keeps it.
- **A memo for an Agenda item** (`memoFor`, wired by main): Agenda's
  *Record memo* starts a memo that is **attached when it starts** (its path
  is known then), so however it is stopped — Alt+M, Record, the dialog — it
  stays attached. Play from Agenda opens the memo here (`openPath`).
- Every command in the menu with its shortcut (principle 4). Ctrl/Alt only
  (keyboard facts).

## Where things run

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| WAV header write/parse/repair maths, file names, the decimating and interpolating FIRs, mic-slot mixing, level (dBFS) | `hb_sound` (shared lib) | yes |
| I2S capture, the capture + writer tasks, the ring | `hb_audio` **service** | platform |
| The output: stream ring, tone mixing, the output task | `hb_audio` | platform |
| Codec bring-up, volume, gain | `hb_board` (as today) | platform |
| List, keys, strip, dialogs | `hb_app_record` | UI |
| Journal / Agenda attach | wired in `main` (no app includes another) | — |

## Tests

Host: WAV header round trip; repair of every cut point (header only, mid
sample, mid data); names with a collision; FIR responses (pass band,
stop band, DC gain 1, no clipping on a full-scale square wave); mixing
and level; ring overrun counting.
Hardware: the mic slots identified (a spoken word, a tone into each mic);
a 10 s memo recorded, copied back to the dev machine (`tab5d get`, added
with Record) and checked by ear and with a tool (rate, length, no gaps); a
30-minute memo with the screen off (no overruns logged, internal SRAM
flat); a power cut mid-recording (reset by the adapter) → the memo plays to
within 5 s of the cut; an alarm ringing over playback; playback across app
switches.

## Quick memo (DECISIONS 2026-12-19)

`Alt+M` from any app starts a memo without leaving the app (toast "Recording a
memo - Alt+M stops", **REC** in the status line); `Alt+M` again stops and saves
it to Recordings, where Record lists and plays it.
