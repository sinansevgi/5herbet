# Storage

| At the start | Files are kept |
| :--- | :--- |
| A card with a FAT file system | on the card (`/sd`) |
| No card, or one that cannot be read | in the Tab5's memory: partition `store`, 8 MB, mounted at `/sd` in the card's place |

- **Nothing is erased unasked.** Control panel > Storage > Prepare card asks,
  then restarts; the format happens only if the card still cannot be read at
  either speed.
- **Copy to the card** copies what the memory holds and skips every file the
  card already has. The originals stay in the memory.
- Both jobs run at the next start, before any file is open (`Key::CardJob`,
  cleared before the work begins).
- Moving or resizing `store` in `partitions.csv` loses what is in it.
- The firmware runs from PSRAM (`SPIRAM_XIP_FROM_PSRAM`), so ESP-IDF does not
  stop the caches while it writes flash.

**Status:** compiles. Not yet run on a Tab5: the first start without a card,
speed of saving, a power cut while saving, Prepare card, copying to a card.
