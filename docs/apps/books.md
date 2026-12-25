# Books — spec (EPUB reader)

| | |
| :--- | :--- |
| **Status** | Built; ran on hardware 2026-12-25 (§10 says what has not been tried). Not yet used by a person. |
| **Code** | `components/hb_app_books/` (screens, worker, store); the book itself in `components/hb_book/` (shared pure lib) |
| **Logic (pure, host-tested)** | `hb_zip.h`, `hb_epub.h`, `hb_book_text.h`, `hb_book_pages.h`, `hb_book_places.h` |
| **Tests** | `tests/test_book.cpp` |
| **Decisions** | DECISIONS 2026-12-25 "Books"; §9 |

## 1. Purpose

Read a book from the card, offline, and keep a passage worth keeping. It
serves *thinking*: a passage goes into the journal with the book's name on it.
It is not a shop or a library manager, does not open copy-protected books, and
does not reproduce a publisher's layout or fonts.

## 2. Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| Zip: the index at the end of the file, entries stored or deflated. Reads through a function the caller gives; inflates with the chip's ROM `tinfl` on the device, zlib in host tests | `hb_book` `hb_zip.h` | yes |
| EPUB 2 and 3: container, title, author, language, reading order, contents (`nav` or `ncx`), copy protection | `hb_book` `hb_epub.h` | yes |
| Chapter XHTML → text with marks (paragraph, heading, bold, italic, quote, list, picture, link target) | `hb_book` `hb_book_text.h` | yes |
| Text → lines and pages; the width of a letter comes from the caller | `hb_book` `hb_book_pages.h` | yes |
| Places: which book, where in it, bookmarks; merge and limits | `hb_book` `hb_book_places.h` | yes |
| Reading the card, the chapter worker, views, keys | `hb_app_books` | platform / UI |

Used as they are: entities (`hb_feed` `decodeEntity`), pictures
(`hb_imaging`, which gains "decode from memory" beside "decode a file"),
`hb_open`, `hb_clipboard`, `hb_store`. The XML scanner inside `hb_feed` moves
to a header of its own for both to use; a second one is not written.
**No new library** (ESP-IDF checked: the ROM's `tinfl` inflates).

## 3. Views

**Shelf** (opens here when no book was being read):

```
+-----------------------------------------------------------------------+
| The title of the book                          Author            42 % |
| Another book                                   Author             new |
| …                                                                     |
+-----------------------------------------------------------------------+
  12 books in Home/Books
```

- Last read first, then by title. Titles and authors are read on the worker
  and remembered; until then the file name stands in.
- Empty: "Put .epub files in Home/Books — from the card, a USB drive or Web
  access."

**Page**:

```
+-----------------------------------------------------------------------+
|     Chapter title                                                     |
|                                                                       |
|     The text of the page, one column of about 65 letters a line at    |
|     the normal size, with bold, italic, headings, quotes, lists and   |
|     pictures.                                                         |
|                                                                       |
|  Part 3 of 40 · page 4 of 17                                      42 %   |
+-----------------------------------------------------------------------+
```

- Pages, not scrolling. The last line of a page is never cut.
- Tap the right two thirds: next page. Left third: previous. Swipes the same.
- Toolbar: **Contents**, **Find**, **Bookmark**, **Quote**.

## 4. Keys and touch

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| Book | Open (shelf) | `Enter` / tap |
| Book | Back to the shelf | `Esc` |
| Book | About this book… | `Ctrl+I` |
| Go | Next page | `Right`, `Down`, `Space` / tap |
| Go | Previous page | `Left`, `Up` / tap |
| Go | Next / previous chapter | `Ctrl+Right` / `Ctrl+Left` |
| Go | Contents and bookmarks… | `Ctrl+O` |
| Go | Go to a percentage… | `Ctrl+G` |
| Go | Back to where I was (after a jump) | `Ctrl+Z` |
| Find | Find… / next match | `Ctrl+F` / `Ctrl+J` |
| Passage | Bookmark this page, on / off | `Ctrl+D` |
| Passage | Quote… | `Ctrl+E` |
| View | Larger / smaller text | `Ctrl++` / `Ctrl+-` (global) |

**Quote** marks the first paragraph of the page. `Up` / `Down` choose another,
`Space` adds the next one, `Enter` puts it in today's journal, `Ctrl+C` copies
it, `Esc` leaves. By touch: tap a paragraph, then the toolbar's buttons.

None of these is a global key (SHORTCUTS.md §1, checked 2026-12-25).

## 5. Dialogs

- **Contents** — chapters, indented as in the book, then bookmarks; the
  current chapter is selected. `Enter` goes there, `Del` removes a bookmark.
- **Find** — one text field. Searches from here to the end, then from the
  start, on the worker; `Esc` stops it. Upper and lower case are the same,
  for Turkish letters too.
- **Go to** — a number, 0–100.
- **About** — title, author, language, file, size.

## 6. Data

```
/sd/Home/Books/*.epub          the user's files: read only, never written
/sd/5herbet/books/books.json   {schema:1, books:[{key, file, title, author,
                                chapter, offset, percent, readUtc,
                                marks:[{chapter, offset, text}]}]}
```

- `key`: the book's own identifier and title, so a renamed or moved file keeps
  its place.
- A place is a chapter and an offset in its text, not a page number: it
  survives a change of text size.
- Written through `hb_store` off the UI task: 5 s after the last page turn, on
  leaving the app, on sleep and before a power-off. At most 300 books; the
  longest unread goes first, one with bookmarks last.
- Books are not in Web desk's backup (large, and the user has the originals);
  the places are.
- Zoom is remembered as in the other apps.
- No card: "Books needs the card."

## 7. Rules

- R1. A broken or unsupported file gives one sentence and opens nothing.
- R2. No size, count or path in a file is trusted: every one has a limit, and
  an entry that inflates past its stated size stops there.
- R3. A copy-protected book is named as such: "This book is copy-protected."
  A book that only scrambles its fonts opens.
- R4. Changing the text size keeps the first word of the page on the screen.
- R5. Next then previous shows the same page.
- R6. Every letter of a chapter is on exactly one page.
- R7. A chapter that is not well-formed XML is still shown, read leniently.
- R8. Letters the fonts do not have show as a box, and the book says so once
  when it opens.
- R9. The UI task reads no file, inflates nothing and lays out nothing longer
  than one page.
- R10. Memory: one chapter, the next one when it is ready, and one page's
  pictures — all in PSRAM. Nothing is kept after leaving the app.
- R11. A reminder rings over a book as over any app.

## 8. Edge cases

| Case | What happens |
| :--- | :--- |
| No keyboard | everything by touch |
| Clock not set | order by title; `readUtc` stays 0 |
| Card pulled while reading | the loaded chapter stays readable; then "The card is gone" |
| A chapter over 4 MB of text | shown to there; the rest is left out |
| A file over 64 MB | refused from Files (`hb_open`), opened from the shelf: a book is read in parts |
| Bold or italic made by a style sheet | not seen: only `<b>`, `<i>`, `<em>`, `<strong>` and headings are |
| Circled digits (❶ ➊ ①) | written (1) |
| Letters with separate marks (i + dot) | joined; a mark with no such letter is left out |
| Zip64, encrypted zip | refused (R1) |
| Tables | rows as lines, cells separated by " · " |
| A picture that cannot be decoded | its description, or "[picture]" |
| Right-to-left, Chinese, Japanese | R8: not readable |
| Footnotes and links in the book | `Enter` on a page with links lists them; `Ctrl+Z` comes back |
| Links to the web | shown, not opened |
| `.fb2`, `.mobi`, `.azw3` | not opened |

## 9. Decisions (all as recommended, the user 2026-12-25)

| # | Question | Options | Recommendation | Needed by |
| :-: | :--- | :--- | :--- | :-: |
| D1 | Typeface | (a) the Tab5's own, with bold and italic extended to Turkish and European letters · (b) a serif book face as well: a font to download and more flash | (a); add (b) later if long reading asks for it | step 4 |
| D2 | Where a quote goes | (a) today's journal, or copied · (b) one note for each book | (a): it exists | step 6 |
| D3 | Bold and italic faces | move from Word to the shell, for both apps · a second copy in Books | move: one owner | step 4 |

## 10. Tests

Host: zip index (stored, deflated, cut short, wrong sizes, path tricks);
container and reading order (EPUB 2 and 3); contents from `nav` and `ncx`;
copy protection against font scrambling; marks from XHTML, well-formed and
not; R4–R6 over random text and every size; places (rename, limit, merge).
Test books are made by the test, not taken from anyone.

On hardware: open a small and a large book, time to the first page and to a
page turn; every view captured in Backlit and a dark theme; a book with many
pictures; 20 open / close cycles with memory back where it started; the place
after sleep, after a restart and after a power-off; a reminder over a page;
the log read whole.

**Measured** (2026-12-25): a 100 KB chapter read in 0.15 s and laid out in
0.06 s; one chapter of 3.6 MB in 5.5 s; a picture of 900 × 600 in 0.09 s. The
next chapter is ready before it is asked for. 20 open / close cycles: PSRAM
free the same to 1 KB, internal 208 KB as before. Worker stack: 3.7 of 16 KB.
The parser alone, on a PC, read 327 books of a real library with no error.

**Not tried on hardware yet:** a reminder over a page, sleep and power-off
while reading, the card pulled out, a real book.

## 11. Build order

| # | Step | Level |
| :-: | :--- | :--- |
| 1 | Zip and EPUB structure | host-tested |
| 2 | Chapter text with marks (XML scanner shared with Feeds) | host-tested |
| 3 | Pages and places | host-tested |
| 4 | App: shelf, page, contents, text size; faces with the wider letters | done |
| 5 | Pictures | done |
| 6 | Find, bookmarks, quote | done |
| 7 | Soak, SHORTCUTS, DECISIONS, README | done |
