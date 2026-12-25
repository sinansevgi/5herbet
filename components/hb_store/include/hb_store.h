#pragma once

// hb_store — the file service on the SD card (PROJECT.md §7). Apps and domains
// never open files; they come through here.
//
// Every write is atomic in the LESSONS C17 sense: <path>.tmp, fsync, remove
// <path>, rename. (FatFs's f_rename and f_unlink end in sync_fs — ff.c — which
// is the directory fsync IDF's VFS cannot express.) recover() runs at boot
// over each data directory before any store loads. One mutex serialises all
// writes; callers run them off the UI task.

#include <cstddef>
#include <cstdint>
#include <memory>

#include "esp_err.h"
#include "hb_store_names.h"  // kRoot, kHome, the home folders, validName

namespace hb::store {

// Creates the home folders that are missing (never touches what is there).
esp_err_t prepareHome();

// Once, when Home has a partition of its own (hb::board::homeOnOwnPartition):
// copies partition 1's old /Home there, file by file — each to `.part`, size
// checked, then renamed; a file already in the new Home is never overwritten.
// The old copies stay on partition 1 (hidden under the mount) for the user to
// remove. A marker in kRoot records it, written only when every file copied,
// so a failed copy is retried at the next boot. Runs at boot, before the apps.
esp_err_t moveHomeOnce();

// True when the card is mounted (no card is a normal state: callers carry on
// without saving and say so).
bool available();

// Free space on the card, in bytes.
esp_err_t freeBytes(uint64_t *out);

// Creates the directory (and kRoot) if missing, then runs the recovery pass on
// it. `dir` is relative to kRoot, e.g. "net".
esp_err_t prepareDir(const char *dir);

struct FreeDeleter {
    void operator()(char *p) const;
};
using Buffer = std::unique_ptr<char, FreeDeleter>;

// Reads a whole file (PSRAM, NUL-terminated). ESP_ERR_NOT_FOUND when absent.
// `maxLen` guards against a runaway file.
esp_err_t readAll(const char *path, Buffer *out, size_t *len, size_t maxLen = 256 * 1024);

// Atomic replace of `path` with `data`.
esp_err_t writeAtomic(const char *path, const void *data, size_t len);

// Adds to the end of `path`, made when absent: for logs, never rewritten. A
// power cut can lose the end of what was being added, nothing before it.
esp_err_t append(const char *path, const void *data, size_t len);

// A malformed file is kept for the user: renamed to <path>.bad-<utc>
// (PROJECT.md §7). Never deleted.
esp_err_t quarantine(const char *path, int64_t utc);

// Removes a file (ESP_ERR_NOT_FOUND when absent).
esp_err_t removeFile(const char *path);
bool exists(const char *path);
// A file kept open for reads at any offset (a map: docs/apps/map.md). One
// owner task at a time; close it before the card may go.
struct ReadFile;
ReadFile *openRead(const char *path, uint64_t *size);  // null: absent or no card
esp_err_t readAt(ReadFile *f, uint64_t offset, void *buf, size_t len);
void closeRead(ReadFile *f);

// A file written in pieces (Web access uploads, docs/apps/web.md R3): the
// bytes go to <path>.tmp (truncated if a stale one is there); commitWrite()
// fsyncs, and only then does the file take its name. The store's mutex is
// held for the commit only, so the other stores keep saving during a long
// upload. One owner task per WriteFile.
struct WriteFile;
WriteFile *openWrite(const char *path);  // null: no card, or the .tmp cannot be made
esp_err_t writeChunk(WriteFile *f, const void *data, size_t len);
// Closes and renames. `replace`: an existing file of that name is removed
// first; without it ESP_ERR_INVALID_STATE (and the .tmp is removed). The
// WriteFile is freed whatever the result; on failure the .tmp is removed.
esp_err_t commitWrite(WriteFile *f, bool replace);
void abortWrite(WriteFile *f);  // closes, removes the .tmp, frees

// One directory entry (listDir, statPath). `name` is valid during the call.
struct DirEntry {
    const char *name;
    bool dir;
    uint32_t size;   // bytes; 0 for a directory
    int64_t mtime;   // UTC seconds; 0 if unknown
};
using DirFn = void (*)(const DirEntry &e, void *ctx);

// Calls `fn` for each entry of the absolute directory `path` (not "." / "..",
// not "*.tmp"), in the card's order. ESP_ERR_NOT_FOUND when absent.
esp_err_t listDir(const char *path, DirFn fn, void *ctx);
// The entry at an absolute path; `name` points into `path`.
esp_err_t statPath(const char *path, DirEntry *out);
// mkdir -p for an absolute path under the card.
esp_err_t makeDirs(const char *path);
// Renames or moves a file or folder (absolute paths). ESP_ERR_INVALID_STATE
// when `to` exists (FATFS cannot replace; nothing is overwritten), ESP_ERR_NOT_FOUND
// when `from` is gone.
esp_err_t renamePath(const char *from, const char *to);
// Removes an empty folder (ESP_ERR_INVALID_STATE when it is not empty).
esp_err_t removeDir(const char *path);

// A plain, NON-atomic write: for self-tests that stage what a power cut leaves
// behind (a stray .tmp). Nothing else may use it.
esp_err_t writeUnsafeForTest(const char *path, const void *data, size_t len);

}  // namespace hb::store
