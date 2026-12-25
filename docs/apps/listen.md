# Listen — spec (M9, second half)

| | |
| :--- | :--- |
| **Status** | **Being built (2026-12-19), Music first.** A stub app in Extras until then. Built on `hb_audio`; needs `esp_audio_codec ~2.5.0` added to the build (already approved, never bump). |
| **Code** | to be `components/hb_app_listen/`, a pure feed parser `hb_feed` |
| **Logic (pure, host-tested)** | to be written: MP3 frame index, RSS / Atom / OPML parser |
| **Tests** | to be written |
| **Decisions** | DECISIONS 2026-10-26 "M9 decisions"; 2026-11-10 (Gemini's Listen not carried) |

> **Podcasts and gpodder sync were dropped by the user on 2026-12-20**
> (DECISIONS "Podcasts dropped"). Listen is music only; the podcast parts of
> this spec (items 5–6 below, subscribing, downloads, `Podcasts/`, the
> Podcasts list) are kept for history and are not built.

Podcasts and a music folder (PROJECT.md §6.5; LESSONS §I, §F; DECISIONS
2026-10-26 "M9"). Built after Record, on the output service `hb_audio`
that Record brings up. On the app bar slot already reserved ("listen").

## Order of work (DECISIONS 2026-12-19, "Listen is for the units first")

1. **Music on the built-in speaker** (the fallback): the decoder on
   `hb_audio`, the frame index, the Music folder browser, play / pause /
   seek, playback over app switches and with the screen off, Alt+P anywhere.
2. **Quick voice memo** from any app by one shortcut (Record keeps them).
3. **Unit AudioPlayer** (`docs/units/audioplayer.md`): a separate *Unit*
   source at Music's top while it answers — its own card's tracks, played
   out of its own jack (the user's choice, 2026-12-19). Built and ran on
   hardware 2026-12-19.
4. **Unit Synth** (`docs/units/synth.md`): moved to an app of its own,
   Synth (`docs/apps/synth.md`, DECISIONS 2026-12-20).
5. ~~**Podcasts:** feeds, download, episodes, resume.~~ Dropped 2026-12-20.
6. ~~**Sync** with the user's gpodder-API server.~~ Dropped 2026-12-20.

## What it does

- **Podcasts:** subscribe by URL (typed) or by importing an OPML file from
  Files; refresh feeds; **download, then play** — never streaming (I49);
  resume where each episode stopped; mark played.
- **Music:** browse `/sd/Home/Music` by folder and play files in order.
  Never catalogued, never written to (the folder is the user's).
- Playback continues across app switches and with the screen off; an
  alarm or reminder is mixed over it (F32).
- **Sync** of played state and position with a gpodder-API server
  (oPodSync / Nextcloud, I52) — the last step of M9, after everything above
  works without it. Credentials in NVS.

## Formats (decoder: `esp_audio_codec ~2.5.0`, never bumped — LESSONS A)

| Format | Rule |
| :--- | :--- |
| **MP3** (MPEG-1/2 layer III, CBR or VBR, mono or stereo) | first; exact seek and resume through a **frame index** |
| AAC in M4A / ADTS | second, after MP3 works end to end |
| WAV (PCM 16-bit) | through Record's reader |
| Anything else | "This kind of audio is not played here" |

Every decoded rate is **resampled to 48 kHz** (44.1 → 48 is the common
case; F30 — a skipped resample plays 8.8 % sharp).

## Data

```
/sd/5herbet/listen/feeds.json      subscriptions (schema, url, title, etag, last refresh)
/sd/5herbet/listen/episodes.json   per episode: guid, feed, title, date, url, length,
                                   file, state (new / downloaded / played), position (s)
/sd/5herbet/listen/index/<id>.idx  MP3 frame index (a cache, rebuilt from the file)
/sd/Home/Podcasts/<feed>/<date> <title>.mp3   the episodes — the user's files
/sd/Home/Music/…                   the user's music
```

- JSON through `hb_store` (atomic, recovery, schema integers; unknown fields
  kept). Position saved on pause, on stop, and every 30 s while playing,
  through the background flush on the alert daemon (no file I/O on the UI).
- Episodes live under Home so they outlive the firmware and show in Files.
  Deleting a file in Files turns its episode back to *new*.
- Kept per feed: the newest 50 episodes in `episodes.json`; downloaded
  files are never removed by Listen without asking.

## Download (I49, I50)

- A **fetch worker** task, only while downloading (§4.3). One download at
  a time, queued; Wi-Fi off or no card: the queue waits, nothing fails
  loudly (principle 6).
- `esp_http_client` + the cert bundle; **redirects followed by hand**
  (up to 5); the body read in chunks straight to `<file>.part`; resumed
  with `Range` after a drop; renamed when complete.
- An early end is caught **two ways**: a short read, and the byte count
  against `Content-Length` (or the enclosure length).
- The **MP3 frame index is built while the file downloads** — a streaming
  scanner over the bytes as they arrive (pure, host-tested), written next to
  the download. Seek and resume then jump to the exact frame.
- Free space checked before a download (enclosure length + 16 MB).

## Feeds (I51)

- One RSS 2.0 / Atom parser, **our own**, in a shared lib below the domains
  (`hb_feed`, pure, host-tested) — used by Feeds in M10 too. IDF 5.5.5 has
  no XML parser component (checked: no `expat` under `$IDF_PATH/components`);
  this follows the ESP-IDF-first rule and is recorded in DECISIONS.
- All-or-nothing: a feed that fails to parse changes nothing. Unknown inline
  tags dropped, **their text kept** (`<title>Plain <b>bold</b> tail</title>`
  keeps "bold"). Entities: the five XML names, numeric references;
  case-sensitive except the five.
- Refresh: by command (Ctrl+F5 is unreachable — **Ctrl+U**, "Update"), and
  once a day when Wi-Fi is up; `ETag` / `If-Modified-Since` honoured.

## The screen

- Left: **Podcasts** (feeds, then a feed's episodes) and **Music** (folders).
- Right toolbar: Play/Pause (Space), Back 15 s (Left), Forward 30 s (Right),
  Download (Ctrl+D), Mark played (Ctrl+M), Subscribe… (Ctrl+N), Update
  (Ctrl+U).
- A one-line **now playing** strip: title, position / length, state. While
  anything plays, the shell's toolbar shows a small play mark and
  **Alt+P** pauses / resumes from any app (shown in Listen's menu).
- Esc leaves the app; playback goes on until paused.

## Where things run

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| RSS / Atom / OPML parsing, entities | `hb_feed` (shared lib) | yes |
| MP3 frame scanner and index, seek maths, resampler, episode model and state rules | `hb_listen` (domain) | yes |
| HTTP download, redirects, resume, the fetch worker | `hb_net` (service) | platform |
| Decoder task (`esp_audio_codec`), stream into `hb_audio`, output | `hb_audio` (service) | platform |
| Lists, keys, strip | `hb_app_listen` | UI |

## Tests

Host: feed fixtures (RSS, Atom, OPML, broken ones, inline tags, entities,
CDATA); the frame scanner over files cut at every byte of a header and fed
in odd-sized chunks; index → byte offset for a time and back; the episode
state rules; resampler (44.1 → 48: length and pitch on a sine).
Hardware: a real feed refreshed and an episode downloaded with a redirect
and a forced drop; seek accuracy against the index; resume after a reboot
within one frame; an hour of playback with the screen off (no underruns,
internal SRAM flat); an alarm over playback; Wi-Fi lost mid-download.
