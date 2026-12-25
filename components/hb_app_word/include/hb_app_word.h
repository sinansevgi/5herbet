#pragma once

// hb_app_word — Word: documents, the journal and quick capture
// (docs/apps/word.md; DECISIONS 2026-10-18 "M7 decisions"). Markdown files in
// /sd/5herbet/word/, any text file on the card in code mode.

#include "hb_shell.h"
#include "hb_tasks.h"

namespace hb::app::word {

const hb::shell::App *app();
// Registers the save hook on the alert daemon. Before the shell starts.
void init();
// Ctrl+Q from anywhere: today's journal, at its end under a time heading.
void capture();
// Opens a file (absolute path) in Word and switches to it; `readOnly` for a
// store's own file opened from Files.
void openPath(const char *path, bool readOnly = false);
// Before Files renames, moves or deletes `path` (a file or a folder): a
// document open in Word at or below it is saved and closed.
void releasePath(const char *path);

// A day's journal (Agenda's Day view, wired by main): up to `max` entries,
// 0 when there is none; and opening it — `newEntry` on today is Ctrl+Q.
int journalRead(int y, int m, int d, hb::word::JournalEntry *out, int max);
void journalOpen(int y, int m, int d, bool newEntry);
// Opens today's journal under a new time heading and writes `line` there
// (Record's Attach). False when the clock or the card is not there.
bool journalAppend(const char *line);

}  // namespace hb::app::word
