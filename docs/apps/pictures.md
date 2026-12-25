# Pictures — spec (M8)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware. |
| **Code** | `components/hb_app_pictures/`, service `components/hb_imaging/` |
| **Logic (pure, host-tested)** | `hb_image` (sniffing, headers, EXIF, decode plan, BMP, view maths) |
| **Tests** | `tests/test_image.cpp` |
| **Decisions** | DECISIONS 2026-10-18 "M8 Pictures", "Pictures as built"; 2026-10-26 "M8 gaps closed" |

A basic image viewer (DECISIONS 2026-10-18 "M8 Pictures"). It opens what
Files hands it (`hb_open`) and nothing more: fit, zoom, pan, rotate, the
previous / next picture in the folder, animated GIFs. No editing, no albums,
no slideshow. Lives in Extras; `/sd/Home/Pictures` is its place in Files.

## Formats

| Format | Decoder | Rule |
| :--- | :--- | :--- |
| **JPEG** (baseline) | the P4's **hardware decoder** (IDF `esp_driver_jpeg`) | the main format; fast |
| JPEG too large for the hardware path | **tjpgd** (LVGL's copy) at 1/2, 1/4 or 1/8 | software, slower; a "Shrinking…" note |
| JPEG, progressive | none (neither decoder can) | "Progressive JPEG — save it as baseline" |
| **PNG** | **lodepng** (LVGL's copy), decoder only | up to ~2 MP (1920×1080); larger: "save it as JPEG" |
| **BMP** | our own (pure, host-tested): 24/32-bit uncompressed, 8-bit palette | RLE-compressed BMP refused |
| **GIF** | **gifdec** (LVGL's `lv_gif`) | animated when small enough, else its first frame |
| WebP, HEIC, SVG, TIFF | — | "No app opens this kind yet" (Files, hb_open) |

The format is decided by the file's **first bytes**, not its name (a `.jpg`
that is a PNG still opens). Headers (size, progressive, frames) are read
before any big allocation.

## Limits (the guardrails — see also "Large files, every app" below)

| | Limit | Why |
| :--- | :--- | :--- |
| File size, any picture | 32 MB | read into PSRAM whole |
| JPEG, hardware path | ≤ 4 MP decoded (8 MB RGB565) | one buffer in PSRAM, room left for the rest |
| JPEG, larger | scaled by tjpgd to ≤ 4 MP; up to 64 MP source | a 12 MP phone photo (4000×3000) opens at 1/2, 2000×1500 |
| PNG | ≤ 2.1 MP | lodepng holds RGBA and the inflated rows at once (≈ 8 B/pixel): 1920×1080 peaks near 21 MB |
| BMP | ≤ 8 MP | the memory check usually decides first |
| GIF animated | ≤ 0.5 MP per frame (e.g. 800×600) | every frame decoded in software on the UI task |
| GIF still (first frame) | ≤ 2.1 MP | |
| Free PSRAM | the decode needs its buffers + 2 MB spare | checked against the largest free block before allocating; else "Not enough memory to open this picture" |

The decode plan (pure, host-tested) takes the format, the header's size and
these limits and answers: refuse (with the message), decode at scale 1, or
decode at 1/2 / 1/4 / 1/8.

**Advice shown in the spec and on refusal:** pictures copied to the device
open fastest as **baseline JPEG, at most about 2560 px on the long side**.

## Screen

```
┌──────────────────────────────── content 1088×624 ─────────────┬─ toolbar ─┐
│                                                               │ Pictures   │
│               the picture, fitted, on Bg                      │ photo.jpg  │
│                                                               │ ◀ Prev     │
│                                                               │ ▶ Next     │
│                                                               │ ⟲ Rotate   │
│                                                               │ ⊕ Zoom     │
├───────────────────────────────────────────────────────────────┤           │
│ photo.jpg   3000×2250 (shown 1/2)   2.1 MB   4 of 17   100 %  │  clock    │
└───────────────────────────────────────────────────────────────┴───────────┘
```

- Opens **fitted** (the whole picture visible, never enlarged past 100 %
  when small: a small picture shows at 100 % centred).
- **Zoom** steps: fit, 25, 50, 100, 200, 400 % (of the decoded picture).
  Keys Ctrl+= / Ctrl+- (the shell's zoom keys), `+` / `-`, a double tap
  toggles fit ↔ 100 % at the tap. 0 = fit.
- **Pan** when larger than the view: arrows (a tenth of the view per press),
  a drag. At fit, Left / Right go to the previous / next picture.
- Opens **upright**: a JPEG's EXIF orientation (phone photos) is the starting
  rotation; the mirrored orientations get their rotation only.
- **Rotate** left / right by 90° (Ctrl+L / Ctrl+R): the view only — the file
  is never changed.
- **Previous / next**: PageUp / PageDown (and Left / Right at fit): the
  pictures of the same folder, by name.
- Esc closes the picture and returns to where it was opened from (Files).
- Status strip: name, pixel size (and the scale it was decoded at), file
  size, position in the folder, zoom.

## How it draws (performance)

- The decoded picture is one RGB565 buffer in PSRAM.
- What the screen shows is made by **one PPA operation** (scale + rotate +
  crop of only the visible part) into a view-sized buffer, drawn as one
  image. Pan, zoom and rotate redo that operation — no software transform.
  Pictures larger than the screen also get a half (and quarter) copy, made
  once by the PPA, which views below 50 % read. Budget: < 30 ms per step plus
  the one redraw — **measured 23–28 ms** at fit and below 100 %, 36 ms at
  100 % turned (DECISIONS 2026-10-26).
- Animated GIFs use LVGL's `lv_gif` as they are (no zoom or rotate while
  animating; Space pauses and allows them on the current frame).

## Where things run

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| Format sniffing, header parsing (JPEG SOF / progressive, PNG IHDR, GIF screen, BMP header) | `hb_image` (domain) | yes |
| The decode plan (limits, scale) | `hb_image` | yes |
| BMP decoding | `hb_image` | yes |
| View math: fit, zoom steps, pan clamping, rotation, the PPA crop rectangle | `hb_image` | yes |
| Folder neighbours (previous / next by name, pictures only) | `hb_image` | yes |
| Reading the file, decoding (hardware JPEG, tjpgd, lodepng, gifdec), PPA | `hb_imaging` **service** | platform |
| The decode **worker**: a task created per decode, deleted after (an internal-SRAM purchase only while decoding, LESSONS E29) | `hb_imaging` | platform |
| Screen, keys, toolbar, status | `hb_app_pictures` | UI |

The app never touches the decoder or the PPA: it asks `hb_imaging` for a
decode (with a callback) and a view (`transform`). The service knows nothing
of the app.

## Large files, every app (DECISIONS 2026-10-18 "guardrails")

`hb_open` carries a per-kind **file-size limit**, checked by Files before a
handler is called ("Too large to open: 41 MB — pictures up to 32 MB"):
Text/Document 4 MB (Word: editable up to 512 KB, read-only above), Picture
32 MB, Book 64 MB, Music and Video none (streamed). Each app still checks its
own content limits (pixels, memory) after reading the header.

## Tests

Host: sniffing each format (and a misnamed one), header parsing (baseline vs
progressive JPEG, PNG, GIF, BMP variants, truncated files), the decode plan
at every limit edge, BMP decoding (24/32/8-bit, bottom-up / top-down,
padding), view math (fit, steps, pan clamps, rotation swaps width/height,
the PPA rectangle), neighbours.
Hardware: one picture of each format captured; a 12 MP phone JPEG (scaled
path) timed; a 4 MP JPEG timed (hardware path); an animated GIF; zoom/pan/
rotate step time measured; internal SRAM before / during / after a decode.
