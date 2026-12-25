// Word: the Documents list, the editor around editor.h, saving, the journal
// (docs/apps/word.md). Files go through hb_store; writes run on the alert
// daemon's flush hook, never on the UI task.

#include "hb_app_word.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>
#include <strings.h>

#include "editor.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hb_alerts.h"
#include "hb_clock.h"
#include "hb_clock_trust.h"
#include "hb_draft.h"
#include "hb_schedule_store.h"
#include "hb_dialog.h"
#include "hb_focus.h"
#include "hb_icons.h"
#include "hb_input.h"
#include "hb_keymap.h"
#include "hb_store.h"
#include "hb_tasks.h"
#include "hb_theme.h"
#include "hb_widgets.h"


namespace hb::app::word {

using namespace hb::keymap;
using hb::theme::Font;
using hb::widgets::label;
using hb::widgets::plainBox;
using hb::word::Block;
using hb::word::Str;
using hb::word::Text;
using hb::word::Vec;

namespace {

constexpr size_t kMaxEditable = 512 * 1024;  // larger opens read-only
constexpr size_t kMaxReadable = 4 * 1024 * 1024;
constexpr uint32_t kAutosaveMs = 2000;
constexpr const char *kWordDir = hb::store::kDocuments;  // new documents go here

// ---- state --------------------------------------------------------------------------------

struct Entry {
    char name[96];
    char folder[64];  // below word/: "" or "journal"
    bool dir;
    uint32_t size;
    int64_t mtime;
};

lv_obj_t *s_root = nullptr, *s_docs = nullptr, *s_edit = nullptr, *s_status = nullptr;
lv_obj_t *s_list = nullptr;
lv_group_t *s_group = nullptr;
hb::focus::List *s_focus = nullptr;
Vec<Entry> *s_entries = nullptr;
char s_path[320] = {};                   // the open document; "" = none
bool s_open = false;
Vec<int> *s_foldLines = nullptr;  // Outline: lines of folded headings
bool s_visible = false;
lv_timer_t *s_autosave = nullptr;
uint32_t s_captureMark = 0;  // the version right after a capture heading; 0 = none
bool s_captureNew = false;   // the capture created the journal file
bool s_captureClean = false; // the journal had no unsaved edits before the heading
bool s_unsavedNew = false;   // a new file not written yet
bool s_forceRo = false;      // the next open is read-only (a store's file, from Files)
// Documents under word/ save on their own; any other file (opened from Files)
// only on Save / Ctrl+S, and Esc asks: a config file touched by accident must
// not be rewritten behind the user's back (DECISIONS 2026-10-18).
bool s_auto = true;
size_t s_words = 0;
uint32_t s_wordsVersion = UINT32_MAX;

// The save hand-off: the UI task puts a snapshot here, the daemon writes it.
SemaphoreHandle_t s_saveLock = nullptr;
Str *s_pendingData = nullptr;
char s_pendingPath[320] = {};
uint32_t s_pendingVersion = 0;
bool s_pending = false;
std::atomic<uint32_t> s_doneVersion{0};
std::atomic<int> s_doneErr{0};  // esp_err_t of the last write
std::atomic<bool> s_doneNew{false};
bool s_saveAsked = false;  // Save pressed: confirm when written

template <typename T>
T *psNew()
{
    void *m = lv_malloc(sizeof(T));
    return new (m) T();
}

const char *baseName(const char *path)
{
    const char *s = strrchr(path, '/');
    return s != nullptr ? s + 1 : path;
}

// ---- saving -------------------------------------------------------------------------------

// The daemon's flush hook: writes the latest snapshot, if any.
void flushDoc()
{
    if (s_saveLock == nullptr) return;
    xSemaphoreTake(s_saveLock, portMAX_DELAY);
    if (!s_pending) {
        xSemaphoreGive(s_saveLock);
        return;
    }
    // Write under the lock: a newer snapshot waits rather than racing this one.
    s_pending = false;
    char dir[320];
    snprintf(dir, sizeof dir, "%s", s_pendingPath);
    if (char *slash = strrchr(dir, '/'); slash != nullptr) *slash = '\0';
    esp_err_t err = hb::store::makeDirs(dir);
    if (err == ESP_OK) err = hb::store::writeAtomic(s_pendingPath, s_pendingData->data(), s_pendingData->size());
    s_doneErr = (int)err;
    if (err == ESP_OK) s_doneVersion = s_pendingVersion;
    s_doneNew = true;
    xSemaphoreGive(s_saveLock);
}

void snapshot()
{
    if (!s_open || editor::readOnly()) return;
    Text &t = editor::text();
    if (!t.modified() && !s_unsavedNew) return;
    if (s_captureMark != 0 && t.version() == s_captureMark) return;  // a capture heading alone is not written
    if (!hb::store::available()) return;  // the status line says so
    xSemaphoreTake(s_saveLock, portMAX_DELAY);
    *s_pendingData = t.serialize();
    snprintf(s_pendingPath, sizeof s_pendingPath, "%s", s_path);
    s_pendingVersion = t.version();
    s_pending = true;
    xSemaphoreGive(s_saveLock);
    hb::alerts::wake();
}

void updateStatus();
void updateBar();
void dropClose();
void reconcileTasks();

// Polls the daemon's result (LVGL timer): marks the text saved.
void pollSaved(lv_timer_t *)
{
    if (!s_doneNew.exchange(false)) return;
    if (s_doneErr != ESP_OK) {
        hb::shell::toast("Not saved - the card refused the write");
        s_saveAsked = false;
    } else if (s_open && editor::text().version() == s_doneVersion) {
        editor::text().markSaved();
        s_unsavedNew = false;
        if (s_saveAsked) hb::shell::toast("Saved to the card");
        s_saveAsked = false;
    } else if (s_open) {
        s_unsavedNew = false;
    }
    updateStatus();
}

// ---- status strip --------------------------------------------------------------------------

void updateStatus()
{
    if (s_status == nullptr || !s_open) return;
    Text &t = editor::text();
    const hb::word::Pos c = t.cursor();
    const size_t col = hb::word::utf8Count(std::string_view(t.line(c.line)).substr(0, (size_t)c.col)) + 1;
    const char *state = editor::readOnly()          ? "Read only"
                        : !hb::store::available()   ? "No card - not saved"
                        : (t.modified() || s_unsavedNew) ? (s_auto ? "Unsaved" : "Unsaved - Ctrl+S saves")
                                                    : "Saved";
    char buf[160];
    snprintf(buf, sizeof buf, "Line %d, col %u   %u words   %s   %s   %s", c.line + 1, (unsigned)col,
             (unsigned)s_words, hb::word::langName(editor::lang()),
             editor::mode() == editor::Mode::Document ? "Styled"
             : editor::lang() == hb::word::Lang::Markdown ? "Raw"
                                                          : "Code",
             state);
    lv_label_set_text(s_status, buf);
}

// Counting words is a pass over the whole document (15 ms at 8,700 lines):
// it waits until typing pauses for a second, so a key never pays for it.
uint32_t s_lastEdit = 0;

void countWords(lv_timer_t *)
{
    if (!s_open || s_wordsVersion == editor::text().version() || lv_tick_elaps(s_lastEdit) < 1000) return;
    s_words = hb::word::wordCount(editor::text());
    s_wordsVersion = editor::text().version();
    updateStatus();
}

void onEdit()
{
    s_lastEdit = lv_tick_get();
    if (s_autosave != nullptr) {
        lv_timer_reset(s_autosave);
        lv_timer_resume(s_autosave);
    }
    updateStatus();
}

void onCursor()
{
    updateStatus();
    updateBar();
}

// ---- Documents view: a table of every document under word/ ----------------------------------

enum Kind : uint8_t { kRowJournal, kRowFile, kRowEmpty };
enum class Sort : uint8_t { Name, Folder, Date, Size };
Sort s_sort = Sort::Date;
bool s_desc = true;  // Date: newest first

// Column x positions in a row (the row is the content width less padding).
constexpr int kColName = 44, kColFolder = 600, kColDate = 770, kColSize = 960;

void showDocs();
void oskUpdate();
void openFile(const char *path, bool isNew);
void openJournal(const hb::word::Day &day, bool newEntry);

struct WalkCtx {
    const char *rel;
    Vec<Entry> *dirs;
};

void collect(const hb::store::DirEntry &e, void *ctx)
{
    WalkCtx &w = *(WalkCtx *)ctx;
    if (e.name[0] == '.') return;
    Entry x{};
    snprintf(x.name, sizeof x.name, "%s", e.name);
    snprintf(x.folder, sizeof x.folder, "%s", w.rel);
    x.dir = e.dir;
    x.size = e.size;
    x.mtime = e.mtime;
    (e.dir ? w.dirs : s_entries)->push_back(x);
}

// Every file under `dir`, folders three deep.
void walk(const char *dir, const char *rel, int depth)
{
    Vec<Entry> dirs;
    WalkCtx ctx{rel, &dirs};
    hb::store::listDir(dir, collect, &ctx);
    if (depth >= 3) return;
    for (const Entry &d : dirs) {
        char sub[320], subRel[64];
        if (snprintf(sub, sizeof sub, "%s/%s", dir, d.name) >= (int)sizeof sub) continue;
        if (snprintf(subRel, sizeof subRel, "%s%s%s", rel, rel[0] ? "/" : "", d.name) >= (int)sizeof subRel) continue;
        walk(sub, subRel, depth + 1);
    }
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

void sortEntries()
{
    std::sort(s_entries->begin(), s_entries->end(), [](const Entry &a, const Entry &b) {
        int c = 0;
        switch (s_sort) {
            case Sort::Name: c = strcasecmp(a.name, b.name); break;
            case Sort::Folder: c = strcasecmp(a.folder, b.folder); break;
            case Sort::Date: c = a.mtime < b.mtime ? -1 : a.mtime > b.mtime; break;
            case Sort::Size: c = a.size < b.size ? -1 : a.size > b.size; break;
        }
        if (c == 0) c = strcasecmp(a.name, b.name);
        return s_desc ? c > 0 : c < 0;
    });
}

void activate(const hb::focus::Item &it)
{
    if (it.kind == kRowJournal) {
        capture();
        return;
    }
    if (it.kind != kRowFile || it.index >= (int)s_entries->size()) return;
    const Entry &e = (*s_entries)[(size_t)it.index];
    char path[320];
    if (snprintf(path, sizeof path, "%s/%s/%s", hb::store::kHome, e.folder, e.name) >=
        (int)sizeof path) {
        hb::shell::toast("Path too long");
        return;
    }
    openFile(path, false);
}

void setSort(Sort s)
{
    if (s_sort == s) {
        s_desc = !s_desc;
    } else {
        s_sort = s;
        s_desc = s == Sort::Date || s == Sort::Size;  // newest / largest first
    }
    showDocs();
}

lv_obj_t *cell(lv_obj_t *row, const char *text, int x, int w, bool muted)
{
    lv_obj_t *l = label(row, text, Font::Body, muted);
    lv_obj_set_width(l, w);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, x, 0);
    return l;
}

void buildDocs()
{
    if (s_list != nullptr) lv_obj_delete(s_list);
    s_focus->clear();
    s_entries->clear();
    s_list = plainBox(s_docs);
    lv_obj_set_size(s_list, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_list, 12, 0);
    lv_obj_set_style_pad_row(s_list, 0, 0);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    hb::theme::scrollable(s_list);

    // Column headers: a tap sorts by that column (again: the other way).
    lv_obj_t *head = plainBox(s_list);
    lv_obj_set_size(head, LV_PCT(100), 40);
    lv_obj_add_style(head, hb::theme::recessed(), 0);
    lv_obj_add_style(head, hb::theme::rule(), 0);
    lv_obj_set_style_border_side(head, LV_BORDER_SIDE_BOTTOM, 0);
    struct Col {
        const char *name;
        Sort sort;
        int x, w;
    };
    static const Col kCols[] = {{"Name", Sort::Name, kColName, 520},
                                {"Folder", Sort::Folder, kColFolder, 160},
                                {"Date", Sort::Date, kColDate, 180},
                                {"Size", Sort::Size, kColSize, 100}};
    for (const Col &c : kCols) {
        char t[32];
        snprintf(t, sizeof t, "%s%s", c.name, s_sort == c.sort ? (s_desc ? " " LV_SYMBOL_DOWN : " " LV_SYMBOL_UP) : "");
        lv_obj_t *l = cell(head, t, c.x, c.w, s_sort != c.sort);
        lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(l, 8);
        lv_obj_add_event_cb(l, [](lv_event_t *e) { setSort((Sort)(intptr_t)lv_event_get_user_data(e)); },
                            LV_EVENT_CLICKED, (void *)(intptr_t)c.sort);
    }

    if (!hb::store::available()) {
        lv_obj_t *o = plainBox(s_list);
        lv_obj_set_size(o, LV_PCT(100), 48);
        cell(o, "No card.", 12, 600, true);
        return;
    }
    hb::store::prepareHome();
    walk(hb::store::kDocuments, "Documents", 0);
    walk(hb::store::kJournal, "Journal", 0);
    sortEntries();

    auto row = [](const char *icon) {
        lv_obj_t *o = plainBox(s_list);
        lv_obj_set_size(o, LV_PCT(100), 46);
        lv_obj_t *ic = label(o, icon, Font::Body);
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, 8, 0);
        return o;
    };
    // Today's journal, always first.
    {
        lv_obj_t *o = row(LV_SYMBOL_EDIT);
        cell(o, "Today's journal", kColName, 520, false);
        cell(o, "Journal", kColFolder, 160, true);
        cell(o, "Ctrl+Q", kColDate, 180, true);
        s_focus->add(o, kRowJournal);
    }
    for (size_t i = 0; i < s_entries->size(); ++i) {
        const Entry &e = (*s_entries)[i];
        lv_obj_t *o = row(LV_SYMBOL_FILE);
        char when[24], size[16];
        fmtWhen(e.mtime, when, sizeof when);
        fmtSize(e.size, size, sizeof size);
        cell(o, e.name, kColName, 540, false);
        cell(o, e.folder[0] ? e.folder : "-", kColFolder, 160, true);
        cell(o, when, kColDate, 180, true);
        cell(o, size, kColSize, 100, true);
        s_focus->add(o, kRowFile, (int)i);
    }
    if (s_entries->empty()) {
        lv_obj_t *o = plainBox(s_list);
        lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(o, 12, 0);
        label(o, "No documents yet. New (Ctrl+N) starts one.", Font::Body, true);
    }
    s_focus->focus(s_entries->empty() ? 0 : 1);  // the newest document, below the journal row
}

void showDocs()
{
    s_open = false;
    dropClose();
    lv_obj_add_flag(s_edit, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_docs, LV_OBJ_FLAG_HIDDEN);
    hb::shell::setViewTitle("Documents");
    buildDocs();
}

// ---- open / close -----------------------------------------------------------------------------

// Leaves the open document: saves it, or drops an empty capture.
void closeDoc()
{
    if (!s_open) return;
    Text &t = editor::text();
    if (s_captureMark != 0 && t.version() == s_captureMark) {
        t.undo();  // the capture heading nobody wrote under
        if (s_captureNew || s_captureClean) {  // back to what the card holds: nothing to write
            t.markSaved();
            s_unsavedNew = false;
        }
    }
    s_captureMark = 0;
    s_captureNew = false;
    if (s_auto) snapshot();
    s_open = false;
}

void openFile(const char *path, bool isNew)
{
    if (s_open && !s_auto && editor::text().modified() && strcmp(path, s_path) != 0) {
        char msg[400];
        snprintf(msg, sizeof msg, "%s has unsaved changes: Ctrl+S, or Esc to close it first", baseName(s_path));
        hb::shell::switchToApp("word");
        hb::shell::toast(msg);
        return;
    }
    closeDoc();
    const int64_t t0 = esp_timer_get_time();
    Text &t = editor::text();
    bool ro = false;
    if (isNew) {
        t.load("", 0);
    } else {
        hb::store::Buffer buf;
        size_t len = 0;
        esp_err_t err = hb::store::readAll(path, &buf, &len, kMaxEditable);
        if (err == ESP_ERR_INVALID_SIZE) {
            err = hb::store::readAll(path, &buf, &len, kMaxReadable);
            ro = true;
        }
        if (err == ESP_ERR_NOT_FOUND) {
            t.load("", 0);
            isNew = true;
        } else if (err != ESP_OK) {
            hb::shell::toast(err == ESP_ERR_INVALID_SIZE ? "Too large to open (over 4 MB)" : "Could not read the file");
            return;
        } else {
            t.load(buf.get(), len);
        }
    }
    snprintf(s_path, sizeof s_path, "%s", path);
    // Documents and the journal save on their own; anything else waits for Save.
    auto inside = [&](const char *dir) { return strncmp(path, dir, strlen(dir)) == 0 && path[strlen(dir)] == '/'; };
    s_auto = inside(hb::store::kDocuments) || inside(hb::store::kJournal);
    s_unsavedNew = isNew;
    s_open = true;
    if (s_foldLines != nullptr) s_foldLines->clear();  // folds belong to the document
    const hb::word::Lang lang = hb::word::langForPath(path);
    editor::setMode(hb::word::documentByDefault(path) ? editor::Mode::Document : editor::Mode::Code, lang);
    editor::setReadOnly(ro || t.invalidUtf8() || s_forceRo);
    if (t.invalidUtf8()) hb::shell::toast("Not UTF-8 text: opened read-only");
    else if (ro) hb::shell::toast("Over 512 KB: opened read-only");
    lv_obj_add_flag(s_docs, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_edit, LV_OBJ_FLAG_HIDDEN);
    oskUpdate();  // before the layout: the text area is shorter with it
    lv_obj_update_layout(s_root);
    editor::reset();
    ESP_LOGI("word", "opened %s: %d lines, %d us", baseName(path), t.lineCount(), (int)(esp_timer_get_time() - t0));
    if (!editor::readOnly() && hb::word::documentByDefault(path)) reconcileTasks();
    hb::shell::setViewTitle(baseName(path));
    s_words = hb::word::wordCount(t);
    s_wordsVersion = t.version();
    updateStatus();
}

void leaveEditor()
{
    if (s_open && !s_auto && !editor::readOnly() && editor::text().modified()) {
        lv_obj_t *body = hb::dialog::open("Save changes?", 760);
        hb::dialog::hideButtons();
        hb::dialog::addInfo(body, "File", s_path);
        hb::dialog::addAction(body, "", "Save", [](void *) {
            hb::dialog::close(false);
            s_saveAsked = true;
            snapshot();
            closeDoc();
            showDocs();
        }, nullptr);
        hb::dialog::addAction(body, "", "Don't save", [](void *) {
            hb::dialog::close(false);
            editor::text().markSaved();  // drop the edits
            s_unsavedNew = false;
            closeDoc();
            showDocs();
        }, nullptr);
        hb::dialog::addAction(body, "", "Keep editing (Esc)", [](void *) { hb::dialog::close(false); }, nullptr);
        return;
    }
    closeDoc();
    showDocs();
}

// ---- dialogs ----------------------------------------------------------------------------------

char s_name[96] = {};
char s_find[96] = {};
char s_with[96] = {};
int32_t s_lineNo = 1;

bool validName(const char *n)
{
    if (n[0] == '\0' || n[0] == ' ' || n[strlen(n) - 1] == ' ' || n[0] == '.') return false;
    for (const char *p = n; *p; ++p)
        if (strchr("/\\:*?\"<>|", *p) != nullptr) return false;
    return true;
}

void cmdNew()
{
    if (!hb::store::available()) {
        hb::shell::toast("No card");
        return;
    }
    s_name[0] = '\0';
    lv_obj_t *body = hb::dialog::open("New document", 720, [](bool ok) {
        if (!ok) return;
        if (!validName(s_name)) {
            hb::shell::toast("Not a usable name (no / \\ : * ? \" < > |)");
            return;
        }
        char path[320];
        const bool hasExt = strchr(s_name, '.') != nullptr;
        const char *dir = kWordDir;
        if (snprintf(path, sizeof path, "%s/%s%s", dir, s_name, hasExt ? "" : ".md") >= (int)sizeof path) {
            hb::shell::toast("Name too long");
            return;
        }
        if (hb::store::exists(path)) {
            hb::shell::toast("A file with that name exists");
            return;
        }
        openFile(path, true);
        if (!hasExt) {  // a document starts with its title
            Text &t = editor::text();
            char title[110];
            snprintf(title, sizeof title, "# %s\n\n", s_name);
            t.type(title);
            editor::refresh();
        }
        snapshot();
    });
    lv_obj_t *f = hb::dialog::addText(body, "Name", s_name, sizeof s_name, false);
    hb::dialog::addInfo(body, "", "Without an extension it becomes a .md document.");
    hb::dialog::focus(f);
}

bool needDoc()
{
    if (s_open) return true;
    hb::shell::toast("Open a document first");
    return false;
}

void cmdFind()
{
    if (!needDoc()) return;
    lv_obj_t *body = hb::dialog::open("Find", 720, [](bool ok) {
        if (ok && !editor::find(s_find)) hb::shell::toast("Not found");
    });
    lv_obj_t *f = hb::dialog::addText(body, "Find", s_find, sizeof s_find, false);
    hb::dialog::addInfo(body, "Ctrl+G", "find the next one");
    hb::dialog::focus(f);
}

void cmdFindNext()
{
    if (!needDoc()) return;
    if (s_find[0] == '\0') {
        cmdFind();
        return;
    }
    if (!editor::find(s_find)) hb::shell::toast("Not found");
}

void cmdReplace()
{
    if (!needDoc()) return;
    lv_obj_t *body = hb::dialog::open("Replace all", 720, [](bool ok) {
        if (!ok) return;
        const int n = editor::replaceAll(s_find, s_with);
        char msg[96];
        const int kept = editor::replaceSkipped();
        if (kept > 0)
            snprintf(msg, sizeof msg, "Replaced %d; %d table row%s left alone (cells would change)", n, kept,
                     kept == 1 ? "" : "s");
        else
            snprintf(msg, sizeof msg, n == 1 ? "Replaced 1" : "Replaced %d", n);
        hb::shell::toast(msg);
    });
    lv_obj_t *f = hb::dialog::addText(body, "Find", s_find, sizeof s_find, false);
    hb::dialog::addText(body, "With", s_with, sizeof s_with, false);
    hb::dialog::addInfo(body, "", "Not case-sensitive. Ctrl+Z undoes it all.");
    hb::dialog::focus(f);
}

void cmdGoto()
{
    if (!needDoc()) return;
    s_lineNo = editor::text().cursor().line + 1;
    lv_obj_t *body = hb::dialog::open("Go to line", 600, [](bool ok) {
        if (ok) editor::gotoLine((int)s_lineNo - 1);
    });
    lv_obj_t *f = hb::dialog::addNumber(body, "Line", &s_lineNo, 1, editor::text().lineCount(), nullptr);
    hb::dialog::focus(f);
}

// The Outline dialog (docs/apps/word.md "Outline"): headings as a list, Enter
// or a tap jumps; Left/Right (or a tap on ▸/▾) fold and unfold sub-headings.
// Folds are kept by heading line while the document is open.
constexpr int kOutlineRows = 40;
Vec<hb::word::Heading> *s_heads = nullptr;
Vec<uint8_t> *s_folded = nullptr;
Vec<int> *s_outRows = nullptr;
lv_obj_t *s_outBtn[kOutlineRows];
int s_outFocus = -1;  // heading index to focus after a rebuild

bool isFoldLine(int line)
{
    for (int l : *s_foldLines)
        if (l == line) return true;
    return false;
}

void setFold(int head, bool fold)
{
    const int line = (*s_heads)[(size_t)head].line;
    for (size_t i = 0; i < s_foldLines->size(); ++i)
        if ((*s_foldLines)[i] == line) {
            if (!fold) s_foldLines->erase(s_foldLines->begin() + (long)i);
            return;
        }
    if (fold) s_foldLines->push_back(line);
}

void buildOutline();

// Rebuilt after the current event: the event's own object is deleted by it.
void rebuildOutline(int focusHead)
{
    s_outFocus = focusHead;
    lv_async_call([](void *) { if (hb::dialog::isOpen()) buildOutline(); }, nullptr);
}

int focusedHead()
{
    lv_obj_t *f = lv_group_get_focused(hb::dialog::group());
    const int n = std::min<int>((int)s_outRows->size(), kOutlineRows);
    for (int i = 0; i < n; ++i)
        if (s_outBtn[i] == f) return (*s_outRows)[(size_t)i];
    return -1;
}

bool outlineKey(uint32_t code, uint8_t mods)
{
    if (mods != 0 || (code != kKeyLeft && code != kKeyRight)) return false;
    const int h = focusedHead();
    if (h < 0) return true;
    const bool kids = hb::word::outlineHasChildren(*s_heads, h);
    const bool folded = isFoldLine((*s_heads)[(size_t)h].line);
    if (code == kKeyLeft) {
        if (kids && !folded) setFold(h, true), rebuildOutline(h);
        else if (const int p = hb::word::outlineParent(*s_heads, h); p >= 0) rebuildOutline(p);
    } else if (kids && folded) {
        setFold(h, false);
        rebuildOutline(h);
    }
    return true;
}

void buildOutline()
{
    hb::word::outline(editor::text(), *s_heads);
    s_folded->clear();
    for (const hb::word::Heading &h : *s_heads) s_folded->push_back(isFoldLine(h.line) ? 1 : 0);
    hb::word::outlineRows(*s_heads, *s_folded, *s_outRows);
    lv_obj_t *body = hb::dialog::open("Outline", 820);
    hb::dialog::hideButtons();
    if (s_heads->empty()) {
        hb::dialog::addInfo(body, "", "No headings. Ctrl+1 ... Ctrl+3 make one.");
        return;
    }
    hb::dialog::setKeyHandler(outlineKey);
    const int n = std::min<int>((int)s_outRows->size(), kOutlineRows);
    lv_obj_t *focus = nullptr;
    for (int i = 0; i < n; ++i) {
        const int hi = (*s_outRows)[(size_t)i];
        const hb::word::Heading &h = (*s_heads)[(size_t)hi];
        const std::string_view txt = hb::word::headingText(editor::text().line(h.line));
        char text[96];
        snprintf(text, sizeof text, "%*s%.*s", (h.level - 1) * 4, "", (int)std::min<size_t>(txt.size(), 80),
                 txt.data());
        const bool kids = hb::word::outlineHasChildren(*s_heads, hi);
        char where[24];
        snprintf(where, sizeof where, "%s%d", kids ? ((*s_folded)[(size_t)hi] ? LV_SYMBOL_RIGHT "  " : LV_SYMBOL_DOWN "  ") : "",
                 h.line + 1);
        lv_obj_t *b = hb::dialog::addAction(body, where, text, [](void *ud) {
            hb::dialog::close(false);
            editor::gotoLine((int)(intptr_t)ud);
        }, (void *)(intptr_t)h.line);
        s_outBtn[i] = b;
        if (hi == s_outFocus) focus = b;
        if (kids) {  // a tap on the ▸/▾ label folds or unfolds
            lv_obj_t *label = lv_obj_get_child(lv_obj_get_parent(b), 0);
            lv_obj_add_flag(label, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(label, [](lv_event_t *e) {
                const int head = (int)(intptr_t)lv_event_get_user_data(e);
                setFold(head, !isFoldLine((*s_heads)[(size_t)head].line));
                rebuildOutline(head);
            }, LV_EVENT_CLICKED, (void *)(intptr_t)hi);
        }
    }
    if ((int)s_outRows->size() > n) {
        char more[48];
        snprintf(more, sizeof more, "%d more below - fold to see them", (int)s_outRows->size() - n);
        hb::dialog::addInfo(body, "", more);
    }
    if (focus != nullptr) hb::dialog::focus(focus);
}

void cmdOutline()
{
    if (!needDoc()) return;
    if (s_heads == nullptr) {
        s_heads = psNew<Vec<hb::word::Heading>>();
        s_folded = psNew<Vec<uint8_t>>();
        s_foldLines = psNew<Vec<int>>();
        s_outRows = psNew<Vec<int>>();
    }
    // Open on the heading the cursor is under.
    s_outFocus = -1;
    hb::word::outline(editor::text(), *s_heads);
    const int cur = editor::text().cursor().line;
    for (int i = 0; i < (int)s_heads->size() && (*s_heads)[(size_t)i].line <= cur; ++i) s_outFocus = i;
    buildOutline();
}

void cmdWordCount()
{
    if (!needDoc()) return;
    Text &t = editor::text();
    size_t chars = 0;
    for (int i = 0; i < t.lineCount(); ++i) chars += hb::word::utf8Count(t.line(i));
    char msg[96];
    snprintf(msg, sizeof msg, "%u words, %u characters, %d lines", (unsigned)hb::word::wordCount(t),
             (unsigned)chars, t.lineCount());
    hb::shell::toast(msg);
}

void cmdMode()
{
    if (!needDoc()) return;
    const bool toCode = editor::mode() == editor::Mode::Document;
    editor::setMode(toCode ? editor::Mode::Code : editor::Mode::Document, editor::lang());
    hb::shell::toast(toCode ? "Raw view (Ctrl+M)" : "Styled view (Ctrl+M)");
    updateStatus();
    updateBar();
}

void cmdMarks()
{
    if (!needDoc()) return;
    editor::setShowMarks(!editor::showMarks());
    updateBar();
}

void setSort(Sort s);

void cmdSave()
{
    if (!s_open) {  // in Documents, Ctrl+S cycles the sort column
        setSort((Sort)(((int)s_sort + 1) % 4));
        return;
    }
    if (editor::readOnly()) {
        hb::shell::toast("Read only");
        return;
    }
    if (!hb::store::available()) {
        hb::shell::toast("No card - not saved");
        return;
    }
    if (!editor::text().modified() && !s_unsavedNew) {
        hb::shell::toast("Saved");
        return;
    }
    s_saveAsked = true;  // pollSaved says so when the card has it
    snapshot();
}

template <Block B>
void styleCmd()
{
    if (needDoc()) editor::style(B);
}

#define HB_INLINE(name, marker) \
    void name()                 \
    {                           \
        if (needDoc()) editor::toggleInline(marker); \
    }
HB_INLINE(cmdBold, "**")
HB_INLINE(cmdItalic, "*")
HB_INLINE(cmdStrike, "~~")
HB_INLINE(cmdCode, "`")
#undef HB_INLINE

void cmdUndo() { if (needDoc()) editor::undo(); }
void cmdRedo() { if (needDoc()) editor::redo(); }
void cmdCut() { if (needDoc()) editor::cut(); }
void cmdCopy() { if (needDoc()) editor::copy(); }
void cmdPaste() { if (needDoc()) editor::paste(); }
void cmdSelectAll() { if (needDoc()) editor::selectAll(); }
void cmdDocuments() { if (s_open) leaveEditor(); else showDocs(); }

// ---- task extraction (docs/apps/word.md "Task extraction") -------------------------------------
//
// Alt+T on a line: the date words become the due date / time of a to-do in
// Agenda's store, made through a dialog the user confirms; the line gets
// <!-- todo:ID -->. Ticking the line ticks the to-do; when a document opens,
// Agenda's state wins (the to-do is what reminds).

hb::time::TodoDraft *s_todo = nullptr;
int32_t s_todoWhen = 0;  // 0 no date, 1 on the day, 2 at a time
int32_t s_todoRemind = 1;
int s_todoLine = -1;

void todoDone(bool ok)
{
    if (!ok || !s_open || s_todoLine < 0 || s_todoLine >= editor::text().lineCount()) return;
    hb::time::TodoDraft &d = *s_todo;
    if (d.title[0] == '\0') {
        hb::shell::toast("A to-do needs a title");
        return;
    }
    if (s_todoWhen == 0) {
        d.due = hb::time::LocalDate{};
        d.timeKind = hb::time::TodoTime::None;
        d.remind = hb::time::RemindPreset::None;
    } else {
        if (!d.due.valid()) {
            const time_t now = ::time(nullptr);
            struct tm l;
            localtime_r(&now, &l);
            d.due = hb::time::LocalDate{(int16_t)(l.tm_year + 1900), (int8_t)(l.tm_mon + 1), (int8_t)l.tm_mday};
        }
        d.timeKind = s_todoWhen == 2 ? hb::time::TodoTime::At : hb::time::TodoTime::None;
        d.remind = s_todoRemind == 0 ? hb::time::RemindPreset::None
                   : s_todoWhen == 2  ? hb::time::RemindPreset::AtStart
                                      : hb::time::RemindPreset::SameDay;
    }
    char id[32];
    if (!hb::time::scheduleNewTodo(d, id, sizeof id)) {
        hb::shell::toast("Not added - the to-do file is read-only");
        return;
    }
    Text &t = editor::text();
    const Str line = hb::word::withAnchor(t.line(s_todoLine), id);
    t.setLine(s_todoLine, std::string_view(line.data(), line.size()));
    editor::refresh();
    hb::shell::toast("To-do added to Agenda");
}

void cmdMakeTodo()
{
    if (!needDoc()) return;
    if (editor::readOnly()) {
        hb::shell::toast("Read only");
        return;
    }
    if (editor::inTable()) {
        hb::shell::toast("A table row cannot be a to-do");
        return;
    }
    Text &t = editor::text();
    const int line = t.cursor().line;
    if (hb::word::findAnchor(t.line(line), nullptr, nullptr)) {
        hb::shell::toast("This line is already a to-do in Agenda");
        return;
    }
    const std::string_view words = hb::word::taskText(t.line(line));
    if (words.empty()) {
        hb::shell::toast("Write the task on the line first");
        return;
    }
    const time_t now = ::time(nullptr);
    struct tm l;
    localtime_r(&now, &l);
    const hb::word::Day today{l.tm_year + 1900, l.tm_mon + 1, l.tm_mday};
    const hb::word::TaskParse p = hb::word::parseTask(words, today, l.tm_hour * 60 + l.tm_min);

    *s_todo = hb::time::TodoDraft{};
    hb::time::TodoDraft &d = *s_todo;
    snprintf(d.title, sizeof d.title, "%.*s", (int)std::min<size_t>(p.title.size(), sizeof d.title - 1),
             p.title.data());
    if (p.hasDate) d.due = hb::time::LocalDate{(int16_t)p.date.y, (int8_t)p.date.m, (int8_t)p.date.d};
    else d.due = hb::time::LocalDate{(int16_t)today.y, (int8_t)today.m, (int8_t)today.d};
    if (p.minutes >= 0) d.time = (hb::time::WallMinutes)p.minutes;
    const char *rel = strncmp(s_path, "/sd/Home/", 9) == 0 ? s_path + 9 : s_path;
    snprintf(d.note, sizeof d.note, "From %s", rel);
    s_todoWhen = p.minutes >= 0 ? 2 : p.hasDate ? 1 : 0;
    s_todoRemind = p.hasDate || p.minutes >= 0 ? 1 : 0;
    s_todoLine = line;

    static const char *const kWhen[] = {"No date", "On the day", "At a time"};
    static const char *const kRemind[] = {"No", "Yes"};
    lv_obj_t *body = hb::dialog::open("Make a to-do", 800, todoDone);
    lv_obj_t *f = hb::dialog::addText(body, "Title", d.title, sizeof d.title, false);
    hb::dialog::addChoice(body, "When", kWhen, 3, (int)s_todoWhen, [](int32_t v) { s_todoWhen = v; });
    hb::dialog::addDate(body, "Due", &d.due);
    hb::dialog::addTime(body, "Time", &d.time);
    hb::dialog::addChoice(body, "Remind", kRemind, 2, (int)s_todoRemind, [](int32_t v) { s_todoRemind = v; });
    hb::dialog::addInfo(body, "", "Linked to this line: ticking one ticks the other.");
    hb::dialog::focus(f);
}

// A linked line was ticked here: tick its to-do.
void onTick(int line, bool checked)
{
    std::string_view id;
    if (!hb::word::findAnchor(editor::text().line(line), &id, nullptr)) return;
    char buf[32];
    snprintf(buf, sizeof buf, "%.*s", (int)std::min<size_t>(id.size(), sizeof buf - 1), id.data());
    if (!hb::time::scheduleTickTodo(buf, checked)) hb::shell::toast("Agenda could not tick it (gone or read-only)");
}

// On open: linked lines take the tick state of their to-do.
struct LinkState {
    char id[32];
    int line;
    bool checked;
    int done;  // -1 = to-do not found
};
constexpr int kMaxLinks = 64;
LinkState *s_links = nullptr;
int s_linkCount = 0;

void readLinks(const hb::time::Books &b, void *)
{
    for (int k = 0; k < s_linkCount; ++k) {
        s_links[k].done = -1;
        for (size_t i = 0; b.todos != nullptr && i < b.todos->size(); ++i) {
            const hb::time::Todo &td = (*b.todos)[i];
            if (td.id() != nullptr && strcmp(td.id(), s_links[k].id) == 0) {
                s_links[k].done = td.done ? 1 : 0;
                break;
            }
        }
    }
}

void reconcileTasks()
{
    Text &t = editor::text();
    s_linkCount = 0;
    for (int i = 0; i < t.lineCount() && s_linkCount < kMaxLinks; ++i) {
        std::string_view id;
        bool checked = false;
        if (!hb::word::findAnchor(t.line(i), &id, nullptr) || !hb::word::taskLine(t.line(i), &checked, nullptr))
            continue;
        LinkState &ls = s_links[s_linkCount++];
        snprintf(ls.id, sizeof ls.id, "%.*s", (int)std::min<size_t>(id.size(), sizeof ls.id - 1), id.data());
        ls.line = i;
        ls.checked = checked;
    }
    if (s_linkCount == 0) return;
    hb::time::scheduleRead(readLinks, nullptr);
    int changed = 0;
    t.beginGroup();
    for (int k = 0; k < s_linkCount; ++k) {
        const LinkState &ls = s_links[k];
        if (ls.done < 0 || (ls.done == 1) == ls.checked) continue;
        const Str now = hb::word::withChecked(t.line(ls.line), ls.done == 1);
        t.setLine(ls.line, std::string_view(now.data(), now.size()));
        ++changed;
    }
    t.endGroup();
    if (changed > 0) {
        editor::refresh();
        char msg[64];
        snprintf(msg, sizeof msg, changed == 1 ? "1 task updated from Agenda" : "%d tasks updated from Agenda", changed);
        hb::shell::toast(msg);
    }
}

void cmdCheck()
{
    if (needDoc()) editor::toggleCheck();
}

// ---- the format bar and its dropdowns ----------------------------------------------------------
//
// Pocket Word's bar (DECISIONS 2026-10-18): the cursor's paragraph style in a
// dropdown, then emphasis and paragraph buttons lit while the cursor is in
// them. Code mode has its own bar: language, Find, Go to line, Marks, Mode.

struct DropItem {
    const char *text;
    const lv_font_t *font;
};
using DropPick = void (*)(int index);

lv_obj_t *s_dropBack = nullptr;  // a full-screen catcher: a tap outside closes
lv_obj_t *s_dropRows[16];
int s_dropN = 0, s_dropSel = 0;
DropPick s_dropPick = nullptr;

void dropClose()
{
    if (s_dropBack == nullptr) return;
    lv_obj_delete(s_dropBack);
    s_dropBack = nullptr;
    s_dropN = 0;
}

void dropMark()
{
    for (int i = 0; i < s_dropN; ++i) {
        if (i == s_dropSel) lv_obj_add_state(s_dropRows[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(s_dropRows[i], LV_STATE_CHECKED);
    }
}

void dropChoose(int i)
{
    const DropPick pick = s_dropPick;
    dropClose();
    if (pick != nullptr && i >= 0) pick(i);
}

void dropOpen(lv_obj_t *anchor, const DropItem *items, int n, int sel, DropPick pick)
{
    dropClose();
    s_dropBack = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_dropBack);
    lv_obj_set_size(s_dropBack, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(s_dropBack, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_dropBack, [](lv_event_t *) { lv_async_call([](void *) { dropClose(); }, nullptr); },
                        LV_EVENT_CLICKED, nullptr);
    lv_obj_t *box = plainBox(s_dropBack);
    lv_obj_add_style(box, hb::theme::raised(), 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(box, 4, 0);
    lv_area_t a;
    lv_obj_get_coords(anchor, &a);
    lv_obj_set_pos(box, a.x1, a.y2 + 2);
    lv_obj_set_size(box, std::max<int32_t>(lv_area_get_width(&a), 300), LV_SIZE_CONTENT);
    s_dropN = std::min(n, 16);
    s_dropSel = std::clamp(sel, 0, s_dropN - 1);
    s_dropPick = pick;
    for (int i = 0; i < s_dropN; ++i) {
        lv_obj_t *r = plainBox(box);
        lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_hor(r, 12, 0);
        lv_obj_set_style_pad_ver(r, 4, 0);
        lv_obj_add_style(r, hb::theme::selected(), LV_STATE_CHECKED);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_t *l = lv_label_create(r);
        lv_label_set_text(l, items[i].text);
        lv_obj_set_style_text_font(l, items[i].font, 0);
        lv_obj_add_event_cb(r, [](lv_event_t *e) {
            const int i = (int)(intptr_t)lv_event_get_user_data(e);
            lv_async_call([](void *ud) { dropChoose((int)(intptr_t)ud); }, (void *)(intptr_t)i);
        }, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_dropRows[i] = r;
    }
    dropMark();
}

// While a dropdown is open it owns the keyboard.
bool dropKey(uint32_t code)
{
    switch (code) {
        case kKeyUp: s_dropSel = (s_dropSel + s_dropN - 1) % s_dropN; dropMark(); break;
        case kKeyDown: s_dropSel = (s_dropSel + 1) % s_dropN; dropMark(); break;
        case kKeyEnter: dropChoose(s_dropSel); break;
        case kKeyEsc: dropClose(); break;
        default: break;
    }
    return true;
}

struct StyleItem {
    const char *name;
    Block block;
};
constexpr StyleItem kStyles[] = {
    {"Body", Block::Body},         {"Heading 1", Block::H1},  {"Heading 2", Block::H2},
    {"Heading 3", Block::H3},      {"Bullet", Block::Bullet}, {"Numbered", Block::Numbered},
    {"Checkbox", Block::Check},    {"Quote", Block::Quote},   {"Code block", Block::Code},
};

int styleIndex(Block b)
{
    switch (b) {
        case Block::H1: return 1;
        case Block::H2: return 2;
        case Block::H3:
        case Block::H4:
        case Block::H5:
        case Block::H6: return 3;
        case Block::Bullet: return 4;
        case Block::Numbered: return 5;
        case Block::Check:
        case Block::Checked: return 6;
        case Block::Quote: return 7;
        case Block::Code:
        case Block::Fence: return 8;
        default: return 0;
    }
}

const lv_font_t *styleFont(int i)
{
    switch (i) {
        case 1: return hb::theme::font(Font::Heading);
        case 2: return hb::theme::bold(28);
        case 3: return hb::theme::bold(22);
        case 8: return hb::theme::mono(22);
        default: return hb::theme::font(Font::Body);
    }
}

constexpr hb::word::Lang kLangs[] = {
    hb::word::Lang::Plain, hb::word::Lang::C,    hb::word::Lang::Python, hb::word::Lang::Js,       hb::word::Lang::Shell,
    hb::word::Lang::Ini,   hb::word::Lang::Yaml, hb::word::Lang::Csv,    hb::word::Lang::Markdown,
};

lv_obj_t *s_barDoc = nullptr, *s_barCode = nullptr;
lv_obj_t *s_styleBtn = nullptr, *s_styleLbl = nullptr, *s_langBtn = nullptr, *s_langLbl = nullptr;
lv_obj_t *s_btnB, *s_btnI, *s_btnS, *s_btnCode, *s_btnBullet, *s_btnNum, *s_btnCheck, *s_btnQuote, *s_btnMarks;
lv_obj_t *s_btnRawDoc = nullptr, *s_btnRawCode = nullptr;

void cmdStyleList()
{
    if (!needDoc()) return;
    if (editor::mode() == editor::Mode::Code) {
        static DropItem items[sizeof kLangs / sizeof kLangs[0]];
        int sel = 0;
        for (size_t i = 0; i < sizeof kLangs / sizeof kLangs[0]; ++i) {
            items[i] = DropItem{hb::word::langName(kLangs[i]), hb::theme::mono(22)};
            if (kLangs[i] == editor::lang()) sel = (int)i;
        }
        dropOpen(s_langBtn, items, (int)(sizeof kLangs / sizeof kLangs[0]), sel, [](int i) {
            editor::setMode(editor::Mode::Code, kLangs[i]);
            updateBar();
            updateStatus();
        });
        return;
    }
    static DropItem items[sizeof kStyles / sizeof kStyles[0]];
    for (size_t i = 0; i < sizeof kStyles / sizeof kStyles[0]; ++i) items[i] = DropItem{kStyles[i].name, styleFont((int)i)};
    dropOpen(s_styleBtn, items, (int)(sizeof kStyles / sizeof kStyles[0]), styleIndex(editor::currentBlock()),
             [](int i) {
                 if (styleIndex(editor::currentBlock()) == i) return;  // already that style
                 if (kStyles[i].block == Block::Code) editor::codeBlock();
                 else editor::style(kStyles[i].block);
             });
}

void cmdCodeBlock()
{
    if (needDoc()) editor::codeBlock();
}

lv_obj_t *barButton(lv_obj_t *bar, const char *text, const lv_font_t *font, int w, void (*run)())
{
    lv_obj_t *b = plainBox(bar);
    lv_obj_set_size(b, w, 40);
    lv_obj_add_style(b, hb::theme::raised(), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_add_style(b, hb::theme::selected(), LV_STATE_CHECKED);
    lv_obj_add_style(b, hb::theme::selected(), LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, [](lv_event_t *e) {
        auto fn = (void (*)())lv_event_get_user_data(e);
        if (fn != nullptr) fn();
    }, LV_EVENT_CLICKED, (void *)run);
    return b;
}

void barGap(lv_obj_t *bar)
{
    lv_obj_t *g = plainBox(bar);
    lv_obj_set_size(g, 2, 28);
    lv_obj_add_style(g, hb::theme::inkFill(), 0);
    lv_obj_set_style_bg_opa(g, LV_OPA_40, 0);
}

lv_obj_t *makeBar(lv_obj_t *parent)
{
    lv_obj_t *bar = plainBox(parent);
    lv_obj_set_size(bar, LV_PCT(100), 52);
    lv_obj_add_style(bar, hb::theme::recessed(), 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(bar, 8, 0);
    lv_obj_set_style_pad_column(bar, 6, 0);
    return bar;
}

// The dropdown button: its text left, an arrow right.
lv_obj_t *dropButton(lv_obj_t *bar, int w, lv_obj_t **textOut)
{
    lv_obj_t *b = barButton(bar, "", hb::theme::font(Font::Body), w, cmdStyleList);
    lv_obj_t *arrow = lv_obj_get_child(b, 0);
    lv_label_set_text(arrow, LV_SYMBOL_DOWN);
    lv_obj_align(arrow, LV_ALIGN_RIGHT_MID, -10, 0);
    lv_obj_t *t = lv_label_create(b);
    lv_obj_set_style_text_font(t, hb::theme::font(Font::Body), 0);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 12, 0);
    *textOut = t;
    return b;
}

void cmdRaw();

// Save, undo, redo and the Raw toggle sit in both bars, at the same place.
void commonButtons(lv_obj_t *bar, lv_obj_t **raw)
{
    const lv_font_t *body = hb::theme::font(Font::Body);
    barGap(bar);
    barButton(bar, HB_ICON_UNDO, body, 48, cmdUndo);
    barButton(bar, HB_ICON_REDO, body, 48, cmdRedo);
    barButton(bar, LV_SYMBOL_SAVE, body, 48, cmdSave);
    *raw = barButton(bar, "Raw", body, 72, cmdRaw);
}

void buildBars(lv_obj_t *parent)
{
    const lv_font_t *body = hb::theme::font(Font::Body);
    s_barDoc = makeBar(parent);
    s_styleBtn = dropButton(s_barDoc, 200, &s_styleLbl);
    barGap(s_barDoc);
    s_btnB = barButton(s_barDoc, "B", hb::theme::bold(22), 46, cmdBold);
    s_btnI = barButton(s_barDoc, "I", hb::theme::italic(22), 46, cmdItalic);
    s_btnS = barButton(s_barDoc, "S", body, 46, cmdStrike);
    lv_obj_set_style_text_decor(lv_obj_get_child(s_btnS, 0), LV_TEXT_DECOR_STRIKETHROUGH, 0);
    s_btnCode = barButton(s_barDoc, "<>", hb::theme::mono(18), 50, cmdCode);
    barGap(s_barDoc);
    s_btnBullet = barButton(s_barDoc, LV_SYMBOL_LIST, body, 48, styleCmd<Block::Bullet>);
    s_btnNum = barButton(s_barDoc, "1.", body, 48, styleCmd<Block::Numbered>);
    s_btnCheck = barButton(s_barDoc, LV_SYMBOL_OK, body, 48, cmdCheck);
    s_btnQuote = barButton(s_barDoc, "\"", hb::theme::bold(28), 48, styleCmd<Block::Quote>);
    commonButtons(s_barDoc, &s_btnRawDoc);

    s_barCode = makeBar(parent);
    s_langBtn = dropButton(s_barCode, 200, &s_langLbl);
    barGap(s_barCode);
    barButton(s_barCode, "Find", body, 80, cmdFind);
    barButton(s_barCode, "Go to line", body, 130, cmdGoto);
    s_btnMarks = barButton(s_barCode, "Marks", body, 90, cmdMarks);
    commonButtons(s_barCode, &s_btnRawCode);
    lv_obj_add_flag(s_barCode, LV_OBJ_FLAG_HIDDEN);
}

void setChecked(lv_obj_t *o, bool on)
{
    if (on == lv_obj_has_state(o, LV_STATE_CHECKED)) return;
    if (on) lv_obj_add_state(o, LV_STATE_CHECKED);
    else lv_obj_remove_state(o, LV_STATE_CHECKED);
}

void setText(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}

// Raw: the same file as plain Markdown text (code mode); again: styled.
void cmdRaw() { cmdMode(); }

void updateBar()
{
    if (s_barDoc == nullptr || !s_open) return;
    const bool doc = editor::mode() == editor::Mode::Document;
    if (doc == lv_obj_has_flag(s_barDoc, LV_OBJ_FLAG_HIDDEN)) {
        if (doc) {
            lv_obj_remove_flag(s_barDoc, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_barCode, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_barDoc, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_barCode, LV_OBJ_FLAG_HIDDEN);
        }
    }
    setChecked(s_btnRawCode, true);  // lit in the raw view: a tap goes back
    setChecked(s_btnRawDoc, false);
    if (!doc) {
        setText(s_langLbl, hb::word::langName(editor::lang()));
        setChecked(s_btnMarks, editor::showMarks());
        return;
    }
    const Block b = editor::currentBlock();
    const uint8_t in = editor::inlineAtCursor();
    setText(s_styleLbl, kStyles[styleIndex(b)].name);
    setChecked(s_btnB, (in & hb::word::kBold) != 0);
    setChecked(s_btnI, (in & hb::word::kItalic) != 0);
    setChecked(s_btnS, (in & hb::word::kStrike) != 0);
    setChecked(s_btnCode, (in & hb::word::kCode) != 0);
    setChecked(s_btnBullet, b == Block::Bullet);
    setChecked(s_btnNum, b == Block::Numbered);
    setChecked(s_btnCheck, b == Block::Check || b == Block::Checked);
    setChecked(s_btnQuote, b == Block::Quote);
}

void cmdFindTool()
{
    if (s_open) cmdFind();
    else hb::shell::toast("Open a document to search in it");
}

const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_PLUS, "New", cmdNew, "Ctrl+N"},
    {LV_SYMBOL_DIRECTORY, "Open", cmdDocuments, "Esc"},
    {LV_SYMBOL_EYE_OPEN, "Find", cmdFindTool, "Ctrl+F"},
    {LV_SYMBOL_EDIT, "Journal", capture, "Ctrl+Q"},
};
const hb::shell::MenuItem kFile[] = {
    {"New document...", "Ctrl+N", 'n', kCtrl, cmdNew},
    {"Documents", "Esc", 0, 0, cmdDocuments},
    {"Save now", "Ctrl+S", 's', kCtrl, cmdSave},
    {"Today's journal", "Ctrl+Q", 0, 0, capture},
};
void cmdLineStart() { if (needDoc()) editor::lineStart(); }
void cmdLineEnd() { if (needDoc()) editor::lineEnd(); }
void cmdPageUp() { if (needDoc()) editor::pageUp(); }
void cmdPageDown() { if (needDoc()) editor::pageDown(); }
const hb::shell::MenuItem kEdit[] = {
    {"Undo", "Ctrl+Z", 'z', kCtrl, cmdUndo},
    {"Redo", "Ctrl+Y", 'y', kCtrl, cmdRedo},
    {"Cut", "Ctrl+X", 'x', kCtrl, cmdCut},
    {"Copy", "Ctrl+C", 'c', kCtrl, cmdCopy},
    {"Paste", "Ctrl+V", 'v', kCtrl, cmdPaste},
    {"Select all", "Ctrl+A", 'a', kCtrl, cmdSelectAll},
    {"Find...", "Ctrl+F", 'f', kCtrl, cmdFind},
    {"Find next", "Ctrl+G", 'g', kCtrl, cmdFindNext},
    {"Replace all...", "Ctrl+R", 'r', kCtrl, cmdReplace},
    {"Go to line...", "Ctrl+J", 'j', kCtrl, cmdGoto},
    {"Line start", "Ctrl+Alt+Left", 0, 0, cmdLineStart},
    {"Line end", "Ctrl+Alt+Right", 0, 0, cmdLineEnd},
    {"Page up", "Ctrl+Alt+Up", 0, 0, cmdPageUp},
    {"Page down", "Ctrl+Alt+Down", 0, 0, cmdPageDown},
};
const hb::shell::MenuItem kStyle[] = {
    {"Body", "Ctrl+0", '0', kCtrl, styleCmd<Block::Body>},
    {"Heading 1", "Ctrl+1", '1', kCtrl, styleCmd<Block::H1>},
    {"Heading 2", "Ctrl+2", '2', kCtrl, styleCmd<Block::H2>},
    {"Heading 3", "Ctrl+3", '3', kCtrl, styleCmd<Block::H3>},
    {"Bullet", "Ctrl+8", '8', kCtrl, styleCmd<Block::Bullet>},
    {"Numbered", "Ctrl+9", '9', kCtrl, styleCmd<Block::Numbered>},
    {"Checkbox / tick", "Ctrl+D", 'd', kCtrl, cmdCheck},
    {"Make to-do...", "Alt+T", 't', kAlt, cmdMakeTodo},
    {"Quote", "", 0, 0, styleCmd<Block::Quote>},
    {"Code block", "Alt+C", 'c', kAlt, cmdCodeBlock},
    {"Style list...", "Alt+S", 's', kAlt, cmdStyleList},
    {"Bold", "Ctrl+B", 'b', kCtrl, cmdBold},
    {"Italic", "Ctrl+I", 'i', kCtrl, cmdItalic},
    {"Strikethrough", "Ctrl+U", 'u', kCtrl, cmdStrike},
    {"Code", "Ctrl+E", 'e', kCtrl, cmdCode},
};
void cmdTableInsert() { if (needDoc()) editor::tableInsert(); }
void cmdTableRow() { if (needDoc()) editor::tableAddRow(); }
void cmdTableColumn() { if (needDoc()) editor::tableAddColumn(); }
void cmdTableDeleteRow() { if (needDoc()) editor::tableDeleteRow(); }
void cmdTableDeleteColumn() { if (needDoc()) editor::tableDeleteColumn(); }
const hb::shell::MenuItem kTable[] = {
    {"Insert table", "Alt+I", 'i', kAlt, cmdTableInsert},
    {"Add row below", "Alt+R", 'r', kAlt, cmdTableRow},
    {"Add column right", "Alt+K", 'k', kAlt, cmdTableColumn},
    {"Delete row", "Alt+D", 'd', kAlt, cmdTableDeleteRow},
    {"Delete column", "Alt+X", 'x', kAlt, cmdTableDeleteColumn},
};
const hb::shell::MenuItem kView[] = {
    {"Outline", "Ctrl+O", 'o', kCtrl, cmdOutline},
    {"Formatting marks", "Ctrl+P", 'p', kCtrl, cmdMarks},
    {"Document / code mode", "Ctrl+M", 'm', kCtrl, cmdMode},
    {"Word count", "Ctrl+W", 'w', kCtrl, cmdWordCount},
};
const hb::shell::Menu kMenus[] = {
    {"File", kFile, 4}, {"Edit", kEdit, 14}, {"Style", kStyle, 15}, {"Table", kTable, 5}, {"View", kView, 4},
};

bool onKey(const hb::input::KeyEvent &ev)
{
    if (!ev.pressed) return false;
    if (s_dropBack != nullptr) return dropKey(ev.key.code);
    if (s_open) {
        if (ev.key.mods == 0 && ev.key.code == kKeyEsc) {
            leaveEditor();
            return true;
        }
        return editor::chord(ev);  // plain keys go on to the editor object (with repeat)
    }
    if (ev.key.mods != 0) return false;
    switch (ev.key.code) {
        case kKeyEnter: s_focus->activateCurrent(); return true;
        case kKeyDown: s_focus->step(1); return true;
        case kKeyUp: s_focus->step(-1); return true;
        case kKeyEsc: return true;
        default: return false;
    }
}

// ---- On-screen keyboard (docs/apps/word.md "Touch") -------------------------------------
// Under the text while a writable document is open and no Tab5 Keyboard is
// attached. Its keys go to the editor object as key events, so typing on it is
// typing on the keyboard. The hide key (or OK) puts it away; a tap in the text
// brings it back. Checked on a timer, so plugging the keyboard in or out takes
// effect within half a second.

constexpr int32_t kOskH = 300;
lv_obj_t *s_osk = nullptr;
lv_obj_t *s_editor = nullptr;
bool s_oskAway = false;  // the user put it away; a tap in the text undoes this

void oskKey(uint32_t key) { lv_obj_send_event(s_editor, LV_EVENT_KEY, &key); }

void oskPressed(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_target_obj(e);
    const uint32_t id = lv_buttonmatrix_get_selected_button(kb);
    if (id == LV_BUTTONMATRIX_BUTTON_NONE) return;
    const char *t = lv_buttonmatrix_get_button_text(kb, id);
    if (t == nullptr) return;
    // LVGL's own handler switches the layouts and turns hide / OK into CANCEL / READY.
    static const char *const kTheirs[] = {"abc", "ABC", "1#", LV_SYMBOL_KEYBOARD, LV_SYMBOL_CLOSE, LV_SYMBOL_OK};
    for (const char *x : kTheirs)
        if (strcmp(t, x) == 0) return;
    if (strcmp(t, LV_SYMBOL_BACKSPACE) == 0) return oskKey(kKeyBackspace);
    if (strcmp(t, LV_SYMBOL_NEW_LINE) == 0) return oskKey(kKeyEnter);
    if (strcmp(t, LV_SYMBOL_LEFT) == 0) return oskKey(kKeyLeft);
    if (strcmp(t, LV_SYMBOL_RIGHT) == 0) return oskKey(kKeyRight);
    // A key's text is UTF-8; the editor takes one code point per key event.
    for (const auto *u = reinterpret_cast<const uint8_t *>(t); *u != 0;) {
        const int n = *u >= 0xF0 ? 4 : *u >= 0xE0 ? 3 : *u >= 0xC0 ? 2 : 1;
        uint32_t cp = n == 1 ? *u : *u & (0x7F >> n);
        int i = 1;
        for (; i < n && (u[i] & 0xC0) == 0x80; ++i) cp = (cp << 6) | (u[i] & 0x3F);
        if (i == n) oskKey(cp);
        u += i;
    }
}

void oskUpdate()
{
    if (s_osk == nullptr) return;
    const bool want = s_open && !editor::readOnly() && !s_oskAway && !hb::input::tab5KeyboardConnected();
    if (want == !lv_obj_has_flag(s_osk, LV_OBJ_FLAG_HIDDEN)) return;
    if (want) lv_obj_remove_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
}

void buildOsk(lv_obj_t *parent)
{
    s_osk = lv_keyboard_create(parent);
    lv_group_remove_obj(s_osk);  // the editor keeps the focus
    lv_obj_remove_flag(s_osk, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_set_size(s_osk, LV_PCT(100), kOskH);
    lv_obj_add_style(s_osk, hb::theme::recessed(), 0);
    lv_obj_add_style(s_osk, hb::theme::raised(), LV_PART_ITEMS);
    lv_obj_set_style_text_font(s_osk, hb::theme::font(Font::BodyBold), LV_PART_ITEMS);
    lv_obj_add_event_cb(s_osk, oskPressed, LV_EVENT_VALUE_CHANGED, nullptr);
    auto away = [](lv_event_t *) {
        s_oskAway = true;
        oskUpdate();
    };
    lv_obj_add_event_cb(s_osk, away, LV_EVENT_CANCEL, nullptr);
    lv_obj_add_event_cb(s_osk, away, LV_EVENT_READY, nullptr);
    lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    lv_timer_create([](lv_timer_t *) {
        if (hb::input::tab5KeyboardConnected()) s_oskAway = false;  // next time it is unplugged, it shows
        oskUpdate();
    }, 500, nullptr);
}

void create(lv_obj_t *content)
{
    s_root = content;
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    s_entries = psNew<Vec<Entry>>();
    s_focus = new (lv_malloc(sizeof(hb::focus::List))) hb::focus::List(activate);
    s_group = lv_group_create();

    s_docs = plainBox(content);
    lv_obj_set_size(s_docs, LV_PCT(100), LV_PCT(100));

    s_edit = plainBox(content);
    lv_obj_set_size(s_edit, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(s_edit, LV_FLEX_FLOW_COLUMN);
    buildBars(s_edit);
    lv_obj_t *ed = editor::create(s_edit, s_group);
    lv_obj_set_width(ed, LV_PCT(100));
    lv_obj_set_flex_grow(ed, 1);
    s_status = label(s_edit, "", Font::Fine, true);
    lv_obj_set_width(s_status, LV_PCT(100));
    lv_obj_set_style_pad_hor(s_status, 16, 0);
    lv_obj_set_style_pad_ver(s_status, 4, 0);
    lv_obj_add_style(s_status, hb::theme::recessed(), 0);
    s_editor = ed;
    buildOsk(s_edit);
    lv_obj_add_event_cb(ed, [](lv_event_t *) {
        s_oskAway = false;
        oskUpdate();
    }, LV_EVENT_SHORT_CLICKED, nullptr);
    lv_obj_add_flag(s_edit, LV_OBJ_FLAG_HIDDEN);
    editor::setOnEdit(onEdit);
    editor::setOnCursor(onCursor);
    editor::setOnTick(onTick);
    s_todo = psNew<hb::time::TodoDraft>();
    s_links = (LinkState *)lv_malloc(sizeof(LinkState) * kMaxLinks);

    s_autosave = lv_timer_create([](lv_timer_t *t) {
        lv_timer_pause(t);
        if (s_auto) snapshot();
    }, kAutosaveMs, nullptr);
    lv_timer_pause(s_autosave);
    lv_timer_create(pollSaved, 200, nullptr);
    lv_timer_create(countWords, 250, nullptr);
    showDocs();
}

void onShow()
{
    s_visible = true;
    if (s_open) {
        hb::shell::setViewTitle(baseName(s_path));
        updateStatus();
    } else {
        showDocs();
    }
}

void onHide()
{
    s_visible = false;
    if (s_auto) snapshot();  // leaving the app writes what is there (other files wait for Save)
}

void onZoom(int level) { editor::setZoom(level); }

lv_group_t *group() { return s_group; }

const hb::shell::App kApp = {
    "word", "Word", HB_ICON_WORD, kTools, 4, kMenus, 5, create, onShow, onHide, onKey, group, onZoom,
};

}  // namespace

const hb::shell::App *app() { return &kApp; }

void init()
{
    s_saveLock = xSemaphoreCreateMutex();
    s_pendingData = psNew<Str>();
    hb::alerts::addFlushHook(flushDoc);
}

void releasePath(const char *path)
{
    if (!s_open) return;
    const size_t n = strlen(path);
    if (strncmp(s_path, path, n) != 0 || (s_path[n] != '\0' && s_path[n] != '/')) return;
    if (!s_auto) snapshot();  // its edits go with it, not lost
    closeDoc();
    flushDoc();  // write it now, on this task: the file is about to change
    if (lv_obj_has_flag(s_docs, LV_OBJ_FLAG_HIDDEN)) showDocs();
}

void openPath(const char *path, bool readOnly)
{
    hb::shell::switchToApp("word");
    s_forceRo = readOnly;
    openFile(path, false);
    s_forceRo = false;
}

namespace {

hb::word::Day today()
{
    const time_t now = ::time(nullptr);
    struct tm l;
    localtime_r(&now, &l);
    return hb::word::Day{l.tm_year + 1900, l.tm_mon + 1, l.tm_mday};
}

bool journalPathFor(const hb::word::Day &day, char *path, size_t n)
{
    const Str rel = hb::word::journalPath(day);
    return snprintf(path, n, "%s/%s", hb::store::kJournal, rel.c_str()) < (int)n;
}

// Opens a day's journal at its end; `newEntry` adds a time heading (now).
void openJournal(const hb::word::Day &day, bool newEntry)
{
    if (!hb::store::available()) {
        hb::shell::toast("No card - the journal lives on the card");
        return;
    }
    char path[320];
    if (!journalPathFor(day, path, sizeof path)) return;
    hb::shell::switchToApp("word");
    if (!(s_open && strcmp(s_path, path) == 0)) {
        const bool exists = hb::store::exists(path);
        openFile(path, !exists);
        if (!s_open) return;
        s_captureNew = !exists;
    }
    if (editor::readOnly()) return;
    Text &t = editor::text();
    s_captureClean = !t.modified() && !s_unsavedNew;
    t.breakUndo();
    t.beginGroup();
    t.move(hb::word::Move::DocEnd, false);
    Str add;
    if (t.bytes() == 0) {
        add = hb::word::journalTitle(day);
        add += "\n";
    }
    if (newEntry) {
        const hb::word::Pos end = t.cursor();  // a blank line before the heading
        if (end.col > 0) add += "\n\n";
        else if (end.line > 0 && !t.line(end.line - 1).empty()) add += "\n";
        const time_t now = ::time(nullptr);
        struct tm l;
        localtime_r(&now, &l);
        add += hb::word::captureHeading(l.tm_hour, l.tm_min);
        add += "\n";
    } else if (t.bytes() > 0 && t.cursor().col > 0) {
        add += "\n";
    }
    if (!add.empty()) t.type(std::string_view(add.data(), add.size()));
    t.endGroup();
    // Nothing written under it yet: leaving drops it again (closeDoc).
    s_captureMark = add.empty() ? 0 : t.version();
    editor::refresh();
}

}  // namespace

void capture()
{
    if (!hb::time::trusted(hb::time::clockSource())) {
        hb::shell::toast("The clock is not set - the journal needs today's date (System, Time & date)");
        return;
    }
    openJournal(today(), true);
}

bool journalAppend(const char *line)
{
    if (!hb::time::trusted(hb::time::clockSource())) {
        hb::shell::toast("The clock is not set - the journal needs today's date (System, Time & date)");
        return false;
    }
    openJournal(today(), true);
    char path[320];
    if (!s_open || editor::readOnly() || !journalPathFor(today(), path, sizeof path) || strcmp(s_path, path) != 0)
        return false;
    Text &t = editor::text();
    t.beginGroup();
    t.type(line);
    t.type("\n");
    t.endGroup();
    s_captureMark = 0;  // written under the heading: closing keeps it
    editor::refresh();
    return true;
}

void journalOpen(int y, int m, int d, bool newEntry)
{
    const hb::word::Day day{y, m, d};
    if (newEntry && day == today()) {
        capture();
        return;
    }
    openJournal(day, false);
}

int journalRead(int y, int m, int d, hb::word::JournalEntry *out, int max)
{
    if (!hb::store::available() || max <= 0) return 0;
    char path[320];
    if (!journalPathFor(hb::word::Day{y, m, d}, path, sizeof path)) return 0;
    // The open journal may hold more than the card: read the editor's text.
    static Vec<hb::word::JournalEntry> *entries = psNew<Vec<hb::word::JournalEntry>>();
    if (s_open && strcmp(s_path, path) == 0) {
        const Str all = editor::text().serialize();
        hb::word::journalEntries(std::string_view(all.data(), all.size()), *entries);
    } else {
        hb::store::Buffer buf;
        size_t len = 0;
        if (hb::store::readAll(path, &buf, &len, kMaxEditable) != ESP_OK) return 0;
        hb::word::journalEntries(std::string_view(buf.get(), len), *entries);
    }
    const int n = std::min((int)entries->size(), max);
    for (int i = 0; i < n; ++i) out[i] = (*entries)[(size_t)i];
    return n;
}

}  // namespace hb::app::word
