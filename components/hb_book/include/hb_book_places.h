// hb_book_places — books.json: which books, where in them, bookmarks
// (docs/apps/books.md §6). Pure, on a cJSON document; fields it does not know
// are kept.
#pragma once

#include <cstdint>
#include <string_view>

#include "hb_json.h"

namespace hb::book::places {

constexpr int kSchema = 1;
constexpr int kMaxBooks = 300;
constexpr int kMaxMarks = 100;  // in one book

struct Place {
    int chapter = 0;
    uint32_t offset = 0;
    int permille = 0;
};

// A document to work on: `doc` when it is ours, a fresh one when null. Null
// when it was written by newer firmware (leave the file alone).
hb::json::Doc adopt(hb::json::Doc doc);

// The key of a book: its identifier and title (a renamed file keeps its
// place); without either, the file's name. 16 hex digits.
void keyOf(std::string_view id, std::string_view title, std::string_view file, char out[17]);

cJSON *byKey(cJSON *root, const char *key);              // null when absent
cJSON *byFile(cJSON *root, const char *path, int64_t size);  // the same file as last time

// Adds the book or updates what is known of it; keeps its place and marks.
// Drops the least worth keeping beyond kMaxBooks: never read first, then the
// longest unread, those with bookmarks last. Never drops the one given.
cJSON *put(cJSON *root, const char *key, const char *path, int64_t size, const char *title, const char *author);

Place place(const cJSON *book);
int64_t readUtc(const cJSON *book);  // 0: never
void setPlace(cJSON *book, const Place &p, int64_t nowUtc);  // now 0 (clock not set) keeps the time

int markCount(const cJSON *book);
bool markAt(const cJSON *book, int i, Place *p, const char **text);
// On the page [from, to) of a chapter: the first mark's index, or -1.
int markOn(const cJSON *book, int chapter, uint32_t from, uint32_t to);
bool addMark(cJSON *book, const Place &p, const char *text);  // in reading order; false when full
void removeMark(cJSON *book, int i);

}  // namespace hb::book::places
