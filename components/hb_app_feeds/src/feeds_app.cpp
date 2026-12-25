// Feeds (docs/apps/feeds.md §3–§5): the places (All unread, Starred, each
// feed) beside the items of the chosen one; an item's text; subscribe, update
// (Ctrl+U, the only way feeds update), read, starred, rename, unsubscribe.
// The data is hb::feeds; what the list shows is hb_feed_view.h. This file
// copies what it draws (under the store's lock) and dispatches.

#include "hb_app_feeds.h"

#include <cstdio>
#include <cstring>
#include <ctime>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "hb_clock.h"
#include "hb_feed.h"
#include "hb_feed_store.h"
#include "hb_feed_view.h"
#include "hb_feeds_store.h"
#include "hb_format.h"
#include "hb_icons.h"
#include "hb_json.h"
#include "hb_keymap.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::app::feeds {

using namespace hb::keymap;
namespace fs = hb::feed::store;
namespace fv = hb::feed::view;
using hb::theme::Font;
using hb::widgets::label;
using hb::widgets::plainBox;

namespace {

const char *TAG = "feedsapp";

// Rows a place lists (newest first; the heading counts the rest). They are
// drawn kPage at a time: a row costs ~6 ms of the UI task (DECISIONS "The
// Feeds screen").
constexpr size_t kMaxRows = 100;
constexpr size_t kMaxPlaces = 2 * fs::kMaxFeeds + 2;  // fixed two, categories, the open one's feeds or loose feeds
constexpr size_t kTitle = 96;  // what a row shows of a title

struct RowData {
    char feedId[fs::kIdLen + 1];
    char itemId[hb::feed::kMaxUrl + 1];
    char title[kTitle];
    char feedTitle[48];
    int64_t date;
    bool read;
    bool starred;
};

struct PlaceData {
    fv::PlaceKind kind;
    char feedId[fs::kIdLen + 1];
    char cat[64];       // Category: its name
    bool inCategory;    // a feed under its open category
    bool open;          // an open category
    char title[64];
    size_t unread, total;
    bool failed;
};

// Everything that scales with the data, in PSRAM (internal SRAM is the budget).
struct State {
    fv::Place vplaces[kMaxPlaces];
    fv::Row vrows[kMaxRows];
    PlaceData places[kMaxPlaces];
    size_t nPlaces;
    RowData rows[kMaxRows];
    size_t nRows, totalRows;
    lv_obj_t *placeRows[kMaxPlaces];
    lv_obj_t *itemRows[kMaxRows];
    // the place on screen, by kind and feed id (indexes move on every update)
    fv::PlaceKind curKind;
    char curFeedId[fs::kIdLen + 1];
    char curCat[64];
    char openCat[64];  // the category whose feeds show under it ("" none)
    // the item to keep focused through a rebuild
    char keepFeed[fs::kIdLen + 1];
    char keepItem[hb::feed::kMaxUrl + 1];
    int keepIndex;
    // the article
    bool article;
    RowData art;
    int artIndex;  // its row when opened: where the next one is when it leaves the list
    char artLink[hb::feed::kMaxUrl + 1];
    char artAuthor[hb::feed::kMaxAuthor + 1];
    char artFullTitle[hb::feed::kMaxTitle + 1];
    char *artText;  // kMaxText + 1
    // dialogs
    char url[hb::feed::kMaxUrl + 1];
    char rename[hb::feed::kMaxTitle + 1];
    char dlgFeed[fs::kIdLen + 1];
    size_t dlgCount;
    char frServer[160];
    char frUser[96];
    char frPass[160];
    char askTitles[1200];  // the first sync's question
    // status
    char lastUpdate[24];
    size_t feedCount, unreadAll;
};
State *S = nullptr;

lv_obj_t *s_root = nullptr, *s_listView = nullptr, *s_places = nullptr, *s_itemsHead = nullptr, *s_items = nullptr;
lv_obj_t *s_status = nullptr, *s_article = nullptr, *s_artTitle = nullptr, *s_artMeta = nullptr, *s_artText = nullptr,
         *s_artLink = nullptr, *s_empty = nullptr;
lv_group_t *s_group = nullptr;
uint32_t s_shownRev = 0;
constexpr size_t kPage = 15;  // rows drawn at a time
size_t s_drawn = 0;           // item rows drawn (itemRows[0..s_drawn))
bool s_showFeed = false;
bool s_fresh = false;         // created this show: onShow need not rebuild again
bool s_wasRunning = false;
int s_zoom = 0;

bool visible() { return s_root != nullptr && !lv_obj_has_flag(s_root, LV_OBJ_FLAG_HIDDEN); }

void copy(char *dst, size_t n, const char *src) { snprintf(dst, n, "%s", src ? src : ""); }

// ---- dates ------------------------------------------------------------------------------

bool localTm(int64_t utc, struct tm *out)
{
    const time_t t = (time_t)(utc + hb::time::homeOffset(utc));
    return gmtime_r(&t, out) != nullptr;
}

const char *kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};

// A row's time: "14:05" today, "Sat" this week, else the date.
void fmtWhen(int64_t utc, char *out, size_t n)
{
    out[0] = 0;
    struct tm a, b;
    const int64_t now = (int64_t)::time(nullptr);
    if (utc <= 0 || !localTm(utc, &a) || !localTm(now, &b)) return;
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) {
        hb::time::formatTime(out, n, a.tm_hour, a.tm_min, hb::time::clock24h());
    } else if (utc < now && now - utc < 6 * 86400) {
        copy(out, n, kDays[a.tm_wday]);
    } else {
        hb::time::formatDate(out, n, a.tm_year + 1900, a.tm_mon + 1, a.tm_mday, hb::time::dateOrder());
    }
}

// The article's: "Sun 20.12.2026 14:05".
void fmtFull(int64_t utc, char *out, size_t n)
{
    out[0] = 0;
    struct tm a;
    if (utc <= 0 || !localTm(utc, &a)) return;
    char d[24], t[16];
    hb::time::formatDate(d, sizeof d, a.tm_year + 1900, a.tm_mon + 1, a.tm_mday, hb::time::dateOrder());
    hb::time::formatTime(t, sizeof t, a.tm_hour, a.tm_min, hb::time::clock24h());
    snprintf(out, n, "%s %s %s", kDays[a.tm_wday], d, t);
}

// ---- copying the data (under the store's lock) --------------------------------------------

const cJSON *feedJson(const hb::feeds::Data &d, int i) { return fs::feedAt(const_cast<cJSON *>(d.feeds), (size_t)i); }

void feedTitle(const cJSON *f, char *out, size_t n)
{
    const char *t = hb::json::str(f, "title", "");
    copy(out, n, t[0] ? t : hb::json::str(f, "url", ""));
}

bool isCurrent(const PlaceData &p)
{
    if (p.kind != S->curKind) return false;
    if (p.kind == fv::PlaceKind::Feed) return strcmp(p.feedId, S->curFeedId) == 0;
    if (p.kind == fv::PlaceKind::Category) return strcmp(p.cat, S->curCat) == 0;
    return true;
}

void collect(const hb::feeds::Data &d, void *)
{
    S->nPlaces = fv::places(d.feeds, d.items, S->vplaces, kMaxPlaces, S->openCat[0] ? S->openCat : nullptr);
    int cur = 0;  // All unread when the chosen one is gone
    S->feedCount = fs::feedCount(d.feeds);
    S->unreadAll = S->nPlaces ? S->vplaces[0].unread : 0;
    int64_t last = 0;
    for (size_t i = 0; i < S->nPlaces; ++i) {
        const fv::Place &v = S->vplaces[i];
        PlaceData &p = S->places[i];
        p.kind = v.kind;
        p.unread = v.unread;
        p.total = v.total;
        p.failed = v.failed;
        p.feedId[0] = 0;
        p.cat[0] = 0;
        p.inCategory = v.inCategory;
        p.open = v.open;
        if (v.kind == fv::PlaceKind::Unread) copy(p.title, sizeof p.title, "All unread");
        else if (v.kind == fv::PlaceKind::Starred) copy(p.title, sizeof p.title, "Starred");
        else if (v.kind == fv::PlaceKind::Category) {
            copy(p.title, sizeof p.title, v.category);
            copy(p.cat, sizeof p.cat, v.category);
        } else {
            const cJSON *f = feedJson(d, v.feed);
            feedTitle(f, p.title, sizeof p.title);
            copy(p.feedId, sizeof p.feedId, hb::json::str(f, "id", ""));
            const int64_t u = hb::json::num(f, "updatedUtc", 0);
            if (u > last) last = u;
        }
        if (isCurrent(p)) cur = (int)i;
    }
    S->curKind = S->places[cur].kind;
    copy(S->curFeedId, sizeof S->curFeedId, S->places[cur].feedId);
    copy(S->curCat, sizeof S->curCat, S->places[cur].cat);
    S->lastUpdate[0] = 0;
    if (last > 0) fmtWhen(last, S->lastUpdate, sizeof S->lastUpdate);

    S->nRows = fv::rows(d.feeds, d.items, S->vplaces[cur], S->vrows, kMaxRows, &S->totalRows);
    for (size_t i = 0; i < S->nRows; ++i) {
        const fv::Row &v = S->vrows[i];
        RowData &r = S->rows[i];
        const cJSON *f = feedJson(d, v.feed);
        const cJSON *it = fs::itemAt(const_cast<cJSON *>(d.items((size_t)v.feed)), (size_t)v.item);
        copy(r.feedId, sizeof r.feedId, hb::json::str(f, "id", ""));
        copy(r.itemId, sizeof r.itemId, hb::json::str(it, "id", ""));
        copy(r.title, sizeof r.title, hb::json::str(it, "title", ""));
        if (!r.title[0]) copy(r.title, sizeof r.title, "(no title)");
        feedTitle(f, r.feedTitle, sizeof r.feedTitle);
        r.date = v.dateUtc;
        r.read = v.read;
        r.starred = v.starred;
    }
}

// The article's full fields and text.
void collectArticle(const hb::feeds::Data &d, void *)
{
    S->artText[0] = 0;
    S->artLink[0] = S->artAuthor[0] = 0;
    copy(S->artFullTitle, sizeof S->artFullTitle, S->art.title);
    for (size_t i = 0; i < fs::feedCount(d.feeds); ++i) {
        if (strcmp(hb::json::str(feedJson(d, (int)i), "id", ""), S->art.feedId) != 0) continue;
        const cJSON *it = fs::findItem(const_cast<cJSON *>(d.items(i)), S->art.itemId);
        if (!it) return;
        copy(S->artFullTitle, sizeof S->artFullTitle, hb::json::str(it, "title", ""));
        copy(S->artText, hb::feed::kMaxText + 1, hb::json::str(it, "text", ""));
        copy(S->artLink, sizeof S->artLink, hb::json::str(it, "link", ""));
        copy(S->artAuthor, sizeof S->artAuthor, hb::json::str(it, "author", ""));
        return;
    }
}

// ---- the list ---------------------------------------------------------------------------

void rebuild();
void openArticle(int row);
void updateStatus();

int focusedItem()
{
    lv_obj_t *f = s_group ? lv_group_get_focused(s_group) : nullptr;
    for (size_t i = 0; f && i < s_drawn; ++i)
        if (S->itemRows[i] == f) return (int)i;
    return -1;
}

int focusedPlace()
{
    lv_obj_t *f = s_group ? lv_group_get_focused(s_group) : nullptr;
    for (size_t i = 0; f && i < S->nPlaces; ++i)
        if (S->placeRows[i] == f) return (int)i;
    return -1;
}

int curPlaceIndex()
{
    for (size_t i = 0; i < S->nPlaces; ++i)
        if (isCurrent(S->places[i])) return (int)i;
    return 0;
}

int findRow(const char *feedId, const char *itemId)
{
    for (size_t i = 0; i < S->nRows; ++i)
        if (strcmp(S->rows[i].feedId, feedId) == 0 && strcmp(S->rows[i].itemId, itemId) == 0) return (int)i;
    return -1;
}

void choosePlace(int i)
{
    if (i < 0 || i >= (int)S->nPlaces) return;
    const PlaceData &p = S->places[i];
    S->curKind = p.kind;
    copy(S->curFeedId, sizeof S->curFeedId, p.feedId);
    copy(S->curCat, sizeof S->curCat, p.cat);
    // Choosing a category opens it (its feeds show under it); choosing an
    // open one again closes it. A feed inside keeps its category open.
    if (p.kind == fv::PlaceKind::Category) copy(S->openCat, sizeof S->openCat, p.open ? "" : p.cat);
    S->keepItem[0] = 0;
    S->keepIndex = -1;
    rebuild();
    if (s_drawn > 0) lv_group_focus_obj(S->itemRows[0]);
}

void onPlace(void *ud) { choosePlace((int)(intptr_t)ud); }
void onItem(void *ud) { openArticle((int)(intptr_t)ud); }

// Rows are drawn kPage at a time (each costs ~6 ms of the UI task, DECISIONS
// "The Feeds screen"); the next page is added as the selection or a touch
// scroll nears the end.
void appendMore(void * = nullptr);

void onRowFocused(lv_event_t *e)
{
    const size_t i = (size_t)(intptr_t)lv_event_get_user_data(e);
    if (i + 3 >= s_drawn && s_drawn < S->nRows) lv_async_call(appendMore, nullptr);
}

void onItemsScrolled(lv_event_t *)
{
    if (s_drawn < S->nRows && lv_obj_get_scroll_bottom(s_items) < 300) appendMore();
}

void drawRows(size_t upTo)
{
    if (upTo > S->nRows) upTo = S->nRows;
    for (size_t i = s_drawn; i < upTo; ++i) {
        const RowData &r = S->rows[i];
        char when[24], detail[80];
        fmtWhen(r.date, when, sizeof when);
        snprintf(detail, sizeof detail, "%s%s%s", s_showFeed ? r.feedTitle : "", s_showFeed && r.starred ? "  -  " : "",
                 r.starred ? "Starred" : "");
        lv_obj_t *row = hb::widgets::listAddRow(s_items, r.read ? "" : LV_SYMBOL_BULLET, r.title,
                                                detail[0] ? detail : nullptr, when, onItem, (void *)(intptr_t)i);
        if (r.read) {  // a read item is dimmed (§3)
            lv_obj_t *text = lv_obj_get_child(row, 1);
            if (text) {
                lv_obj_t *t = lv_obj_get_child(text, 0);
                lv_obj_add_style(t, hb::theme::muted(), 0);
                lv_obj_add_style(t, hb::theme::selectedInk(), LV_STATE_USER_2);  // readable when selected
            }
        }
        lv_obj_add_event_cb(row, onRowFocused, LV_EVENT_FOCUSED, (void *)(intptr_t)i);
        S->itemRows[i] = row;
    }
    s_drawn = upTo;
    if (s_zoom != 0) hb::widgets::listSetZoom(s_items, s_zoom);
}

void appendMore(void *)
{
    if (S->article || s_drawn >= S->nRows) return;
    const int64_t t0 = esp_timer_get_time();
    drawRows(s_drawn + kPage);
    ESP_LOGI(TAG, "drew rows up to %u in %u ms", (unsigned)s_drawn, (unsigned)((esp_timer_get_time() - t0) / 1000));
}

void rebuild()
{
    if (s_places == nullptr) return;
    const int64_t t0 = esp_timer_get_time();
    // What to keep focused: the item (by id), else the place.
    const int fi = focusedItem();
    const bool inItems = fi >= 0 || (S->article && S->nRows > 0);
    if (fi >= 0 && !S->article) {
        copy(S->keepFeed, sizeof S->keepFeed, S->rows[fi].feedId);
        copy(S->keepItem, sizeof S->keepItem, S->rows[fi].itemId);
        S->keepIndex = fi;
    }
    s_shownRev = hb::feeds::revision();
    lv_obj_clean(s_places);
    lv_obj_clean(s_items);
    S->nPlaces = S->nRows = S->totalRows = 0;
    s_drawn = 0;

    const bool card = hb::feeds::available();
    lv_obj_set_flag(s_listView, LV_OBJ_FLAG_HIDDEN, !card);
    lv_obj_set_flag(s_empty, LV_OBJ_FLAG_HIDDEN, card);
    if (!card) {
        lv_label_set_text(s_empty, hb::feeds::readOnly()
                                       ? "The feeds on the card were written by newer firmware - not shown."
                                       : "Feeds need the card.");
        updateStatus();
        return;
    }
    hb::feeds::withData(collect, nullptr);
    const int cur = curPlaceIndex();

    for (size_t i = 0; i < S->nPlaces; ++i) {
        const PlaceData &p = S->places[i];
        char n[16] = "";
        if (p.kind == fv::PlaceKind::Starred) {
            if (p.total) snprintf(n, sizeof n, "%u", (unsigned)p.total);
        } else if (p.unread) {
            snprintf(n, sizeof n, "%u", (unsigned)p.unread);
        }
        const char *icon = p.kind == fv::PlaceKind::Unread     ? HB_ICON_FEEDS
                           : p.kind == fv::PlaceKind::Starred  ? LV_SYMBOL_OK
                           : p.kind == fv::PlaceKind::Category ? (p.open ? LV_SYMBOL_DOWN : LV_SYMBOL_RIGHT)
                           : p.failed                          ? LV_SYMBOL_WARNING
                                                               : LV_SYMBOL_LIST;
        const char *detail = p.kind == fv::PlaceKind::Feed && p.failed ? "last update failed" : nullptr;
        S->placeRows[i] = hb::widgets::listAddRow(s_places, icon, p.title, detail, n, onPlace, (void *)(intptr_t)i);
        if (p.inCategory) lv_obj_set_style_pad_left(S->placeRows[i], 40, 0);  // under its category
    }

    char head[160];
    const PlaceData &cp = S->places[cur];
    if (S->totalRows > S->nRows)
        snprintf(head, sizeof head, "%s  -  newest %u of %u", cp.title, (unsigned)S->nRows, (unsigned)S->totalRows);
    else
        snprintf(head, sizeof head, "%s", cp.title);
    lv_label_set_text(s_itemsHead, head);

    s_showFeed = cp.kind != fv::PlaceKind::Feed;
    s_drawn = 0;
    // The row to focus, decided from the data: rows are drawn a page at a time.
    int k = -1;
    if (inItems && S->nRows > 0) {
        k = S->keepItem[0] ? findRow(S->keepFeed, S->keepItem) : -1;
        if (k < 0) k = S->keepIndex >= 0 ? (S->keepIndex < (int)S->nRows ? S->keepIndex : (int)S->nRows - 1) : 0;
    }
    drawRows(k + 1 > (int)kPage ? (size_t)k + 5 : kPage);
    if (S->nRows == 0) {
        const char *msg = S->feedCount == 0
                              ? "Ctrl+N subscribes to a feed by its address, or open an OPML file from Files."
                              : cp.kind == fv::PlaceKind::Starred ? "Nothing starred. Ctrl+S stars an item."
                              : cp.kind == fv::PlaceKind::Unread  ? "Nothing new. Ctrl+U updates the feeds."
                                                                  : "No items.";
        label(s_items, msg, Font::Body, true);
    }

    // Focus: the kept item, or the row that took its place, else the place.
    lv_obj_t *focus = nullptr;
    if (k >= 0 && k < (int)s_drawn) {
        focus = S->itemRows[k];
    } else if (S->nPlaces > 0) {
        focus = S->placeRows[cur];
    }
    if (focus) {
        lv_group_focus_obj(focus);
        lv_obj_scroll_to_view(focus, LV_ANIM_OFF);
    }
    updateStatus();
    ESP_LOGI(TAG, "rebuilt %u places, %u rows in %u ms", (unsigned)S->nPlaces, (unsigned)S->nRows,
             (unsigned)((esp_timer_get_time() - t0) / 1000));
}

void updateStatus()
{
    if (s_status == nullptr) return;
    char buf[200];
    const hb::feeds::Progress p = hb::feeds::progress();
    if (p.syncing) {
        snprintf(buf, sizeof buf, "Syncing with FreshRSS...");
    } else if (p.running) {
        snprintf(buf, sizeof buf, "Updating %d of %d...", p.done + 1 > p.total ? p.total : p.done + 1, p.total);
    } else if (!hb::feeds::available()) {
        buf[0] = 0;
    } else if (S->lastUpdate[0]) {
        snprintf(buf, sizeof buf, "updated %s  -  %u feed%s  -  %u unread", S->lastUpdate, (unsigned)S->feedCount,
                 S->feedCount == 1 ? "" : "s", (unsigned)S->unreadAll);
    } else {
        snprintf(buf, sizeof buf, "%u feed%s  -  %u unread", (unsigned)S->feedCount, S->feedCount == 1 ? "" : "s",
                 (unsigned)S->unreadAll);
    }
    lv_label_set_text(s_status, buf);
}

// ---- the article ------------------------------------------------------------------------

void setFaces();

void showArticle(bool on)
{
    S->article = on;
    lv_obj_set_flag(s_article, LV_OBJ_FLAG_HIDDEN, !on);
    lv_obj_set_flag(s_listView, LV_OBJ_FLAG_HIDDEN, on);
    hb::shell::setViewTitle(on ? "Article" : nullptr);
    setFaces();
}

void openArticle(int row)
{
    if (row < 0 || row >= (int)S->nRows) return;
    S->art = S->rows[row];
    S->artIndex = row;
    copy(S->keepFeed, sizeof S->keepFeed, S->art.feedId);
    copy(S->keepItem, sizeof S->keepItem, S->art.itemId);
    S->keepIndex = row;
    hb::feeds::withData(collectArticle, nullptr);
    lv_label_set_text(s_artTitle, S->artFullTitle);
    char when[48], meta[256];
    fmtFull(S->art.date, when, sizeof when);
    snprintf(meta, sizeof meta, "%s  -  %s%s%.120s", S->art.feedTitle, when, S->artAuthor[0] ? "  -  " : "", S->artAuthor);
    lv_label_set_text(s_artMeta, meta);
    lv_label_set_text(s_artText, S->artText[0] ? S->artText : "(This item has no text in the feed.)");
    char link[hb::feed::kMaxUrl + 16];
    snprintf(link, sizeof link, "%s%s", S->artLink[0] ? "Link: " : "", S->artLink);
    lv_label_set_text(s_artLink, link);
    lv_obj_set_style_text_font(s_artText, hb::theme::bodyAtZoom(s_zoom), 0);
    lv_obj_scroll_to_y(s_article, 0, LV_ANIM_OFF);
    showArticle(true);
    if (!S->art.read) {
        S->art.read = true;
        hb::feeds::setRead(S->art.feedId, S->art.itemId, true);  // opening marks it read (§3)
    }
}

void closeArticle()
{
    showArticle(false);
    rebuild();
}

// The article's row in the list as it is now; -1 when it left it (All unread).
int artRowNow() { return findRow(S->art.feedId, S->art.itemId); }

void stepArticle(int dir)
{
    int at = artRowNow();
    int to;
    if (at >= 0) to = at + dir;
    else to = dir > 0 ? S->artIndex : S->artIndex - 1;  // the rows moved up into its place
    if (to < 0 || to >= (int)S->nRows) {
        hb::shell::toast(dir > 0 ? "That was the last item" : "That was the first item");
        return;
    }
    openArticle(to);
}

void nextUnread()
{
    const int at = artRowNow();
    const int from = at >= 0 ? at : S->artIndex - 1;
    const int to = fv::nextUnread(S->vrows, S->nRows, from);
    if (to < 0) {
        hb::shell::toast("No more unread items here");
        return;
    }
    openArticle(to);
}

void scrollArticle(int dy)
{
    const int32_t bottom = lv_obj_get_scroll_bottom(s_article);
    const int32_t top = lv_obj_get_scroll_y(s_article);
    if (dy > 0 && dy > bottom) dy = bottom;
    if (dy < 0 && -dy > top) dy = -top;
    if (dy) lv_obj_scroll_by(s_article, 0, -dy, LV_ANIM_OFF);
}

void pageDown()
{
    if (lv_obj_get_scroll_bottom(s_article) <= 0) {
        nextUnread();  // Space at the end goes on to the next unread item (§3)
        return;
    }
    scrollArticle(lv_obj_get_content_height(s_article) - 60);
}

// ---- commands ---------------------------------------------------------------------------

// The item a command acts on: the article, else the focused row.
const RowData *target()
{
    if (S->article) return &S->art;
    const int i = focusedItem();
    return i >= 0 ? &S->rows[i] : nullptr;
}

void cmdUpdate()
{
    const hb::feeds::Start s = hb::feeds::updateAll();
    if (s != hb::feeds::Start::Started) hb::shell::toast(hb::feeds::startText(s));
    s_wasRunning = hb::feeds::progress().running;
    updateStatus();
}

void onSubscribeDone(bool ok)
{
    if (!ok || S->url[0] == 0) return;
    const hb::feeds::Start s = hb::feeds::subscribe(S->url);
    hb::shell::toast(s == hb::feeds::Start::Started ? "Subscribing..." : hb::feeds::startText(s));
    s_wasRunning = hb::feeds::progress().running;
    updateStatus();
}

void cmdSubscribe()
{
    if (!hb::feeds::available()) {
        hb::shell::toast("Feeds need the card");
        return;
    }
    S->url[0] = 0;
    lv_obj_t *body = hb::dialog::open("Subscribe", 760, onSubscribeDone);
    hb::dialog::addText(body, "Address", S->url, sizeof S->url, false);
    hb::dialog::addInfo(body, "", "The feed's address, e.g. example.com/feed.xml");
}

void cmdMarkRead()
{
    const RowData *r = target();
    if (!r) {
        hb::shell::toast("Choose an item first");
        return;
    }
    const bool to = !r->read;
    hb::feeds::setRead(r->feedId, r->itemId, to);
    if (S->article) S->art.read = to;
    hb::shell::toast(to ? "Marked read" : "Marked unread");
}

void cmdStar()
{
    const RowData *r = target();
    if (!r) {
        hb::shell::toast("Choose an item first");
        return;
    }
    const bool to = !r->starred;
    hb::feeds::setStarred(r->feedId, r->itemId, to);
    if (S->article) S->art.starred = to;
    hb::shell::toast(to ? "Starred" : "Not starred");
}

void onMarkAllDone(bool ok)
{
    if (!ok) return;
    const PlaceData &p = S->places[curPlaceIndex()];
    size_t n = 0;
    if (p.kind == fv::PlaceKind::Feed) {
        n = hb::feeds::markAllRead(p.feedId);
    } else if (p.kind == fv::PlaceKind::Category) {
        n = hb::feeds::markCategoryRead(p.cat);
    } else if (p.kind == fv::PlaceKind::Unread) {
        n = hb::feeds::markAllRead(nullptr);
    } else {
        for (size_t i = 0; i < S->nRows; ++i)
            if (!S->rows[i].read && hb::feeds::setRead(S->rows[i].feedId, S->rows[i].itemId, true)) ++n;
    }
    char t[48];
    snprintf(t, sizeof t, "%u marked read", (unsigned)n);
    hb::shell::toast(t);
}

void cmdMarkAll()
{
    if (S->nPlaces == 0) return;
    const PlaceData &p = S->places[curPlaceIndex()];
    size_t unread = p.kind == fv::PlaceKind::Starred ? 0 : p.unread;
    if (p.kind == fv::PlaceKind::Starred)
        for (size_t i = 0; i < S->nRows; ++i) unread += S->rows[i].read ? 0 : 1;
    if (unread == 0) {
        hb::shell::toast("Nothing unread here");
        return;
    }
    char q[96];
    snprintf(q, sizeof q, "Mark %u item%s in %s read?", (unsigned)unread, unread == 1 ? "" : "s", p.title);
    lv_obj_t *body = hb::dialog::open("Mark all read", 640, onMarkAllDone);
    hb::dialog::addInfo(body, "", q);
}

void onUnsubscribeDone(bool ok)
{
    if (!ok) return;
    const hb::feeds::Start st = hb::feeds::unsubscribe(S->dlgFeed);
    if (st != hb::feeds::Start::Started) {
        hb::shell::toast(hb::feeds::startText(st));
        return;
    }
    if (S->curKind == fv::PlaceKind::Feed && strcmp(S->curFeedId, S->dlgFeed) == 0) S->curKind = fv::PlaceKind::Unread;
    s_wasRunning = hb::feeds::progress().running;  // with FreshRSS: the outcome is toasted when it answers
    if (!s_wasRunning) hb::shell::toast("Unsubscribed");
}

void askUnsubscribe(void *)
{
    char q[160];
    snprintf(q, sizeof q, "Remove %.80s and its %u items from the card%s?", S->rename, (unsigned)S->dlgCount,
             hb::feeds::accountInfo(nullptr, 0, nullptr, 0) ? " and from FreshRSS" : "");
    lv_obj_t *body = hb::dialog::open("Unsubscribe", 700, onUnsubscribeDone);
    hb::dialog::addInfo(body, "", q);
}

bool feedDialogKeys(uint32_t code, uint8_t mods)
{
    if (mods == kCtrl && code == 'x') {
        askUnsubscribe(nullptr);
        return true;
    }
    return false;
}

struct FeedInfo {
    char url[hb::feed::kMaxUrl + 1];
    char title[hb::feed::kMaxTitle + 1];
    char result[96];
    char items[48];
};
FeedInfo *s_info = nullptr;  // PSRAM

void collectFeed(const hb::feeds::Data &d, void *)
{
    for (size_t i = 0; i < fs::feedCount(d.feeds); ++i) {
        const cJSON *f = feedJson(d, (int)i);
        if (strcmp(hb::json::str(f, "id", ""), S->dlgFeed) != 0) continue;
        copy(s_info->url, sizeof s_info->url, hb::json::str(f, "url", ""));
        copy(s_info->title, sizeof s_info->title, hb::json::str(f, "title", ""));
        char when[48];
        fmtFull(hb::json::num(f, "updatedUtc", 0), when, sizeof when);
        const char *err = hb::json::str(f, "error", "");
        snprintf(s_info->result, sizeof s_info->result, "%s%s%s", when[0] ? when : "never", when[0] ? "  -  " : "",
                 !when[0] ? "" : err[0] ? err : "OK");
        const cJSON *its = d.items(i);
        S->dlgCount = fs::itemCount(its);
        snprintf(s_info->items, sizeof s_info->items, "%u, %u unread", (unsigned)S->dlgCount,
                 (unsigned)fs::unreadCount(its));
        return;
    }
    s_info->url[0] = 0;
}

void onFeedDone(bool ok)
{
    if (ok && strcmp(S->rename, s_info->title) != 0) hb::feeds::rename(S->dlgFeed, S->rename);
}

void cmdFeed()
{
    const char *id = nullptr;
    if (const RowData *r = target()) id = r->feedId;
    const int fp = focusedPlace();
    const PlaceData &cp = S->places[fp >= 0 ? fp : curPlaceIndex()];
    if ((fp >= 0 || !id) && S->nPlaces && cp.kind == fv::PlaceKind::Feed) id = cp.feedId;
    if (!id || !id[0]) {
        hb::shell::toast("Choose a feed first");
        return;
    }
    copy(S->dlgFeed, sizeof S->dlgFeed, id);
    hb::feeds::withData(collectFeed, nullptr);
    if (!s_info->url[0]) return;
    copy(S->rename, sizeof S->rename, s_info->title);
    lv_obj_t *body = hb::dialog::open("Feed", 860, onFeedDone);
    hb::dialog::addText(body, "Title", S->rename, sizeof S->rename, false);
    hb::dialog::addInfo(body, "Address", s_info->url);
    hb::dialog::addInfo(body, "Last update", s_info->result);
    hb::dialog::addInfo(body, "Items", s_info->items);
    hb::dialog::addButton("[Ctrl+X] Unsubscribe", askUnsubscribe, nullptr);
    hb::dialog::setKeyHandler(feedDialogKeys);
}

void cmdBack()
{
    if (S->article) closeArticle();
}

void cmdPanes()
{
    if (S->article) return;
    if (focusedItem() >= 0 || s_drawn == 0) {
        if (S->nPlaces) lv_group_focus_obj(S->placeRows[curPlaceIndex()]);
    } else {
        lv_group_focus_obj(S->itemRows[0]);
    }
}

void cmdNext() { S->article ? stepArticle(1) : void(); }
void cmdPrev() { S->article ? stepArticle(-1) : void(); }
void cmdOpen()
{
    const int i = focusedItem();
    if (i >= 0) openArticle(i);
}

// ---- the app ----------------------------------------------------------------------------

const hb::shell::App *appPtr();

// The toolbar is the list's commands, and in an article Back, Previous, Next
// and Star (touch complete: the article has no other way out; faces swapped
// in showArticle).
void tool0() { S->article ? closeArticle() : cmdUpdate(); }
void tool1() { S->article ? stepArticle(-1) : cmdSubscribe(); }
void tool2() { S->article ? stepArticle(1) : cmdMarkRead(); }
void tool3() { S->article ? cmdStar() : cmdFeed(); }
const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_REFRESH, "Update", tool0, "Ctrl+U"},
    {LV_SYMBOL_PLUS, "Subscribe", tool1, "Ctrl+N"},
    {LV_SYMBOL_EYE_OPEN, "Mark read", tool2, "Ctrl+M"},
    {LV_SYMBOL_SETTINGS, "Feed...", tool3, "Ctrl+E"},
};
const hb::shell::Tool kArticleTools[] = {
    {LV_SYMBOL_LEFT, "Back", nullptr, "Esc"},
    {LV_SYMBOL_UP, "Previous", nullptr, "Left"},
    {LV_SYMBOL_DOWN, "Next", nullptr, "Right"},
    {LV_SYMBOL_OK, "Star", nullptr, "Ctrl+S"},
};

void setFaces()
{
    const hb::shell::Tool *t = S->article ? kArticleTools : kTools;
    for (int i = 0; i < 4; ++i) hb::shell::setToolFace(appPtr(), i, t[i].symbol, t[i].label, t[i].shortcut);
}
// ---- FreshRSS (feeds.md §7a) ------------------------------------------------------------

void onSignInDone(bool ok)
{
    if (!ok) {
        memset(S->frPass, 0, sizeof S->frPass);
        return;
    }
    const hb::feeds::Start st = hb::feeds::signIn(S->frServer, S->frUser, S->frPass);
    memset(S->frPass, 0, sizeof S->frPass);  // the store keeps it (NVS) only if FreshRSS takes it
    hb::shell::toast(st == hb::feeds::Start::Started ? "Signing in to FreshRSS..." : hb::feeds::startText(st));
    s_wasRunning = hb::feeds::progress().running;
}

void signOut(void *)
{
    hb::dialog::close(false);
    if (!hb::feeds::signOut()) hb::shell::toast("Wait for the update to finish");
    else hb::shell::toast("Signed out of FreshRSS");
}

bool accountKeys(uint32_t code, uint8_t mods)
{
    if (mods == kCtrl && code == 'x') {
        signOut(nullptr);
        return true;
    }
    return false;
}

void cmdAccount()
{
    char server[160], user[96];
    if (hb::feeds::accountInfo(server, sizeof server, user, sizeof user)) {
        lv_obj_t *body = hb::dialog::open("FreshRSS account", 860, nullptr);
        hb::dialog::addInfo(body, "Server", server);
        hb::dialog::addInfo(body, "User", user);
        hb::dialog::addInfo(body, "", "Ctrl+U syncs the feed list, read and starred.");
        hb::dialog::addButton("[Ctrl+X] Sign out", signOut, nullptr);
        hb::dialog::setKeyHandler(accountKeys);
        return;
    }
    if (!S->frServer[0]) copy(S->frServer, sizeof S->frServer, "http://");
    memset(S->frPass, 0, sizeof S->frPass);
    lv_obj_t *body = hb::dialog::open("FreshRSS account", 860, onSignInDone);
    lv_obj_t *serverField = hb::dialog::addText(body, "Server", S->frServer, sizeof S->frServer, false);
    hb::dialog::addText(body, "User", S->frUser, sizeof S->frUser, false);
    hb::dialog::addText(body, "API password", S->frPass, sizeof S->frPass, true);
    hb::dialog::addInfo(body, "", "The API password is set in FreshRSS: Settings, Profile.");
    hb::dialog::focus(serverField);
}

void onAskDone(bool ok)
{
    const hb::feeds::Start st = hb::feeds::answerFirstSync(ok);
    if (st != hb::feeds::Start::Started) hb::shell::toast(hb::feeds::startText(st));
    s_wasRunning = hb::feeds::progress().running;
}

// After a run: the first sync found feeds FreshRSS does not have.
void askFirstSync()
{
    if (hb::dialog::isOpen()) return;
    const int n = hb::feeds::firstSyncQuestion(S->askTitles, sizeof S->askTitles);
    if (n == 0) return;
    char q[96];
    snprintf(q, sizeof q, "Add these %d feed%s to FreshRSS? No removes %s from the Tab5.", n, n == 1 ? "" : "s",
             n == 1 ? "it" : "them");
    lv_obj_t *body = hb::dialog::open("FreshRSS", 860, onAskDone);
    hb::dialog::addInfo(body, "", q);
    hb::dialog::addInfo(body, "", S->askTitles);
}

const hb::shell::MenuItem kFeedsMenu[] = {
    {"Update all", "Ctrl+U", 'u', kCtrl, cmdUpdate},
    {"Subscribe...", "Ctrl+N", 'n', kCtrl, cmdSubscribe},
    {"Feed: rename, unsubscribe...", "Ctrl+E", 'e', kCtrl, cmdFeed},
    {"FreshRSS account...", nullptr, 0, 0, cmdAccount},
};
const hb::shell::MenuItem kItemMenu[] = {
    {"Open", "Enter", 0, 0, cmdOpen},
    {"Mark read / unread", "Ctrl+M", 'm', kCtrl, cmdMarkRead},
    {"Mark all here read...", "Ctrl+A", 'a', kCtrl, cmdMarkAll},
    {"Star / unstar", "Ctrl+S", 's', kCtrl, cmdStar},
};
const hb::shell::MenuItem kViewMenu[] = {
    {"Next item (article)", "Right", 0, 0, cmdNext},
    {"Previous item (article)", "Left", 0, 0, cmdPrev},
    {"Next unread (at the end)", "Space", 0, 0, pageDown},
    {"Back to the list", "Esc", 0, 0, cmdBack},
    {"Places / items", "Tab", 0, 0, cmdPanes},
};
template <size_t N> constexpr int countOf(const hb::shell::MenuItem (&)[N]) { return (int)N; }
const hb::shell::Menu kMenus[] = {{"Feeds", kFeedsMenu, countOf(kFeedsMenu)},
                                  {"Item", kItemMenu, countOf(kItemMenu)},
                                  {"View", kViewMenu, countOf(kViewMenu)}};

bool onKey(const hb::input::KeyEvent &ev)
{
    if (!ev.pressed) return false;
    const uint32_t c = ev.key.code;
    if (S->article) {
        if (ev.key.mods == kCtrl) {
            if (c == kKeyDown) stepArticle(1);
            else if (c == kKeyUp) stepArticle(-1);
            else return false;
            return true;
        }
        if (ev.key.mods != 0) return false;
        const int line = 48, page = lv_obj_get_content_height(s_article) - 60;
        switch (c) {
            case kKeyEsc: closeArticle(); return true;
            case kKeyLeft: stepArticle(-1); return true;   // previous / next item: plain keys,
            case kKeyRight: stepArticle(1); return true;   // shown on the toolbar
            case kKeyDown: scrollArticle(line); return true;
            case kKeyUp: scrollArticle(-line); return true;
            case ' ': pageDown(); return true;
            case kKeyPageDown: scrollArticle(page); return true;
            case kKeyPageUp: scrollArticle(-page); return true;
            case kKeyHome: scrollArticle(-1000000); return true;
            case kKeyEnd: scrollArticle(1000000); return true;
            default: return true;  // nothing in the article takes text
        }
    }
    if (ev.key.mods == 0 && c == kKeyNext) {
        cmdPanes();
        return true;
    }
    return false;  // arrows and Enter go to the lists; Esc leaves the app
}

void poll(lv_timer_t *)
{
    if (hb::feeds::importStep()) {  // parses on this task; said even if Feeds is not in front
        char msg[160];
        hb::feeds::lastMessage(msg, sizeof msg);
        if (msg[0]) hb::shell::toast(msg);
    }
    if (!visible()) return;
    const bool running = hb::feeds::progress().running;
    if (s_wasRunning && !running) {  // a run ended: say how it went
        char msg[160];
        hb::feeds::lastMessage(msg, sizeof msg);
        if (msg[0]) hb::shell::toast(msg);
        askFirstSync();
    }
    s_wasRunning = running;
    if (hb::feeds::revision() != s_shownRev) {
        if (S->article) {
            s_shownRev = hb::feeds::revision();
            hb::feeds::withData(collect, nullptr);  // the rows for next / previous, not drawn
        } else {
            rebuild();
        }
    }
    updateStatus();
}

void create(lv_obj_t *content)
{
    S = static_cast<State *>(heap_caps_calloc(1, sizeof(State), MALLOC_CAP_SPIRAM));
    s_info = static_cast<FeedInfo *>(heap_caps_calloc(1, sizeof(FeedInfo), MALLOC_CAP_SPIRAM));
    if (S) S->artText = static_cast<char *>(heap_caps_calloc(1, hb::feed::kMaxText + 1, MALLOC_CAP_SPIRAM));
    if (!S || !s_info || !S->artText) {
        ESP_LOGE(TAG, "no memory for Feeds");
        label(content, "Out of memory.", Font::Body, true);
        return;
    }
    S->keepIndex = -1;
    S->curKind = fv::PlaceKind::Unread;
    s_root = content;
    s_group = lv_group_create();
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);

    s_empty = label(content, "", Font::Body, true);
    lv_obj_set_style_pad_all(s_empty, 24, 0);

    // The list: places on the left, the items of the chosen one on the right.
    s_listView = plainBox(content);
    lv_obj_set_width(s_listView, LV_PCT(100));
    lv_obj_set_flex_grow(s_listView, 1);
    lv_obj_set_flex_flow(s_listView, LV_FLEX_FLOW_ROW);

    lv_obj_t *left = plainBox(s_listView);
    lv_obj_set_size(left, 330, LV_PCT(100));
    lv_obj_add_style(left, hb::theme::recessed(), 0);
    s_places = hb::widgets::listCreate(left, s_group, 1);

    lv_obj_t *right = plainBox(s_listView);
    lv_obj_set_height(right, LV_PCT(100));
    lv_obj_set_flex_grow(right, 1);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    s_itemsHead = label(right, "", Font::BodyBold);
    lv_obj_set_style_pad_hor(s_itemsHead, 16, 0);
    lv_obj_set_style_pad_top(s_itemsHead, 8, 0);
    s_items = hb::widgets::listCreate(right, s_group, 1);
    lv_obj_set_width(s_items, LV_PCT(100));
    lv_obj_set_flex_grow(s_items, 1);
    lv_obj_add_event_cb(s_items, onItemsScrolled, LV_EVENT_SCROLL_END, nullptr);
    // The heading floats over the top of the list with its own background,
    // drawn last, so rows scrolled up pass under it rather than through it.
    lv_obj_add_flag(s_itemsHead, LV_OBJ_FLAG_FLOATING);
    lv_obj_set_width(s_itemsHead, LV_PCT(100));
    lv_obj_set_style_pad_bottom(s_itemsHead, 6, 0);
    lv_obj_add_style(s_itemsHead, hb::theme::field(), 0);
    lv_obj_align(s_itemsHead, LV_ALIGN_TOP_LEFT, 0, -40);  // aligned to the content area: up into the padding
    lv_obj_move_foreground(s_itemsHead);
    lv_obj_set_style_pad_top(right, 40, 0);  // room for it above the first row

    // The article, in place of the list.
    s_article = lv_obj_create(content);
    lv_obj_remove_style_all(s_article);
    lv_obj_set_width(s_article, LV_PCT(100));
    lv_obj_set_flex_grow(s_article, 1);
    lv_obj_set_flex_flow(s_article, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s_article, 32, 0);
    lv_obj_set_style_pad_ver(s_article, 20, 0);
    lv_obj_set_style_pad_row(s_article, 10, 0);
    lv_obj_set_scroll_dir(s_article, LV_DIR_VER);
    hb::theme::scrollable(s_article);
    s_artTitle = label(s_article, "", Font::Heading);
    s_artMeta = label(s_article, "", Font::Body, true);
    lv_obj_t *rule = plainBox(s_article);
    lv_obj_set_size(rule, LV_PCT(100), 2);
    lv_obj_add_style(rule, hb::theme::inkFill(), 0);
    s_artText = label(s_article, "", Font::Body);
    s_artLink = label(s_article, "", Font::Fine, true);
    for (lv_obj_t *l : {s_artTitle, s_artMeta, s_artText, s_artLink}) {
        lv_obj_set_width(l, LV_PCT(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    }
    lv_obj_add_flag(s_article, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *strip = plainBox(content);
    lv_obj_set_size(strip, LV_PCT(100), 40);
    lv_obj_add_style(strip, hb::theme::field(), 0);
    lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(strip, 16, 0);
    s_status = label(strip, "", Font::Body);

    lv_timer_create(poll, 400, nullptr);
    rebuild();
    s_fresh = true;
}

void onShow()
{
    if (!S) return;
    hb::shell::setViewTitle(S->article ? "Article" : nullptr);
    setFaces();
    if (s_fresh) {  // create() has just drawn it
        s_fresh = false;
        return;
    }
    if (!S->article) rebuild();
}

void onZoom(int level)
{
    s_zoom = level;
    if (!S) return;
    hb::widgets::listSetZoom(s_items, level);
    lv_obj_set_style_text_font(s_artText, hb::theme::bodyAtZoom(level), 0);
}

lv_group_t *group() { return s_group; }

const hb::shell::App kApp = {
    "feeds", "Feeds", HB_ICON_FEEDS, kTools, 4, kMenus, 3, create, onShow, nullptr, onKey, group, onZoom,
};

const hb::shell::App *appPtr() { return &kApp; }

}  // namespace

const hb::shell::App *app() { return &kApp; }
void importPath(const char *path, bool)
{
    hb::shell::switchToApp("feeds");
    const hb::feeds::Start st = hb::feeds::importOpml(path);
    hb::shell::toast(st == hb::feeds::Start::Started ? "Importing the feed list..." : hb::feeds::startText(st));
}

// ---- the dashboard's headlines ----------------------------------------------------------

namespace {

struct HeadlineIds {
    char feedId[fs::kIdLen + 1];
    char itemId[hb::feed::kMaxUrl + 1];
};
HeadlineIds *s_headIds = nullptr;  // kMaxHeadlines, PSRAM
int s_headCount = 0;

struct HeadlineRead {
    Headline *out;
    int max;
    int n;
    size_t unread;
};

void collectHeadlines(const hb::feeds::Data &d, void *ctx)
{
    HeadlineRead &h = *static_cast<HeadlineRead *>(ctx);
    fv::Row rows[kMaxHeadlines];
    fv::Place all;
    all.kind = fv::PlaceKind::Unread;
    const size_t n = fv::rows(d.feeds, d.items, all, rows, (size_t)h.max, &h.unread);
    for (size_t i = 0; i < n; ++i) {
        const cJSON *f = feedJson(d, rows[i].feed);
        const cJSON *it = fs::itemAt(const_cast<cJSON *>(d.items((size_t)rows[i].feed)), (size_t)rows[i].item);
        Headline &o = h.out[i];
        copy(o.title, sizeof o.title, hb::json::str(it, "title", ""));
        if (!o.title[0]) copy(o.title, sizeof o.title, "(no title)");
        feedTitle(f, o.feed, sizeof o.feed);
        o.dateUtc = rows[i].dateUtc;
        copy(s_headIds[i].feedId, sizeof s_headIds[i].feedId, hb::json::str(f, "id", ""));
        copy(s_headIds[i].itemId, sizeof s_headIds[i].itemId, hb::json::str(it, "id", ""));
    }
    h.n = (int)n;
}

}  // namespace

int headlines(Headline *out, int max, size_t *unread)
{
    if (unread) *unread = 0;
    s_headCount = 0;
    if (max > kMaxHeadlines) max = kMaxHeadlines;
    if (out == nullptr || max <= 0 || !hb::feeds::available()) return 0;
    if (s_headIds == nullptr) {
        s_headIds = static_cast<HeadlineIds *>(heap_caps_calloc(kMaxHeadlines, sizeof(HeadlineIds), MALLOC_CAP_SPIRAM));
        if (s_headIds == nullptr) return 0;
    }
    HeadlineRead h = {out, max, 0, 0};
    hb::feeds::withData(collectHeadlines, &h);
    s_headCount = h.n;
    if (unread) *unread = h.unread;
    return h.n;
}

void openHeadline(int index)
{
    hb::shell::switchToApp("feeds");
    if (S == nullptr || index < 0 || index >= s_headCount) return;
    // All unread, rebuilt now: the headline is among its newest rows unless
    // it was read or went since the dashboard drew it.
    S->curKind = fv::PlaceKind::Unread;
    S->curFeedId[0] = S->curCat[0] = 0;
    if (S->article) showArticle(false);
    rebuild();
    const int r = findRow(s_headIds[index].feedId, s_headIds[index].itemId);
    if (r >= 0) openArticle(r);
    else hb::shell::toast("That item is no longer unread");
}

uint32_t revision() { return hb::feeds::revision(); }

}  // namespace hb::app::feeds
