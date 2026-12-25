#pragma once

// The Books worker: one task at idle priority with its stack in PSRAM, made
// when Books first needs it. It does everything slow (R9): the card, the
// unpacking, a chapter's text and pages, pictures, finding. The screen asks,
// and picks the results up from its own timer; nothing here touches LVGL.

#include <memory>

#include "books_store.h"
#include "hb_book_pages.h"
#include "hb_epub.h"

namespace hb::app::books::worker {

using namespace hb::book;

// Letter widths and line heights at one text size, measured by the screen.
struct Faces {
    // The letters the fonts may have (tools/gen-fonts.sh), as ranges.
    struct Range {
        uint32_t from, to;
    };
    static constexpr Range kRanges[] = {{0x20, 0x17F},     {0x2010, 0x203F}, {0x391, 0x3D6},   {0x2070, 0x209C},
                                        {0x20AC, 0x20AC},  {0x2102, 0x2135}, {0x2190, 0x22C5}, {0x2308, 0x230B},
                                        {0x2500, 0x25CF}, {0x2605, 0x2606}, {0x2660, 0x2666},
                                        {0x2713, 0x2717}, {0x27E8, 0x27E9}, {0xFFFD, 0xFFFD}};
    static constexpr int kSlots = [] {
        int n = 0;
        for (const Range &r : kRanges) n += (int)(r.to - r.from + 1);
        return n;
    }();
    int zoom = 0;
    Metrics m;  // ctx and advance are set by use()
    uint8_t adv[(int)Face::Count][kSlots];
    uint8_t missing[(int)Face::Count];
    bool have[kSlots];
    static int slot(uint32_t cp);           // -1: not one of ours
    static uint32_t codeOf(int slot);
    int advance(Face f, uint32_t cp) const
    {
        const int s = slot(cp);
        return s >= 0 && have[s] ? adv[(int)f][s] : missing[(int)f];
    }
};

struct Book {
    Epub epub;  // its zip is the worker's to read; the rest never changes
    Str path;
    int64_t size = 0;
    char key[17] = {};
};
using BookP = std::shared_ptr<Book>;

struct Loaded {
    BookP book;
    int chapter = 0;
    Error error = Error::None;
    std::shared_ptr<const Chapter> text;  // never null; empty on an error
    std::shared_ptr<const Faces> faces;
    PageStarts pages;
    struct Head {
        uint32_t at;
        int toc;
    };
    hb::json::Vec<Head> heads;  // the contents entries that begin in this chapter
    int tocBefore = -1;         // the last one before it
    bool missing = false;  // letters no font has
};
using LoadedP = std::shared_ptr<const Loaded>;

struct ShelfRow {
    Str path, title, author;
    int64_t readUtc = 0;
    int permille = 0;
    bool known = false;  // its title was read
    bool bad = false;    // not a book we can open: `author` says why
};
using Shelf = hb::json::Vec<ShelfRow>;

struct PictureWant {
    int picture;
    int w, h;
};
struct Bitmap {
    int chapter = 0, picture = 0;
    int w = 0, h = 0;
    uint16_t *px = nullptr;  // RGB565, w pixels a row
    Bitmap() = default;
    Bitmap(const Bitmap &) = delete;
    ~Bitmap();
};
using BitmapP = std::shared_ptr<const Bitmap>;

bool begin();

void scan();                    // the shelf
void open(const char *path);
// A chapter; `text` when it is only to be paged again. The newest wins.
void load(const BookP &b, int chapter, const std::shared_ptr<const Faces> &f, const std::shared_ptr<const Chapter> &text);
void ahead(const BookP &b, int chapter, const std::shared_ptr<const Faces> &f);  // when there is nothing else to do
void pictures(const LoadedP &l, const hb::json::Vec<PictureWant> &list, uint16_t bg);
void find(const BookP &b, const char *what, int chapter, uint32_t offset);
void stopFind();
void forget();  // drops every wish but the shelf

// Results; true once for each.
bool takeShelf(Shelf *out, bool *more);
bool takeBook(BookP *out, Error *error);
bool takeLoaded(LoadedP *out);  // from load() or ahead()
bool takeBitmap(BitmapP *out);
struct Found {
    bool found = false;
    int chapter = 0;
    uint32_t offset = 0, len = 0;
    bool wrapped = false;
};
bool takeFound(Found *out);
int findPercent();  // -1: not finding

}  // namespace hb::app::books::worker
