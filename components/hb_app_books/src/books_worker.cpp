#include "books_worker.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <new>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hb_image.h"
#include "hb_imaging.h"
#include "hb_store.h"
#include "miniz.h"

namespace hb::app::books::worker {

namespace {

const char *TAG = "books";
constexpr uint32_t kStack = 16 * 1024;  // PSRAM
constexpr size_t kMaxShelf = 200;

struct Wants {
    bool scan = false;
    bool open = false;
    Str openPath;
    bool load = false;
    BookP loadBook;
    int loadChapter = 0;
    std::shared_ptr<const Faces> loadFaces;
    std::shared_ptr<const Chapter> loadText;
    bool ahead = false;
    BookP aheadBook;
    int aheadChapter = 0;
    std::shared_ptr<const Faces> aheadFaces;
    LoadedP picFrom;
    hb::json::Vec<PictureWant> pics;
    uint16_t picBg = 0;
    bool find = false;  // a new search to start
    BookP findBook;
    Str findWhat;
    int findChapter = 0;
    uint32_t findOffset = 0;
};
struct Results {
    bool shelf = false, shelfMore = false;
    Shelf rows;
    bool book = false;
    BookP opened;
    Error openError = Error::None;
    hb::json::Vec<LoadedP> loaded;
    hb::json::Vec<BitmapP> bitmaps;
    bool found = false;
    Found where;
};

SemaphoreHandle_t s_mutex = nullptr, s_go = nullptr;
Wants *s_want = nullptr;
Results *s_res = nullptr;
// Bumped, under the lock with the wish itself, by whatever makes the work in
// hand pointless: it stops, and its result is dropped.
std::atomic<uint32_t> s_urgent{0};
std::atomic<int> s_findPercent{-1};
std::atomic<bool> s_finding{false};

struct Lock {
    Lock() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(s_mutex); }
};

template <typename T>
std::shared_ptr<T> make()
{
    return std::allocate_shared<T>(hb::json::Allocator<T>());  // PSRAM
}

size_t largestFree() { return heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM); }

// ---- a book's bytes ---------------------------------------------------------------------

// The file is open only while a job reads it, so that Files can move it and
// the card can go in between.
struct Reader {
    hb::store::ReadFile *f = nullptr;
    uint64_t size = 0;
    explicit Reader(const Str &path) { f = hb::store::openRead(path.c_str(), &size); }
    ~Reader()
    {
        if (f) hb::store::closeRead(f);
    }
};
hb::store::ReadFile *s_file = nullptr;  // the job's (worker only)

bool inflateRom(void *, const uint8_t *in, size_t inLen, uint8_t *out, size_t outLen, size_t *written)
{
    static tinfl_decompressor *d = nullptr;  // 11 KB: not on a stack
    if (!d) d = (tinfl_decompressor *)heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM);
    if (!d) return false;
    tinfl_init(d);
    size_t inSize = inLen, outSize = outLen;
    const tinfl_status st = tinfl_decompress(d, in, &inSize, out, out, &outSize, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    *written = outSize;
    return st == TINFL_STATUS_DONE || (st == TINFL_STATUS_HAS_MORE_OUTPUT && outSize == outLen);
}

Source source()
{
    Source s;
    s.read = [](void *, uint64_t off, void *buf, size_t n) {
        return s_file != nullptr && hb::store::readAt(s_file, off, buf, n) == ESP_OK;
    };
    s.inflate = inflateRom;
    s.largestFree = [](void *) { return largestFree(); };
    return s;
}

const char *baseName(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

BookP openBook(const Str &path, Error *error)
{
    Reader r(path);
    if (!r.f) {
        *error = Error::Read;
        return nullptr;
    }
    s_file = r.f;
    BookP b = make<Book>();
    b->path = path;
    b->size = (int64_t)r.size;
    *error = b->epub.open(source(), r.size);
    s_file = nullptr;
    if (*error != Error::None) return nullptr;
    const Epub &e = b->epub;
    places::keyOf({e.id.data(), e.id.size()}, {e.title.data(), e.title.size()}, baseName(path.c_str()), b->key);
    if (b->epub.title.empty()) {
        const char *n = baseName(path.c_str());
        const char *dot = strrchr(n, '.');
        b->epub.title.assign(n, dot ? (size_t)(dot - n) : strlen(n));
    }
    store::remember(b->key, path.c_str(), b->size, b->epub.title.c_str(), b->epub.author.c_str());
    return b;
}

// ---- a chapter --------------------------------------------------------------------------

bool interrupted(void *seen) { return s_urgent.load() != *(const uint32_t *)seen; }

int advance(void *ctx, Face f, uint32_t cp) { return ((const Faces *)ctx)->advance(f, cp); }

Metrics use(const Faces &f)
{
    Metrics m = f.m;
    m.ctx = (void *)&f;
    m.advance = advance;
    return m;
}

Str chapterFile(const Book &b, int chapter)
{
    const std::string_view n = b.epub.zip.name((size_t)b.epub.spine[(size_t)chapter].entry);
    return Str(n.data(), n.size());
}

int entryOf(const Book &b, int chapter, const Str &href)
{
    const Str from = chapterFile(b, chapter);
    const Str path = resolve({from.data(), from.size()}, {href.data(), href.size()}, nullptr);
    return path.empty() ? -1 : b.epub.zip.find({path.data(), path.size()});
}

// The size a picture will have, from its first bytes.
void measurePicture(const Book &b, int chapter, Picture &p)
{
    const int e = entryOf(b, chapter, p.href);
    if (e < 0) return;
    Bytes buf;
    for (const size_t want : {(size_t)4096, (size_t)65536, (size_t)1048576}) {
        if (b.epub.zip.readStart(e, want, buf) != Error::None) return;
        if (hb::image::sniff(buf.data(), buf.size()) == hb::image::Format::Gif && buf.size() >= 10) {
            p.w = buf[6] | buf[7] << 8;
            p.h = buf[8] | buf[9] << 8;
            return;
        }
        hb::image::Header h;
        if (hb::image::readHeader(buf.data(), buf.size(), &h)) {
            if (h.format != hb::image::Format::Webp && !h.unsupported) {
                p.w = (int32_t)h.w;
                p.h = (int32_t)h.h;
            }
            return;
        }
        if (buf.size() < want) return;
    }
}

std::shared_ptr<const Chapter> readChapter(const Book &b, int chapter, bool withPictures, Error *error)
{
    std::shared_ptr<Chapter> c = make<Chapter>();
    *error = Error::None;
    Reader r(b.path);
    if (!r.f) {
        *error = Error::Read;
        return c;
    }
    s_file = r.f;
    Bytes raw;
    *error = b.epub.zip.read(b.epub.spine[(size_t)chapter].entry, Epub::kMaxPart, raw);
    if (*error == Error::None) {
        // Room for the text and for its marks at their most (hb_book_text.h).
        const size_t marks = std::min<size_t>(raw.size() * 4, 8 * 1024 * 1024);
        if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < raw.size() + marks + 1024 * 1024 ||
            largestFree() < raw.size() + 256 * 1024)
            *error = Error::NoMemory;
        else
            *error = c->parse(raw.data(), raw.size());
    }
    raw = Bytes();
    if (*error == Error::None && withPictures)
        for (Picture &p : c->pictures) measurePicture(b, chapter, p);
    s_file = nullptr;
    return c;
}

// Null when something more urgent came in.
LoadedP loadChapter(const BookP &b, int chapter, const std::shared_ptr<const Faces> &faces,
                    std::shared_ptr<const Chapter> text, uint32_t seen)
{
    const int64_t t0 = esp_timer_get_time();
    const size_t before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    std::shared_ptr<Loaded> l = make<Loaded>();
    l->book = b;
    l->chapter = chapter;
    l->faces = faces;
    l->text = text ? text : readChapter(*b, chapter, true, &l->error);
    // Where the contents entries of this chapter begin in it.
    const auto &toc = b->epub.toc;
    for (size_t i = 0; i < toc.size(); ++i) {
        const TocItem &t = toc[i];
        if (t.chapter < 0 || t.chapter > chapter) continue;
        if (t.chapter < chapter) {
            if (l->tocBefore < 0 || t.chapter >= toc[(size_t)l->tocBefore].chapter) l->tocBefore = (int)i;
        } else {
            if (interrupted(&seen)) return nullptr;
            l->heads.push_back({t.anchor.empty() ? 0 : l->text->anchorAt({t.anchor.data(), t.anchor.size()}), (int)i});
        }
    }
    const int64_t t1 = esp_timer_get_time();
    if (!paginate(*l->text, use(*faces), l->pages, interrupted, &seen)) return nullptr;
    const Str &s = l->text->text;
    for (size_t i = 0; i < s.size() && !l->missing;) {
        int n;
        const uint32_t cp = charAt(s.data(), s.size(), i, &n);
        const int slot = Faces::slot(cp);
        if (cp != '\n' && (slot < 0 || !faces->have[slot])) l->missing = true;
        i += (size_t)n;
    }
    ESP_LOGI(TAG, "chapter %d: %u KB text, %u pages, %u pictures; read %d ms, pages %d ms; stack left %u B; PSRAM free %u KB before, %u after", chapter + 1,
             (unsigned)(s.size() / 1024), (unsigned)l->pages.size(), (unsigned)l->text->pictures.size(),
             (int)((t1 - t0) / 1000), (int)((esp_timer_get_time() - t1) / 1000),
             (unsigned)uxTaskGetStackHighWaterMark(nullptr), (unsigned)(before / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    return l;
}

// ---- pictures ---------------------------------------------------------------------------

BitmapP drawPicture(const Loaded &from, const PictureWant &w, uint16_t bg)
{
    const Picture &p = from.text->pictures[(size_t)w.picture];
    const int e = entryOf(*from.book, from.chapter, p.href);
    Reader r(from.book->path);
    if (e < 0 || !r.f) return nullptr;
    s_file = r.f;
    Bytes raw;
    const Error err = from.book->epub.zip.read(e, 16 * 1024 * 1024, raw);
    s_file = nullptr;
    if (err != Error::None) return nullptr;
    const int64_t t0 = esp_timer_get_time();
    const char *why = nullptr;
    hb::imaging::Picture *pic = hb::imaging::decode(raw.data(), raw.size(), 255, &why);
    if (!pic) {
        ESP_LOGW(TAG, "picture: %s", why);
        return nullptr;
    }
    std::shared_ptr<Bitmap> b = make<Bitmap>();
    b->chapter = from.chapter;
    b->picture = w.picture;
    b->w = w.w;
    b->h = w.h;
    size_t bytes = 0;
    b->px = (uint16_t *)hb::imaging::allocView((size_t)w.w * (size_t)w.h * 2, &bytes);
    bool ok = b->px != nullptr;
    if (ok) {
        hb::image::View v;
        v.imgW = pic->w;
        v.imgH = pic->h;
        v.viewW = (uint32_t)w.w;
        v.viewH = (uint32_t)w.h;
        v.levels = pic->levels;
        hb::image::viewReset(v);
        ok = hb::imaging::blit(*pic, hb::image::viewBlit(v), b->px, v.viewW, v.viewH, bytes, bg) == ESP_OK;
    }
    hb::imaging::freePicture(pic);
    ESP_LOGI(TAG, "picture %d: %dx%d in %d ms", w.picture, w.w, w.h, (int)((esp_timer_get_time() - t0) / 1000));
    if (!ok) return nullptr;
    return b;
}

// ---- finding, one chapter a turn ----------------------------------------------------------

struct Search {
    BookP book;
    Str what;
    int startChapter = 0, chapter = 0, done = 0;
    uint32_t from = 0;
};

// True when it ended.
bool searchStep(Search &s, Found *out)
{
    const int n = (int)s.book->epub.spine.size();
    Error err;
    const std::shared_ptr<const Chapter> c = readChapter(*s.book, s.chapter, false, &err);
    size_t len = 0;
    const size_t at = findText(c->text, {s.what.data(), s.what.size()}, s.from, &len);
    if (at != Str::npos) {
        // Back at the first chapter: only what lies before the start is new.
        out->found = true;
        out->chapter = s.chapter;
        out->offset = (uint32_t)at;
        out->len = (uint32_t)len;
        out->wrapped = s.done > 0 && (s.chapter < s.startChapter || s.done == n);
        return true;
    }
    s.from = 0;
    if (++s.done > n) return true;  // every chapter, the first one twice
    s.chapter = (s.chapter + 1) % n;
    s_findPercent = s.done * 100 / (n + 1);
    return false;
}

// ---- the shelf, one book a turn -----------------------------------------------------------

struct Scan {
    bool on = false;
    Shelf rows;
    hb::json::Vec<int64_t> sizes;
    size_t next = 0;
    int64_t shown = 0;
};

void order(Shelf &rows)
{
    std::stable_sort(rows.begin(), rows.end(), [](const ShelfRow &a, const ShelfRow &b) {
        if (a.readUtc != b.readUtc) return a.readUtc > b.readUtc;
        return strcasecmp(a.title.c_str(), b.title.c_str()) < 0;
    });
}

void fillRow(ShelfRow &r, const store::Known &k)
{
    r.title = k.title;
    r.author = k.author;
    r.readUtc = k.readUtc;
    r.permille = k.place.permille;
    r.known = true;
}

void publish(const Scan &s, bool more)
{
    Shelf copy = s.rows;
    order(copy);
    Lock l;
    s_res->rows = std::move(copy);
    s_res->shelf = true;
    s_res->shelfMore = more;
}

void startScan(Scan &s)
{
    s = Scan();
    s.on = true;
    hb::store::listDir(
        hb::store::kBooks,
        [](const hb::store::DirEntry &e, void *ctx) {
            Scan &s = *(Scan *)ctx;
            const size_t n = strlen(e.name);
            if (e.dir || e.name[0] == '.' || n < 6 || strcasecmp(e.name + n - 5, ".epub") != 0 || s.rows.size() >= kMaxShelf)
                return;
            ShelfRow r;
            r.path = hb::store::kBooks;
            r.path += '/';
            r.path += e.name;
            r.title.assign(e.name, n - 5);
            s.rows.push_back(std::move(r));
            s.sizes.push_back(e.size);
        },
        &s);
    store::Known k;
    for (size_t i = 0; i < s.rows.size(); ++i)
        if (store::byFile(s.rows[i].path.c_str(), s.sizes[i], &k)) fillRow(s.rows[i], k);
    hb::json::Vec<store::Known> other;
    store::elsewhere(hb::store::kBooks, &other);
    for (const store::Known &o : other) {
        if (s.rows.size() >= kMaxShelf || !hb::store::exists(o.file.c_str())) continue;
        ShelfRow r;
        r.path = o.file;
        fillRow(r, o);
        s.rows.push_back(std::move(r));
        s.sizes.push_back(o.size);
    }
    s.next = 0;
}

// Reads the title of the next book not known yet. False when all are done.
bool scanStep(Scan &s)
{
    while (s.next < s.rows.size() && s.rows[s.next].known) ++s.next;
    if (s.next >= s.rows.size()) return false;
    ShelfRow &r = s.rows[s.next++];
    Error err;
    const BookP b = openBook(r.path, &err);
    store::Known k;
    if (b && store::byKey(b->key, &k)) fillRow(r, k);  // a renamed book has its place already
    else {
        r.author = errorText(err);
        r.bad = true;
    }
    r.known = true;
    return true;
}

// ---- the task -----------------------------------------------------------------------------

void run(void *)
{
    Scan scan;
    Search search;
    bool searching = false;
    for (;;) {
        bool idle = true;
        // The most urgent wish; the slow ones do one part and come back here.
        Str path;
        BookP book;
        std::shared_ptr<const Faces> faces;
        std::shared_ptr<const Chapter> text;
        LoadedP from;
        PictureWant pic{};
        uint16_t bg = 0;
        int chapter = 0;
        enum { None, Open, Load, Pic, Ahead } job = None;
        uint32_t seen;
        {
            Lock l;
            Wants &w = *s_want;
            seen = s_urgent.load();
            if (w.open) {
                job = Open;
                path = w.openPath;
                w.open = false;
            } else if (w.load) {
                job = Load;
                book = std::move(w.loadBook);
                chapter = w.loadChapter;
                faces = std::move(w.loadFaces);
                text = std::move(w.loadText);
                w.load = false;
            } else if (w.picFrom && !w.pics.empty()) {
                job = Pic;
                from = w.picFrom;
                pic = w.pics.front();
                bg = w.picBg;
                w.pics.erase(w.pics.begin());
                if (w.pics.empty()) w.picFrom = nullptr;
            } else if (w.ahead) {
                job = Ahead;
                book = std::move(w.aheadBook);
                chapter = w.aheadChapter;
                faces = std::move(w.aheadFaces);
                w.ahead = false;
            }
            if (w.find) {
                search = Search();
                search.book = std::move(w.findBook);
                search.what = w.findWhat;
                search.startChapter = search.chapter = w.findChapter;
                search.from = w.findOffset;
                searching = true;
                w.find = false;
            }
            if (w.scan) {
                w.scan = false;
                scan.on = false;
                scan.next = SIZE_MAX;  // starts below, outside the lock
            }
        }
        if (searching && !s_finding) {
            searching = false;
            search = Search();
        }
        if (job == Open) {
            Error err = Error::None;
            BookP b = openBook(path, &err);
            Lock l;
            if (s_urgent.load() == seen) {
                s_res->book = true;
                s_res->opened = b;
                s_res->openError = err;
            }
            idle = false;
        } else if (job == Load || job == Ahead) {
            LoadedP done = loadChapter(book, chapter, faces, text, seen);
            Lock l;
            if (done && s_urgent.load() == seen) s_res->loaded.push_back(done);  // else no longer wanted
            idle = false;
        } else if (job == Pic) {
            const BitmapP b = drawPicture(*from, pic, bg);
            Lock l;
            if (b && s_urgent.load() == seen) s_res->bitmaps.push_back(b);
            idle = false;
        } else if (searching) {
            Found f;
            if (searchStep(search, &f)) {
                searching = false;
                Lock l;
                if (s_finding) {
                    s_res->found = true;
                    s_res->where = f;
                }
                s_finding = false;
                s_findPercent = -1;
                search = Search();
            }
            idle = false;
        } else if (scan.next == SIZE_MAX) {
            startScan(scan);
            publish(scan, true);
            idle = false;
        } else if (scan.on) {
            const bool more = scanStep(scan);
            const int64_t now = esp_timer_get_time();
            if (!more || now - scan.shown > 500000) {
                publish(scan, more);
                scan.shown = now;
            }
            if (!more) scan = Scan();
            idle = false;
        }
        if (idle) xSemaphoreTake(s_go, portMAX_DELAY);
    }
}

void go() { xSemaphoreGive(s_go); }

}  // namespace

int Faces::slot(uint32_t cp)
{
    int first = 0;
    for (const Range &r : kRanges) {
        if (cp >= r.from && cp <= r.to) return first + (int)(cp - r.from);
        first += (int)(r.to - r.from + 1);
    }
    return -1;
}

uint32_t Faces::codeOf(int s)
{
    for (const Range &r : kRanges) {
        const int n = (int)(r.to - r.from + 1);
        if (s < n) return r.from + (uint32_t)s;
        s -= n;
    }
    return 0xFFFD;
}

Bitmap::~Bitmap() { hb::imaging::freeView(px); }

bool begin()
{
    if (s_want != nullptr) return true;
    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
    if (!s_go) s_go = xSemaphoreCreateBinary();
    void *w = heap_caps_malloc(sizeof(Wants), MALLOC_CAP_SPIRAM), *r = heap_caps_malloc(sizeof(Results), MALLOC_CAP_SPIRAM);
    if (!s_mutex || !s_go || !w || !r) {
        heap_caps_free(w);
        heap_caps_free(r);
        return false;
    }
    s_res = new (r) Results();
    s_want = new (w) Wants();
    // Idle priority (AGENTS §5), its stack in PSRAM: it never writes flash.
    if (xTaskCreatePinnedToCoreWithCaps(run, "books", kStack, nullptr, tskIDLE_PRIORITY, nullptr, tskNO_AFFINITY,
                                        MALLOC_CAP_SPIRAM) == pdPASS)
        return true;
    ESP_LOGE(TAG, "no memory for the worker");
    s_want->~Wants();
    s_res->~Results();
    heap_caps_free(w);
    heap_caps_free(r);
    s_want = nullptr;
    s_res = nullptr;
    return false;
}

void scan()
{
    if (!begin()) return;
    {
        Lock l;
        s_want->scan = true;
    }
    go();
}

void open(const char *path)
{
    if (!begin()) return;
    forget();
    {
        Lock l;
        s_want->open = true;
        s_want->openPath = path;
        ++s_urgent;
    }
    go();
}

void load(const BookP &b, int chapter, const std::shared_ptr<const Faces> &f, const std::shared_ptr<const Chapter> &text)
{
    if (!begin()) return;
    {
        Lock l;
        Wants &w = *s_want;
        w.load = true;
        w.loadBook = b;
        w.loadChapter = chapter;
        w.loadFaces = f;
        w.loadText = text;
        w.ahead = false;
        w.picFrom = nullptr;
        w.pics.clear();
        ++s_urgent;
    }
    go();
}

void ahead(const BookP &b, int chapter, const std::shared_ptr<const Faces> &f)
{
    if (!begin()) return;
    {
        Lock l;
        s_want->ahead = true;
        s_want->aheadBook = b;
        s_want->aheadChapter = chapter;
        s_want->aheadFaces = f;
    }
    go();
}

void pictures(const LoadedP &from, const hb::json::Vec<PictureWant> &list, uint16_t bg)
{
    if (!begin()) return;
    {
        Lock l;
        s_want->pics = list;
        s_want->picFrom = list.empty() ? nullptr : from;
        s_want->picBg = bg;
        s_res->bitmaps.clear();
    }
    go();
}

void find(const BookP &b, const char *what, int chapter, uint32_t offset)
{
    if (!begin()) return;
    {
        Lock l;
        s_want->find = true;
        s_want->findBook = b;
        s_want->findWhat = what;
        s_want->findChapter = chapter;
        s_want->findOffset = offset;
        s_res->found = false;
        s_finding = true;
        s_findPercent = 0;
    }
    go();
}

void stopFind()
{
    if (!s_want) return;
    Lock l;
    s_want->find = false;
    s_res->found = false;
    s_finding = false;
    s_findPercent = -1;
}

void forget()
{
    if (!s_want) return;
    stopFind();
    {
        Lock l;
        const bool scan = s_want->scan;
        *s_want = Wants();
        s_want->scan = scan;
        s_res->book = false;
        s_res->opened = nullptr;
        s_res->loaded.clear();
        s_res->bitmaps.clear();
        ++s_urgent;
    }
    go();
}

bool takeShelf(Shelf *out, bool *more)
{
    if (!s_want) return false;
    Lock l;
    if (!s_res->shelf) return false;
    s_res->shelf = false;
    *out = std::move(s_res->rows);
    s_res->rows = Shelf();
    *more = s_res->shelfMore;
    return true;
}

bool takeBook(BookP *out, Error *error)
{
    if (!s_want) return false;
    Lock l;
    if (!s_res->book) return false;
    s_res->book = false;
    *out = std::move(s_res->opened);
    *error = s_res->openError;
    return true;
}

bool takeLoaded(LoadedP *out)
{
    if (!s_want) return false;
    Lock l;
    if (s_res->loaded.empty()) return false;
    *out = s_res->loaded.front();
    s_res->loaded.erase(s_res->loaded.begin());
    return true;
}

bool takeBitmap(BitmapP *out)
{
    if (!s_want) return false;
    Lock l;
    if (s_res->bitmaps.empty()) return false;
    *out = s_res->bitmaps.front();
    s_res->bitmaps.erase(s_res->bitmaps.begin());
    return true;
}

bool takeFound(Found *out)
{
    if (!s_want) return false;
    Lock l;
    if (!s_res->found) return false;
    s_res->found = false;
    *out = s_res->where;
    return true;
}

int findPercent() { return s_findPercent.load(); }

}  // namespace hb::app::books::worker
