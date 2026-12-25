// Record (docs/apps/record.md): the memos of /sd/Home/Recordings, newest
// first; record, play, rename, delete, attach. Capture and playback run in
// hb_audio; this file only draws and dispatches.

#include "hb_app_record.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "hb_audio.h"
#include "hb_dialog.h"
#include "hb_icons.h"
#include "hb_json.h"
#include "hb_keymap.h"
#include "hb_settings.h"
#include "hb_sound.h"
#include "hb_store.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::app::record {

using namespace hb::keymap;
using hb::palette::Role;
using hb::theme::Font;
using hb::widgets::label;
using hb::widgets::plainBox;

namespace {

const char *TAG = "record";

struct Memo {
    char name[128];
    uint32_t size;
    int64_t mtime;
    uint32_t ms;  // 0 when the header could not be read
};
hb::json::Vec<Memo> *s_memos = nullptr;
lv_obj_t **s_rows = nullptr;  // one per memo, same order

lv_obj_t *s_root = nullptr, *s_list = nullptr, *s_strip = nullptr, *s_stripText = nullptr, *s_meter = nullptr;
lv_group_t *s_group = nullptr;
char s_keep[160] = {};     // the name to select after a rebuild
char s_name[128] = {};     // the rename dialog's field
char s_from[320] = {};     // the memo a dialog acts on
bool s_wasRecording = false;
AttachLinks s_links = {};

bool memoFile(const char *n)
{
    const size_t len = strlen(n);
    return len > 4 && strcasecmp(n + len - 4, ".wav") == 0 && n[0] != '.';
}

void pathOf(char *out, size_t n, const char *name) { snprintf(out, n, "%s/%s", hb::store::kRecordings, name); }

void fmtDuration(uint32_t ms, char *out, size_t n)
{
    const uint32_t s = ms / 1000;
    if (s >= 3600) snprintf(out, n, "%u:%02u:%02u", (unsigned)(s / 3600), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
    else snprintf(out, n, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

void fmtSize(uint32_t b, char *out, size_t n)
{
    if (b < 1024 * 1024) snprintf(out, n, "%u KB", (unsigned)((b + 1023) / 1024));
    else snprintf(out, n, "%u.%u MB", (unsigned)(b >> 20), (unsigned)(((b & 0xFFFFF) * 10) >> 20));
}

int selected()
{
    lv_obj_t *f = s_group != nullptr ? lv_group_get_focused(s_group) : nullptr;
    for (size_t i = 0; s_rows != nullptr && i < s_memos->size(); ++i)
        if (s_rows[i] == f) return (int)i;
    return -1;
}

// ---- the list ---------------------------------------------------------------------------

void play(int i);

void collect(const hb::store::DirEntry &e, void *)
{
    if (e.dir || !memoFile(e.name)) return;
    Memo m{};
    snprintf(m.name, sizeof m.name, "%s", e.name);
    m.size = e.size;
    m.mtime = e.mtime;
    s_memos->push_back(m);
}

void rebuild()
{
    if (s_list == nullptr) return;
    int keep = selected();
    if (keep >= 0 && s_keep[0] == '\0') snprintf(s_keep, sizeof s_keep, "%s", (*s_memos)[(size_t)keep].name);
    lv_obj_clean(s_list);
    lv_free(s_rows);
    s_rows = nullptr;
    s_memos->clear();
    if (!hb::store::available()) {
        label(s_list, "No card - memos are saved on the SD card.", Font::Body, true);
        return;
    }
    hb::store::listDir(hb::store::kRecordings, collect, nullptr);
    std::sort(s_memos->begin(), s_memos->end(), [](const Memo &a, const Memo &b) {
        return a.mtime != b.mtime ? a.mtime > b.mtime : strcasecmp(a.name, b.name) > 0;
    });
    // Lengths from the headers; a memo cut by a power loss is repaired here.
    for (Memo &m : *s_memos) {
        char path[320];
        pathOf(path, sizeof path, m.name);
        bool repaired = false;
        hb::audio::wavRepair(path, &repaired);
        hb::sound::WavInfo w;
        uint64_t bytes = 0;
        if (hb::audio::wavInfo(path, &w, &bytes) == ESP_OK) m.ms = hb::sound::wavDurationMs(w);
        if (repaired) m.size = (uint32_t)bytes;
    }
    if (s_memos->empty()) {
        label(s_list, "No memos yet. Ctrl+N records one.", Font::Body, true);
        return;
    }
    s_rows = (lv_obj_t **)lv_malloc(sizeof(lv_obj_t *) * s_memos->size());
    lv_obj_t *focus = nullptr;
    for (size_t i = 0; i < s_memos->size(); ++i) {
        const Memo &m = (*s_memos)[i];
        char title[128], detail[64], meta[24], len[16];
        snprintf(title, sizeof title, "%.*s", (int)strlen(m.name) - 4, m.name);
        fmtDuration(m.ms, len, sizeof len);
        char when[24] = "";
        if (m.mtime > 0) {
            const time_t t = (time_t)m.mtime;
            struct tm l;
            localtime_r(&t, &l);
            strftime(when, sizeof when, "%d %b %H:%M", &l);
        }
        snprintf(detail, sizeof detail, "%s   %s", when, len);
        fmtSize(m.size, meta, sizeof meta);
        s_rows[i] = hb::widgets::listAddRow(s_list, HB_ICON_RECORD, title, detail, meta,
                                            [](void *ud) { play((int)(intptr_t)ud); }, (void *)(intptr_t)i);
        if (strcmp(m.name, s_keep) == 0) focus = s_rows[i];
    }
    if (focus != nullptr) lv_group_focus_obj(focus);
    s_keep[0] = '\0';
}

// ---- the strip --------------------------------------------------------------------------

void updateStrip()
{
    if (s_stripText == nullptr) return;
    char buf[360], a[16], b[16];
    const hb::audio::RecStatus r = hb::audio::recordStatus();
    if (r.active) {
        fmtDuration(r.ms, a, sizeof a);
        if (r.saving) snprintf(buf, sizeof buf, "Saving %s ...", strrchr(r.path, '/') + 1);
        else snprintf(buf, sizeof buf, "Recording  %s   %d dB%s        Stop: Space or Esc", a, (int)r.levelDb,
                      r.overruns > 0 ? "   (the card fell behind)" : "");
        lv_obj_remove_flag(s_meter, LV_OBJ_FLAG_HIDDEN);
        // -60 dB empty, 0 dB full.
        const int v = r.levelDb <= -60 ? 0 : r.levelDb >= 0 ? 100 : (int)((r.levelDb + 60) * 100 / 60);
        lv_bar_set_value(s_meter, v, LV_ANIM_OFF);
    } else {
        lv_obj_add_flag(s_meter, LV_OBJ_FLAG_HIDDEN);
        const hb::audio::PlayStatus p = hb::audio::playStatus();
        if (p.state != hb::audio::Play::Stopped) {
            fmtDuration(p.posMs, a, sizeof a);
            fmtDuration(p.lenMs, b, sizeof b);
            snprintf(buf, sizeof buf, "%s  %s / %s   %s", p.state == hb::audio::Play::Paused ? "Paused" : "Playing", a,
                     b, strrchr(p.path, '/') != nullptr ? strrchr(p.path, '/') + 1 : p.path);
        } else if (r.failed && r.path[0]) {
            snprintf(buf, sizeof buf, "The last memo stopped on a card error - saved up to it.");
        } else {
            snprintf(buf, sizeof buf, "Ctrl+N records.   Space plays the selected memo.");
        }
    }
    lv_label_set_text(s_stripText, buf);
}

void poll(lv_timer_t *)
{
    const bool rec = hb::audio::recordStatus().active;
    if (s_wasRecording && !rec) {  // just saved: show it
        const hb::audio::RecStatus r = hb::audio::recordStatus();
        snprintf(s_keep, sizeof s_keep, "%s", strrchr(r.path, '/') + 1);
        rebuild();
    }
    s_wasRecording = rec;
    if (s_root != nullptr && !lv_obj_has_flag(s_root, LV_OBJ_FLAG_HIDDEN)) updateStrip();
}

// ---- commands ---------------------------------------------------------------------------

int volume() { return (int)hb::settings::get(hb::settings::Key::Volume); }

void play(int i)
{
    if (i < 0 || i >= (int)s_memos->size()) return;
    if (hb::audio::recordStatus().active) return;
    char path[320];
    pathOf(path, sizeof path, (*s_memos)[(size_t)i].name);
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    if (p.state != hb::audio::Play::Stopped && strcmp(p.path, path) == 0) {
        hb::audio::pause(p.state == hb::audio::Play::Playing);
        updateStrip();
        return;
    }
    const esp_err_t err = hb::audio::playWav(path, 0, volume());
    if (err == ESP_ERR_NOT_SUPPORTED) hb::shell::toast("This WAV is compressed - not played here");
    else if (err != ESP_OK) hb::shell::toast("The memo could not be played");
    updateStrip();
}

// Starts a memo; false (after a toast) when it could not.
bool startMemo(char *outPath = nullptr, size_t outLen = 0);

void cmdRecord()
{
    if (hb::audio::recordStatus().active) {
        hb::audio::recordStop();
        updateStrip();
        return;
    }
    startMemo();
}

bool startMemo(char *outPath, size_t outLen)
{
    if (!hb::store::available()) {
        hb::shell::toast("No card - memos are saved on the SD card");
        return false;
    }
    uint64_t free = 0;
    if (hb::store::freeBytes(&free) == ESP_OK && free < (64ull << 20)) {
        hb::shell::toast("The card is nearly full (under 64 MB free)");
        return false;
    }
    hb::store::makeDirs(hb::store::kRecordings);
    const time_t now = ::time(nullptr);
    struct tm l;
    localtime_r(&now, &l);
    char name[64], path[320];
    for (int copy = 1; copy < 100; ++copy) {
        hb::sound::memoName(name, sizeof name, l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, l.tm_hour, l.tm_min, copy);
        pathOf(path, sizeof path, name);
        if (!hb::store::exists(path)) break;
    }
    const esp_err_t err = hb::audio::recordStart(path);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "record %s: %s", path, esp_err_to_name(err));
        hb::shell::toast("Recording could not start");
        return false;
    }
    s_wasRecording = true;
    updateStrip();
    if (outPath != nullptr) snprintf(outPath, outLen, "%s", path);
    return true;
}

void cmdPlay()
{
    if (hb::audio::recordStatus().active) {
        hb::audio::recordStop();
        return;
    }
    play(selected());
}

void cmdStop()
{
    if (hb::audio::recordStatus().active) hb::audio::recordStop();
    else hb::audio::stop();
    updateStrip();
}

void cmdBack() { hb::audio::seekBy(-5000); }
void cmdForward() { hb::audio::seekBy(5000); }

// The selected memo, unless it is being recorded; fills s_from.
const Memo *changeable()
{
    const int i = selected();
    if (i < 0) return nullptr;
    const Memo *m = &(*s_memos)[(size_t)i];
    pathOf(s_from, sizeof s_from, m->name);
    const hb::audio::RecStatus r = hb::audio::recordStatus();
    if (r.active && strcmp(r.path, s_from) == 0) {
        hb::shell::toast("Stop the recording first");
        return nullptr;
    }
    return m;
}

void releaseIfPlaying(const char *path)
{
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    if (p.state != hb::audio::Play::Stopped && strcmp(p.path, path) == 0) hb::audio::stop();
}

bool validName(const char *n)
{
    if (n[0] == '\0' || n[0] == ' ' || n[0] == '.') return false;
    for (const char *c = n; *c; ++c)
        if ((unsigned char)*c < 0x20 || strchr("/\\:*?\"<>|", *c) != nullptr) return false;
    return true;
}

void cmdRename()
{
    const Memo *m = changeable();
    if (m == nullptr) return;
    snprintf(s_name, sizeof s_name, "%.*s", (int)strlen(m->name) - 4, m->name);
    lv_obj_t *body = hb::dialog::open("Rename memo", 760, [](bool ok) {
        if (!ok) return;
        char to[320], file[140];
        snprintf(file, sizeof file, "%s.wav", s_name);
        if (!validName(s_name) || snprintf(to, sizeof to, "%s/%s", hb::store::kRecordings, file) >= (int)sizeof to) {
            hb::shell::toast("Not a usable name (no / \\ : * ? \" < > |)");
            return;
        }
        if (strcmp(to, s_from) == 0) return;
        releaseIfPlaying(s_from);
        const esp_err_t err = hb::store::renamePath(s_from, to);
        if (err == ESP_ERR_INVALID_STATE) hb::shell::toast("A memo with that name exists");
        else if (err != ESP_OK) hb::shell::toast("The card refused the rename");
        snprintf(s_keep, sizeof s_keep, "%s", file);
        rebuild();
    });
    lv_obj_t *f = hb::dialog::addText(body, "Name", s_name, sizeof s_name, false);
    hb::dialog::focus(f);
}

void cmdDelete()
{
    const Memo *m = changeable();
    if (m == nullptr) return;
    char size[24], len[16];
    fmtSize(m->size, size, sizeof size);
    fmtDuration(m->ms, len, sizeof len);
    lv_obj_t *body = hb::dialog::open("Delete memo?", 720);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "Memo", m->name);
    hb::dialog::addInfo(body, "Length", len);
    hb::dialog::addInfo(body, "Size", size);
    hb::dialog::addInfo(body, "", "This cannot be undone.");
    hb::dialog::addAction(body, "", "Delete", [](void *) {
        hb::dialog::close(false);
        releaseIfPlaying(s_from);
        hb::shell::toast(hb::store::removeFile(s_from) == ESP_OK ? "Deleted" : "The card refused the delete");
        rebuild();
    }, nullptr);
    hb::dialog::addAction(body, "", "Keep it (Esc)", [](void *) { hb::dialog::close(false); }, nullptr);
}

constexpr int kMaxItems = 10;
AttachItem *s_items = nullptr;  // PSRAM, from the first Attach…
int s_itemCount = 0;

void attachToItem(void *p)
{
    hb::dialog::close(false);
    const int k = (int)(intptr_t)p;
    if (k < 0 || k >= s_itemCount || s_links.toItem == nullptr) return;
    char msg[140];
    if (s_links.toItem(s_items[k].id, s_from)) snprintf(msg, sizeof msg, "Attached to %.100s", s_items[k].title);
    else snprintf(msg, sizeof msg, "Not attached - the item is gone, read-only or has 16 files");
    hb::shell::toast(msg);
}

void cmdAttach()
{
    const Memo *m = changeable();
    if (m == nullptr) return;
    if (s_items == nullptr) s_items = static_cast<AttachItem *>(heap_caps_calloc(kMaxItems, sizeof(AttachItem), MALLOC_CAP_SPIRAM));
    s_itemCount = s_items != nullptr && s_links.todayItems != nullptr ? s_links.todayItems(s_items, kMaxItems) : 0;
    lv_obj_t *body = hb::dialog::open("Attach memo", 720);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "Memo", m->name);
    hb::dialog::addAction(body, "", "To today's journal", [](void *) {
        hb::dialog::close(false);
        const int i = selected();
        if (i < 0 || s_links.toJournal == nullptr) return;
        const Memo &m = (*s_memos)[(size_t)i];
        char len[16], line[400];
        fmtDuration(m.ms, len, sizeof len);
        // A Markdown link: Word shows it, any editor keeps it, the path finds the file.
        snprintf(line, sizeof line, "Voice memo: [%.*s, %s](<%s>)", (int)strlen(m.name) - 4, m.name, len, s_from);
        hb::shell::toast(s_links.toJournal(line) ? "Added to today's journal" : "The journal could not be written");
    }, nullptr);
    for (int k = 0; k < s_itemCount; ++k) {
        char text[128];
        snprintf(text, sizeof text, "%s  %.96s", s_items[k].when, s_items[k].title);
        hb::dialog::addAction(body, k == 0 ? "Today" : "", text, attachToItem, (void *)(intptr_t)k);
    }
    if (s_itemCount == 0) hb::dialog::addInfo(body, "Today", "No entries or to-dos today");
    hb::dialog::addAction(body, "", "Cancel (Esc)", [](void *) { hb::dialog::close(false); }, nullptr);
}

void cmdRefresh() { rebuild(); }

// ---- the app ----------------------------------------------------------------------------

const hb::shell::Tool kTools[] = {
    {HB_ICON_RECORD, "Record", cmdRecord, "Ctrl+N"},
    {LV_SYMBOL_PLAY, "Play", cmdPlay, "Space"},
    {LV_SYMBOL_EDIT, "Rename", cmdRename, "Ctrl+R"},
    {LV_SYMBOL_UPLOAD, "Attach", cmdAttach, "Ctrl+J"},
};
const hb::shell::MenuItem kFile[] = {
    {"Record / stop", "Ctrl+N", 'n', kCtrl, cmdRecord},
    {"Rename...", "Ctrl+R", 'r', kCtrl, cmdRename},
    {"Attach to journal or today...", "Ctrl+J", 'j', kCtrl, cmdAttach},
    {"Delete...", "Del", 0, 0, cmdDelete},
    {"Refresh", "", 0, 0, cmdRefresh},
};
const hb::shell::MenuItem kPlay[] = {
    {"Play / pause", "Space", 0, 0, cmdPlay},
    {"Back 5 s", "Left", 0, 0, cmdBack},
    {"Forward 5 s", "Right", 0, 0, cmdForward},
    {"Stop", "Esc", 0, 0, cmdStop},
};
const hb::shell::Menu kMenus[] = {{"Memo", kFile, 5}, {"Play", kPlay, 4}};

bool onKey(const hb::input::KeyEvent &ev)
{
    if (!ev.pressed || ev.key.mods != 0) return false;
    const bool busy = hb::audio::recordStatus().active || hb::audio::playStatus().state != hb::audio::Play::Stopped;
    switch (ev.key.code) {
        case ' ': cmdPlay(); return true;
        case kKeyEsc:
            if (!busy) return false;
            cmdStop();
            return true;
        case kKeyLeft: cmdBack(); return true;
        case kKeyRight: cmdForward(); return true;
        case kKeyDel: cmdDelete(); return true;
        default: return false;
    }
}

void create(lv_obj_t *content)
{
    s_root = content;
    s_memos = new (lv_malloc(sizeof(hb::json::Vec<Memo>))) hb::json::Vec<Memo>();
    s_group = lv_group_create();
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);

    s_list = hb::widgets::listCreate(content, s_group, 1);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);

    s_strip = plainBox(content);
    lv_obj_set_size(s_strip, LV_PCT(100), 40);
    lv_obj_add_style(s_strip, hb::theme::field(), 0);
    lv_obj_set_flex_flow(s_strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_strip, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(s_strip, 16, 0);
    lv_obj_set_style_pad_column(s_strip, 16, 0);
    s_meter = lv_bar_create(s_strip);
    lv_obj_set_size(s_meter, 240, 14);
    lv_bar_set_range(s_meter, 0, 100);
    lv_obj_set_style_radius(s_meter, 0, 0);
    lv_obj_set_style_radius(s_meter, 0, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_meter, hb::theme::color(Role::BgRecessed), 0);
    lv_obj_set_style_border_color(s_meter, hb::theme::color(Role::Rule), 0);
    lv_obj_set_style_border_width(s_meter, 1, 0);
    lv_obj_set_style_bg_color(s_meter, hb::theme::color(Role::Ink), LV_PART_INDICATOR);
    lv_obj_add_flag(s_meter, LV_OBJ_FLAG_HIDDEN);
    s_stripText = label(s_strip, "", Font::Body);
    lv_obj_set_flex_grow(s_stripText, 1);

    lv_timer_create(poll, 100, nullptr);
    rebuild();
    updateStrip();
}

void onShow()
{
    rebuild();
    updateStrip();
}

lv_group_t *group() { return s_group; }

const hb::shell::App kApp = {
    "record", "Record", HB_ICON_RECORD, kTools, 4, kMenus, 2, create, onShow, nullptr, onKey, group, nullptr,
};

}  // namespace

const hb::shell::App *app() { return &kApp; }

void setAttachLinks(const AttachLinks &links) { s_links = links; }

void quickMemo()
{
    const hb::audio::RecStatus r = hb::audio::recordStatus();
    if (r.active) {
        if (r.saving) return;  // already finishing
        hb::audio::recordStop();
        hb::shell::toast("Memo saved - Record plays it");
        updateStrip();
        return;
    }
    if (startMemo()) hb::shell::toast("Recording a memo - Alt+M stops");
}

bool startMemoFor(char *path, size_t len)
{
    if (hb::audio::recordStatus().active) {
        hb::shell::toast("A memo is already recording - stop it first");
        return false;
    }
    if (!startMemo(path, len)) return false;
    hb::shell::toast("Recording a memo for this item - Alt+M stops");
    return true;
}

void openPath(const char *path, bool)
{
    hb::shell::switchToApp("record");
    if (hb::audio::recordStatus().active) {
        hb::shell::toast("Recording - stop it first");
        return;
    }
    const esp_err_t err = hb::audio::playWav(path, 0, volume());
    if (err == ESP_ERR_NOT_SUPPORTED) hb::shell::toast("This WAV is compressed - not played here");
    else if (err != ESP_OK) hb::shell::toast("This file could not be played");
    updateStrip();
}

void releasePath(const char *path)
{
    const size_t n = strlen(path);
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    if (p.state != hb::audio::Play::Stopped && strncmp(p.path, path, n) == 0 && (p.path[n] == '\0' || p.path[n] == '/'))
        hb::audio::stop();
}

}  // namespace hb::app::record
