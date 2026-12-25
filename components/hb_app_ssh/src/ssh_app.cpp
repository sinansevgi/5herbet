// SSH: the saved hosts, and a terminal to one of them (docs/apps/ssh.md). The
// session is hb_ssh's worker, the screen's contents hb_term's; this file moves
// bytes between them on a timer, draws the cells and holds the dialogs.

#include "hb_app_ssh.h"

#include <strings.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>

#include "esp_log.h"
#include "esp_timer.h"
#include "hb_clipboard.h"
#include "hb_clock.h"
#include "hb_dialog.h"
#include "hb_focus.h"
#include "hb_format.h"
#include "hb_icons.h"
#include "hb_input.h"
#include "hb_keymap.h"
#include "hb_net.h"
#include "hb_settings.h"
#include "hb_ssh.h"
#include "hb_store.h"
#include "hb_store_names.h"
#include "hb_term.h"
#include "hb_term_keys.h"
#include "hb_theme.h"
#include "hb_widgets.h"

LV_FONT_DECLARE(term_mono_18);
LV_FONT_DECLARE(term_mono_22);
LV_FONT_DECLARE(term_mono_28);

namespace hb::app::ssh {

namespace {

using namespace hb::keymap;
using hb::ssh::Host;
using hb::ssh::Phase;
using hb::term::Cell;
using hb::theme::Font;
using hb::theme::Role;
using hb::widgets::label;
using hb::widgets::plainBox;

const char *TAG = "sshapp";
constexpr const char *kHostsKey = "ssh_hosts";
constexpr size_t kMaxBlob = 6 * 1024;
constexpr int kStatusH = 28, kStripH = 60, kOskH = 270;
constexpr size_t kFeedPerTick = 32 * 1024;

// ---- the hosts ------------------------------------------------------------------------------

hb::ssh::Hosts s_hosts;
bool s_hostsDamaged = false;  // not overwritten until the user saves a host

void loadHosts()
{
    hb::json::Vec<char> buf(kMaxBlob);
    size_t len = buf.size();
    if (hb::settings::getBlob(kHostsKey, buf.data(), &len) != ESP_OK) return;
    s_hostsDamaged = !hb::ssh::decode({buf.data(), len}, &s_hosts);
    if (s_hostsDamaged) ESP_LOGE(TAG, "the saved hosts could not be read");
}

bool saveHosts()
{
    const hb::json::Text t = hb::ssh::encode(s_hosts);
    const size_t n = t ? strlen(t.get()) : 0;
    if (n == 0 || n > kMaxBlob || hb::settings::setBlob(kHostsKey, t.get(), n) != ESP_OK) {
        ESP_LOGE(TAG, "hosts not saved (%u bytes)", (unsigned)n);
        hb::shell::toast("The hosts could not be saved");
        return false;
    }
    return true;
}

Host *hostNamed(const char *name)
{
    for (Host &h : s_hosts)
        if (strcmp(h.name, name) == 0) return &h;
    return nullptr;
}

// ---- state ----------------------------------------------------------------------------------

lv_obj_t *s_root = nullptr, *s_list = nullptr, *s_page = nullptr, *s_grid = nullptr, *s_status = nullptr,
         *s_strip = nullptr, *s_ctrlKey = nullptr, *s_osk = nullptr;
hb::focus::List *s_focus = nullptr;
std::unique_ptr<hb::term::Term> s_term;
Host s_host;              // the session's
bool s_session = false;   // this app started one; its screen is kept after it ends
bool s_inTerm = false;    // the terminal is what is shown, not the hosts
bool s_visible = false;
bool s_strips = false;    // the touch keys are shown
bool s_stripsChosen = false;  // by the user; else they follow the keyboard
bool s_stickyCtrl = false;
bool s_slept = false;     // we ended it because the screen slept (D5)
int s_back = 0;           // lines scrolled back
int s_zoom = 1;
Phase s_phase = Phase::Idle;
uint32_t s_answeredAt = 0;  // lv_tick of the last answer to a question; 0 = none waits
std::string s_out;          // typed or pasted, waiting for room
Host s_edit;                // the host dialog's fields
int s_editing = -1;         // index in s_hosts, -1 = new
int32_t s_editPort = 22;
char s_typed[64];
int s_slowestMs = 0;

const lv_font_t *face() { return s_zoom <= 0 ? &term_mono_18 : s_zoom == 1 ? &term_mono_22 : &term_mono_28; }
int cellW() { return lv_font_get_glyph_width(face(), 'M', 0); }
int cellH() { return s_zoom <= 0 ? 21 : s_zoom == 1 ? 24 : 31; }  // tighter than the face: 24 rows at the default size

bool live() { return s_session && s_phase == Phase::Open; }

// ---- the terminal's drawing -------------------------------------------------------------------

struct Look {
    Role ink = Role::Ink;
    bool filled = false;  // on SelectionBg
    bool bold = false, underline = false;
    bool operator==(const Look &) const = default;
};

// Eight colours on a calm screen: what is an error stays red, the rest falls
// on the code colours; anything on a coloured ground is drawn inverse.
Look look(const Cell &c)
{
    Look l;
    l.bold = c.attr & hb::term::kBold;
    l.underline = c.attr & hb::term::kUnderline;
    l.filled = ((c.attr & hb::term::kReverse) != 0) != (c.bg > 1);
    if (l.filled) {
        l.ink = Role::SelectionInk;
        return l;
    }
    switch (c.fg) {
        case 1: l.ink = Role::InkMuted; break;                     // black: bold black is grey everywhere
        case 2: l.ink = Role::Danger; break;
        case 3: case 4: case 7: l.ink = Role::Code2; break;        // green, yellow, cyan
        case 5: case 6: l.ink = Role::Code1; break;                // blue, magenta
        default: break;
    }
    if (c.attr & hb::term::kFaint) l.ink = Role::InkMuted;
    return l;
}

void fill(lv_layer_t *layer, const lv_area_t &a, Role role)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = hb::theme::color(role);
    d.bg_opa = LV_OPA_COVER;
    lv_draw_rect(layer, &d, &a);
}

void write(lv_layer_t *layer, const char *text, Role ink, int x, int y, int w)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = text;
    d.text_local = 1;
    d.font = face();
    d.color = hb::theme::color(ink);
    const lv_area_t a = {x, y, x + w + 64, y + lv_font_get_line_height(face()) - 1};  // wide: never wrapped
    lv_draw_label(layer, &d, &a);
}

void drawRow(lv_layer_t *layer, const Cell *row, int cols, int x0, int y, int cursor)
{
    const int cw = cellW(), ch = cellH();
    const int ty = y + (ch - lv_font_get_line_height(face())) / 2;
    char run[hb::term::kMaxCols + 8];
    for (int x = 0; x < cols;) {
        Look l = look(row[x]);
        const bool atCursor = x == cursor;
        if (atCursor) {
            l.filled = !l.filled;
            l.ink = l.filled ? Role::SelectionInk : Role::Ink;
        }
        // A run of like cells; what is not ASCII stands alone, in its own cell.
        size_t n = 0;
        int end = x;
        bool ink = false;
        if (row[x].cp >= 0x80) {
            char b[8];
            n = hb::term::keyBytes(row[x].cp, false, false, b);
            memcpy(run, b, n);
            end = x + 1;
            ink = true;
        } else {
            while (end < cols && row[end].cp < 0x80 && (end == x || (end != cursor && !atCursor && look(row[end]) == l))) {
                run[n++] = (char)std::max<uint32_t>(row[end].cp, ' ');
                ink |= run[n - 1] != ' ';
                ++end;
            }
        }
        const int px = x0 + x * cw, w = (end - x) * cw;
        if (l.filled) fill(layer, {px, y, px + w - 1, y + ch - 1}, Role::SelectionBg);
        if (ink) {
            while (n > 0 && run[n - 1] == ' ') --n;
            run[n] = 0;
            write(layer, run, l.ink, px, ty, w);
            if (l.bold) write(layer, run, l.ink, px + 1, ty, w);
        }
        if (l.underline) fill(layer, {px, y + ch - 2, px + w - 1, y + ch - 2}, l.ink);
        x = end;
    }
}

void drawGrid(lv_event_t *e)
{
    if (!s_term) return;
    const int64_t t0 = esp_timer_get_time();
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t box;
    lv_obj_get_coords(s_grid, &box);
    const lv_area_t clip = layer->_clip_area;
    const int ch = cellH();
    const bool cursor = s_back == 0 && s_term->cursorVisible() && live();
    for (int r = 0; r < s_term->rows(); ++r) {
        const int y = box.y1 + r * ch;
        if (y > clip.y2 || y + ch <= clip.y1) continue;
        drawRow(layer, s_term->line(r, s_back), s_term->cols(), box.x1, y, cursor && r == s_term->cursorY() ? s_term->cursorX() : -1);
    }
    s_slowestMs = std::max(s_slowestMs, (int)((esp_timer_get_time() - t0) / 1000));
}

void invalidateRows(uint64_t rows)
{
    if (rows == 0 || !s_visible || !s_inTerm) return;
    if (rows == ~0ull || s_back > 0) {
        lv_obj_invalidate(s_grid);
        return;
    }
    lv_area_t box;
    lv_obj_get_coords(s_grid, &box);
    const int ch = cellH();
    for (int r = 0; r < s_term->rows(); ++r) {
        if (!(rows >> r & 1)) continue;
        const lv_area_t a = {box.x1, box.y1 + r * ch - 2, box.x2, box.y1 + (r + 1) * ch + 1};
        lv_obj_invalidate_area(s_grid, &a);
    }
}

// ---- the session ------------------------------------------------------------------------------

void drain()
{
    if (s_out.empty()) return;
    if (!live()) {
        s_out.clear();
        return;
    }
    const size_t n = hb::ssh::write(s_out.data(), s_out.size());
    s_out.erase(0, n);
}

void send(const char *bytes, size_t n)
{
    if (n == 0 || !live()) return;
    if (s_back != 0) {
        s_back = 0;
        lv_obj_invalidate(s_grid);
    }
    s_out.append(bytes, n);
    drain();
}

void sendKey(uint32_t code, uint8_t mods)
{
    if (!s_term) return;
    char b[9];
    size_t n = hb::term::keyBytes(code, (mods & kCtrl) || s_stickyCtrl, s_term->appCursorKeys(), b + 1);
    if (n == 0) return;
    if (s_stickyCtrl) {
        s_stickyCtrl = false;
        lv_obj_remove_state(s_ctrlKey, LV_STATE_CHECKED);
    }
    b[0] = 0x1b;  // Alt is an Esc before the key
    if (mods & kAlt) send(b, n + 1);
    else send(b + 1, n);
}

void fitTerm()  // the screen as large as the room and the text size give (R6)
{
    if (!s_inTerm || !s_term) return;
    lv_obj_update_layout(s_page);
    const int cols = std::clamp((int)lv_obj_get_width(s_grid) / cellW(), 20, hb::term::kMaxCols);
    const int rows = std::clamp((int)lv_obj_get_height(s_grid) / cellH(), 4, hb::term::kMaxRows);
    if (cols != s_term->cols() || rows != s_term->rows()) {
        s_term->resize(cols, rows);
        s_back = 0;
        if (s_session) hb::ssh::resize(cols, rows);
    }
    lv_obj_invalidate(s_grid);
}

void showStatus()
{
    if (!s_inTerm) return;
    const hb::ssh::Status st = hb::ssh::status();
    char t[260];
    if (s_back > 0) {
        snprintf(t, sizeof t, "%d lines back  -  Alt+Down returns", s_back);
    } else if (s_phase == Phase::Open) {
        const int min = (int)(st.openMs / 60000);
        char size[24];
        if (st.received < 1024 * 1024) snprintf(size, sizeof size, "%u KB", (unsigned)(st.received / 1024));
        else snprintf(size, sizeof size, "%.1f MB", (double)st.received / (1024 * 1024));
        snprintf(t, sizeof t, "%s  -  %d x %d  -  connected %d min, %s received", s_host.name, s_term->cols(), s_term->rows(), min, size);
    } else if (s_phase == Phase::Closed) {
        snprintf(t, sizeof t, "%s  -  Enter connects again, Esc goes to the hosts",
                 s_slept ? "Closed when the screen went to sleep" : st.said);
    } else {
        snprintf(t, sizeof t, "Connecting to %s@%s ...  -  Esc stops", s_host.user, s_host.address);
    }
    if (strcmp(lv_label_get_text(s_status), t) != 0) lv_label_set_text(s_status, t);
}

void showPage();

void connectTo(const Host &h)
{
    if (s_session && s_phase != Phase::Closed) {
        if (strcmp(h.name, s_host.name) == 0) {  // the one that is open
            s_inTerm = true;
            showPage();
        } else {
            hb::shell::toast("One session at a time: disconnect the other first");
        }
        return;
    }
    if (hb::net::status().state != hb::net::State::Connected) {
        hb::shell::toast("SSH needs the network - Control panel, Wi-Fi");
        return;
    }
    const Host want = h;  // `h` may be s_host
    s_host = want;
    s_inTerm = true;
    if (!s_term) s_term = std::make_unique<hb::term::Term>(80, 24);
    else s_term->reset();
    s_back = 0;
    s_slept = false;
    s_out.clear();
    showPage();
    char key[600];
    size_t len = sizeof key;
    if (!s_host.useKey || hb::settings::getBlob("ssh_key", key, &len) != ESP_OK) key[0] = 0;
    const bool ok = hb::ssh::connect(s_host, key, s_term->cols(), s_term->rows());
    explicit_bzero(key, sizeof key);
    if (!ok) {
        hb::shell::toast("A session is still closing - try again");
        s_inTerm = s_session = false;
        showPage();
        return;
    }
    s_session = true;
    s_phase = Phase::Connecting;
    s_answeredAt = 0;
    showStatus();
}

// The questions of a login: is this the right machine, and the password.
void askTrust()
{
    const hb::ssh::Status st = hb::ssh::status();
    lv_obj_t *body = hb::dialog::open("A host seen for the first time", 900, [](bool ok) {
        s_answeredAt = lv_tick_get() | 1;
        if (ok) {
            const hb::ssh::Status now = hb::ssh::status();
            snprintf(s_host.known, sizeof s_host.known, "%s", now.fingerprint);
            if (Host *h = hostNamed(s_host.name)) {
                snprintf(h->known, sizeof h->known, "%s", now.fingerprint);
                saveHosts();
            }
        }
        hb::ssh::trust(ok);
    });
    hb::dialog::addInfo(body, "Host", s_host.name);
    hb::dialog::addInfo(body, "Address", s_host.address);
    // All of it: it is what the user compares.
    lv_obj_t *key = label(body, st.fingerprint, Font::Body);
    lv_obj_set_style_text_font(key, &term_mono_22, 0);
    lv_obj_t *l = label(body, "OK trusts this key from now on. If it ever changes, the Tab5 will not connect.", Font::Fine, true);
    lv_obj_set_width(l, LV_PCT(100));
}

void askPassword()
{
    char title[80];
    snprintf(title, sizeof title, "Password for %s on %s", s_host.user, s_host.name);
    s_typed[0] = 0;
    lv_obj_t *body = hb::dialog::open(title, 640, [](bool ok) {
        s_answeredAt = lv_tick_get() | 1;
        hb::ssh::password(ok ? s_typed : nullptr);
        explicit_bzero(s_typed, sizeof s_typed);
    });
    hb::dialog::addText(body, "Password", s_typed, sizeof s_typed, true);
}

void phaseChanged(Phase was)
{
    s_answeredAt = 0;
    if (s_phase == Phase::Open) {
        if (Host *h = hostNamed(s_host.name)) {
            h->last = (int64_t)::time(nullptr);
            saveHosts();
        }
    }
    if (s_phase == Phase::Closed) {
        explicit_bzero(s_host.password, sizeof s_host.password);
        if (const Host *h = hostNamed(s_host.name)) s_host = *h;
        ESP_LOGI(TAG, "over; slowest draw %d ms", s_slowestMs);
        s_slowestMs = 0;
        if (s_visible && was != Phase::Open && !s_slept) hb::shell::toast(hb::ssh::status().said);
    }
    if (s_visible) {
        lv_obj_invalidate(s_grid);
        showStatus();
    }
}

void placeStrips();

void tick(lv_timer_t *)
{
    if (!s_session) return;
    static bool keyboard = false;
    if (s_visible && s_inTerm && keyboard != hb::input::tab5KeyboardConnected()) {  // plugged in or out
        keyboard = !keyboard;
        placeStrips();
    }
    static char buf[4096];
    // What arrived is read before the phase: the last words of a session count.
    const Phase now = hb::ssh::status().phase;
    size_t fed = 0;
    const int before = s_term->scrolledLines();
    while (fed < kFeedPerTick) {
        const size_t n = hb::ssh::read(buf, sizeof buf);
        if (n == 0) break;
        s_term->feed({buf, n});
        fed += n;
    }
    if (fed > 0) {
        if (s_back > 0) s_back = std::min(s_back + s_term->scrolledLines() - before, s_term->scrolledLines());
        const std::string reply = s_term->takeReply();
        if (!reply.empty() && live()) s_out += reply;
        invalidateRows(s_term->takeDirty());
    }
    // The cursor moves without its row changing.
    static int cx = -1, cy = -1;
    if (s_term->cursorX() != cx || s_term->cursorY() != cy) {
        const uint64_t rows = (cy >= 0 ? 1ull << cy : 0) | 1ull << s_term->cursorY();
        cx = s_term->cursorX();
        cy = s_term->cursorY();
        if (s_back == 0) invalidateRows(rows);
    }
    if (now != s_phase && !(now == Phase::Closed && fed == kFeedPerTick)) {
        const Phase was = s_phase;
        s_phase = now;
        phaseChanged(was);
    }
    drain();
    if (hb::input::asleep() && s_phase != Phase::Closed && !s_slept) {  // D5
        s_slept = true;
        hb::ssh::disconnect();
    }
    if (s_visible && (s_phase == Phase::AskHostKey || s_phase == Phase::AskPassword) && !hb::dialog::isOpen() && !hb::shell::menuOpen()) {
        // After an answer the worker needs a moment; a wrong password asks again.
        if (s_answeredAt == 0 || lv_tick_elaps(s_answeredAt) > 1500) s_phase == Phase::AskHostKey ? askTrust() : askPassword();
    }
    static uint32_t shown = 0;
    if (s_visible && lv_tick_elaps(shown) > 1000) {
        shown = lv_tick_get();
        showStatus();
    }
}

// ---- the hosts' view --------------------------------------------------------------------------

enum Kind : uint8_t { kHost, kEmpty };

void whenText(int64_t utc, char *out, size_t n)
{
    if (utc <= 0) {
        snprintf(out, n, "not used yet");
        return;
    }
    const time_t t = (time_t)utc;
    struct tm l = {};
    localtime_r(&t, &l);
    char d[24], h[16];
    hb::time::formatDate(d, sizeof d, l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, hb::time::dateOrder());
    hb::time::formatTime(h, sizeof h, l.tm_hour, l.tm_min, hb::time::clock24h());
    snprintf(out, n, "last %s %s", d, h);
}

void buildList(int focus)
{
    s_focus->clear();
    lv_obj_clean(s_list);
    label(s_list, "Hosts", Font::Heading);
    if (s_hosts.empty()) {
        lv_obj_t *o = plainBox(s_list);
        lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(o, 8, 0);
        label(o, s_hostsDamaged ? "The saved hosts could not be read. Ctrl+N starts again." : "Ctrl+N adds a host - name, address, user", Font::Body, true);
        s_focus->add(o, kEmpty);
    }
    for (size_t i = 0; i < s_hosts.size(); ++i) {
        const Host &h = s_hosts[i];
        lv_obj_t *o = plainBox(s_list);
        lv_obj_set_size(o, LV_PCT(100), 64);
        lv_obj_set_style_pad_hor(o, 8, 0);
        lv_obj_t *name = label(o, h.name, Font::Title);
        lv_obj_set_width(name, 260);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);
        char t[160], when[64];
        if (h.port == 22) snprintf(t, sizeof t, "%s@%s", h.user, h.address);
        else snprintf(t, sizeof t, "%s@%s:%u", h.user, h.address, (unsigned)h.port);
        lv_obj_t *where = label(o, t, Font::Body);
        lv_obj_set_width(where, 420);
        lv_label_set_long_mode(where, LV_LABEL_LONG_DOT);
        lv_obj_align(where, LV_ALIGN_LEFT_MID, 276, 0);
        const bool open = s_session && s_phase != Phase::Closed && strcmp(h.name, s_host.name) == 0;
        whenText(h.last, when, sizeof when);
        snprintf(t, sizeof t, "%s  -  %s", h.useKey ? "key" : "password", open ? "connected" : when);
        lv_obj_t *how = label(o, t, Font::Fine, true);
        lv_obj_align(how, LV_ALIGN_RIGHT_MID, 0, 0);
        s_focus->add(o, kHost, (int)i);
    }
    lv_obj_t *hint = label(s_list, "To log in with the Tab5's key, add the line in Home/SSH/tab5.pub to ~/.ssh/authorized_keys on the host.", Font::Fine, true);
    lv_obj_set_width(hint, LV_PCT(100));
    lv_obj_set_style_pad_top(hint, 12, 0);
    s_focus->focus(focus);
}

int focusedHost()
{
    const hb::focus::Item *it = s_inTerm ? nullptr : s_focus->focused();
    return it != nullptr && it->kind == kHost && it->index < (int)s_hosts.size() ? it->index : -1;
}

void openHostDialog(const char *problem);

void hostDone(bool ok)
{
    if (!ok) {
        explicit_bzero(s_edit.password, sizeof s_edit.password);
        return;
    }
    s_edit.port = (uint16_t)std::clamp<int32_t>(s_editPort, 0, 65535);
    if (strchr(s_edit.address, '@') != nullptr || strchr(s_edit.address, ':') != nullptr) {  // "me@box:2222" typed as one
        Host h = s_edit;
        if (hb::ssh::parseAddress(s_edit.address, &h)) s_edit = h;
    }
    const char *wrong = hb::ssh::problem(s_edit);
    for (size_t i = 0; wrong == nullptr && i < s_hosts.size(); ++i)
        if ((int)i != s_editing && strcasecmp(s_hosts[i].name, s_edit.name) == 0) wrong = "Another host has that name";
    if (wrong != nullptr) {
        openHostDialog(wrong);
        return;
    }
    int at = s_editing;
    if (at >= 0 && at < (int)s_hosts.size()) {
        // Another machine, another key: the trust was in the old one.
        if (strcmp(s_hosts[(size_t)at].address, s_edit.address) != 0 || s_hosts[(size_t)at].port != s_edit.port) s_edit.known[0] = 0;
        s_hosts[(size_t)at] = s_edit;
    } else {
        at = (int)s_hosts.size();
        s_hosts.push_back(s_edit);
    }
    explicit_bzero(s_edit.password, sizeof s_edit.password);
    if (saveHosts()) s_hostsDamaged = false;
    buildList(at);
}

void openHostDialog(const char *problem)
{
    static const char *const kLogin[] = {"The Tab5's key", "A password"};
    s_editPort = s_edit.port;
    lv_obj_t *body = hb::dialog::open(s_editing < 0 ? "New host" : "Host", 720, hostDone);
    if (problem != nullptr) {
        lv_obj_t *l = label(body, problem, Font::BodyBold);
        lv_obj_set_style_text_color(l, hb::theme::color(Role::Danger), 0);
    }
    lv_obj_t *first = hb::dialog::addText(body, "Name", s_edit.name, sizeof s_edit.name, false);
    hb::dialog::addText(body, "Address", s_edit.address, sizeof s_edit.address, false);
    hb::dialog::addNumber(body, "Port", &s_editPort, 1, 65535, nullptr);
    hb::dialog::addText(body, "User", s_edit.user, sizeof s_edit.user, false);
    hb::dialog::addChoice(body, "Log in with", kLogin, 2, s_edit.useKey ? 0 : 1, [](int32_t v) { s_edit.useKey = v == 0; });
    hb::dialog::addText(body, "Password", s_edit.password, sizeof s_edit.password, true);
    lv_obj_t *hint = label(body, "Leave the password empty to be asked each time; a saved one is kept in the Tab5.", Font::Fine, true);
    lv_obj_set_width(hint, LV_PCT(100));
    if (s_edit.known[0] != 0) {
        hb::dialog::addAction(body, "Its host key", "Forget - asks again", [](void *) {
            s_edit.known[0] = 0;
            openHostDialog(nullptr);
        }, nullptr);
    }
    hb::dialog::focus(first);  // the last field added has the cursor otherwise
}

void cmdNew()
{
    if (s_inTerm) return;
    if ((int)s_hosts.size() >= hb::ssh::kMaxHosts) {
        hb::shell::toast("16 hosts is the most");
        return;
    }
    s_edit = Host();
    s_editing = -1;
    openHostDialog(nullptr);
}

void cmdEdit()
{
    const int i = focusedHost();
    if (i < 0) return;
    s_edit = s_hosts[(size_t)i];
    s_editing = i;
    openHostDialog(nullptr);
}

void cmdDelete()
{
    const int i = focusedHost();
    if (i < 0) return;
    s_editing = i;
    lv_obj_t *body = hb::dialog::open("Delete this host?", 560, [](bool ok) {
        if (!ok || s_editing < 0 || s_editing >= (int)s_hosts.size()) return;
        s_hosts.erase(s_hosts.begin() + s_editing);
        saveHosts();
        buildList(s_editing);
    });
    hb::dialog::addInfo(body, "Host", s_hosts[(size_t)i].name);
}

void cmdConnect()
{
    const int i = focusedHost();
    if (i >= 0) connectTo(s_hosts[(size_t)i]);
}

// ---- both views -------------------------------------------------------------------------------

void cmdHosts()  // and back: the session stays (D4)
{
    if (!s_inTerm && !s_session) return;
    s_inTerm = !s_inTerm;
    showPage();
}

void cmdDisconnect()
{
    if (s_session && s_phase != Phase::Closed) hb::ssh::disconnect();
    else hb::shell::toast("Not connected");
}

void cmdPaste()
{
    if (!s_inTerm || !live()) return;
    const std::string bytes = hb::term::pasteBytes(hb::clipboard::get(), s_term->bracketedPaste());
    if (hb::clipboard::get().empty()) hb::shell::toast("Nothing copied yet");
    else send(bytes.data(), bytes.size());
}

void scroll(int lines)
{
    if (!s_inTerm || !s_term || s_term->alternate()) return;
    const int to = std::clamp(s_back + lines, 0, s_term->scrolledLines());
    if (to == s_back) return;
    s_back = to;
    lv_obj_invalidate(s_grid);
    showStatus();
}

void cmdBack() { scroll(s_term ? s_term->rows() / 2 : 0); }
void cmdForward() { scroll(s_term ? -s_term->rows() / 2 : 0); }

void placeStrips()
{
    if (!s_stripsChosen) s_strips = !hb::input::tab5KeyboardConnected();
    const bool typing = s_strips && !hb::input::tab5KeyboardConnected();
    s_strips ? lv_obj_remove_flag(s_strip, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(s_strip, LV_OBJ_FLAG_HIDDEN);
    typing ? lv_obj_remove_flag(s_osk, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    fitTerm();
}

void cmdKeys()
{
    if (!s_inTerm) return;
    s_strips = !s_strips;
    s_stripsChosen = true;
    placeStrips();
}

extern const hb::shell::App kApp;

void showPage()
{
    if (s_inTerm) {
        lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_page, LV_OBJ_FLAG_HIDDEN);
        placeStrips();
        showStatus();
    } else {
        lv_obj_add_flag(s_page, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_list, LV_OBJ_FLAG_HIDDEN);
        const Host *h = s_session ? hostNamed(s_host.name) : nullptr;
        buildList(h ? (int)(h - s_hosts.data()) : std::max(0, s_focus->current()));
    }
    if (!s_visible) return;
    hb::shell::setViewTitle(s_inTerm ? s_host.name : nullptr);
    if (s_inTerm) {
        hb::shell::setToolFace(&kApp, 0, LV_SYMBOL_LIST, "Hosts", "Alt+O");
        hb::shell::setToolFace(&kApp, 1, LV_SYMBOL_CLOSE, "Disconnect", "Alt+W");
        hb::shell::setToolFace(&kApp, 2, LV_SYMBOL_PASTE, "Paste", "Alt+V");
        hb::shell::setToolFace(&kApp, 3, LV_SYMBOL_KEYBOARD, "Keys", "Alt+K");
    } else {
        hb::shell::setToolFace(&kApp, 0, LV_SYMBOL_PLUS, "New", "Ctrl+N");
        hb::shell::setToolFace(&kApp, 1, LV_SYMBOL_EDIT, "Edit", "Ctrl+E");
        hb::shell::setToolFace(&kApp, 2, LV_SYMBOL_TRASH, "Delete", "Del");
        hb::shell::setToolFace(&kApp, 3, HB_ICON_SSH, "Session", "Alt+O");
    }
}

void touchGrid(lv_event_t *e)
{
    static int acc = 0;
    lv_indev_t *in = lv_indev_active();
    if (in == nullptr) return;
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        acc = 0;
        return;
    }
    lv_point_t v;
    lv_indev_get_vect(in, &v);
    acc += v.y;
    const int lines = acc / cellH();
    acc -= lines * cellH();
    scroll(lines);
}

struct StripKey {
    const char *text;
    uint32_t code;
};
constexpr StripKey kStrip[] = {
    {"Esc", kKeyEsc}, {"Tab", kKeyNext}, {"Ctrl", 0}, {LV_SYMBOL_LEFT, kKeyLeft}, {LV_SYMBOL_DOWN, kKeyDown},
    {LV_SYMBOL_UP, kKeyUp}, {LV_SYMBOL_RIGHT, kKeyRight}, {"|", '|'}, {"/", '/'}, {"~", '~'}, {":", ':'},
    {"\"", '"'}, {"=", '='}, {"<", '<'}, {">", '>'}, {"-", '-'},
};

void buildStrip()
{
    s_strip = plainBox(s_page);
    lv_obj_set_size(s_strip, LV_PCT(100), kStripH);
    lv_obj_set_flex_flow(s_strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(s_strip, 4, 0);
    lv_obj_set_style_pad_column(s_strip, 4, 0);
    for (const StripKey &k : kStrip) {
        lv_obj_t *b = plainBox(s_strip);
        lv_obj_add_style(b, hb::theme::raised(), 0);
        lv_obj_add_style(b, hb::theme::selected(), LV_STATE_CHECKED);
        lv_obj_add_style(b, hb::theme::selected(), LV_STATE_PRESSED);
        lv_obj_set_height(b, LV_PCT(100));
        lv_obj_set_flex_grow(b, 1);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(label(b, k.text, Font::BodyBold));
        if (k.code == 0) s_ctrlKey = b;
        lv_obj_add_event_cb(b, [](lv_event_t *e) {
            const auto *key = static_cast<const StripKey *>(lv_event_get_user_data(e));
            if (key->code != 0) {
                sendKey(key->code, 0);
                return;
            }
            s_stickyCtrl = !s_stickyCtrl;  // for the next key
            s_stickyCtrl ? lv_obj_add_state(s_ctrlKey, LV_STATE_CHECKED) : lv_obj_remove_state(s_ctrlKey, LV_STATE_CHECKED);
        }, LV_EVENT_CLICKED, const_cast<StripKey *>(&k));
    }
}

// The on-screen keyboard has no text field here: each key goes to the host.
// Asked before LVGL's own handler, which may change the map under the key.
void oskKey(lv_event_t *)
{
    const uint32_t i = lv_buttonmatrix_get_selected_button(s_osk);
    const char *t = i == LV_BUTTONMATRIX_BUTTON_NONE ? nullptr : lv_buttonmatrix_get_button_text(s_osk, i);
    if (t == nullptr) return;
    if (strcmp(t, LV_SYMBOL_BACKSPACE) == 0) sendKey(kKeyBackspace, 0);
    else if (strcmp(t, LV_SYMBOL_NEW_LINE) == 0 || strcmp(t, LV_SYMBOL_OK) == 0) sendKey(kKeyEnter, 0);
    else if (strcmp(t, LV_SYMBOL_LEFT) == 0) sendKey(kKeyLeft, 0);
    else if (strcmp(t, LV_SYMBOL_RIGHT) == 0) sendKey(kKeyRight, 0);
    else if (strcmp(t, LV_SYMBOL_KEYBOARD) == 0) lv_async_call([](void *) { cmdKeys(); }, nullptr);
    else if (t[0] != 0 && t[1] == 0) sendKey((uint8_t)t[0], 0);
}

void create(lv_obj_t *content)
{
    s_root = content;
    loadHosts();
    s_list = plainBox(content);
    lv_obj_set_size(s_list, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_list, 16, 0);
    lv_obj_set_style_pad_row(s_list, 6, 0);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    hb::theme::scrollable(s_list);
    s_focus = new hb::focus::List([](const hb::focus::Item &it) { it.kind == kHost ? cmdConnect() : cmdNew(); });

    s_page = plainBox(content);
    lv_obj_set_size(s_page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(s_page, LV_FLEX_FLOW_COLUMN);
    s_grid = plainBox(s_page);
    lv_obj_set_width(s_grid, LV_PCT(100));
    lv_obj_set_flex_grow(s_grid, 1);
    lv_obj_add_flag(s_grid, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_grid, drawGrid, LV_EVENT_DRAW_MAIN, nullptr);
    lv_obj_add_event_cb(s_grid, touchGrid, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(s_grid, touchGrid, LV_EVENT_PRESSING, nullptr);
    s_status = label(s_page, "", Font::Fine, true);
    lv_obj_set_size(s_status, LV_PCT(100), kStatusH);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_pad_hor(s_status, 8, 0);
    lv_obj_set_style_pad_top(s_status, 4, 0);
    buildStrip();
    s_osk = lv_keyboard_create(s_page);
    lv_group_remove_obj(s_osk);
    lv_obj_remove_flag(s_osk, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_set_size(s_osk, LV_PCT(100), kOskH);
    lv_obj_add_style(s_osk, hb::theme::recessed(), 0);
    lv_obj_add_style(s_osk, hb::theme::raised(), LV_PART_ITEMS);
    lv_obj_set_style_text_font(s_osk, hb::theme::font(Font::BodyBold), LV_PART_ITEMS);
    lv_obj_add_event_cb(s_osk, oskKey, (lv_event_code_t)(LV_EVENT_VALUE_CHANGED | LV_EVENT_PREPROCESS), nullptr);
    // The toolbar hidden or shown (Ctrl+T) changes the room.
    lv_obj_add_event_cb(content, [](lv_event_t *) { lv_async_call([](void *) { fitTerm(); }, nullptr); }, LV_EVENT_SIZE_CHANGED, nullptr);
    lv_timer_create(tick, 30, nullptr);
}

void onShow()
{
    s_visible = true;
    showPage();
}

void onHide() { s_visible = false; }

void onZoom(int level)
{
    s_zoom = level;
    fitTerm();
}

bool takesCtrl(const hb::input::KeyEvent &ev)
{
    if (!s_inTerm || !live()) return false;
    sendKey(ev.key.code, kCtrl);
    return true;
}

bool onKey(const hb::input::KeyEvent &ev)
{
    const uint32_t c = ev.key.code;
    const uint8_t m = ev.key.mods & (kCtrl | kAlt);
    if (s_inTerm) {
        if (live()) {
            sendKey(c, m);
        } else if (m == 0 && s_phase == Phase::Closed) {
            if (c == kKeyEnter) connectTo(s_host);
            else if (c == kKeyEsc) cmdHosts();
        } else if (m == 0 && c == kKeyEsc) {
            hb::ssh::disconnect();
        }
        return true;
    }
    if (m != 0) return false;
    switch (c) {
        case kKeyDown: s_focus->step(1); return true;
        case kKeyUp: s_focus->step(-1); return true;
        case kKeyEnter: s_focus->activateCurrent(); return true;
        case kKeyDel: cmdDelete(); return true;
        default: return false;
    }
}

const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_PLUS, "New", [] { s_inTerm ? cmdHosts() : cmdNew(); }, "Ctrl+N"},
    {LV_SYMBOL_EDIT, "Edit", [] { s_inTerm ? cmdDisconnect() : cmdEdit(); }, "Ctrl+E"},
    {LV_SYMBOL_TRASH, "Delete", [] { s_inTerm ? cmdPaste() : cmdDelete(); }, "Del"},
    {HB_ICON_SSH, "Session", [] { s_inTerm ? cmdKeys() : cmdHosts(); }, "Alt+O"},
};
const hb::shell::MenuItem kHostItems[] = {
    {"Connect", "Enter", 0, 0, cmdConnect},
    {"New host...", "Ctrl+N", 'n', kCtrl, cmdNew},
    {"Edit...", "Ctrl+E", 'e', kCtrl, cmdEdit},
    {"Delete...", "Del", 0, 0, cmdDelete},
};
const hb::shell::MenuItem kSessionItems[] = {
    {"Hosts / the session", "Alt+O", 'o', kAlt, cmdHosts},
    {"Disconnect", "Alt+W", 'w', kAlt, cmdDisconnect},
    {"Paste", "Alt+V", 'v', kAlt, cmdPaste},
};
const hb::shell::MenuItem kViewItems[] = {
    {"Scroll back", "Alt+Up", kKeyUp, kAlt, cmdBack},
    {"Scroll forward", "Alt+Down", kKeyDown, kAlt, cmdForward},
    {"Touch keys", "Alt+K", 'k', kAlt, cmdKeys},
};
const hb::shell::Menu kMenus[] = {{"Host", kHostItems, 4}, {"Session", kSessionItems, 3}, {"View", kViewItems, 3}};

const hb::shell::App kApp = {
    "ssh", "SSH", HB_ICON_SSH, kTools, 4, kMenus, 3, create, onShow, onHide, onKey, nullptr, onZoom, takesCtrl,
};

}  // namespace

const hb::shell::App *app() { return &kApp; }

void start()
{
    char pub[200];
    size_t len = sizeof pub;
    if (hb::settings::getBlob("ssh_pub", pub, &len) != ESP_OK) {
        char priv[600];
        if (!hb::ssh::makeKey(priv, sizeof priv, pub, sizeof pub)) {
            ESP_LOGE(TAG, "no key made");
            return;
        }
        const bool kept = hb::settings::setBlob("ssh_key", priv, strlen(priv) + 1) == ESP_OK &&
                          hb::settings::setBlob("ssh_pub", pub, strlen(pub) + 1) == ESP_OK;
        explicit_bzero(priv, sizeof priv);
        if (!kept) {
            ESP_LOGE(TAG, "the key could not be kept");
            return;
        }
        ESP_LOGI(TAG, "a key pair was made");
    }
    // The public half on the card, to copy to a host (D3). An existing file is left alone.
    const std::string dir = std::string(hb::store::kHome) + "/SSH", path = dir + "/tab5.pub";
    if (!hb::store::available() || hb::store::exists(path.c_str())) return;
    if (hb::store::makeDirs(dir.c_str()) != ESP_OK || hb::store::writeAtomic(path.c_str(), pub, strlen(pub)) != ESP_OK)
        ESP_LOGE(TAG, "%s not written", path.c_str());
}

}  // namespace hb::app::ssh
