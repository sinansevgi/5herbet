#pragma once

// hb_app_books — Books, an EPUB reader (docs/apps/books.md): the shelf, pages,
// contents, find, bookmarks, a passage into the journal. Never changes a book.

#include "hb_shell.h"

namespace hb::app::books {

const hb::shell::App *app();
// At boot, after the card is mounted and before hb::alerts::start().
void start();
// Files' open-with for .epub (hb_open.h).
void openPath(const char *path, bool readOnly);
// Before Files renames, moves or deletes `path`: let go of it.
void releasePath(const char *path);
// Where a quoted passage goes, wired in main (Word's journal): true when it
// was written and is on screen.
void setJournal(bool (*append)(const char *text));

}  // namespace hb::app::books
