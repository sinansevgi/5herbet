// Books: the screens (docs/apps/books.md §3–§5). LVGL task only. Everything
// slow is asked of the worker (books_worker.h) and picked up by poll(); here
// one page is laid out and drawn.

#include "hb_app_books.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "books_worker.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "hb_alerts.h"
#include "hb_clipboard.h"
#include "hb_icons.h"
#include "hb_input.h"
#include "hb_keymap.h"
#include "hb_row_list.h"
#include "hb_theme.h"

namespace hb::app::books {

namespace {

using namespace hb::book;
using namespace hb::keymap;
using hb::palette::Role;
using hb::theme::Font;
using worker::BitmapP;
using worker::BookP;
using worker::Faces;
using worker::LoadedP;
using store::Str;

const char *TAG = "books";

constexpr int kTop = 48;       // the running head
constexpr int kBottom = 44;    // chapter, page, percent
constexpr int kTextH = hb::shell::kContentH - kTop - kBottom;
constexpr int kMaxTextW = 992;
constexpr size_t kMaxQuote = 8 * 1024;
constexpr size_t kMaxBack = 20;
constexpr int64_t kSaveAfterUs = 5'000'000;

// Where to land in a chapter once it is there.
struct Target {
    enum Kind : uint8_t { Offset, Anchor, Permille, LastPage } kind = Offset;
    uint32_t offset = 0;  // or the permille
    Str anchor;
    int dir = 0;  // an empty chapter met while turning pages is passed over
    uint32_t hiLen = 0;  // a match to mark, at `offset`
};

struct Shown {
    BitmapP bitmap;
    lv_image_dsc_t dsc = {};
};

struct State {
    // shelf
    worker::Shelf shelf;
    bool shelfMore = false, shelfRead = false;
    // the book; `path` outlives it while another app is in front
    Str path;
    BookP book;
    bool opening = false;
    bool saidMissing = false;
    // the chapter
    std::shared_ptr<const Faces> faces;
    LoadedP cur, ahead;
    int wanted = -1;  // the chapter being waited for
    Target target;
    // the page
    size_t page = 0;
    uint32_t from = 0, to = 0;  // its text
    uint32_t at = 0;            // the word a change of text size keeps
    hb::json::Vec<Line> lines;
    Shown pics[8];
    int nPics = 0;
    bool marked = false;
    uint32_t hiFrom = 0, hiTo = 0;
    hb::json::Vec<store::Place> back;
    // finding
    char needle[96] = "";
    bool finding = false;
    // quoting: paragraphs [quoteA, quoteB]
    bool quoting = false;
    size_t quoteA = 0, quoteB = 0;
    // saving
    int64_t turnedAt = 0;
    // dialogs
    int32_t percent = 0;
};

State *S = nullptr;
int s_zoom = 1;
lv_obj_t *s_shelfView = nullptr, *s_shelfEmpty = nullptr, *s_shelfNote = nullptr, *s_pageView = nullptr;
rows::List s_shelfList, s_places;
lv_group_t *s_group = nullptr;
lv_timer_t *s_timer = nullptr;
int32_t s_pressX = 0;
bool (*s_journal)(const char *) = nullptr;

const hb::shell::App *appPtr();
bool visible() { return hb::shell::currentApp() == appPtr(); }
bool reading() { return S != nullptr && !S->path.empty(); }

// ---- letters ------------------------------------------------------------------------------

const lv_font_t *fontOf(Face f, int zoom)
{
    static const int px[4] = {18, 22, 28, 36};
    const int p = px[zoom];
    switch (f) {
        case Face::Bold: return hb::theme::bold(p);
        case Face::Italic: return hb::theme::italic(p);
        case Face::H1: return zoom == 3 ? hb::theme::font(Font::Hero) : hb::theme::bold(zoom == 0 ? 28 : 36);
        case Face::H2: return hb::theme::bold(zoom == 0 ? 22 : zoom == 1 ? 28 : 36);
        case Face::H3: return hb::theme::bold(p);
        case Face::Mono: return hb::theme::mono(zoom <= 1 ? 18 : p == 28 ? 22 : 28);
        default: return hb::theme::bodyAtZoom(zoom);
    }
}

std::shared_ptr<const Faces> measure(int zoom)
{
    const std::shared_ptr<Faces> f = std::allocate_shared<Faces>(hb::json::Allocator<Faces>());
    f->zoom = zoom;
    for (int s = 0; s < Faces::kSlots; ++s) f->have[s] = true;
    for (int i = 0; i < (int)Face::Count; ++i) {
        const lv_font_t *font = fontOf((Face)i, zoom);
        for (int s = 0; s < Faces::kSlots; ++s) {
            lv_font_glyph_dsc_t g;
            const bool ok = lv_font_get_glyph_dsc(font, &g, Faces::codeOf(s), 0);
            f->adv[i][s] = (uint8_t)LV_MIN(g.adv_w, 255);
            if (!ok) f->have[s] = false;
        }
        f->missing[i] = (uint8_t)LV_MIN(lv_font_get_glyph_width(font, 0x4E00, 0), 255);
        f->m.lineHeight[i] = font->line_height * 5 / 4;
    }
    // Bold and italic words do not push their line apart from its neighbours.
    f->m.lineHeight[(int)Face::Bold] = f->m.lineHeight[(int)Face::Italic] = f->m.lineHeight[(int)Face::Regular];
    static const int px[4] = {18, 22, 28, 36};
    f->m.width = LV_MIN(px[zoom] * 36, kMaxTextW);  // about 65 letters
    f->m.height = kTextH;
    f->m.indent = px[zoom] * 2;
    f->m.gap = px[zoom] / 2;
    return f;
}

int advanceOf(void *ctx, Face f, uint32_t cp) { return ((const Faces *)ctx)->advance(f, cp); }

Metrics metrics(const Faces &f)
{
    Metrics m = f.m;
    m.ctx = (void *)&f;
    m.advance = advanceOf;
    return m;
}

// ---- where we are --------------------------------------------------------------------------

const Chapter &text() { return *S->cur->text; }

int permilleHere()
{
    return S->book->epub.permille(S->cur->chapter, S->to >= text().text.size() ? S->to : S->from,
                                  (uint32_t)text().text.size());
}

store::Place placeHere()
{
    store::Place p;
    p.chapter = S->cur->chapter;
    p.offset = S->from;
    p.permille = permilleHere();
    return p;
}

// The contents entry the page falls under, or -1.
int tocHere()
{
    int best = S->cur->tocBefore;
    for (const worker::Loaded::Head &h : S->cur->heads)
        if (h.at < LV_MAX(S->to, 1u)) best = h.toc;
    return best;
}

void copyStr(char *out, size_t n, const Str &s)
{
    size_t len = LV_MIN(s.size(), n - 1);
    while (len > 0 && len < s.size() && ((uint8_t)s[len] & 0xC0) == 0x80) --len;  // not inside a letter
    memcpy(out, s.data(), len);
    out[len] = 0;
}

void save()
{
    S->turnedAt = 0;
    hb::alerts::wake();  // the flush hook writes books.json
}

// ---- views -----------------------------------------------------------------------------------

void setFaces()
{
    struct F {
        const char *symbol, *label, *shortcut;
    };
    static const F shelf[4] = {{HB_ICON_BOOK, "Open", "Enter"},
                               {LV_SYMBOL_LIST, "Contents", "Ctrl+O"},
                               {LV_SYMBOL_EYE_OPEN, "Find", "Ctrl+F"},
                               {LV_SYMBOL_REFRESH, "Look again", ""}};
    static const F page[4] = {{LV_SYMBOL_LIST, "Contents", "Ctrl+O"},
                              {LV_SYMBOL_EYE_OPEN, "Find", "Ctrl+F"},
                              {HB_ICON_BOOK, "Bookmark", "Ctrl+D"},
                              {LV_SYMBOL_EDIT, "Quote", "Ctrl+E"}};
    static const F quote[4] = {{LV_SYMBOL_PLUS, "Add next", "Space"},
                               {LV_SYMBOL_OK, "To journal", "Enter"},
                               {LV_SYMBOL_COPY, "Copy", "Ctrl+C"},
                               {LV_SYMBOL_CLOSE, "Cancel", "Esc"}};
    const F *f = !reading() ? shelf : S->quoting ? quote : page;
    for (int i = 0; i < 4; ++i) hb::shell::setToolFace(appPtr(), i, f[i].symbol, f[i].label, f[i].shortcut);
}

void redraw() { lv_obj_invalidate(s_pageView); }

void shelfNote()
{
    const size_t n = S->shelf.size();
    const bool none = n == 0 && S->shelfRead && !S->shelfMore;
    lv_label_set_text(s_shelfEmpty, !store::available() ? "Books needs the card."
                                    : none ? "Put .epub files in Home/Books - from the card, a USB drive or Web access."
                                           : "Looking for books...");
    if (n == 0) lv_obj_remove_flag(s_shelfEmpty, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_shelfEmpty, LV_OBJ_FLAG_HIDDEN);
    char t[64] = "";
    if (n > 0)
        snprintf(t, sizeof t, "%u book%s%s", (unsigned)n, n == 1 ? "" : "s", S->shelfMore ? " - reading their titles..." : "");
    lv_label_set_text(s_shelfNote, t);
}

void showView()
{
    const bool r = reading();
    if (r) {
        lv_obj_add_flag(s_shelfView, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_pageView, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s_shelfView, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_pageView, LV_OBJ_FLAG_HIDDEN);
        shelfNote();
    }
    if (!visible()) return;
    setFaces();
    char title[64] = "";
    if (r && S->book) copyStr(title, sizeof title, S->book->epub.title);
    hb::shell::setViewTitle(title[0] ? title : nullptr);
}

void dropPictures()
{
    for (Shown &p : S->pics) {
        if (p.bitmap) lv_image_cache_drop(&p.dsc);
        p.bitmap = nullptr;
    }
    S->nPics = 0;
}

void dropChapters()
{
    dropPictures();
    S->cur = nullptr;
    S->ahead = nullptr;
    S->wanted = -1;
    S->lines.clear();
    S->quoting = false;
    S->hiFrom = S->hiTo = 0;
}

void toShelf()
{
    if (S->cur) save();
    worker::forget();
    S->finding = false;
    dropChapters();
    S->book = nullptr;
    S->opening = false;
    S->path.clear();
    S->back.clear();
    showView();
    worker::scan();
}

// ---- pages ----------------------------------------------------------------------------------

void askPictures()
{
    hb::json::Vec<worker::PictureWant> want;
    for (const Line &l : S->lines) {
        const Para &p = text().paras[l.para];
        if (p.kind == ParaKind::Picture && p.picture >= 0 && l.w > 0 && want.size() < std::size(S->pics))
            want.push_back({p.picture, l.w, l.h});
    }
    worker::pictures(S->cur, want, lv_color_to_u16(hb::theme::color(Role::Bg)));
}

void checkMark() { S->marked = store::markOn(S->book->key, S->cur->chapter, S->from, LV_MAX(S->to, S->from + 1)) >= 0; }

// Shows page `n` of the chapter; `turned`: the reader is here now.
void showPage(size_t n)
{
    dropPictures();
    S->page = LV_MIN(n, S->cur->pages.size() - 1);
    S->from = S->cur->pages[S->page];
    S->to = layoutPage(text(), metrics(*S->cur->faces), S->from, S->lines);
    checkMark();
    askPictures();
    store::setPlace(S->book->key, placeHere());
    S->turnedAt = esp_timer_get_time();
    redraw();
}

void askAhead()
{
    const int next = S->cur->chapter + 1;
    if (next >= (int)S->book->epub.spine.size()) return;
    if (S->ahead && S->ahead->chapter == next && S->ahead->faces == S->faces) return;
    S->ahead = nullptr;
    worker::ahead(S->book, next, S->faces);
}

bool blank(const worker::Loaded &l)
{
    if (l.error != Error::None || !l.text->pictures.empty()) return false;
    for (const char c : l.text->text)
        if (c != ' ' && c != '\n') return false;
    return true;
}

void goTo(int chapter, Target t);

void arrive(const LoadedP &l)
{
    const Target t = S->target;
    const int n = (int)S->book->epub.spine.size();
    S->wanted = -1;
    if (t.dir != 0 && blank(*l) && l->chapter + t.dir >= 0 && l->chapter + t.dir < n) {
        goTo(l->chapter + t.dir, t);
        return;
    }
    S->cur = l;
    const uint32_t size = (uint32_t)l->text->text.size();
    uint32_t at = 0;
    switch (t.kind) {
        case Target::Offset: at = t.offset; break;
        case Target::Anchor: at = l->text->anchorAt({t.anchor.data(), t.anchor.size()}); break;
        case Target::Permille: at = (uint32_t)((uint64_t)size * t.offset / 1000); break;
        case Target::LastPage: at = l->pages.back(); break;
    }
    if (at > size) at = size;  // the file changed since
    S->at = at;
    S->hiFrom = t.hiLen ? at : 0;
    S->hiTo = t.hiLen ? at + t.hiLen : 0;
    showPage(pageOf(l->pages, at));
    askAhead();
    if (l->missing && !S->saidMissing) {
        S->saidMissing = true;
        hb::shell::toast("Some letters of this book cannot be shown: boxes stand for them");
    }
}

void goTo(int chapter, Target t)
{
    if (!S->book) return;
    chapter = LV_CLAMP(0, chapter, (int)S->book->epub.spine.size() - 1);
    S->target = std::move(t);
    S->quoting = false;
    setFaces();
    if (S->cur && S->cur->chapter == chapter && S->cur->faces == S->faces && S->cur->error == Error::None) {
        arrive(S->cur);
        return;
    }
    if (S->ahead && S->ahead->chapter == chapter && S->ahead->faces == S->faces) {
        const LoadedP l = S->ahead;
        S->ahead = nullptr;
        arrive(l);
        return;
    }
    S->wanted = chapter;
    worker::load(S->book, chapter, S->faces, S->cur && S->cur->chapter == chapter ? S->cur->text : nullptr);
    redraw();
}

void remember()  // before a jump
{
    if (!S->cur) return;
    if (S->back.size() >= kMaxBack) S->back.erase(S->back.begin());
    S->back.push_back(placeHere());
}

void turn(int dir)
{
    if (!S->cur || S->wanted >= 0) return;  // one at a time
    S->hiFrom = S->hiTo = 0;
    const size_t pages = S->cur->pages.size();
    if (dir > 0 && S->page + 1 < pages) showPage(S->page + 1);
    else if (dir < 0 && S->page > 0) showPage(S->page - 1);
    else {
        const int to = S->cur->chapter + dir;
        if (to < 0 || to >= (int)S->book->epub.spine.size()) {
            hb::shell::toast(dir > 0 ? "The end of the book" : "The start of the book");
            return;
        }
        Target t;
        t.kind = dir > 0 ? Target::Offset : Target::LastPage;
        t.dir = dir;
        goTo(to, std::move(t));
        return;
    }
    S->at = S->from;
}

void openBook(const char *path)
{
    if (S->cur) save();
    worker::forget();
    dropChapters();
    S->finding = false;
    S->book = nullptr;
    S->back.clear();
    S->saidMissing = false;
    S->path = path;
    S->opening = true;
    worker::open(path);
    showView();
    redraw();
}

void opened(const BookP &b, Error err)
{
    S->opening = false;
    if (!b) {
        hb::shell::toast(errorText(err));
        toShelf();
        return;
    }
    S->book = b;
    showView();
    store::Known k;
    Target t;
    if (store::byKey(b->key, &k)) t.offset = k.place.offset;
    t.dir = k.readUtc == 0 && k.place.chapter == 0 && k.place.offset == 0 ? 1 : 0;
    goTo(k.place.chapter, std::move(t));
}

// ---- drawing --------------------------------------------------------------------------------

void drawShelfRow(lv_layer_t *layer, int row, const lv_area_t &a, bool selected)
{
    const worker::ShelfRow &r = S->shelf[(size_t)row];
    const lv_font_t *title = s_zoom >= 2 ? hb::theme::font(Font::Heading) : hb::theme::font(Font::Title);
    const lv_font_t *body = hb::theme::bodyAtZoom(s_zoom);
    const Role ink = selected ? Role::SelectionInk : Role::Ink, soft = selected ? Role::SelectionInk : Role::InkMuted;
    char how[16];
    if (r.bad) how[0] = 0;
    else if (r.readUtc == 0 && r.permille == 0) snprintf(how, sizeof how, "new");
    else snprintf(how, sizeof how, "%d %%", r.permille / 10);
    const int32_t w = rows::textWidth(how, strlen(how), body);
    rows::text(layer, how, strlen(how), body, soft, a.x2 - 24 - w, a.y1 + (lv_area_get_height(&a) - body->line_height) / 2);
    const int32_t x = a.x1 + 24, room = lv_area_get_width(&a) - 48 - 120;
    rows::text(layer, r.title.data(), r.title.size(), title, ink, x, a.y1 + 8, room);
    rows::text(layer, r.author.data(), r.author.size(), body, soft, x, a.y1 + 10 + title->line_height, room);
}

int32_t pageLeft(const lv_area_t &box)
{
    return box.x1 + (lv_area_get_width(&box) - S->cur->faces->m.width) / 2;
}

bool linked(uint32_t at)
{
    const auto &links = text().links;  // in order, not overlapping
    const auto it = std::partition_point(links.begin(), links.end(), [at](const Link &l) { return l.end <= at; });
    return it != links.end() && it->start <= at;
}

void drawTextLine(lv_layer_t *layer, const Line &l, int32_t left, int32_t top)
{
    const Chapter &c = text();
    const Para &p = c.paras[l.para];
    const Faces &faces = *S->cur->faces;
    const bool quoted = S->quoting && l.para >= S->quoteA && l.para <= S->quoteB;
    if (quoted) rows::fill(layer, {left - 12, top, left + faces.m.width + 12, top + l.h - 1}, Role::SelectionBg);
    if (p.kind == ParaKind::Quote && !quoted)
        rows::fill(layer, {left + l.x - faces.m.indent / 2, top, left + l.x - faces.m.indent / 2 + 2, top + l.h - 1}, Role::Rule);
    // Every face of the line stands on the paragraph's base line.
    const lv_font_t *own = fontOf(faceOf(p.kind, 0), faces.zoom);
    const int32_t base = top + (l.h - own->line_height) / 2 + own->line_height - own->base_line;
    int32_t x = left + l.x;
    uint32_t until = 0;
    uint8_t marks = 0;
    for (uint32_t i = l.start; i < l.end;) {
        // One piece: letters of one face to the next blank, drawn where the
        // layout put it (the drawing kerns, the layout does not).
        if (i >= until) marks = c.marksAt(i, &until);
        const Face face = faceOf(p.kind, marks);
        const lv_font_t *f = fontOf(face, faces.zoom);
        const bool hi = i >= S->hiFrom && i < S->hiTo;
        const bool link = !c.links.empty() && linked(i);
        uint32_t e = i;
        int32_t w = 0;
        while (e < l.end && (e == i || (e < until && (e >= S->hiFrom && e < S->hiTo) == hi &&
                                        (c.links.empty() || linked(e) == link)))) {
            int n;
            const uint32_t cp = charAt(c.text.data(), l.end, e, &n);
            w += faces.advance(face, cp);
            e += (uint32_t)n;
            if (cp == ' ') break;
        }
        const int32_t y = base - (f->line_height - f->base_line);
        if (hi && !quoted) rows::fill(layer, {x, top, x + w - 1, top + l.h - 1}, Role::SelectionBg);
        rows::text(layer, c.text.data() + i, e - i, f, quoted || hi ? Role::SelectionInk : Role::Ink, x, y);
        if (link) rows::fill(layer, {x, y + f->line_height, x + w - 1, y + f->line_height}, quoted || hi ? Role::SelectionInk : Role::InkMuted);
        x += w;
        i = e;
    }
}

void drawPictureLine(lv_layer_t *layer, const Line &l, int32_t left, int32_t top)
{
    const Chapter &c = text();
    const Para &p = c.paras[l.para];
    const Picture *pic = p.picture >= 0 ? &c.pictures[(size_t)p.picture] : nullptr;
    const lv_area_t a = {left + l.x, top, left + l.x + l.w - 1, top + l.h - 1};
    for (int i = 0; pic && l.w > 0 && i < S->nPics; ++i) {
        const Shown &s = S->pics[i];
        if (!s.bitmap || s.bitmap->picture != p.picture || s.bitmap->w != l.w) continue;
        lv_draw_image_dsc_t d;
        lv_draw_image_dsc_init(&d);
        d.src = &s.dsc;
        lv_draw_image(layer, &d, &a);
        return;
    }
    if (l.w > 0) rows::fill(layer, a, Role::BgRecessed);  // on its way, or not one we can show
    const lv_font_t *f = hb::theme::bodyAtZoom(S->cur->faces->zoom);
    const bool alt = pic && !pic->alt.empty();
    const char *t = alt ? pic->alt.data() : "[picture]";
    if (l.w == 0 || l.h >= f->line_height)
        rows::text(layer, t, alt ? pic->alt.size() : strlen(t), f, Role::InkMuted, a.x1 + (l.w > 0 ? 8 : 0), top,
                   (l.w > 0 ? l.w : S->cur->faces->m.width) - 16);
}

void centred(lv_layer_t *layer, const lv_area_t &box, const char *t)
{
    const lv_font_t *f = hb::theme::font(Font::Body);
    const int32_t w = rows::textWidth(t, strlen(t), f);
    rows::text(layer, t, strlen(t), f, Role::InkMuted, (box.x1 + box.x2 - w) / 2, (box.y1 + box.y2) / 2 - f->line_height);
}

void onDrawPage(lv_event_t *e)
{
    if (!reading()) return;
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t box;
    lv_obj_get_coords(s_pageView, &box);
    if (!S->cur) {
        centred(layer, box, "Opening...");
        return;
    }
    const Faces &faces = *S->cur->faces;
    const int32_t left = pageLeft(box), top = box.y1 + kTop, right = left + faces.m.width;
    const lv_font_t *fine = hb::theme::font(Font::Fine);
    // The running head, and a mark at the corner of a bookmarked page.
    const int t = tocHere();
    if (t >= 0) {
        const Str &s = S->book->epub.toc[(size_t)t].title;
        rows::text(layer, s.data(), s.size(), fine, Role::InkMuted, left, box.y1 + 14, faces.m.width - 40);
    }
    if (S->marked) rows::fill(layer, {box.x2 - 60, box.y1, box.x2 - 40, box.y1 + 36}, Role::Accent);

    if (S->cur->error != Error::None) centred(layer, box, errorText(S->cur->error));
    for (const Line &l : S->lines) {
        const int32_t y = top + l.y;
        if (y > layer->_clip_area.y2 || y + l.h < layer->_clip_area.y1) continue;
        switch (text().paras[l.para].kind) {
            case ParaKind::Rule:
                rows::fill(layer, {left + l.x + l.w / 3, y + l.h / 2, left + l.x + l.w * 2 / 3, y + l.h / 2 + 1}, Role::Rule);
                break;
            case ParaKind::Picture: drawPictureLine(layer, l, left, y); break;
            default: drawTextLine(layer, l, left, y); break;
        }
    }

    // The foot.
    char foot[96];
    const int pct = worker::findPercent();
    if (S->finding) snprintf(foot, sizeof foot, "Finding... %d %% - Esc stops", LV_MAX(pct, 0));
    else if (S->wanted >= 0) snprintf(foot, sizeof foot, "Opening part %d...", S->wanted + 1);
    else
        snprintf(foot, sizeof foot, "Part %d of %u \xC2\xB7 page %u of %u", S->cur->chapter + 1,
                 (unsigned)S->book->epub.spine.size(), (unsigned)S->page + 1, (unsigned)S->cur->pages.size());
    const int32_t y = box.y2 - kBottom + 14;
    rows::text(layer, foot, strlen(foot), fine, Role::InkMuted, left, y);
    snprintf(foot, sizeof foot, "%d %%", permilleHere() / 10);
    rows::text(layer, foot, strlen(foot), fine, Role::InkMuted, right - rows::textWidth(foot, strlen(foot), fine), y);
}

// ---- contents, bookmarks, links: one list in a dialog ------------------------------------------

struct PlaceRow {
    enum Kind : uint8_t { Toc, Part, Mark, LinkTo } kind;
    int index;  // in the toc, spine, marks or links
    uint8_t depth;
    Str label;
    int permille;  // -1: not shown
};
hb::json::Vec<PlaceRow> *s_placeRows = nullptr;

void drawPlaceRow(lv_layer_t *layer, int row, const lv_area_t &a, bool selected)
{
    if (!s_placeRows || row >= (int)s_placeRows->size()) return;
    const PlaceRow &r = (*s_placeRows)[(size_t)row];
    const lv_font_t *f = hb::theme::font(Font::Body);
    const Role ink = selected ? Role::SelectionInk : Role::Ink, soft = selected ? Role::SelectionInk : Role::InkMuted;
    const int32_t y = a.y1 + (lv_area_get_height(&a) - f->line_height) / 2;
    int32_t x = a.x1 + 12 + LV_MIN(r.depth, 5) * 28;
    if (r.kind == PlaceRow::Mark) {
        rows::text(layer, HB_ICON_BOOK, strlen(HB_ICON_BOOK), f, soft, x, y);
        x += 36;
    }
    int32_t end = a.x2 - 20;
    if (r.permille >= 0) {
        char p[16];
        snprintf(p, sizeof p, "%d %%", r.permille / 10);
        const int32_t w = rows::textWidth(p, strlen(p), f);
        rows::text(layer, p, strlen(p), f, soft, end - w, y);
        end -= 80;
    }
    rows::text(layer, r.label.data(), r.label.size(), f, ink, x, y, end - x);
}

void follow(const Link &l)
{
    const char *href = l.href.c_str();
    const Epub &e = S->book->epub;
    const std::string_view here = e.zip.name((size_t)e.spine[(size_t)S->cur->chapter].entry);
    Str anchor;
    const Str path = resolve(here, {l.href.data(), l.href.size()}, &anchor);
    const int entry = path.empty() ? -1 : e.zip.find({path.data(), path.size()});
    const int chapter = entry < 0 ? -1 : e.chapterOf(entry);
    if (chapter < 0) {
        char t[120];
        snprintf(t, sizeof t, strstr(href, "://") || strncmp(href, "mailto:", 7) == 0 ? "Outside the book: %.80s"
                                                                                       : "Not in the book: %.80s", href);
        hb::shell::toast(t);
        return;
    }
    remember();
    Target t;
    if (!anchor.empty()) {
        t.kind = Target::Anchor;
        t.anchor = std::move(anchor);
    }
    goTo(chapter, std::move(t));
}

void choosePlace(void *index)
{
    const size_t i = (size_t)(intptr_t)index;
    if (!hb::dialog::isOpen() || !s_placeRows || i >= s_placeRows->size() || !S->cur) return;
    const PlaceRow r = (*s_placeRows)[i];
    hb::dialog::close(true);
    if (r.kind == PlaceRow::LinkTo) {
        if ((size_t)r.index < text().links.size()) follow(text().links[(size_t)r.index]);
        return;
    }
    Target t;
    int chapter = r.index;
    if (r.kind == PlaceRow::Toc) {
        const TocItem &item = S->book->epub.toc[(size_t)r.index];
        chapter = item.chapter;
        if (chapter < 0) return;
        if (!item.anchor.empty()) {
            t.kind = Target::Anchor;
            t.anchor = item.anchor;
        }
    } else if (r.kind == PlaceRow::Mark) {
        hb::json::Vec<store::Mark> marks;
        store::marks(S->book->key, &marks);
        if ((size_t)r.index >= marks.size()) return;
        chapter = marks[(size_t)r.index].place.chapter;
        t.offset = marks[(size_t)r.index].place.offset;
    }
    remember();
    goTo(chapter, std::move(t));
}

void onPlaceChosen(int row) { lv_async_call(choosePlace, (void *)(intptr_t)row); }  // after this event: it closes the dialog

void addMarkRows()
{
    hb::json::Vec<store::Mark> marks;
    store::marks(S->book->key, &marks);
    for (size_t i = 0; i < marks.size(); ++i)
        s_placeRows->push_back({PlaceRow::Mark, (int)i, 0, std::move(marks[i].text), marks[i].place.permille});
}

bool placeKeys(uint32_t code, uint8_t mods)
{
    if (mods != 0 || !s_places.obj || !s_placeRows) return false;
    if (code == kKeyDel || code == kKeyBackspace) {
        const size_t i = (size_t)s_places.selected;
        if (i >= s_placeRows->size() || (*s_placeRows)[i].kind != PlaceRow::Mark) return true;
        store::removeMark(S->book->key, (*s_placeRows)[i].index);
        while (!s_placeRows->empty() && s_placeRows->back().kind == PlaceRow::Mark) s_placeRows->pop_back();
        addMarkRows();
        rows::set(s_places, (int)s_placeRows->size(), (int)i);
        checkMark();
        redraw();
        save();
        return true;
    }
    return rows::key(s_places, code);
}

void openPlaces(const char *title, const char *hint, int selected)
{
    lv_obj_t *body = hb::dialog::open(title, 900, nullptr);
    s_places = rows::List();
    s_places.rowH = 48;
    s_places.draw = drawPlaceRow;
    s_places.activate = onPlaceChosen;
    rows::create(s_places, body);
    lv_obj_set_size(s_places.obj, LV_PCT(100), LV_CLAMP(1, (int)s_placeRows->size(), 9) * s_places.rowH);
    lv_obj_add_event_cb(s_places.obj, [](lv_event_t *) { s_places.obj = nullptr; }, LV_EVENT_DELETE, nullptr);
    if (hint) hb::dialog::addInfo(body, "", hint);
    hb::dialog::hideButtons();
    hb::dialog::setKeyHandler(placeKeys);
    rows::set(s_places, (int)s_placeRows->size(), selected);
}

bool needPage()
{
    if (S->cur && S->book) return true;
    hb::shell::toast(reading() ? "The book is still opening" : "Open a book first");
    return false;
}

void cmdContents()
{
    if (!needPage()) return;
    s_placeRows->clear();
    const Epub &e = S->book->epub;
    int selected = 0;
    if (!e.toc.empty()) {
        for (size_t i = 0; i < e.toc.size(); ++i)
            s_placeRows->push_back({PlaceRow::Toc, (int)i, e.toc[i].depth, e.toc[i].title,
                                    e.toc[i].chapter >= 0 ? e.permille(e.toc[i].chapter, 0, 1) : -1});
        selected = LV_MAX(tocHere(), 0);
    } else {
        for (size_t i = 0; i < e.spine.size(); ++i) {
            char t[24];
            snprintf(t, sizeof t, "Part %u", (unsigned)i + 1);
            s_placeRows->push_back({PlaceRow::Part, (int)i, 0, Str(t), e.permille((int)i, 0, 1)});
        }
        selected = S->cur->chapter;
    }
    const size_t before = s_placeRows->size();
    addMarkRows();
    openPlaces("Contents", s_placeRows->size() > before ? "Bookmarks are at the end; Del removes one" : nullptr, selected);
}

void openLinks()
{
    s_placeRows->clear();
    const auto &links = text().links;
    for (size_t i = 0; i < links.size(); ++i) {
        const Link &l = links[i];
        if (l.end <= S->from || l.start >= S->to) continue;
        Str label(text().text, l.start, l.end - l.start);
        for (char &c : label)
            if (c == '\n') c = ' ';
        if (label.empty()) label = l.href;
        s_placeRows->push_back({PlaceRow::LinkTo, (int)i, 0, std::move(label), -1});
    }
    if (s_placeRows->empty()) hb::shell::toast("No links on this page");
    else openPlaces("Links on this page", "Ctrl+Z comes back here", 0);
}

// ---- commands -------------------------------------------------------------------------------

void cmdOpen()
{
    if (reading() || S->shelf.empty()) return;
    openBook(S->shelf[(size_t)s_shelfList.selected].path.c_str());
}

void cmdShelf()
{
    if (reading()) toShelf();
}

void cmdAbout()
{
    if (!needPage()) return;
    const Epub &e = S->book->epub;
    char size[32];
    snprintf(size, sizeof size, "%.1f MB, %u parts", (double)S->book->size / (1024 * 1024), (unsigned)e.spine.size());
    const char *file = strrchr(S->book->path.c_str(), '/');
    lv_obj_t *body = hb::dialog::open("About this book", 860, nullptr);
    hb::dialog::addInfo(body, "Title", e.title.c_str());
    hb::dialog::addInfo(body, "Author", e.author.empty() ? "-" : e.author.c_str());
    hb::dialog::addInfo(body, "Language", e.language.empty() ? "-" : e.language.c_str());
    hb::dialog::addInfo(body, "File", file ? file + 1 : S->book->path.c_str());
    hb::dialog::addInfo(body, "Size", size);
}

void cmdNext()
{
    if (reading()) turn(1);
}
void cmdPrev()
{
    if (reading()) turn(-1);
}

void chapterBy(int dir)
{
    if (!needPage() || S->wanted >= 0) return;
    // Back: first to the start of this one, as a player does.
    int to = S->cur->chapter + dir;
    if (dir < 0 && S->page > 0) to = S->cur->chapter;
    if (to < 0 || to >= (int)S->book->epub.spine.size()) {
        hb::shell::toast(dir > 0 ? "This is the last chapter" : "This is the first chapter");
        return;
    }
    remember();
    Target t;
    t.dir = dir;
    goTo(to, std::move(t));
}
void cmdNextChapter() { chapterBy(1); }
void cmdPrevChapter() { chapterBy(-1); }

void onPercentDone(bool ok)
{
    if (!ok || !S->cur) return;
    int within = 0;
    const int chapter = S->book->epub.atPermille((int)S->percent * 10, &within);
    remember();
    Target t;
    t.kind = Target::Permille;
    t.offset = (uint32_t)within;
    goTo(chapter, std::move(t));
}

void cmdPercent()
{
    if (!needPage()) return;
    S->percent = permilleHere() / 10;
    lv_obj_t *body = hb::dialog::open("Go to", 560, onPercentDone);
    hb::dialog::addNumber(body, "Place", &S->percent, 0, 100, "%");
}

void cmdBack()
{
    if (!needPage()) return;
    if (S->back.empty()) {
        hb::shell::toast("No jump to come back from");
        return;
    }
    const store::Place p = S->back.back();
    S->back.pop_back();
    Target t;
    t.offset = p.offset;
    goTo(p.chapter, std::move(t));
}

void startFind(uint32_t from)
{
    S->finding = true;
    worker::find(S->book, S->needle, S->cur->chapter, from);
    redraw();
}

void onFindDone(bool ok)
{
    if (ok && S->cur && S->needle[0]) startFind(S->from);
}

void cmdFind()
{
    if (!needPage()) return;
    lv_obj_t *body = hb::dialog::open("Find", 760, onFindDone);
    hb::dialog::addText(body, "Text", S->needle, sizeof S->needle, false);
    hb::dialog::addInfo(body, "", "From this page to the end, then from the start. Ctrl+J finds the next.");
}

void cmdFindNext()
{
    if (!needPage()) return;
    if (!S->needle[0]) {
        cmdFind();
        return;
    }
    startFind(S->hiTo > S->hiFrom ? S->hiTo : S->from);
}

void stopFind()
{
    worker::stopFind();
    S->finding = false;
    redraw();
}

void found(const worker::Found &f)
{
    S->finding = false;
    if (!f.found) {
        hb::shell::toast("Not in this book");
        redraw();
        return;
    }
    if (f.wrapped) hb::shell::toast("From the start again");
    // Another match on this page is not a jump.
    if (!(f.chapter == S->cur->chapter && f.offset >= S->from && f.offset < S->to)) remember();
    Target t;
    t.offset = f.offset;
    t.hiLen = f.len;
    goTo(f.chapter, std::move(t));
}

void cmdBookmark()
{
    if (!needPage()) return;
    const int i = store::markOn(S->book->key, S->cur->chapter, S->from, LV_MAX(S->to, S->from + 1));
    if (i >= 0) {
        store::removeMark(S->book->key, i);
        hb::shell::toast("Bookmark removed");
    } else {
        Str t(text().text, S->from, LV_MIN(S->to - S->from, 400u));
        for (char &c : t)
            if (c == '\n') c = ' ';
        const size_t first = t.find_first_not_of(' ');
        t.erase(0, first == Str::npos ? t.size() : first);
        char line[81];
        copyStr(line, sizeof line, t);
        const bool ok = store::addMark(S->book->key, placeHere(), line[0] ? line : "[picture]");
        hb::shell::toast(ok ? "Bookmarked" : "This book has 100 bookmarks: remove one first");
    }
    checkMark();
    redraw();
    save();
}

// ---- quoting (§4) ----------------------------------------------------------------------------

bool quotable(size_t i)
{
    const Para &p = text().paras[i];
    return p.kind != ParaKind::Rule && p.kind != ParaKind::Picture && p.end > p.start;
}

void endQuote()
{
    S->quoting = false;
    setFaces();
    redraw();
}

void cmdQuote()
{
    if (!needPage() || S->wanted >= 0) return;
    if (S->quoting) {
        endQuote();
        return;
    }
    for (const Line &l : S->lines) {
        // The first that begins here, else the one that runs through the page.
        if (!quotable(l.para)) continue;
        if (!S->quoting) S->quoteA = S->quoteB = l.para;
        S->quoting = true;
        if (l.start == text().paras[l.para].start) {
            S->quoteA = S->quoteB = l.para;
            break;
        }
    }
    if (!S->quoting) hb::shell::toast("No text on this page");
    setFaces();
    redraw();
}

void quoteMove(int dir, bool extend)
{
    size_t i = extend || dir > 0 ? S->quoteB : S->quoteA;
    do {
        if ((dir < 0 && i == 0) || (dir > 0 && i + 1 >= text().paras.size())) return;
        i += (size_t)dir;
    } while (!quotable(i));
    S->quoteB = i;
    if (!extend) S->quoteA = i;
    const uint32_t at = text().paras[i].start;
    if (at < S->from || at >= S->to) showPage(pageOf(S->cur->pages, at));
    redraw();
}

// The passage as Markdown: a quote, and whose it is.
Str passage(bool markdown)
{
    const Chapter &c = text();
    Str out;
    for (size_t i = S->quoteA; i <= S->quoteB && i < c.paras.size(); ++i) {
        if (!quotable(i)) continue;
        const Para &p = c.paras[i];
        if (!out.empty()) out += markdown ? "\n>\n" : "\n";
        if (markdown) out += "> ";
        size_t n = p.end - p.start;
        const bool full = out.size() + n > kMaxQuote;
        if (full) {
            n = kMaxQuote > out.size() ? kMaxQuote - out.size() : 0;
            while (n > 0 && ((uint8_t)c.text[p.start + n] & 0xC0) == 0x80) --n;
        }
        for (size_t k = 0; k < n; ++k) {
            const char ch = c.text[p.start + k];
            out += ch;
            if (ch == '\n' && markdown) out += "> ";  // lines of code
        }
        if (full) {
            out += " ...";
            break;
        }
    }
    const Epub &e = S->book->epub;
    char pct[16];
    snprintf(pct, sizeof pct, ", %d %%", permilleHere() / 10);
    out += markdown ? "\n\n\xE2\x80\x94 " : "\n\xE2\x80\x94 ";  // —
    if (!e.author.empty()) {
        out += e.author;
        out += ", ";
    }
    if (markdown) out += '*';
    out += e.title;
    if (markdown) out += '*';
    out += pct;
    return out;
}

void quoteToJournal()
{
    if (!s_journal) return;
    const Str t = passage(true);
    endQuote();
    save();
    s_journal(t.c_str());  // Word comes to the front, or says why not
}

void cmdCopy()
{
    if (!S->quoting) {
        hb::shell::toast("Ctrl+E chooses a passage first");
        return;
    }
    const Str t = passage(false);
    hb::clipboard::set({t.data(), t.size()});
    endQuote();
    hb::shell::toast("Copied");
}

// ---- the app --------------------------------------------------------------------------------

void tool0() { !reading() ? cmdOpen() : S->quoting ? quoteMove(1, true) : cmdContents(); }
void tool1() { S->quoting ? quoteToJournal() : reading() ? cmdFind() : cmdContents(); }
void tool2() { S->quoting ? cmdCopy() : reading() ? cmdBookmark() : cmdFind(); }
void tool3() { reading() ? cmdQuote() : worker::scan(); }
const hb::shell::Tool kTools[] = {
    {HB_ICON_BOOK, "Open", tool0, "Enter"},
    {LV_SYMBOL_LIST, "Contents", tool1, "Ctrl+O"},
    {LV_SYMBOL_EYE_OPEN, "Find", tool2, "Ctrl+F"},
    {LV_SYMBOL_REFRESH, "Look again", tool3, nullptr},
};

void cmdLinks()
{
    if (needPage()) openLinks();
}

const hb::shell::MenuItem kBookMenu[] = {
    {"Open (shelf)", "Enter", 0, 0, cmdOpen},
    {"Back to the shelf", "Esc", 0, 0, cmdShelf},
    {"About this book...", "Ctrl+I", 'i', kCtrl, cmdAbout},
};
const hb::shell::MenuItem kGoMenu[] = {
    {"Next page", "Right", 0, 0, cmdNext},
    {"Previous page", "Left", 0, 0, cmdPrev},
    {"Next chapter", "Ctrl+Right", kKeyRight, kCtrl, cmdNextChapter},
    {"Previous chapter", "Ctrl+Left", kKeyLeft, kCtrl, cmdPrevChapter},
    {"Contents and bookmarks...", "Ctrl+O", 'o', kCtrl, cmdContents},
    {"Go to a percentage...", "Ctrl+G", 'g', kCtrl, cmdPercent},
    {"Links on this page...", "Enter", 0, 0, cmdLinks},
    {"Back to where I was", "Ctrl+Z", 'z', kCtrl, cmdBack},
};
const hb::shell::MenuItem kFindMenu[] = {
    {"Find...", "Ctrl+F", 'f', kCtrl, cmdFind},
    {"Next match", "Ctrl+J", 'j', kCtrl, cmdFindNext},
};
const hb::shell::MenuItem kPassageMenu[] = {
    {"Bookmark this page, on / off", "Ctrl+D", 'd', kCtrl, cmdBookmark},
    {"Quote...", "Ctrl+E", 'e', kCtrl, cmdQuote},
    {"Copy the quote", "Ctrl+C", 'c', kCtrl, cmdCopy},
};
template <size_t N> constexpr int countOf(const hb::shell::MenuItem (&)[N]) { return (int)N; }
const hb::shell::Menu kMenus[] = {{"Book", kBookMenu, countOf(kBookMenu)},
                                  {"Go", kGoMenu, countOf(kGoMenu)},
                                  {"Find", kFindMenu, countOf(kFindMenu)},
                                  {"Passage", kPassageMenu, countOf(kPassageMenu)}};

bool onKey(const hb::input::KeyEvent &ev)
{
    if (!ev.pressed || S == nullptr || ev.key.mods != 0) return false;
    const uint32_t c = ev.key.code;
    if (!reading()) return rows::key(s_shelfList, c);
    if (S->quoting) {
        switch (c) {
            case kKeyUp: case kKeyLeft: quoteMove(-1, false); return true;
            case kKeyDown: case kKeyRight: quoteMove(1, false); return true;
            case ' ': quoteMove(1, true); return true;
            case kKeyEnter: quoteToJournal(); return true;
            case kKeyEsc: endQuote(); return true;
            default: return true;
        }
    }
    switch (c) {
        case kKeyRight: case kKeyDown: case ' ': case kKeyPageDown: turn(1); return true;
        case kKeyLeft: case kKeyUp: case kKeyPageUp: turn(-1); return true;
        case kKeyEnter:
            if (S->cur) openLinks();
            return true;
        case kKeyEsc:
            if (S->finding) stopFind();
            else toShelf();
            return true;
        default: return true;  // nothing here takes text
    }
}

void onTouch(lv_event_t *e)
{
    lv_indev_t *in = lv_indev_active();
    if (in == nullptr || lv_indev_get_type(in) != LV_INDEV_TYPE_POINTER || !S->cur) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        s_pressX = p.x;
        return;
    }
    const int32_t dx = p.x - s_pressX;
    lv_area_t box;
    lv_obj_get_coords(s_pageView, &box);
    if (S->quoting && LV_ABS(dx) < 60) {  // a tap chooses the paragraph
        const int32_t y = p.y - box.y1 - kTop;
        for (const Line &l : S->lines)
            if (y >= l.y && y < l.y + l.h && quotable(l.para)) {
                S->quoteA = S->quoteB = l.para;
                redraw();
            }
        return;
    }
    if (S->quoting) return;
    if (LV_ABS(dx) >= 60) turn(dx < 0 ? 1 : -1);
    else turn(p.x - box.x1 < lv_area_get_width(&box) / 3 ? -1 : 1);
}

void poll(lv_timer_t *)
{
    if (!S || !visible()) return;
    worker::Shelf shelf;
    bool more = false;
    if (worker::takeShelf(&shelf, &more)) {
        // The row stays on its book while the titles come in.
        Str keep;
        if (!S->shelf.empty() && s_shelfList.selected > 0) keep = S->shelf[(size_t)s_shelfList.selected].path;
        S->shelf = std::move(shelf);
        S->shelfMore = more;
        S->shelfRead = true;
        int sel = 0;
        for (size_t i = 0; !keep.empty() && i < S->shelf.size(); ++i)
            if (S->shelf[i].path == keep) sel = (int)i;
        rows::set(s_shelfList, (int)S->shelf.size(), sel);
        if (!reading()) shelfNote();
    }
    BookP b;
    Error err = Error::None;
    if (worker::takeBook(&b, &err) && S->opening) opened(b, err);
    LoadedP l;
    while (worker::takeLoaded(&l)) {
        if (l->book != S->book || l->faces != S->faces) continue;  // from before
        if (l->chapter == S->wanted) arrive(l);
        else if (S->cur && l->chapter == S->cur->chapter + 1 && l->error == Error::None) S->ahead = l;
    }
    BitmapP m;
    while (worker::takeBitmap(&m)) {
        if (!S->cur || m->chapter != S->cur->chapter || S->nPics >= (int)std::size(S->pics)) continue;
        Shown &s = S->pics[S->nPics++];
        s.bitmap = m;
        s.dsc = {};
        s.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s.dsc.header.w = (uint32_t)m->w;
        s.dsc.header.h = (uint32_t)m->h;
        s.dsc.header.stride = (uint32_t)m->w * 2;
        s.dsc.data_size = (uint32_t)m->w * (uint32_t)m->h * 2;
        s.dsc.data = (const uint8_t *)m->px;
        redraw();
    }
    if (S->finding) {
        worker::Found f;
        if (worker::takeFound(&f)) {
            if (S->cur) found(f);
        } else {
            static int shown = -1;
            if (worker::findPercent() != shown) {
                shown = worker::findPercent();
                redraw();
            }
        }
    }
    if (S->turnedAt != 0 && esp_timer_get_time() - S->turnedAt > kSaveAfterUs) save();
}

void sizeShelfRows()
{
    const lv_font_t *title = s_zoom >= 2 ? hb::theme::font(Font::Heading) : hb::theme::font(Font::Title);
    s_shelfList.rowH = title->line_height + hb::theme::bodyAtZoom(s_zoom)->line_height + 20;
    rows::set(s_shelfList, s_shelfList.count, s_shelfList.selected);
}

lv_obj_t *box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(o, LV_PCT(100), LV_PCT(100));
    return o;
}

// Before the first show too: openPath() may come first.
bool ensureState()
{
    if (S) return true;
    void *m = heap_caps_malloc(sizeof(State), MALLOC_CAP_SPIRAM);
    void *r = heap_caps_malloc(sizeof *s_placeRows, MALLOC_CAP_SPIRAM);
    if (!m || !r) {
        heap_caps_free(m);
        heap_caps_free(r);
        return false;
    }
    S = new (m) State();
    s_placeRows = new (r) hb::json::Vec<PlaceRow>();
    return true;
}

void create(lv_obj_t *content)
{
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    s_group = lv_group_create();
    if (!ensureState() || !worker::begin()) {
        ESP_LOGE(TAG, "no memory for Books");
        lv_obj_t *l = lv_label_create(content);
        lv_label_set_text(l, "Out of memory.");
        return;
    }
    s_shelfView = box(content);
    lv_obj_set_flex_flow(s_shelfView, LV_FLEX_FLOW_COLUMN);
    s_shelfEmpty = lv_label_create(s_shelfView);
    lv_obj_set_style_pad_all(s_shelfEmpty, 24, 0);
    lv_obj_add_style(s_shelfEmpty, hb::theme::muted(), 0);
    s_shelfList.draw = drawShelfRow;
    s_shelfList.activate = [](int) { cmdOpen(); };
    rows::create(s_shelfList, s_shelfView);
    lv_obj_set_width(s_shelfList.obj, LV_PCT(100));
    lv_obj_set_flex_grow(s_shelfList.obj, 1);
    s_shelfNote = lv_label_create(s_shelfView);
    lv_obj_set_style_text_font(s_shelfNote, hb::theme::font(Font::Fine), 0);
    lv_obj_add_style(s_shelfNote, hb::theme::muted(), 0);
    lv_obj_set_style_pad_hor(s_shelfNote, 24, 0);
    lv_obj_set_style_pad_ver(s_shelfNote, 8, 0);

    s_pageView = box(content);
    lv_obj_add_flag(s_pageView, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_pageView, onDrawPage, LV_EVENT_DRAW_MAIN, nullptr);
    lv_obj_add_event_cb(s_pageView, onTouch, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(s_pageView, onTouch, LV_EVENT_RELEASED, nullptr);
    S->faces = measure(s_zoom);
    sizeShelfRows();
    s_timer = lv_timer_create(poll, 50, nullptr);
}

void onShow()
{
    if (!S || !s_pageView) return;
    lv_timer_resume(s_timer);
    if (reading() && !S->book && !S->opening) {  // it was let go in onHide()
        const Str path = S->path;
        const hb::json::Vec<store::Place> back = S->back;
        const bool said = S->saidMissing;
        openBook(path.c_str());
        S->back = back;
        S->saidMissing = said;
        return;
    }
    showView();
    if (!reading()) worker::scan();
}

// Nothing of the book stays in memory behind another app (R10): only which
// one it was. Its place is saved.
void onHide()
{
    if (!S || !s_pageView) return;
    lv_timer_pause(s_timer);
    if (S->cur) save();
    worker::forget();
    dropChapters();
    S->finding = false;
    S->opening = false;
    S->book = nullptr;
}

void onZoom(int level)
{
    s_zoom = LV_CLAMP(0, level, 3);
    if (!S || !s_pageView || (S->faces && S->faces->zoom == s_zoom)) return;
    S->faces = measure(s_zoom);
    sizeShelfRows();
    S->ahead = nullptr;
    if (!S->book || (!S->cur && S->wanted < 0)) return;
    if (S->wanted >= 0) {  // still on its way: the same place in the new size
        worker::load(S->book, S->wanted, S->faces, nullptr);
        return;
    }
    Target t;
    t.offset = S->at;
    t.hiLen = S->hiTo - S->hiFrom;
    if (t.hiLen) t.offset = S->hiFrom;
    goTo(S->cur->chapter, std::move(t));
}

lv_group_t *group() { return s_group; }

const hb::shell::App kApp = {
    "books", "Books", HB_ICON_BOOK, kTools, 4, kMenus, 4, create, onShow, onHide, onKey, group, onZoom,
};
const hb::shell::App *appPtr() { return &kApp; }

}  // namespace

const hb::shell::App *app() { return &kApp; }

void start() { store::start(); }

void setJournal(bool (*append)(const char *)) { s_journal = append; }

void openPath(const char *path, bool)
{
    if (!ensureState()) {
        hb::shell::toast("Not enough memory to open this book");
        return;
    }
    if (visible()) {
        if (S->path != path || !S->book) openBook(path);
        return;
    }
    if (S->path != path) {
        S->back.clear();
        S->saidMissing = false;
    }
    S->path = path;  // onShow opens it
    hb::shell::switchToApp("books");
}

void releasePath(const char *path)
{
    if (!reading()) return;
    const size_t n = strlen(path);
    if (strncmp(S->path.c_str(), path, n) != 0 || (S->path[n] != 0 && S->path[n] != '/')) return;
    if (S->cur) save();
    worker::forget();
    dropChapters();
    S->book = nullptr;
    S->opening = false;
    S->finding = false;
    S->path.clear();
    S->back.clear();
    if (s_pageView) showView();
}

}  // namespace hb::app::books
