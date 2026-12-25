#pragma once

// hb_app_record — Record: voice memos in /sd/Home/Recordings
// (docs/apps/record.md; M9). Record, list, play, rename, delete, attach.

#include "hb_shell.h"

namespace hb::app::record {

const hb::shell::App *app();
// Plays `path` (a WAV, from Files) and switches to Record.
void openPath(const char *path, bool readOnly);
// The quick memo (Alt+M, wired by main): from any app, starts a memo, or stops
// and saves the one recording; the app stays where it is (a toast says so).
void quickMemo();
// Starts a memo (as quickMemo does) and gives its path, for an Agenda item
// to attach it (DECISIONS 2026-12-20). False, with a toast, when it could not
// start — or when a memo is already recording.
bool startMemoFor(char *path, size_t len);
// Before Files renames, moves or deletes `path`: stop playing it.
void releasePath(const char *path);

// Where Attach… puts a memo (wired by main; no app includes another).
// Returns false when it could not.
struct AttachItem {
    char id[24];
    char title[96];
    char when[12];  // "14:00", "All day", "To-do"
};
struct AttachLinks {
    bool (*toJournal)(const char *line);
    // Today's entries and the to-dos due today (up to `max`).
    int (*todayItems)(AttachItem *out, int max);
    bool (*toItem)(const char *id, const char *path);
};
void setAttachLinks(const AttachLinks &links);

}  // namespace hb::app::record
