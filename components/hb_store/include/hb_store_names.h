#pragma once

// Where things live on the card, and the rules for the names people give
// them. Pure: no ESP-IDF (tests/ compiles names.cpp on the host). One home for
// these rules: Files, Word, Record and Web access all use them.

#include <cstddef>
#include <string_view>

namespace hb::store {

constexpr const char *kRoot = "/sd/5herbet";  // app data: the stores (Files shows it read-only)

// The user's own files, apart from app data (DECISIONS 2026-10-18 "Home
// folder"): Word documents, the journal, and the folders later apps read.
constexpr const char *kHome = "/sd/Home";
constexpr const char *kDocuments = "/sd/Home/Documents";
constexpr const char *kJournal = "/sd/Home/Journal";
constexpr const char *kPictures = "/sd/Home/Pictures";
constexpr const char *kMusic = "/sd/Home/Music";
constexpr const char *kMaps = "/sd/Home/Maps";      // the Map app's maps (docs/apps/map.md)
constexpr const char *kTracks = "/sd/Home/Tracks";  // the Map app's GPX tracks
constexpr const char *kSheets = "/sd/Home/Sheets";  // the Sheet app (docs/apps/sheet.md)
constexpr const char *kBooks = "/sd/Home/Books";
constexpr const char *kDownloads = "/sd/Home/Downloads";
constexpr const char *kRecordings = "/sd/Home/Recordings";  // Record's memos (M9)

// Every standard folder under kHome, made at boot by prepareHome().
constexpr const char *kHomeFolders[] = {kDocuments, kJournal, kPictures, kMusic, kBooks,
                                        kDownloads, kRecordings, kMaps, kTracks, kSheets};
constexpr size_t kHomeFolderCount = sizeof(kHomeFolders) / sizeof(kHomeFolders[0]);

// A name the card accepts and people can type: not empty, not "." / "..", no
// / \ : * ? " < > |, no control characters, no leading or trailing blank or
// trailing dot, at most 255 bytes (FAT long names).
bool validName(std::string_view name);

// "/sd", kHome and the standard folders (a trailing '/' ignored): apps rely
// on them, so they are never renamed, moved or deleted. Their contents are
// the user's.
bool homeFolder(std::string_view absPath);

}  // namespace hb::store
