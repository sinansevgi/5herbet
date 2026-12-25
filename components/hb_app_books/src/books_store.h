#pragma once

// The places, platform half (docs/apps/books.md §6): books.json through
// hb_store; the rules are hb_book_places.h's. Any task; every file write runs
// in the hb_alerts flush hook.

#include <cstdint>

#include "hb_book_places.h"
#include "hb_zip.h"

namespace hb::app::books::store {

using hb::book::Str;
using hb::book::places::Place;

struct Known {
    char key[17] = {};
    Str file, title, author;
    int64_t size = 0;
    Place place;
    int64_t readUtc = 0;
    int marks = 0;
};
struct Mark {
    Place place;
    Str text;
};

void start();
bool available();  // false: no card
bool byFile(const char *path, int64_t size, Known *out);
bool byKey(const char *key, Known *out);
void remember(const char *key, const char *path, int64_t size, const char *title, const char *author);
// Books read before that lie outside `folder`.
void elsewhere(const char *folder, hb::json::Vec<Known> *out);
void setPlace(const char *key, const Place &p);
void marks(const char *key, hb::json::Vec<Mark> *out);
int markOn(const char *key, int chapter, uint32_t from, uint32_t to);
bool addMark(const char *key, const Place &p, const char *text);
void removeMark(const char *key, int i);
bool dirty();

}  // namespace hb::app::books::store
