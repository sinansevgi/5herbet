// Listen (docs/apps/listen.md): the Music folder, browsed by folder; a track
// plays, then the rest of its folder in order. Decoding and output run in
// hb_audio; the order and names are hb_listen's; this file draws and
// dispatches. Its poll timer runs while the app is hidden and the screen is
// off (the screen's sleep only darkens it), so the next track starts there.

#include "hb_app_listen.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "hb_audio.h"
#include "hb_icons.h"
#include "hb_json.h"
#include "hb_keymap.h"
#include "hb_music.h"
#include "hb_settings.h"
#include "hb_store.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::app::listen {

using namespace hb::keymap;
namespace music = hb::listen::music;
using hb::audio::Play;
using hb::theme::Font;
using hb::widgets::label;
using hb::widgets::plainBox;

namespace {

const char *TAG = "listen";

constexpr size_t kPath = 320;
struct Entry {
    char name[128];
    bool dir;
    uint32_t size;
};
using Names = hb::json::Vec<Entry>;

// The paths, in PSRAM (internal SRAM is the budget; 1.4 KB of strings was .bss).
struct Paths {
    char dir[kPath];        // the folder on screen
    char qDir[kPath];       // the queue's folder
    char qPath[kPath];      // the queue's track
    char shownPath[kPath];  // the track the rows were drawn with
    char keep[128];         // the name to focus after a rebuild
};
Paths *P = nullptr;

// The folder on screen.
Names *s_entries = nullptr;
lv_obj_t **s_rows = nullptr;  // one per row
int *s_rowIds = nullptr;      // each row's id: kUpRow or an entry index
int s_rowCount = 0;
bool s_upRow = false;
constexpr int kUpRow = -1, kNoRow = -2;

// The queue: the tracks of the folder a track was started in, in order.
Names *s_queue = nullptr;
int s_qPos = -1;         // the track playing (or last played); -1: none
bool s_qArmed = false;   // P->qPath was started by the queue and has not ended yet
int s_qFailures = 0;     // tracks in a row that would not play

lv_obj_t *s_root = nullptr, *s_head = nullptr, *s_list = nullptr, *s_stripText = nullptr;
lv_group_t *s_group = nullptr;

int volume() { return (int)hb::settings::get(hb::settings::Key::Volume); }
bool visible() { return s_root != nullptr && !lv_obj_has_flag(s_root, LV_OBJ_FLAG_HIDDEN); }

// False (and `out` empty) when the path would not fit: such a file is left alone.
bool join(char *out, size_t n, const char *dir, const char *name)
{
    if (snprintf(out, n, "%s/%s", dir, name) < (int)n) return true;
    out[0] = '\0';
    return false;
}

void fmtSize(uint32_t b, char *out, size_t n)
{
    if (b < 1024 * 1024) snprintf(out, n, "%u KB", (unsigned)((b + 1023) / 1024));
    else snprintf(out, n, "%u.%u MB", (unsigned)(b >> 20), (unsigned)(((b & 0xFFFFF) * 10) >> 20));
}

// The folder's folders, then its tracks, each in natural order.
struct ListCtx {
    Names *out;
    bool withDirs;
};

void listFolder(const char *dir, Names *out, bool withDirs)
{
    out->clear();
    ListCtx ctx{out, withDirs};
    hb::store::listDir(
        dir,
        [](const hb::store::DirEntry &e, void *c) {
            const ListCtx &x = *static_cast<ListCtx *>(c);
            if (e.name[0] == '.') return;
            if (e.dir ? !x.withDirs : !music::playable(e.name)) return;
            Entry en{};
            snprintf(en.name, sizeof en.name, "%s", e.name);
            en.dir = e.dir;
            en.size = e.size;
            x.out->push_back(en);
        },
        &ctx);
    std::sort(out->begin(), out->end(), [](const Entry &a, const Entry &b) {
        if (a.dir != b.dir) return a.dir;
        return music::naturalCompare(a.name, b.name) < 0;
    });
}

// ---- the queue --------------------------------------------------------------------------

// Plays queue entry `i`; false when it would not start.
bool playQueued(int i)
{
    if (i < 0 || i >= (int)s_queue->size()) return false;
    s_qPos = i;
    if (!join(P->qPath, sizeof P->qPath, P->qDir, (*s_queue)[(size_t)i].name)) return false;
    const esp_err_t err = hb::audio::play(P->qPath, 0, volume());
    s_qArmed = err == ESP_OK;
    if (err != ESP_OK) ESP_LOGW(TAG, "%s: %s", P->qPath, esp_err_to_name(err));
    return err == ESP_OK;
}

// Starts `name` in `dir`, with the rest of `dir` queued after it.
void playFrom(const char *dir, const char *name)
{
    snprintf(P->qDir, sizeof P->qDir, "%s", dir);
    listFolder(dir, s_queue, false);
    s_qFailures = 0;
    for (size_t i = 0; i < s_queue->size(); ++i)
        if (strcmp((*s_queue)[i].name, name) == 0) {
            if (!playQueued((int)i)) hb::shell::toast("This track could not be played");
            return;
        }
    hb::shell::toast("This track is not there any more");
}

bool queueOwnsPlayback(const hb::audio::PlayStatus &p) { return s_qPos >= 0 && strcmp(p.path, P->qPath) == 0; }

void step(int dir)
{
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    if (!queueOwnsPlayback(p)) {
        hb::shell::toast("Nothing from Music is playing");
        return;
    }
    if (dir < 0 && p.posMs > 3000) {  // back: to the start of this track first
        playQueued(s_qPos);
        return;
    }
    const int to = s_qPos + dir;
    if (to < 0) playQueued(0);
    else if (to >= (int)s_queue->size()) hb::shell::toast("That was the last track in the folder");
    else playQueued(to);
}

// After a track ends: the next one, or after a failure the one after it
// (three failures in a row stop the queue).
void advance(const hb::audio::PlayStatus &p)
{
    if (!s_qArmed || p.state != Play::Stopped || !queueOwnsPlayback(p) || !(p.ended || p.failed)) return;
    s_qArmed = false;
    if (p.failed && ++s_qFailures >= 3) {
        hb::shell::toast("Three tracks would not play - stopped");
        return;
    }
    if (p.ended) s_qFailures = 0;
    for (int i = s_qPos + 1; i < (int)s_queue->size(); ++i) {
        if (playQueued(i)) return;
        if (++s_qFailures >= 3) return;
    }
    ESP_LOGI(TAG, "the end of %s", P->qDir);
}

// ---- the list ---------------------------------------------------------------------------

void openFolder(const char *dir);
void rebuild();

void onRow(void *ud)
{
    const int i = (int)(intptr_t)ud;
    if (i < 0) {  // the up row
        char up[kPath];
        if (music::parent(P->dir, hb::store::kMusic, up, sizeof up)) openFolder(up);
        return;
    }
    if (i >= (int)s_entries->size()) return;
    const Entry &e = (*s_entries)[(size_t)i];
    if (e.dir) {
        char to[kPath];
        if (join(to, sizeof to, P->dir, e.name)) openFolder(to);
        else hb::shell::toast("This folder's path is too long");
        return;
    }
    char path[kPath];
    join(path, sizeof path, P->dir, e.name);
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    if (path[0] != '\0' && p.state != Play::Stopped && strcmp(p.path, path) == 0) {  // this one: pause / resume
        hb::audio::pause(p.state == Play::Playing);
        return;
    }
    playFrom(P->dir, e.name);
    rebuild();
}

// The focused row's id (kNoRow: nothing).
int selectedIndex()
{
    lv_obj_t *f = s_group != nullptr ? lv_group_get_focused(s_group) : nullptr;
    for (int r = 0; s_rows != nullptr && r < s_rowCount; ++r)
        if (s_rows[r] == f) return s_rowIds[r];
    return kNoRow;
}

lv_obj_t *addRow(const char *icon, const char *title, const char *detail, const char *meta, int id)
{
    lv_obj_t *row = hb::widgets::listAddRow(s_list, icon, title, detail, meta, onRow, (void *)(intptr_t)id);
    s_rows[s_rowCount] = row;
    s_rowIds[s_rowCount++] = id;
    return row;
}

void allocRows(size_t n)
{
    s_rows = (lv_obj_t **)lv_malloc(sizeof(lv_obj_t *) * (n ? n : 1));
    s_rowIds = (int *)lv_malloc(sizeof(int) * (n ? n : 1));
    s_rowCount = 0;
}

void header()
{
    // "Music / Albums / One"
    char buf[kPath + 32];
    const size_t root = strlen(hb::store::kMusic);
    snprintf(buf, sizeof buf, "Music");
    for (const char *p = P->dir + root; *p == '/';) {
        const char *next = strchr(p + 1, '/');
        const int len = next != nullptr ? (int)(next - p - 1) : (int)strlen(p + 1);
        const size_t at = strlen(buf);
        snprintf(buf + at, sizeof buf - at, "  /  %.*s", len, p + 1);
        if (next == nullptr) break;
        p = next;
    }
    lv_label_set_text(s_head, buf);
}

void rebuild()
{
    if (s_list == nullptr) return;
    const int sel = selectedIndex();
    if (P->keep[0] == '\0' && sel >= 0 && sel < (int)s_entries->size())
        snprintf(P->keep, sizeof P->keep, "%s", (*s_entries)[(size_t)sel].name);
    lv_obj_clean(s_list);
    lv_free(s_rows);
    lv_free(s_rowIds);
    s_rows = nullptr;
    s_rowIds = nullptr;
    s_rowCount = 0;
    s_entries->clear();
    header();
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    snprintf(P->shownPath, sizeof P->shownPath, "%s", p.state != Play::Stopped ? p.path : "");
    if (!hb::store::available()) {
        s_upRow = false;
        allocRows(1);
        label(s_list, "No card - music is played from the SD card.", Font::Body, true);
        return;
    }
    listFolder(P->dir, s_entries, true);
    char up[kPath];
    s_upRow = music::parent(P->dir, hb::store::kMusic, up, sizeof up);
    const size_t rows = s_entries->size() + (s_upRow ? 1 : 0);
    allocRows(rows);
    if (rows == 0) {
        label(s_list, "No music here. Copy MP3 files into Home/Music - folders become albums.", Font::Body, true);
        return;
    }
    if (s_upRow) addRow(LV_SYMBOL_UP, "Up a folder", "Backspace", "", kUpRow);
    lv_obj_t *focus = nullptr;
    for (size_t i = 0; i < s_entries->size(); ++i) {
        const Entry &e = (*s_entries)[i];
        char title[128], meta[24] = "", path[kPath];
        const char *icon = HB_ICON_FILES, *detail = "Folder";
        if (!e.dir) {
            music::title(e.name, title, sizeof title);
            fmtSize(e.size, meta, sizeof meta);
            join(path, sizeof path, P->dir, e.name);
            const bool now = strcmp(path, P->shownPath) == 0;
            icon = now ? (p.state == Play::Paused ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY) : LV_SYMBOL_AUDIO;
            detail = now ? (p.state == Play::Paused ? "Paused" : "Playing") : "";
        } else {
            snprintf(title, sizeof title, "%s", e.name);
        }
        lv_obj_t *row = addRow(icon, e.dir ? e.name : title, detail, meta, (int)i);
        if (strcmp(e.name, P->keep) == 0) focus = row;
    }
    if (focus != nullptr) lv_group_focus_obj(focus);
    P->keep[0] = '\0';
}

void openFolder(const char *dir)
{
    // Coming up: keep the folder we came from in focus.
    const size_t n = strlen(dir);
    if (strncmp(P->dir, dir, n) == 0 && P->dir[n] == '/') {
        const char *child = P->dir + n + 1;
        const char *slash = strchr(child, '/');
        snprintf(P->keep, sizeof P->keep, "%.*s", slash != nullptr ? (int)(slash - child) : (int)strlen(child), child);
    } else {
        P->keep[0] = '\0';
    }
    snprintf(P->dir, sizeof P->dir, "%s", dir);
    rebuild();
}

// ---- the strip --------------------------------------------------------------------------

void updateStrip()
{
    if (s_stripText == nullptr) return;
    char buf[400], a[16], b[16], t[128];
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    if (p.state != Play::Stopped) {
        music::formatTime(p.posMs, false, a, sizeof a);
        music::formatTime(p.lenMs, p.loading, b, sizeof b);
        const char *slash = strrchr(p.path, '/');
        music::title(slash != nullptr ? slash + 1 : p.path, t, sizeof t);
        char of[24] = "";
        if (queueOwnsPlayback(p) && s_queue->size() > 1)
            snprintf(of, sizeof of, "   %d of %u", s_qPos + 1, (unsigned)s_queue->size());
        snprintf(buf, sizeof buf, "%s  %s / %s   %s%s", p.state == Play::Paused ? "Paused" : "Playing", a, b, t, of);
    } else {
        snprintf(buf, sizeof buf, "Enter plays a track, then the rest of its folder.   Alt+P pauses from any app.");
    }
    lv_label_set_text(s_stripText, buf);
}

// The Play button says what it will do: Pause while something plays.
void updatePlayButton()
{
    const bool playing = hb::audio::playStatus().state == Play::Playing;
    hb::shell::setToolFace(app(), 0, playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY, playing ? "Pause" : "Play");
}

void poll(lv_timer_t *)
{
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    advance(p);
    if (!visible()) return;
    updateStrip();
    updatePlayButton();
    // The playing mark follows the track (the next one started, or it stopped).
    const char *now = p.state != Play::Stopped ? p.path : "";
    if (strcmp(now, P->shownPath) != 0) rebuild();
}

// ---- commands ---------------------------------------------------------------------------

void cmdPlayPause()
{
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    if (p.state != Play::Stopped) {
        hb::audio::pause(p.state == Play::Playing);
    } else {
        const int i = selectedIndex();
        if (i >= 0 && i < (int)s_entries->size() && !(*s_entries)[(size_t)i].dir) {
            playFrom(P->dir, (*s_entries)[(size_t)i].name);
        } else if (s_qPos >= 0 && s_qPos < (int)s_queue->size()) {
            playQueued(s_qPos);  // the last track again
        } else {
            hb::shell::toast("Select a track first");
            return;
        }
    }
    updateStrip();
    rebuild();
}

void cmdBack() { hb::audio::seekBy(-15000); }
void cmdForward() { hb::audio::seekBy(30000); }
void cmdPrev() { step(-1); }
void cmdNext() { step(1); }
void cmdStop()
{
    s_qArmed = false;
    hb::audio::stop();
    updateStrip();
    rebuild();
}
void cmdUp()
{
    char up[kPath];
    if (music::parent(P->dir, hb::store::kMusic, up, sizeof up)) openFolder(up);
}
void cmdTop()
{
    openFolder(hb::store::kMusic);
}
void cmdNowPlaying()
{
    if (s_qPos < 0 || P->qDir[0] == '\0') {
        hb::shell::toast("Nothing from Music has played yet");
        return;
    }
    const char *slash = strrchr(P->qPath, '/');
    snprintf(P->dir, sizeof P->dir, "%s", P->qDir);
    snprintf(P->keep, sizeof P->keep, "%s", slash != nullptr ? slash + 1 : "");
    rebuild();
}
void cmdPauseAnywhere()
{
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    if (p.state == Play::Stopped) hb::shell::toast("Nothing is playing");
    else hb::audio::pause(p.state == Play::Playing);
    updateStrip();
}
void cmdRefresh() { rebuild(); }

// ---- the app ----------------------------------------------------------------------------

const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_PLAY, "Play", cmdPlayPause, "Space"},
    {LV_SYMBOL_LEFT, "Back 15 s", cmdBack, "Left"},
    {LV_SYMBOL_RIGHT, "Fwd 30 s", cmdForward, "Right"},
    {LV_SYMBOL_NEXT, "Next", cmdNext, "Ctrl+Right"},
};
const hb::shell::MenuItem kPlay[] = {
    {"Play / pause", "Space", 0, 0, cmdPlayPause},
    {"Back 15 s", "Left", 0, 0, cmdBack},
    {"Forward 30 s", "Right", 0, 0, cmdForward},
    {"Previous track", "Ctrl+Left", 0, 0, cmdPrev},
    {"Next track", "Ctrl+Right", 0, 0, cmdNext},
    {"Stop", "", 0, 0, cmdStop},
    {"Pause / resume from any app", "Alt+P", 0, 0, cmdPauseAnywhere},
};
const hb::shell::MenuItem kFolder[] = {
    {"Up a folder", "Backspace", 0, 0, cmdUp},
    {"Music (top)", "", 0, 0, cmdTop},
    {"Go to what is playing", "Ctrl+G", 'g', kCtrl, cmdNowPlaying},
    {"Refresh", "", 0, 0, cmdRefresh},
};
const hb::shell::Menu kMenus[] = {{"Play", kPlay, 7}, {"Folder", kFolder, 4}};

bool onKey(const hb::input::KeyEvent &ev)
{
    if (!ev.pressed) return false;
    if (ev.key.mods == kCtrl) {
        if (ev.key.code == kKeyLeft) cmdPrev();
        else if (ev.key.code == kKeyRight) cmdNext();
        else return false;
        return true;
    }
    if (ev.key.mods != 0) return false;
    switch (ev.key.code) {
        case ' ': cmdPlayPause(); return true;
        case kKeyLeft: cmdBack(); return true;
        case kKeyRight: cmdForward(); return true;
        case kKeyBackspace: cmdUp(); return true;
        default: return false;  // Esc leaves the app; playback goes on
    }
}

void ensureState()
{
    if (s_entries != nullptr) return;
    P = static_cast<Paths *>(heap_caps_calloc(1, sizeof(Paths), MALLOC_CAP_SPIRAM));
    s_entries = new (lv_malloc(sizeof(Names))) Names();
    s_queue = new (lv_malloc(sizeof(Names))) Names();
    snprintf(P->dir, sizeof P->dir, "%s", hb::store::kMusic);
}

void create(lv_obj_t *content)
{
    ensureState();
    s_root = content;
    s_group = lv_group_create();
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);

    s_head = label(content, "Music", Font::BodyBold);
    lv_obj_set_style_pad_hor(s_head, 16, 0);
    lv_obj_set_style_pad_top(s_head, 6, 0);

    s_list = hb::widgets::listCreate(content, s_group, 1);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);

    lv_obj_t *strip = plainBox(content);
    lv_obj_set_size(strip, LV_PCT(100), 40);
    lv_obj_add_style(strip, hb::theme::field(), 0);
    lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(strip, 16, 0);
    s_stripText = label(strip, "", Font::Body);
    lv_obj_set_flex_grow(s_stripText, 1);

    // 250 ms: the next track starts within a quarter second of the last one's end.
    lv_timer_create(poll, 250, nullptr);
    rebuild();
    updateStrip();
}

void onShow()
{
    rebuild();
    updateStrip();
    updatePlayButton();
}

lv_group_t *group() { return s_group; }

const hb::shell::App kApp = {
    "listen", "Listen", HB_ICON_LISTEN, kTools, 4, kMenus, 3, create, onShow, nullptr, onKey, group, nullptr,
};

}  // namespace

const hb::shell::App *app() { return &kApp; }

void openPath(const char *path, bool)
{
    hb::shell::switchToApp("listen");  // creates the app on first use
    ensureState();
    const char *slash = strrchr(path, '/');
    if (slash == nullptr) return;
    char dir[kPath];
    snprintf(dir, sizeof dir, "%.*s", (int)(slash - path), path);
    playFrom(dir, slash + 1);
    // Show its folder when it is in Music.
    const size_t lr = strlen(hb::store::kMusic);
    if (strncmp(dir, hb::store::kMusic, lr) == 0 && (dir[lr] == '\0' || dir[lr] == '/')) {
        snprintf(P->dir, sizeof P->dir, "%s", dir);
        snprintf(P->keep, sizeof P->keep, "%s", slash + 1);
    }
    rebuild();
    updateStrip();
}

void releasePath(const char *path)
{
    const size_t n = strlen(path);
    const hb::audio::PlayStatus p = hb::audio::playStatus();
    if (p.state != Play::Stopped && strncmp(p.path, path, n) == 0 && (p.path[n] == '\0' || p.path[n] == '/')) {
        s_qArmed = false;
        hb::audio::stop();
    }
}

}  // namespace hb::app::listen
