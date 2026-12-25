// Files: browse the card, open, rename, move, delete (docs/apps/files.md).
// A places pane (Home and its folders, the card, app data), a path bar with
// Back, Up and a tappable path, and a table with a type icon per row. A file
// opens in the app that registered its type (hb_open.h). Every operation goes
// through hb_store; a delete always asks first.

#include "hb_app_files.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>
#include <strings.h>

#include "files_model.h"
#include "hb_dialog.h"
#include "hb_focus.h"
#include "hb_icons.h"
#include "hb_json.h"
#include "hb_keymap.h"
#include "hb_open.h"
#include "hb_store.h"
#include "hb_usb.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::app::files {

using namespace hb::keymap;
using hb::open::Kind;
using hb::theme::Font;
using hb::widgets::label;
using hb::widgets::plainBox;

namespace {

// Files' top is the user's Home: the device's own files (/sd/5herbet, the
// card's first partition) are never listed (DECISIONS 2026-12-19 "two partitions").
constexpr const char *kCardRoot = hb::store::kHome;
constexpr size_t kMaxItems = 1000;  // a folder larger than this shows its first 1000
constexpr int kPlacesW = 220;
constexpr int kHistory = 16;

struct Entry {
    char name[128];
    bool dir;
    uint32_t size;
    int64_t mtime;
};

struct Place {
    const char *name;
    const char *icon;
    const char *path;
};
const Place kPlaces[] = {
    {"Home", LV_SYMBOL_HOME, hb::store::kHome},
    {"Documents", LV_SYMBOL_FILE, hb::store::kDocuments},
    {"Journal", LV_SYMBOL_EDIT, hb::store::kJournal},
    {"Pictures", LV_SYMBOL_IMAGE, hb::store::kPictures},
    {"Music", LV_SYMBOL_AUDIO, hb::store::kMusic},
    {"Books", HB_ICON_BOOK, hb::store::kBooks},
    {"Downloads", LV_SYMBOL_DOWNLOAD, hb::store::kDownloads},
    {"Recordings", HB_ICON_RECORD, hb::store::kRecordings},
    {"USB drive", LV_SYMBOL_USB, hb::copyplan::kDrive},  // docs/apps/usb-drives.md
};
constexpr int kPlaceCount = (int)(sizeof kPlaces / sizeof kPlaces[0]);

enum Kinds : uint8_t { kItem, kNone };

lv_obj_t *s_root = nullptr, *s_places = nullptr, *s_main = nullptr, *s_bar = nullptr, *s_list = nullptr;
lv_obj_t *s_placeRows[kPlaceCount];
hb::focus::List *s_focus = nullptr;
hb::json::Vec<Entry> *s_items = nullptr;
char s_dir[320] = "/sd/Home";
char (*s_back)[320] = nullptr;  // Back history (PSRAM)
int s_backCount = 0;
Sort s_sort = Sort::Name;
bool s_truncated = false;
bool s_hidden = false;   // names starting with '.' (macOS leaves many on a card)
bool s_inPlaces = false; // Tab moves the keyboard between the places and the list
int s_placeSel = 0;
char s_keep[128] = {};  // the name to focus after a rebuild
hb::json::Vec<hb::copyplan::Text> *s_marks = nullptr;  // names marked here, for Copy
lv_obj_t *s_progress = nullptr;  // the copy's line, under the list
hb::usb::Status s_usb;           // as last seen by the timer

template <typename T>
T *psNew()
{
    return new (lv_malloc(sizeof(T))) T();
}

// On the USB drive: its folders come from hb_usb, and files are only copied.
bool onDrive() { return hb::copyplan::onDrive(s_dir); }
bool atRoot() { return strcmp(s_dir, kCardRoot) == 0 || strcmp(s_dir, hb::copyplan::kDrive) == 0; }

bool join(char *out, size_t n, const char *dir, const char *name)
{
    return snprintf(out, n, "%s/%s", dir, name) < (int)n;
}

bool under(const char *path, const char *dir)
{
    const size_t n = strlen(dir);
    return strncmp(path, dir, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

const char *kindIcon(Kind k)
{
    switch (k) {
        case Kind::Folder: return LV_SYMBOL_DIRECTORY;
        case Kind::Image: return LV_SYMBOL_IMAGE;
        case Kind::Audio: return LV_SYMBOL_AUDIO;
        case Kind::Video: return LV_SYMBOL_VIDEO;
        case Kind::Book: return HB_ICON_BOOK;
        case Kind::Document: return LV_SYMBOL_EDIT;
        default: return LV_SYMBOL_FILE;
    }
}

void collect(const hb::store::DirEntry &e, void *)
{
    if (!s_hidden && e.name[0] == '.') return;
    if (s_items->size() >= kMaxItems) {
        s_truncated = true;
        return;
    }
    Entry x{};
    snprintf(x.name, sizeof x.name, "%s", e.name);
    x.dir = e.dir;
    x.size = e.size;
    x.mtime = e.mtime;
    s_items->push_back(x);
}

void fmtWhen(int64_t t, char *buf, size_t n)
{
    if (t <= 0) {
        snprintf(buf, n, "-");
        return;
    }
    const time_t tt = (time_t)t, now = ::time(nullptr);
    struct tm l, nl;
    localtime_r(&tt, &l);
    localtime_r(&now, &nl);
    strftime(buf, n, l.tm_year == nl.tm_year ? "%d %b %H:%M" : "%d %b %Y", &l);
}

void fmtSize(uint32_t size, char *buf, size_t n)
{
    if (size < 1024) snprintf(buf, n, "%u B", (unsigned)size);
    else if (size < 1024 * 1024) snprintf(buf, n, "%u KB", (unsigned)((size + 1023) / 1024));
    else snprintf(buf, n, "%u.%u MB", (unsigned)(size >> 20), (unsigned)(((size & 0xFFFFF) * 10) >> 20));
}

const Entry *focusedEntry()
{
    const hb::focus::Item *it = s_focus->focused();
    if (it == nullptr || it->kind != kItem || it->index >= (int)s_items->size()) return nullptr;
    return &(*s_items)[(size_t)it->index];
}

void rebuild();

// ---- navigation ---------------------------------------------------------------------------

void go(const char *path, bool remember)
{
    if (strcmp(path, s_dir) == 0) return;
    if (remember) {
        if (s_backCount == kHistory) {
            memmove(s_back[0], s_back[1], sizeof s_back[0] * (kHistory - 1));
            --s_backCount;
        }
        snprintf(s_back[s_backCount++], sizeof s_back[0], "%s", s_dir);
    }
    // Only the user's Home is shown: the device's own files are never listed,
    // whoever asks (DECISIONS 2026-12-19 "two partitions").
    if (!under(path, hb::store::kHome) && !hb::copyplan::onDrive(path)) path = hb::store::kHome;
    snprintf(s_dir, sizeof s_dir, "%s", path);
    s_keep[0] = '\0';
    s_marks->clear();
    // The port has power only once someone looks for a drive (it costs battery
    // and 9 KB of internal memory).
    if (onDrive() && (s_usb.phase == hb::usb::Phase::Off || s_usb.phase == hb::usb::Phase::Ejected)) hb::usb::powerOn();
    rebuild();
}

void back()
{
    if (s_backCount == 0) {
        hb::shell::toast("Nothing to go back to");
        return;
    }
    char to[320];
    snprintf(to, sizeof to, "%s", s_back[--s_backCount]);
    go(to, false);
}

void up()
{
    if (atRoot()) return;
    char to[320];
    snprintf(to, sizeof to, "%s", s_dir);
    char *slash = strrchr(to, '/');
    char keep[128];
    snprintf(keep, sizeof keep, "%s", slash + 1);  // the folder we came out of
    *slash = '\0';
    if (to[0] == '\0') snprintf(to, sizeof to, "%s", kCardRoot);
    go(to, true);
    snprintf(s_keep, sizeof s_keep, "%s", keep);
    rebuild();  // focus the folder we left
}

void enter(const char *name)
{
    char path[320];
    if (!join(path, sizeof path, s_dir, name)) {
        hb::shell::toast("Path too long");
        return;
    }
    go(path, true);
}

void details(const Entry &e)
{
    char path[320], size[24], when[32];
    if (!join(path, sizeof path, s_dir, e.name)) return;
    fmtSize(e.size, size, sizeof size);
    fmtWhen(e.mtime, when, sizeof when);
    const Kind kind = hb::open::kindOf(e.name, e.dir);
    const hb::open::Handler *h = e.dir ? nullptr : hb::open::handlerFor(e.name);
    lv_obj_t *body = hb::dialog::open("Details", 820);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "Name", e.name);
    hb::dialog::addInfo(body, "Where", s_dir);
    hb::dialog::addInfo(body, "Kind", hb::open::kindName(kind));
    if (!e.dir) {
        hb::dialog::addInfo(body, "Size", size);
        hb::dialog::addInfo(body, "Opens with", h != nullptr ? h->verb : "no app yet");
    }
    hb::dialog::addInfo(body, "Changed", when);
    if (protectedPath(path)) hb::dialog::addInfo(body, "", "App data: read-only here.");
}

void cmdCopy();

void openEntry(const Entry &e, const hb::open::Handler *h)
{
    char path[320];
    if (!join(path, sizeof path, s_dir, e.name)) return;
    if (h == nullptr) {
        char msg[96];
        snprintf(msg, sizeof msg, "No app opens %s files yet", hb::open::kindName(hb::open::kindOf(e.name)));
        hb::shell::toast(msg);
        details(e);
        return;
    }
    char why[96];
    if (!hb::open::admit(e.name, e.size, why, sizeof why)) {
        hb::shell::toast(why);
        return;
    }
    h->open(path, protectedPath(path));
}

void activate(const hb::focus::Item &)
{
    const Entry *e = focusedEntry();
    if (e == nullptr) return;
    if (e->dir) enter(e->name);
    else if (onDrive()) cmdCopy();  // files open from the card only (D3)
    else openEntry(*e, hb::open::handlerFor(e->name));
}

// ---- the places pane ----------------------------------------------------------------------

// The place the folder is in: the deepest place whose path holds it.
int currentPlace()
{
    int best = -1;
    size_t bestLen = 0;
    for (int i = 0; i < kPlaceCount; ++i) {
        const size_t n = strlen(kPlaces[i].path);
        if (under(s_dir, kPlaces[i].path) && n >= bestLen) {
            best = i;
            bestLen = n;
        }
    }
    return best;
}

void markPlaces()
{
    const int here = currentPlace();
    for (int i = 0; i < kPlaceCount; ++i) {
        lv_obj_t *r = s_placeRows[i];
        if (i == here) lv_obj_add_state(r, LV_STATE_CHECKED);
        else lv_obj_remove_state(r, LV_STATE_CHECKED);
        if (s_inPlaces && i == s_placeSel) lv_obj_add_state(r, LV_STATE_FOCUSED);
        else lv_obj_remove_state(r, LV_STATE_FOCUSED);
    }
}

void buildPlaces()
{
    s_places = plainBox(s_root);
    lv_obj_set_size(s_places, kPlacesW, LV_PCT(100));
    lv_obj_add_style(s_places, hb::theme::recessed(), 0);
    lv_obj_add_style(s_places, hb::theme::rule(), 0);
    lv_obj_set_style_border_side(s_places, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_flex_flow(s_places, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_places, 8, 0);
    lv_obj_set_style_pad_row(s_places, 2, 0);
    for (int i = 0; i < kPlaceCount; ++i) {
        if (i == kPlaceCount - 1) {  // a gap between the home folders and the drive
            lv_obj_t *gap = plainBox(s_places);
            lv_obj_set_size(gap, LV_PCT(100), 10);
        }
        lv_obj_t *r = plainBox(s_places);
        lv_obj_set_size(r, LV_PCT(100), 50);
        lv_obj_set_style_pad_hor(r, 10, 0);
        lv_obj_add_style(r, hb::theme::selected(), LV_STATE_CHECKED);
        lv_obj_add_style(r, hb::theme::focusRing(), LV_STATE_FOCUSED);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *ic = label(r, kPlaces[i].icon, Font::Body);
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_t *t = label(r, kPlaces[i].name, Font::Body);
        lv_obj_align(t, LV_ALIGN_LEFT_MID, 40, 0);
        lv_obj_add_event_cb(r, [](lv_event_t *e) {
            const int i = (int)(intptr_t)lv_event_get_user_data(e);
            s_placeSel = i;
            go(kPlaces[i].path, true);
        }, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_placeRows[i] = r;
    }
}

// ---- the path bar: Back, Up, and the path as buttons --------------------------------------

lv_obj_t *barButton(lv_obj_t *bar, const char *icon, const char *text, int w, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = plainBox(bar);
    lv_obj_set_size(b, w, 48);
    lv_obj_add_style(b, hb::theme::raised(), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_add_style(b, hb::theme::selected(), LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 8, 0);
    if (icon != nullptr) label(b, icon, Font::Body);
    if (text != nullptr) label(b, text, Font::Body);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

// Path segments: the place the path starts at, then each folder below it.
char s_segPaths[12][320];
char s_segNames[12][128];

void buildBar()
{
    s_bar = plainBox(s_main);
    lv_obj_set_size(s_bar, LV_PCT(100), 60);
    lv_obj_set_flex_flow(s_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_bar, 6, 0);
    lv_obj_t *b = barButton(s_bar, LV_SYMBOL_LEFT, "Back", 110, [](lv_event_t *) { back(); }, nullptr);
    if (s_backCount == 0) lv_obj_set_style_text_opa(b, LV_OPA_40, 0);
    lv_obj_t *u = barButton(s_bar, LV_SYMBOL_UP, "Up", 90, [](lv_event_t *) { up(); }, nullptr);
    if (atRoot()) lv_obj_set_style_text_opa(u, LV_OPA_40, 0);

    // The path starts at Home, the top; or at the drive.
    const char *base = onDrive() ? hb::copyplan::kDrive : kCardRoot, *baseName = onDrive() ? "USB drive" : "Home";
    int n = 0;
    snprintf(s_segPaths[n], sizeof s_segPaths[0], "%s", base);
    snprintf(s_segNames[n], sizeof s_segNames[0], "%s", baseName);
    ++n;
    const char *p = s_dir + strlen(base);
    while (*p == '/' && n < 12) {
        const char *next = strchr(p + 1, '/');
        const size_t len = next != nullptr ? (size_t)(next - p - 1) : strlen(p + 1);
        snprintf(s_segNames[n], sizeof s_segNames[0], "%.*s", (int)std::min<size_t>(len, 127), p + 1);
        snprintf(s_segPaths[n], sizeof s_segPaths[0], "%.*s", (int)(p + 1 + len - s_dir), s_dir);
        ++n;
        if (next == nullptr) break;
        p = next;
    }
    // Long paths: the last four segments, "..." before them.
    const int first = n > 4 ? n - 4 : 0;
    if (first > 0) label(s_bar, "...", Font::Body, true);
    for (int i = first; i < n; ++i) {
        if (i > first || first > 0) label(s_bar, LV_SYMBOL_RIGHT, Font::Fine, true);
        lv_obj_t *seg = plainBox(s_bar);
        lv_obj_set_size(seg, LV_SIZE_CONTENT, 44);
        lv_obj_set_style_pad_hor(seg, 8, 0);
        lv_obj_add_style(seg, hb::theme::selected(), LV_STATE_PRESSED);
        lv_obj_add_flag(seg, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *l = label(seg, s_segNames[i], i == n - 1 ? Font::BodyBold : Font::Body, i != n - 1);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_style_max_width(l, 200, 0);
        lv_obj_center(l);
        lv_obj_add_event_cb(seg, [](lv_event_t *e) { go(s_segPaths[(int)(intptr_t)lv_event_get_user_data(e)], true); },
                            LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
}

// ---- the table ----------------------------------------------------------------------------

constexpr int kColName = 44, kColKind = 420, kColDate = 560, kColSize = 730;

lv_obj_t *cell(lv_obj_t *row, const char *text, int x, int w, bool muted)
{
    lv_obj_t *l = label(row, text, Font::Body, muted);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, x, 0);
    return l;
}

void setSort(Sort s)
{
    s_sort = s;
    if (const Entry *e = focusedEntry(); e != nullptr) snprintf(s_keep, sizeof s_keep, "%s", e->name);
    rebuild();
}

bool marked(const char *name)
{
    for (const auto &m : *s_marks)
        if (m == name) return true;
    return false;
}

// What stands where the drive's files would, or null when they are listed.
bool s_driveReading = false, s_driveFailed = false;
const char *driveSays()
{
    switch (s_usb.phase) {
        case hb::usb::Phase::Ready:
            return s_driveFailed ? "This folder could not be read." : s_driveReading ? "Reading..." : nullptr;
        case hb::usb::Phase::Reading: return "Reading the drive...";
        case hb::usb::Phase::Unreadable: return "This drive is not FAT32 (exFAT or NTFS?). Format it as FAT32 on a PC to use it here.";
        case hb::usb::Phase::NotDrive: return "What is plugged in did not answer as a drive.";
        case hb::usb::Phase::Ejected: return "Safe to remove. Ctrl+U reads it again.";
        case hb::usb::Phase::Failed: return "The USB port did not start.";
        default: return "No drive. Plug one into the USB-A port.";
    }
}

void held(lv_event_t *e);

void buildList()
{
    lv_obj_t *head = plainBox(s_main);
    lv_obj_set_size(head, LV_PCT(100), 38);
    lv_obj_add_style(head, hb::theme::recessed(), 0);
    struct Col {
        const char *name;
        int sort;  // -1: not sortable
        int x, w;
    };
    static const Col kCols[] = {{"Name", (int)Sort::Name, kColName, 360},
                                {"Kind", -1, kColKind, 130},
                                {"Date", (int)Sort::Date, kColDate, 160},
                                {"Size", (int)Sort::Size, kColSize, 110}};
    for (const Col &c : kCols) {
        char t[32];
        const bool on = c.sort == (int)s_sort;
        snprintf(t, sizeof t, "%s%s", c.name, on ? " " LV_SYMBOL_DOWN : "");
        lv_obj_t *l = cell(head, t, c.x, c.w, !on);
        if (c.sort < 0) continue;
        lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(l, 8);
        lv_obj_add_event_cb(l, [](lv_event_t *e) { setSort((Sort)(intptr_t)lv_event_get_user_data(e)); },
                            LV_EVENT_CLICKED, (void *)(intptr_t)c.sort);
    }

    s_list = plainBox(s_main);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    hb::theme::scrollable(s_list);

    auto row = [](const char *icon) {
        lv_obj_t *o = plainBox(s_list);
        lv_obj_set_size(o, LV_PCT(100), 46);
        lv_obj_t *ic = label(o, icon, Font::Body);
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, 10, 0);
        return o;
    };
    const char *instead = !onDrive() ? (hb::store::available() ? nullptr : "No card.") : driveSays();
    if (instead != nullptr) {
        lv_obj_t *o = row("");
        cell(o, instead, kColName, 780, true);
        s_focus->add(o, kNone);
        return;
    }
    for (size_t i = 0; i < s_items->size(); ++i) {
        const Entry &e = (*s_items)[i];
        char path[320];
        const bool prot = join(path, sizeof path, s_dir, e.name) && protectedPath(path);
        const Kind kind = hb::open::kindOf(e.name, e.dir);
        lv_obj_t *o = row(marked(e.name) ? LV_SYMBOL_OK : kindIcon(kind));
        lv_obj_add_event_cb(o, held, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
        char when[24], size[16];
        fmtWhen(e.mtime, when, sizeof when);
        fmtSize(e.size, size, sizeof size);
        cell(o, e.name, kColName, 370, false);
        cell(o, hb::open::kindName(kind), kColKind, 130, true);
        cell(o, when, kColDate, 160, true);
        cell(o, prot ? "read-only" : e.dir ? "" : size, kColSize, 120, true);
        s_focus->add(o, kItem, (int)i);
    }
    if (s_items->empty()) {
        lv_obj_t *o = row("");
        cell(o, onDrive() ? "Empty folder." : "Empty folder. Ctrl+N makes a folder here.", kColName, 700, true);
        s_focus->add(o, kNone);
    }
    if (s_truncated) label(s_list, "Only the first 1000 entries are shown.", Font::Body, true);
}

void showProgress()
{
    if (s_progress == nullptr) return;
    char line[200] = "";
    if (s_usb.copying) {
        if (s_usb.item[0]) {
            hb::copyplan::progressText(line, sizeof line - 24, s_usb.item, s_usb.toCard, s_usb.done, s_usb.bytes, s_usb.elapsedMs);
            strcat(line, "  -  Ctrl+E stops");
        } else {
            snprintf(line, sizeof line, "Looking at what to copy...");
        }
    } else if (onDrive() && s_usb.phase == hb::usb::Phase::Ready) {
        char a[16], b[16];
        hb::copyplan::sizeText(s_usb.free, a, sizeof a);
        hb::copyplan::sizeText(s_usb.total, b, sizeof b);
        snprintf(line, sizeof line, "%s free of %s  -  Enter copies to the card, Space marks, Ctrl+J ejects", a, b);
    } else if (!s_marks->empty()) {
        snprintf(line, sizeof line, "%u marked  -  Ctrl+C copies them to the USB drive", (unsigned)s_marks->size());
    }
    lv_label_set_text(s_progress, line);
}

void rebuild()
{
    if (s_root == nullptr) return;
    if (s_main != nullptr) lv_obj_delete(s_main);
    s_main = nullptr;
    s_progress = nullptr;
    s_focus->clear();
    s_items->clear();
    s_truncated = false;
    if (onDrive()) {
        s_usb = hb::usb::status();
        s_driveFailed = false;
        s_driveReading = !hb::usb::listing(s_dir, collect, nullptr, &s_driveFailed);
    } else if (hb::store::available()) {
        if (under(s_dir, hb::store::kHome)) hb::store::prepareHome();
        if (hb::store::listDir(s_dir, collect, nullptr) == ESP_ERR_NOT_FOUND && !atRoot()) {
            snprintf(s_dir, sizeof s_dir, "%s", hb::store::kHome);  // the folder went away
            s_items->clear();
            hb::store::listDir(s_dir, collect, nullptr);
        }
    }
    std::sort(s_items->begin(), s_items->end(), [](const Entry &a, const Entry &b) {
        return before(Item{a.name, a.dir, a.size, a.mtime}, Item{b.name, b.dir, b.size, b.mtime}, s_sort);
    });
    s_main = plainBox(s_root);
    lv_obj_set_size(s_main, lv_obj_get_content_width(s_root) - kPlacesW, LV_PCT(100));
    lv_obj_set_pos(s_main, kPlacesW, 0);
    lv_obj_set_flex_flow(s_main, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s_main, 8, 0);
    buildBar();
    buildList();
    s_progress = label(s_main, "", Font::Fine, true);
    lv_obj_set_width(s_progress, LV_PCT(100));
    lv_label_set_long_mode(s_progress, LV_LABEL_LONG_DOT);
    lv_obj_set_height(s_progress, lv_font_get_line_height(hb::theme::font(Font::Fine)) + 6);
    lv_obj_set_style_pad_top(s_progress, 4, 0);
    showProgress();
    markPlaces();
    hb::shell::setViewTitle(onDrive() ? "USB drive" : s_dir);
    int target = 0;
    if (s_keep[0] != '\0') {
        for (size_t i = 0; i < s_focus->size(); ++i) {
            const hb::focus::Item &it = (*s_focus)[i];
            if (it.kind == kItem && strcmp((*s_items)[(size_t)it.index].name, s_keep) == 0) target = (int)i;
        }
    }
    s_focus->focus(std::min<int>(target, (int)s_focus->size() - 1));
}

// ---- operations ---------------------------------------------------------------------------

char s_name[128] = {};
char s_from[320] = {};  // the entry being renamed / moved / deleted
char s_pick[320] = {};  // Move: the folder being chosen
hb::json::Vec<Entry> *s_pickDirs = nullptr;

// The selected entry, if the user may change it: not app data, not a home
// folder apps rely on.
const Entry *changeable(const char *verb)
{
    if (onDrive()) {
        hb::shell::toast("On the USB drive, files are only copied (Ctrl+C)");
        return nullptr;
    }
    const Entry *e = focusedEntry();
    if (e == nullptr) {
        hb::shell::toast("Select a file or folder first");
        return nullptr;
    }
    if (!join(s_from, sizeof s_from, s_dir, e->name)) return nullptr;
    char msg[96];
    if (protectedPath(s_from)) {
        snprintf(msg, sizeof msg, "App data - it cannot be %s here", verb);
        hb::shell::toast(msg);
        return nullptr;
    }
    if (systemFolder(s_from)) {
        snprintf(msg, sizeof msg, "A home folder apps use - it cannot be %s", verb);
        hb::shell::toast(msg);
        return nullptr;
    }
    return e;
}

bool writableHere()
{
    if (onDrive()) {
        hb::shell::toast("On the USB drive, files are only copied (Ctrl+C)");
        return false;
    }
    if (!protectedPath(s_dir)) return true;
    hb::shell::toast("App data is read-only here");
    return false;
}

void cmdNewFolder()
{
    if (!hb::store::available()) {
        hb::shell::toast("No card");
        return;
    }
    if (!writableHere()) return;
    s_name[0] = '\0';
    lv_obj_t *body = hb::dialog::open("New folder", 720, [](bool ok) {
        if (!ok) return;
        char path[320];
        if (!validName(s_name) || !join(path, sizeof path, s_dir, s_name)) {
            hb::shell::toast("Not a usable name (no / \\ : * ? \" < > |)");
            return;
        }
        if (hb::store::exists(path)) {
            hb::shell::toast("That name exists here");
            return;
        }
        if (hb::store::makeDirs(path) != ESP_OK) {
            hb::shell::toast("The card refused the folder");
            return;
        }
        snprintf(s_keep, sizeof s_keep, "%s", s_name);
        rebuild();
    });
    lv_obj_t *f = hb::dialog::addText(body, "Name", s_name, sizeof s_name, false);
    hb::dialog::focus(f);
}

void cmdRename()
{
    const Entry *e = changeable("renamed");
    if (e == nullptr) return;
    snprintf(s_name, sizeof s_name, "%s", e->name);
    lv_obj_t *body = hb::dialog::open("Rename", 760, [](bool ok) {
        if (!ok) return;
        char to[320];
        if (!validName(s_name) || !join(to, sizeof to, s_dir, s_name)) {
            hb::shell::toast("Not a usable name (no / \\ : * ? \" < > |)");
            return;
        }
        if (strcmp(to, s_from) == 0) return;
        hb::open::releaseAll(s_from);
        const esp_err_t err = hb::store::renamePath(s_from, to);
        if (err == ESP_ERR_INVALID_STATE) hb::shell::toast("That name exists here");
        else if (err != ESP_OK) hb::shell::toast("The card refused the rename");
        snprintf(s_keep, sizeof s_keep, "%s", s_name);
        rebuild();
    });
    lv_obj_t *f = hb::dialog::addText(body, "New name", s_name, sizeof s_name, false);
    hb::dialog::focus(f);
}

// `path` is about to leave the list: what stood after it is focused next, or
// what stood before it when it was the last. Without this a second delete in a
// row would offer the folder's first file.
void keepPlaceOf(const char *path)
{
    const char *slash = strrchr(path, '/');
    const char *name = slash ? slash + 1 : path;
    for (size_t i = 0; i < s_items->size(); ++i) {
        if (strcmp((*s_items)[i].name, name) != 0) continue;
        const size_t next = i + 1 < s_items->size() ? i + 1 : i > 0 ? i - 1 : i;
        snprintf(s_keep, sizeof s_keep, "%s", (*s_items)[next].name);
        return;
    }
}

void deleteNow(void *)
{
    hb::dialog::close(false);
    hb::open::releaseAll(s_from);
    hb::store::DirEntry st{};
    const bool dir = hb::store::statPath(s_from, &st) == ESP_OK && st.dir;
    const esp_err_t err = dir ? hb::store::removeDir(s_from) : hb::store::removeFile(s_from);
    if (err == ESP_OK) keepPlaceOf(s_from);
    else snprintf(s_keep, sizeof s_keep, "%s", strrchr(s_from, '/') + 1);
    if (err == ESP_ERR_INVALID_STATE && dir) hb::shell::toast("Not deleted - the folder is not empty");
    else if (err != ESP_OK) hb::shell::toast("The card refused the delete");
    else hb::shell::toast("Deleted");
    rebuild();
}

void cmdDelete()
{
    const Entry *e = changeable("deleted");
    if (e == nullptr) return;
    char size[24];
    fmtSize(e->size, size, sizeof size);
    lv_obj_t *body = hb::dialog::open("Delete?", 720);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, e->dir ? "Folder" : "File", e->name);
    if (!e->dir) hb::dialog::addInfo(body, "Size", size);
    hb::dialog::addInfo(body, "", e->dir ? "Only an empty folder can be deleted." : "This cannot be undone.");
    hb::dialog::addAction(body, "", "Delete", deleteNow, nullptr);
    hb::dialog::addAction(body, "", "Keep it (Esc)", [](void *) { hb::dialog::close(false); }, nullptr);
}

// Move and Copy: a folder picker in a dialog; it reopens itself on each step.
bool s_picksCopy = false;
void openPicker();
void copyHere(void *);
void addWhat(lv_obj_t *body);

void collectDirs(const hb::store::DirEntry &e, void *)
{
    if (!e.dir || e.name[0] == '.' || s_pickDirs->size() >= 24) return;
    Entry x{};
    snprintf(x.name, sizeof x.name, "%s", e.name);
    x.dir = true;
    s_pickDirs->push_back(x);
}

void pickStep(void *ud)
{
    const int i = (int)(intptr_t)ud;
    hb::dialog::close(false);
    if (i == -1) {  // up
        char *slash = strrchr(s_pick, '/');
        if (slash != nullptr && slash != s_pick && strcmp(s_pick, kCardRoot) != 0) *slash = '\0';
        if (s_pick[0] == '\0') snprintf(s_pick, sizeof s_pick, "%s", kCardRoot);
    } else if (i <= -10) {  // a place
        snprintf(s_pick, sizeof s_pick, "%s", kPlaces[-10 - i].path);
    } else if (i < (int)s_pickDirs->size()) {
        char next[320];
        if (join(next, sizeof next, s_pick, (*s_pickDirs)[(size_t)i].name)) snprintf(s_pick, sizeof s_pick, "%s", next);
    }
    lv_async_call([](void *) { openPicker(); }, nullptr);
}

void moveHere(void *)
{
    hb::dialog::close(false);
    const char *name = strrchr(s_from, '/') + 1;
    char to[320];
    if (!join(to, sizeof to, s_pick, name)) return;
    if (under(s_pick, s_from)) {
        hb::shell::toast("A folder cannot move into itself");
        return;
    }
    if (protectedPath(to)) {
        hb::shell::toast("App data is read-only");
        return;
    }
    if (strcmp(to, s_from) == 0) {
        hb::shell::toast("It is already in that folder");
        return;
    }
    hb::open::releaseAll(s_from);
    const esp_err_t err = hb::store::renamePath(s_from, to);
    if (err == ESP_OK) keepPlaceOf(s_from);
    else snprintf(s_keep, sizeof s_keep, "%s", name);
    if (err == ESP_ERR_INVALID_STATE) hb::shell::toast("That folder already has one with this name");
    else if (err != ESP_OK) hb::shell::toast("The card refused the move");
    else hb::shell::toast("Moved");
    rebuild();
}

// A folder on the drive is read by hb_usb's worker: the dialog opens when it is there.
int s_pickWaits = 0;

void openPicker()
{
    s_pickDirs->clear();
    if (hb::copyplan::onDrive(s_pick)) {
        bool failed = false;
        const bool have = hb::usb::listing(s_pick, collectDirs, nullptr, &failed);
        if (!have && ++s_pickWaits < 100) {
            lv_timer_t *again = lv_timer_create([](lv_timer_t *) { openPicker(); }, 100, nullptr);
            lv_timer_set_repeat_count(again, 1);
            return;
        }
        s_pickWaits = 0;
        if (!have || failed) return hb::shell::toast("The USB drive did not answer");
    } else {
        hb::store::listDir(s_pick, collectDirs, nullptr);
    }
    std::sort(s_pickDirs->begin(), s_pickDirs->end(),
              [](const Entry &a, const Entry &b) { return strcasecmp(a.name, b.name) < 0; });
    const bool drive = hb::copyplan::onDrive(s_pick);
    lv_obj_t *body = hb::dialog::open(s_picksCopy ? (drive ? "Copy to the USB drive" : "Copy to the card") : "Move to...", 820);
    hb::dialog::hideButtons();
    if (s_picksCopy) addWhat(body);
    hb::dialog::addInfo(body, "Into", drive ? (s_pick[4] ? s_pick + 4 : "USB drive (top)") : s_pick);
    hb::dialog::addAction(body, "", s_picksCopy ? "Copy here" : "Move here", s_picksCopy ? copyHere : moveHere, nullptr);
    if (strcmp(s_pick, kCardRoot) != 0 && strcmp(s_pick, hb::copyplan::kDrive) != 0) hb::dialog::addAction(body, "", LV_SYMBOL_UP "  Up", pickStep, (void *)(intptr_t)-1);
    static char names[24][140];
    for (size_t i = 0; i < s_pickDirs->size(); ++i) {
        snprintf(names[i], sizeof names[i], LV_SYMBOL_DIRECTORY "  %s", (*s_pickDirs)[i].name);
        hb::dialog::addAction(body, "", names[i], pickStep, (void *)(intptr_t)i);
    }
    if (drive) return;
    // The home places as shortcuts.
    static char placeNames[kPlaceCount][48];
    for (int p = 0; p < kPlaceCount - 1; ++p) {
        snprintf(placeNames[p], sizeof placeNames[p], "%s  %s", kPlaces[p].icon, kPlaces[p].name);
        hb::dialog::addAction(body, p == 0 ? "Places" : "", placeNames[p], pickStep, (void *)(intptr_t)(-10 - p));
    }
}

void cmdMove()
{
    if (changeable("moved") == nullptr) return;
    snprintf(s_pick, sizeof s_pick, "%s", s_dir);
    s_picksCopy = false;
    openPicker();
}

// ---- the USB drive (docs/apps/usb-drives.md) ------------------------------------------------

hb::json::Vec<hb::copyplan::Text> *s_copyFrom = nullptr;
char s_what[160] = "";

void addWhat(lv_obj_t *body) { hb::dialog::addInfo(body, "What", s_what); }

void copyHere(void *)
{
    hb::dialog::close(false);
    if (!hb::usb::copy(*s_copyFrom, s_pick)) return hb::shell::toast("A copy is running already");
    if (hb::copyplan::onDrive(s_dir) || !s_marks->empty()) {
        s_marks->clear();
        rebuild();
    }
}

// The marked entries, or the selected one, to the other side.
void cmdCopy()
{
    const Entry *e = focusedEntry();
    if (s_marks->empty() && e == nullptr) return hb::shell::toast("Select a file or folder first");
    if (s_usb.copying) return hb::shell::toast("A copy is running already");
    if (!onDrive() && hb::usb::status().phase != hb::usb::Phase::Ready) {
        hb::usb::powerOn();
        return hb::shell::toast("No USB drive yet - plug one in, then copy again");
    }
    if (onDrive() && !hb::store::available()) return hb::shell::toast("No card");
    s_copyFrom->clear();
    uint64_t bytes = 0;
    int folders = 0;
    const char *first = nullptr;
    bool firstDir = false;
    for (const Entry &x : *s_items) {
        if (s_marks->empty() ? &x != e : !marked(x.name)) continue;
        hb::copyplan::Text path(s_dir);
        path += '/';
        path += x.name;
        s_copyFrom->push_back(path);
        if (first == nullptr) first = x.name, firstDir = x.dir;
        folders += x.dir;
        bytes += x.size;
    }
    if (first == nullptr) return;
    char size[16];
    hb::copyplan::sizeText(bytes, size, sizeof size);
    const char *note = folders ? " and the folders' files" : "";
    if (s_copyFrom->size() == 1 && firstDir) snprintf(s_what, sizeof s_what, "%.100s and all in it", first);
    else if (s_copyFrom->size() == 1) snprintf(s_what, sizeof s_what, "%.100s, %s", first, size);
    else snprintf(s_what, sizeof s_what, "%u marked, %s%s", (unsigned)s_copyFrom->size(), size, note);
    snprintf(s_pick, sizeof s_pick, "%s", onDrive() ? hb::copyplan::folderFor(first, firstDir) : hb::copyplan::kDrive);
    s_picksCopy = true;
    s_pickWaits = 0;
    openPicker();
}

void cmdMark()
{
    const Entry *e = focusedEntry();
    if (e == nullptr) return;
    snprintf(s_keep, sizeof s_keep, "%s", e->name);
    for (size_t i = 0; i < s_marks->size(); ++i) {
        if ((*s_marks)[i] != e->name) continue;
        s_marks->erase(s_marks->begin() + (ptrdiff_t)i);
        return rebuild();
    }
    s_marks->emplace_back(e->name);
    rebuild();
    s_focus->step(1);
}

void cmdUsb()
{
    // Again on the place itself: reads an ejected drive once more.
    if (strcmp(s_dir, hb::copyplan::kDrive) == 0) hb::usb::powerOn();
    else go(hb::copyplan::kDrive, true);
}

void cmdEject()
{
    if (s_usb.phase == hb::usb::Phase::Off || s_usb.phase == hb::usb::Phase::Ejected) return hb::shell::toast("No USB drive");
    hb::usb::eject();
}

void cmdStop()
{
    if (!s_usb.copying) return hb::shell::toast("Nothing is being copied");
    hb::usb::stopCopy();
}

// A name that is taken (D4). Esc stops the copy: nothing is decided silently.
int32_t s_forAll = 0;
bool s_asked = false;
void askClash()
{
    s_asked = true;
    s_forAll = 0;
    lv_obj_t *body = hb::dialog::open("There is one with this name", 760, [](bool ok) {
        if (!ok) hb::usb::stopCopy();
    });
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "File", s_usb.item);
    static const char *const kFor[] = {"This one", "All that follow"};
    hb::dialog::addChoice(body, "For", kFor, 2, 0, [](int32_t i) { s_forAll = i; });
    static constexpr struct {
        const char *name;
        hb::usb::Clash what;
    } kWays[] = {{"Keep both", hb::usb::Clash::KeepBoth}, {"Skip it", hb::usb::Clash::Skip},
                 {"Replace the old one", hb::usb::Clash::Replace}};
    for (const auto &w : kWays) {
        lv_obj_t *b = hb::dialog::addAction(body, "", w.name, [](void *ud) {
            hb::usb::answer((hb::usb::Clash)(intptr_t)ud, s_forAll != 0);
            hb::dialog::close(true);
        }, (void *)(intptr_t)w.what);
        if (w.what == hb::usb::Clash::KeepBoth) hb::dialog::focus(b);
    }
}

bool s_shown = false;

// Looks at the drive and the copy; every rebuild it causes is of this app's own view.
void watchUsb(lv_timer_t *)
{
    static uint32_t change = 0, said = 0;
    const hb::usb::Phase was = s_usb.phase;
    s_usb = hb::usb::status();
    if (s_usb.said[0] && s_usb.saidId != said) hb::shell::toast(s_usb.said);
    said = s_usb.saidId;
    if (!s_usb.asking) s_asked = false;
    if (!s_shown) return;
    if (s_usb.asking && !s_asked && !hb::dialog::isOpen()) askClash();
    if (s_usb.change != change) {
        change = s_usb.change;
        if (was != s_usb.phase && onDrive() && s_usb.phase != hb::usb::Phase::Ready)
            snprintf(s_dir, sizeof s_dir, "%s", hb::copyplan::kDrive);  // its folders went with it
        const Entry *e = focusedEntry();
        if (e != nullptr) snprintf(s_keep, sizeof s_keep, "%s", e->name);
        return rebuild();
    }
    showProgress();
}

// A long press: what the keys do, for a finger.
void held(lv_event_t *e)
{
    lv_indev_wait_release(lv_indev_active());  // it is not a tap as well
    const int row = s_focus->find(kItem, (int)(intptr_t)lv_event_get_user_data(e));
    s_focus->focus(row);
    const Entry *it = focusedEntry();
    if (it == nullptr) return;
    static bool drive;
    drive = onDrive();
    lv_obj_t *body = hb::dialog::open(it->name, 640);
    hb::dialog::hideButtons();
    static constexpr struct {
        const char *name;
        void (*run)();
        bool onDrive;
    } kDo[] = {{"Copy...", cmdCopy, true}, {"Mark / unmark", cmdMark, true}, {"Move to...", cmdMove, false},
               {"Rename...", cmdRename, false}, {"Delete...", cmdDelete, false},
               {"Details", [] { if (const Entry *d = focusedEntry(); d != nullptr) details(*d); }, true}};
    for (const auto &d : kDo) {
        if (drive && !d.onDrive) continue;
        hb::dialog::addAction(body, "", d.name, [](void *p) {
            hb::dialog::close(false);
            reinterpret_cast<void (*)()>(p)();
        }, reinterpret_cast<void *>(d.run));
    }
}

void cmdOpen() { s_focus->activateCurrent(); }

const hb::open::Handler *s_with[hb::open::kMaxHandlers];

void cmdOpenWith()
{
    const Entry *e = focusedEntry();
    if (e == nullptr || e->dir) {
        hb::shell::toast("Select a file first");
        return;
    }
    if (onDrive()) return hb::shell::toast("Copy it to the card first (Enter), then open it there");
    const int n = hb::open::handlersFor(e->name, s_with, hb::open::kMaxHandlers);
    if (n == 0) {
        openEntry(*e, nullptr);
        return;
    }
    lv_obj_t *body = hb::dialog::open("Open with", 640);
    hb::dialog::hideButtons();
    for (int i = 0; i < n; ++i) {
        hb::dialog::addAction(body, i == 0 ? "Default" : "", s_with[i]->verb, [](void *ud) {
            hb::dialog::close(false);
            if (const Entry *e = focusedEntry(); e != nullptr) openEntry(*e, s_with[(int)(intptr_t)ud]);
        }, (void *)(intptr_t)i);
    }
}

void cmdDetails()
{
    if (const Entry *e = focusedEntry(); e != nullptr) details(*e);
}

void cmdSort() { setSort((Sort)(((int)s_sort + 1) % 3)); }

void cmdHidden()
{
    s_hidden = !s_hidden;
    hb::shell::toast(s_hidden ? "Showing hidden files" : "Hiding hidden files");
    rebuild();
}

void cmdHome() { go(hb::store::kHome, true); }

void cmdPlaces()
{
    s_inPlaces = !s_inPlaces;
    if (s_inPlaces) s_placeSel = std::max(0, currentPlace());
    markPlaces();
}

const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_HOME, "Home", cmdHome, "Ctrl+H"},
    {LV_SYMBOL_PLUS, "New folder", cmdNewFolder, "Ctrl+N"},
    {LV_SYMBOL_EDIT, "Rename", cmdRename, "Ctrl+R"},
    {LV_SYMBOL_RIGHT, "Move", cmdMove, "Ctrl+M"},
};
const hb::shell::MenuItem kFileItems[] = {
    {"Open", "Enter", 0, 0, cmdOpen},
    {"Open with...", "Ctrl+O", 'o', kCtrl, cmdOpenWith},
    {"New folder...", "Ctrl+N", 'n', kCtrl, cmdNewFolder},
    {"Rename...", "Ctrl+R", 'r', kCtrl, cmdRename},
    {"Move to...", "Ctrl+M", 'm', kCtrl, cmdMove},
    {"Copy to / from the USB drive...", "Ctrl+C", 'c', kCtrl, cmdCopy},
    {"Mark / unmark", "Space", 0, 0, cmdMark},
    {"Delete...", "Ctrl+X", 'x', kCtrl, cmdDelete},
    {"Details", "Ctrl+I", 'i', kCtrl, cmdDetails},
};
const hb::shell::MenuItem kUsbItems[] = {
    {"Show the drive", "Ctrl+U", 'u', kCtrl, cmdUsb},
    {"Eject", "Ctrl+J", 'j', kCtrl, cmdEject},
    {"Stop copying", "Ctrl+E", 'e', kCtrl, cmdStop},
};
const hb::shell::MenuItem kGoItems[] = {
    {"Back", "Esc", 0, 0, back},
    {"Up a folder", "Backspace", 0, 0, up},
    {"Home", "Ctrl+H", 'h', kCtrl, cmdHome},
    {"Places / list", "Tab", 0, 0, cmdPlaces},
};
const hb::shell::MenuItem kViewItems[] = {
    {"Sort by name / date / size", "Ctrl+S", 's', kCtrl, cmdSort},
    {"Hidden files on / off", "Ctrl+.", '.', kCtrl, cmdHidden},
};
const hb::shell::Menu kMenus[] = {{"File", kFileItems, 9}, {"Go", kGoItems, 4}, {"USB", kUsbItems, 3}, {"View", kViewItems, 2}};

bool onKey(const hb::input::KeyEvent &ev)
{
    if (!ev.pressed) return false;
    const uint32_t c = ev.key.code;
    if (ev.key.mods == kAlt && c == kKeyLeft) {
        back();
        return true;
    }
    if (ev.key.mods != 0) return false;
    if (c == kKeyNext) {  // Tab: between the places and the list
        cmdPlaces();
        return true;
    }
    if (s_inPlaces) {
        switch (c) {
            case kKeyDown: s_placeSel = (s_placeSel + 1) % kPlaceCount; markPlaces(); return true;
            case kKeyUp: s_placeSel = (s_placeSel + kPlaceCount - 1) % kPlaceCount; markPlaces(); return true;
            case kKeyEnter:
            case kKeyRight:
                s_inPlaces = false;
                go(kPlaces[s_placeSel].path, true);
                markPlaces();
                return true;
            case kKeyEsc: s_inPlaces = false; markPlaces(); return true;
            default: return true;
        }
    }
    switch (c) {
        case kKeyEnter:
        case kKeyRight: s_focus->activateCurrent(); return true;
        case kKeyDown: s_focus->step(1); return true;
        case kKeyUp: s_focus->step(-1); return true;
        case kKeyBackspace:
        case kKeyLeft: up(); return true;
        case kKeyEsc: back(); return true;
        case kKeyDel: cmdDelete(); return true;
        case ' ': cmdMark(); return true;
        default: return false;
    }
}

void create(lv_obj_t *content)
{
    s_root = content;
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    s_items = psNew<hb::json::Vec<Entry>>();
    s_pickDirs = psNew<hb::json::Vec<Entry>>();
    s_marks = psNew<hb::json::Vec<hb::copyplan::Text>>();
    s_copyFrom = psNew<hb::json::Vec<hb::copyplan::Text>>();
    s_back = (char(*)[320])lv_malloc(sizeof(char[320]) * kHistory);
    s_focus = new (lv_malloc(sizeof(hb::focus::List))) hb::focus::List(activate);
    buildPlaces();
    lv_obj_update_layout(content);
    rebuild();
    lv_timer_create(watchUsb, 300, nullptr);
}

void onShow()
{
    s_shown = true;
    rebuild();  // the card may have changed under any other app
}
void onHide() { s_shown = false; }

const hb::shell::App kApp = {
    "files", "Files", HB_ICON_FILES, kTools, 4, kMenus, 4, create, onShow, onHide, onKey, nullptr, nullptr,
};

}  // namespace

const hb::shell::App *app() { return &kApp; }

void showFolder(const char *path)
{
    hb::shell::switchToApp("files");
    go(path, true);
}

}  // namespace hb::app::files
