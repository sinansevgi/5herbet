#pragma once
// Files attached to an Agenda entry or to-do (DECISIONS 2026-12-20, record.md
// "Attach"): a `files` array of card paths in the item's JSON node, kept by
// every store version (unknown fields survive). Pure; host-tested
// (test_attach.cpp).

#include "cJSON.h"

namespace hb::time {

constexpr int kMaxFiles = 16;    // per item
constexpr int kMaxFilePath = 255;

// Adds `path` once. True when the item has it after the call; false for an
// empty or too-long path, a full list, a `files` that is not an array, or
// no memory.
bool attachFile(cJSON *node, const char *path);
// Removes every copy of `path`; true when one was there. An empty array is
// removed too, so an item with no files looks as it did before.
bool detachFile(cJSON *node, const char *path);
// The item's file paths; entries that are not strings are skipped.
int fileCount(const cJSON *node);
const char *fileAt(const cJSON *node, int i);  // nullptr past the end

}  // namespace hb::time
