// IRC (docs/apps/irc.md): servers and conversations on the left, one of them in
// the middle, the channel's people on the right. hb_irc talks to the servers,
// hb_chat keeps and logs what is said; this file draws it and takes commands.

#include "hb_app_irc.h"

#include <strings.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "hb_chat.h"
#include "hb_chat_log.h"
#include "hb_chat_ui.h"
#include "hb_dialog.h"
#include "hb_focus.h"
#include "hb_icons.h"
#include "hb_input.h"
#include "hb_irc_link.h"
#include "hb_irc_lists.h"
#include "hb_keymap.h"
#include "hb_row_list.h"
#include "hb_settings.h"
#include "hb_store.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::app::irc {

namespace {

using namespace hb::keymap;
using hb::chat::Conversation;
using hb::chat::Message;
using hb::chat::State;
using hb::chat::ui::clockText;
using hb::chat::ui::showable;
using hb::irc::Event;
using hb::irc::Phase;
using hb::theme::Font;
using hb::theme::Role;
using hb::widgets::label;
using hb::widgets::plainBox;
using ChatKind = hb::chat::Kind;

const char *TAG = "ircapp";
constexpr const char *kServersKey = "irc_servers", *kPrefsKey = "irc_prefs";
constexpr const char *kWindow = "Server window";  // with a space: no nick is called that
constexpr int kPage = 30, kMostRows = 90, kListW = 236, kPeopleW = 212, kTimeW = 74, kNickW = 132;
constexpr uint32_t kComing = 1;  // Message.id: a coming or going, drawn muted

int64_t now() { return (int64_t)::time(nullptr); }

// ---- what is kept ---------------------------------------------------------------------------------
// Loaded at boot, then the LVGL task's alone.

hb::chat::Book s_book;
int s_cur = -1;
bool s_visible = false;

// As saved: a version byte before the list (Messages wrote it first).
constexpr uint8_t kServersVersion = 1;
hb::irc::Server s_servers[hb::irc::kMaxServers];
int s_serverN = 0;

struct Prefs {
    uint8_t version = 1;
    bool comings = true, people = true;
    char ignored[20][32] = {};
};
Prefs s_prefs;

// What is known of a channel beside its conversation.
struct Room {
    char network[24] = "", name[64] = "";
    hb::irc::People people;
    std::string topic;
    bool in = false;
};
hb::json::Vec<Room> s_rooms;

Room *room(const char *network, std::string_view name, bool make = false)
{
    for (Room &r : s_rooms)
        if (strcasecmp(r.network, network) == 0 && hb::irc::sameName(r.name, name)) return &r;
    if (!make) return nullptr;
    s_rooms.push_back(Room());
    Room &r = s_rooms.back();
    snprintf(r.network, sizeof r.network, "%s", network);
    snprintf(r.name, sizeof r.name, "%.*s", (int)name.size(), name.data());
    return &r;
}

Room *current()
{
    return s_cur >= 0 && s_book.at(s_cur).kind == ChatKind::Channel ? room(s_book.at(s_cur).network, s_book.at(s_cur).name) : nullptr;
}

int serverOf(const char *network)  // -1: since removed
{
    for (int i = 0; i < s_serverN; ++i)
        if (strcasecmp(s_servers[i].name, network) == 0) return i;
    return -1;
}

int currentServer() { return s_cur >= 0 ? serverOf(s_book.at(s_cur).network) : s_serverN > 0 ? 0 : -1; }

int window(int server) { return s_book.open(s_servers[server].name, kWindow, ChatKind::Console, 0); }

void loadServers()
{
    hb::json::Vec<uint8_t> b(1 + sizeof s_servers);
    size_t len = b.size();
    if (hb::settings::getBlob(kServersKey, b.data(), &len) == ESP_OK && len >= 1) {
        if (b[0] != kServersVersion || (len - 1) % sizeof(hb::irc::Server) != 0) {
            ESP_LOGE(TAG, "the saved servers could not be read");
        } else {
            s_serverN = (int)((len - 1) / sizeof(hb::irc::Server));
            memcpy(static_cast<void *>(s_servers), b.data() + 1, len - 1);
        }
        explicit_bzero(b.data(), b.size());
    }
    Prefs p;
    len = sizeof p;
    if (hb::settings::getBlob(kPrefsKey, &p, &len) == ESP_OK && len == sizeof p && p.version == 1) s_prefs = p;
}

void storeServers()
{
    hb::json::Vec<uint8_t> b(1 + (size_t)s_serverN * sizeof(hb::irc::Server));
    b[0] = kServersVersion;
    memcpy(b.data() + 1, static_cast<const void *>(s_servers), b.size() - 1);
    if (hb::settings::setBlob(kServersKey, b.data(), b.size()) != ESP_OK) hb::shell::toast("The servers could not be saved");
    explicit_bzero(b.data(), b.size());
}

void saveServers()
{
    storeServers();
    hb::irc::setServers(s_servers, s_serverN);
}

void savePrefs()
{
    if (hb::settings::setBlob(kPrefsKey, &s_prefs, sizeof s_prefs) != ESP_OK) hb::shell::toast("The settings could not be saved");
}

bool ignored(std::string_view nick)
{
    for (const auto &n : s_prefs.ignored)
        if (n[0] != 0 && hb::irc::sameName(n, nick)) return true;
    return false;
}

void ignore(const std::string &nick, bool on)
{
    char t[96];
    if (nick.empty() || nick.size() >= sizeof s_prefs.ignored[0]) return hb::shell::toast("Whom?");
    char *place = nullptr;
    for (auto &n : s_prefs.ignored) {
        if (hb::irc::sameName(n, nick)) n[0] = 0;
        if (n[0] == 0 && place == nullptr) place = n;
    }
    if (on && place == nullptr) return hb::shell::toast("The list of 20 ignored is full");
    if (on) snprintf(place, sizeof s_prefs.ignored[0], "%s", nick.c_str());
    savePrefs();
    snprintf(t, sizeof t, on ? "%s is ignored now" : "%s is heard again", nick.c_str());
    hb::shell::toast(t);
}

// ---- the view ---------------------------------------------------------------------------------------

lv_obj_t *s_list = nullptr, *s_head = nullptr, *s_col = nullptr, *s_rows = nullptr, *s_hint = nullptr, *s_right = nullptr, *s_count = nullptr;
hb::chat::ui::Entry s_entry;
hb::focus::List *s_convs = nullptr;
hb::rows::List s_peopleList, s_foundList;
int s_first = 0;  // the oldest message drawn
int s_drawnN = 0;
int s_zoom = 1, s_slowestMs = 0;
std::string s_listed;  // what the left list shows, to draw it only when that changes

hb::irc::Channels s_channels;
bool s_browse = false, s_listing = false;
int s_listServer = -1;
int64_t s_listAt = 0;

void toBottom()
{
    lv_obj_update_layout(s_col);
    lv_obj_scroll_to_y(s_col, lv_obj_get_scroll_y(s_col) + lv_obj_get_scroll_bottom(s_col), LV_ANIM_OFF);
}

void showHint()
{
    char line[200] = "";
    const int server = s_browse ? s_listServer : currentServer();
    const char *card = !hb::store::available() ? "  -  Not kept: no card" : hb::chat::log::failed() ? "  -  Not kept: the card cannot be written" : "";
    if (server < 0) {
        if (s_cur >= 0) snprintf(line, sizeof line, "This server was removed; only its log is left");
    } else {
        const hb::irc::LinkStatus l = hb::irc::linkStatus(server);
        const Room *r = current();
        if (l.phase != Phase::Up) snprintf(line, sizeof line, "%s: %s", s_servers[server].name, l.said[0] ? l.said : "Not connected");
        else if (s_browse) snprintf(line, sizeof line, "Enter joins  -  type to look for a name or topic  -  Esc closes");
        else if (r != nullptr && !r->in) snprintf(line, sizeof line, "You are not in this channel - /join %.60s", r->name);
        else snprintf(line, sizeof line, "%s: connected as %s%s", s_servers[server].name, l.nick, card);
    }
    if (strcmp(lv_label_get_text(s_hint), line) != 0) lv_label_set_text(s_hint, line);
}

void drawList()
{
    hb::json::Vec<int> order;
    for (int i = 0; i < s_book.size(); ++i) order.push_back(i);
    std::stable_sort(order.begin(), order.end(), [](int a, int b) {
        const Conversation &x = s_book.at(a), &y = s_book.at(b);
        const auto place = [](const Conversation &c) {
            const int s = serverOf(c.network);
            return (s < 0 ? 9 : s) * 4 + (c.kind == ChatKind::Console ? 0 : c.kind == ChatKind::Channel ? 1 : 2);
        };
        if (place(x) != place(y)) return place(x) < place(y);
        if (const int n = strcasecmp(x.network, y.network)) return n < 0;
        return strcasecmp(x.name, y.name) < 0;
    });
    std::string now = std::to_string(s_browse ? -1 : s_cur) + "/";
    for (const int i : order) {
        const Conversation &c = s_book.at(i);
        const Room *r = c.kind == ChatKind::Channel ? room(c.network, c.name) : nullptr;
        now += std::string(c.network) + c.name + "," + std::to_string(i) + "," + std::to_string(c.unread) + (r && r->in ? "+" : "-") +
               (c.highlight ? "!" : "");
    }
    for (int i = 0; i < s_serverN; ++i) now += std::to_string((int)hb::irc::linkStatus(i).phase);
    if (now == s_listed) return;
    s_listed = now;
    const int32_t y = lv_obj_get_scroll_y(s_list);
    s_convs->clear();
    lv_obj_clean(s_list);
    const char *network = "";
    for (const int i : order) {
        const Conversation &c = s_book.at(i);
        const int s = serverOf(c.network);
        if (strcasecmp(c.network, network) != 0) {
            network = c.network;
            char t[48];
            snprintf(t, sizeof t, "%s%s", network, s >= 0 && hb::irc::linkStatus(s).phase == Phase::Up ? "  " LV_SYMBOL_OK : "");
            lv_obj_t *h = label(s_list, t, Font::BodyBold);
            lv_obj_set_style_pad_top(h, lv_obj_get_child_count(s_list) > 1 ? 12 : 0, 0);
        }
        const Room *r = c.kind == ChatKind::Channel ? room(c.network, c.name) : nullptr;
        lv_obj_t *o = plainBox(s_list);
        lv_obj_set_size(o, LV_PCT(100), 40);
        lv_obj_set_style_pad_hor(o, 8, 0);
        lv_obj_t *l = label(o, showable(c.name).c_str(), c.unread > 0 ? Font::BodyBold : Font::Body, c.kind == ChatKind::Channel && !(r && r->in));
        lv_obj_set_size(l, kListW - (c.unread > 0 ? 84 : 36), lv_font_get_line_height(hb::theme::font(Font::Body)));
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        if (c.unread > 0) {
            char n[12];
            snprintf(n, sizeof n, c.unread > 999 ? "999+" : "%d", c.unread);
            lv_obj_t *u = label(o, n, Font::BodyBold);
            if (c.highlight) lv_obj_set_style_text_color(u, hb::theme::color(Role::Accent), 0);
            lv_obj_align(u, LV_ALIGN_RIGHT_MID, 0, 0);
        }
        s_convs->add(o, 0, i);
    }
    if (s_book.size() == 0) lv_obj_set_width(label(s_list, "Ctrl+N adds a server, such as irc.libera.chat.", Font::Fine, true), LV_PCT(100));
    lv_obj_update_layout(s_list);
    lv_obj_scroll_to_y(s_list, y, LV_ANIM_OFF);
    for (size_t k = 0; !s_browse && k < s_convs->size(); ++k)
        if ((*s_convs)[k].index == s_cur) s_convs->focus((int)k);
}

bool peopleShown()
{
    const Room *r = current();
    return s_prefs.people && !s_browse && r != nullptr && r->in;
}

void focusPeople(bool on)
{
    s_peopleList.active = on && peopleShown() && s_peopleList.count > 0;
    lv_obj_invalidate(s_peopleList.obj);
}

void drawPeople()
{
    const bool show = peopleShown();
    if (show == lv_obj_has_flag(s_right, LV_OBJ_FLAG_HIDDEN)) {
        show ? lv_obj_remove_flag(s_right, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(s_right, LV_OBJ_FLAG_HIDDEN);
        lv_obj_update_layout(s_right);
    }
    if (!show) {
        s_peopleList.active = false;
        return;
    }
    const Room *r = current();
    char t[32];
    snprintf(t, sizeof t, r->people.size() == 1 ? "1 person" : "%d people", r->people.size());
    if (strcmp(lv_label_get_text(s_count), t) != 0) lv_label_set_text(s_count, t);
    const int32_t scroll = s_peopleList.scroll;
    hb::rows::set(s_peopleList, r->people.size(), s_peopleList.selected);
    if (!s_peopleList.active) {  // where the finger left it
        const int32_t over = (int32_t)s_peopleList.count * s_peopleList.rowH - lv_obj_get_height(s_peopleList.obj);
        s_peopleList.scroll = LV_CLAMP(0, scroll, LV_MAX(0, over));
    }
}

void drawPerson(lv_layer_t *layer, int row, const lv_area_t &a, bool selected)
{
    const Room *r = current();
    if (r == nullptr || row >= r->people.size()) return;
    const hb::irc::Person &p = r->people.at(row);
    const lv_font_t *f = hb::theme::font(Font::Body);
    const int32_t y = a.y1 + (lv_area_get_height(&a) - f->line_height) / 2;
    if (p.rank != ' ') hb::rows::text(layer, &p.rank, 1, f, selected ? Role::SelectionInk : Role::InkMuted, a.x1 + 4, y);
    hb::rows::text(layer, p.nick, strlen(p.nick), f, selected ? Role::SelectionInk : ignored(p.nick) ? Role::InkMuted : Role::Ink, a.x1 + 26, y,
                   a.x2 - a.x1 - 40);
}

void drawFound(lv_layer_t *layer, int row, const lv_area_t &a, bool selected)
{
    if (row >= s_channels.size()) return;
    const hb::irc::Listed &l = s_channels.at(row);
    const lv_font_t *f = hb::theme::font(Font::Body), *fine = hb::theme::font(Font::Fine);
    const Role ink = selected ? Role::SelectionInk : Role::Ink, soft = selected ? Role::SelectionInk : Role::InkMuted;
    const int32_t h = lv_area_get_height(&a), y = a.y1 + (h - f->line_height) / 2;
    char n[12];
    snprintf(n, sizeof n, "%d", l.people);
    hb::rows::text(layer, l.name, strlen(l.name), f, ink, a.x1 + 8, y, 226);
    hb::rows::text(layer, n, strlen(n), f, ink, a.x1 + 312 - hb::rows::textWidth(n, strlen(n), f), y);
    hb::rows::text(layer, l.topic, strlen(l.topic), fine, soft, a.x1 + 332, a.y1 + (h - fine->line_height) / 2, a.x2 - a.x1 - 350);
}

void addRow(const Message &m, const Message *before)
{
    char t[16], day[24], dayBefore[24] = "";
    clockText(m.utc, t, sizeof t, day, sizeof day);
    if (before) {
        char x[16];
        clockText(before->utc, x, sizeof x, dayBefore, sizeof dayBefore);
    }
    if (strcmp(day, dayBefore) != 0) {
        lv_obj_t *d = label(s_rows, day, Font::Fine, true);
        lv_obj_set_width(d, LV_PCT(100));
        lv_obj_set_style_text_align(d, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_pad_ver(d, 4, 0);
    }
    const lv_font_t *font = hb::theme::bodyAtZoom(s_zoom);
    const bool window = s_book.at(s_cur).kind == ChatKind::Console, coming = m.id == kComing;
    const int32_t down = std::max<int32_t>(0, (font->line_height - hb::theme::font(Font::Fine)->line_height) / 2);
    lv_obj_t *r = plainBox(s_rows);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(r, 1, 0);
    lv_obj_set_pos(label(r, t, Font::Fine, true), 0, down);
    int32_t x = kTimeW;
    if (!window) {
        x += kNickW + 12;
        if (!coming) {
            lv_obj_t *l = label(r, showable(m.mine && !m.action ? "me" : m.from).c_str(), Font::BodyBold);
            lv_obj_set_style_text_font(l, hb::theme::bodyAtZoom(std::min(s_zoom, 1)), 0);
            if (m.highlight) lv_obj_set_style_text_color(l, hb::theme::color(Role::Accent), 0);
            lv_obj_set_size(l, kNickW, font->line_height);
            lv_obj_set_pos(l, kTimeW, 0);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, 0);
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        }
    }
    lv_obj_t *text = label(r, showable(m.view()).c_str(), Font::Body, coming);
    lv_obj_set_style_text_font(text, font, 0);
    lv_obj_set_pos(text, x, 0);
    lv_obj_set_width(text, hb::shell::kContentW - kListW - (peopleShown() ? kPeopleW : 0) - 24 - 16 - x);
    lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
}

void drawHead()
{
    char t[300];
    if (s_browse) {
        const char *name = s_listServer >= 0 && s_listServer < s_serverN ? s_servers[s_listServer].name : "";
        if (s_listing && s_channels.all() == 0) snprintf(t, sizeof t, "%s: asking for its channels", name);
        else snprintf(t, sizeof t, "%s: %d channels%s", name, s_channels.size(), s_listing ? ", more coming" : "");
    } else if (s_cur < 0) {
        snprintf(t, sizeof t, "IRC");
    } else {
        const Conversation &c = s_book.at(s_cur);
        const Room *r = current();
        if (r != nullptr && !r->topic.empty()) snprintf(t, sizeof t, "%s  -  %.200s", c.name, r->topic.c_str());
        else snprintf(t, sizeof t, "%s%s%s", c.kind == ChatKind::Channel ? "" : c.network, c.kind == ChatKind::Channel ? "" : "  -  ", c.name);
    }
    const std::string s = showable(t);
    if (s != lv_label_get_text(s_head)) lv_label_set_text(s_head, s.c_str());
}

void drawChat(bool bottom)
{
    const int64_t t0 = esp_timer_get_time();
    drawPeople();
    drawHead();
    if (s_rows) lv_obj_delete(s_rows);
    s_rows = plainBox(s_col);
    lv_obj_set_size(s_rows, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_rows, LV_FLEX_FLOW_COLUMN);
    s_drawnN = 0;
    if (s_cur < 0) {
        label(s_rows, s_serverN == 0 ? "Ctrl+N adds a server." : "Choose a conversation on the left.", Font::Body, true);
        return;
    }
    const Conversation &c = s_book.at(s_cur);
    const int n = (int)c.messages.size();
    if (n == 0) label(s_rows, "Nothing yet.", Font::Body, true);
    s_first = std::clamp(s_first, 0, n);
    for (int i = s_first; i < n; ++i) addRow(c.messages[(size_t)i], i > 0 ? &c.messages[(size_t)i - 1] : nullptr);
    s_drawnN = n;
    if (bottom) toBottom();
    s_slowestMs = std::max(s_slowestMs, (int)((esp_timer_get_time() - t0) / 1000));
}

void drawOlder()
{
    if (s_browse || s_first == 0 || s_cur < 0) return;
    const int32_t fromBottom = lv_obj_get_scroll_bottom(s_col);
    s_first = std::max(0, s_first - kPage);
    drawChat(false);
    lv_obj_update_layout(s_col);
    lv_obj_scroll_to_y(s_col, lv_obj_get_scroll_y(s_col) + lv_obj_get_scroll_bottom(s_col) - fromBottom, LV_ANIM_OFF);
}

// ---- moving about ---------------------------------------------------------------------------------------

std::string s_tabStart, s_tabGiven;  // the nick being finished with Tab

void browse(bool on)
{
    s_browse = on;
    s_entry.clear();
    s_entry.hint(on ? "Part of a name or topic" : "A message, or a / command - Enter sends it");
    on ? lv_obj_add_flag(s_col, LV_OBJ_FLAG_HIDDEN) : lv_obj_remove_flag(s_col, LV_OBJ_FLAG_HIDDEN);
    on ? lv_obj_remove_flag(s_foundList.obj, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(s_foundList.obj, LV_OBJ_FLAG_HIDDEN);
}

void show(int conv)
{
    if (s_browse) browse(false);
    if (conv != s_cur) {
        s_entry.clear();
        s_peopleList.selected = 0;
        s_peopleList.scroll = 0;
        s_peopleList.active = false;
    }
    s_cur = conv;
    if (conv >= 0) {
        s_book.read(conv);
        s_first = std::max(0, (int)s_book.at(conv).messages.size() - kPage);
    }
    drawList();
    drawChat(true);
    showHint();
}

void openChat(int server, const char *nick) { show(s_book.open(s_servers[server].name, nick, ChatKind::Direct, 0)); }

void cmdMove(int dir)
{
    if (s_convs->size() == 0) return;
    if (s_browse) show(s_cur);
    if (s_convs->step(dir)) show(s_convs->focused()->index);
}

void cmdUnread()
{
    const int i = s_book.nextUnread(s_cur);
    if (i >= 0) show(i);
    else hb::shell::toast("Nothing unread");
}

bool s_joining = false;  // the user asked for a channel: shown when it opens

bool command(int server, std::string_view target, const std::string &text)
{
    const char *why = hb::irc::type(server, target, text);
    if (why == nullptr && strncasecmp(text.c_str() + 1, "j", 1) == 0 && (text[0] == '/' || text[0] == '\\')) s_joining = true;
    if (why) hb::shell::toast(why);
    return why == nullptr;
}

void cmdChannels()
{
    if (s_browse) return show(s_cur);
    const int server = currentServer();
    if (server < 0 || hb::irc::linkStatus(server).phase != Phase::Up) return hb::shell::toast("Not connected");
    const bool fresh = s_listServer == server && s_channels.all() > 0 && esp_timer_get_time() - s_listAt < 600LL * 1000000;
    if (!fresh && !(s_listing && s_listServer == server)) {
        if (!command(server, "", "/list")) return;
        s_channels.clear();
        s_listServer = server;
        s_listing = true;
        s_listAt = esp_timer_get_time();
    }
    browse(true);
    s_channels.filter("");
    hb::rows::set(s_foundList, s_channels.size(), 0);
    drawPeople();
    drawHead();
    drawList();
    s_convs->blur();
    showHint();
}

void joinFound(int row)
{
    if (row >= s_channels.size()) return;
    const std::string name = s_channels.at(row).name;
    if (command(s_listServer, "", "/join " + name)) show(s_cur);  // the join opens the channel
}

// ---- the servers ------------------------------------------------------------------------------------------

// The channels joined are joined again at the next connection.
void keepChannel(int server, const char *name, bool keep)
{
    char *list = s_servers[server].channels;
    std::string out;
    bool had = false;
    for (std::string_view all = list; !all.empty();) {
        const size_t end = std::min(all.find_first_of(" ,"), all.size());
        const std::string one((end > 0 && !hb::irc::isChannel(all.substr(0, end)) ? "#" : "") + std::string(all.substr(0, end)));
        all.remove_prefix(std::min(end + 1, all.size()));
        if (one.empty()) continue;
        const bool same = hb::irc::sameName(one, name);
        had |= same;
        if (!same || keep) out += (out.empty() ? "" : " ") + one;
    }
    if (keep == had) return;
    if (keep) out += (out.empty() ? "" : " ") + std::string(name);
    if (out.size() >= sizeof s_servers[server].channels) return;  // joined, but not kept
    snprintf(list, sizeof s_servers[server].channels, "%s", out.c_str());
    saveServers();
}

hb::irc::Server s_edit;
int s_editing = -1;

void openServerDialog(const char *problem);

void removeServer(void *)
{
    hb::dialog::close(false);
    const char *name = s_servers[s_editing].name;
    if (const int w = s_book.find(name, kWindow); w >= 0) {
        s_book.remove(w);
        s_cur = -1;
    }
    for (Room &r : s_rooms)
        if (strcasecmp(r.network, name) == 0) {
            r.in = false;
            r.people.clear();
        }
    for (int i = s_editing; i + 1 < s_serverN; ++i) s_servers[i] = s_servers[i + 1];
    s_servers[--s_serverN] = hb::irc::Server();
    s_listServer = -1;
    s_listing = false;
    saveServers();
    show(s_cur >= 0 ? s_cur : s_book.size() > 0 ? 0 : -1);
}

void serverDone(bool ok)
{
    if (!ok) {
        explicit_bzero(s_edit.password, sizeof s_edit.password);
        return;
    }
    const char *problem = nullptr;
    if (s_edit.name[0] == 0) snprintf(s_edit.name, sizeof s_edit.name, "%.23s", s_edit.host);
    const int same = serverOf(s_edit.name);
    if (s_edit.host[0] == 0 || strchr(s_edit.host, ' ')) problem = "Its address is needed, such as irc.libera.chat";
    else if (s_edit.nick[0] == 0 || strchr(s_edit.nick, ' ')) problem = "A nick of one word is needed";
    else if (strcasecmp(s_edit.name, "Mesh") == 0 || (same >= 0 && same != s_editing)) problem = "That name is taken";
    if (problem != nullptr) return openServerDialog(problem);
    if (s_editing < 0) s_editing = s_serverN++;
    // Renamed: its conversations go with it; what was logged stays under the old name.
    if (const char *old = s_servers[s_editing].name; old[0] != 0 && strcmp(old, s_edit.name) != 0) {
        for (int i = 0; i < s_book.size(); ++i)
            if (strcasecmp(s_book.at(i).network, old) == 0) snprintf(s_book.at(i).network, sizeof s_book.at(i).network, "%s", s_edit.name);
        for (Room &r : s_rooms)
            if (strcasecmp(r.network, old) == 0) snprintf(r.network, sizeof r.network, "%s", s_edit.name);
    }
    s_servers[s_editing] = s_edit;
    explicit_bzero(s_edit.password, sizeof s_edit.password);
    saveServers();
    if (s_servers[s_editing].on) hb::irc::reconnect(s_editing);
    show(window(s_editing));
}

void openServerDialog(const char *problem)
{
    static const char *const kOffOn[] = {"Off", "On"};
    lv_obj_t *body = hb::dialog::open(s_editing < 0 ? "New IRC server" : "IRC server", 860, serverDone);
    if (problem != nullptr) lv_obj_set_style_text_color(label(body, problem, Font::BodyBold), hb::theme::color(Role::Danger), 0);
    lv_obj_t *first = hb::dialog::addText(body, "Address", s_edit.host, sizeof s_edit.host, false);
    hb::dialog::addText(body, "Name here", s_edit.name, sizeof s_edit.name, false);
    hb::dialog::addText(body, "Nick", s_edit.nick, sizeof s_edit.nick, false);
    hb::dialog::addText(body, "Channels", s_edit.channels, sizeof s_edit.channels, false);
    hb::dialog::addText(body, "Account (or empty)", s_edit.user, sizeof s_edit.user, false);
    hb::dialog::addText(body, "Its password", s_edit.password, sizeof s_edit.password, true);
    hb::dialog::addChoice(body, "Encrypted (TLS)", kOffOn, 2, s_edit.tls, [](int32_t v) { s_edit.tls = v == 1; });
    hb::dialog::addNumber(body, "Port", &s_edit.port, 1, 65535, "");
    hb::dialog::addChoice(body, "Connect", kOffOn, 2, s_edit.on, [](int32_t v) { s_edit.on = v == 1; });
    if (s_editing >= 0) hb::dialog::addAction(body, "", "Remove this server", removeServer, nullptr);
    hb::dialog::focus(first);
}

void editServer(int i)
{
    s_editing = i;
    s_edit = i < 0 ? hb::irc::Server() : s_servers[i];
    openServerDialog(nullptr);
}

void cmdServers()
{
    if (s_serverN == 0) return editServer(-1);
    lv_obj_t *body = hb::dialog::open("IRC servers", 720);
    hb::dialog::hideButtons();
    for (int i = 0; i < s_serverN; ++i)
        hb::dialog::addAction(body, i == 0 ? "Change" : "", s_servers[i].name, [](void *p) {
            hb::dialog::close(false);
            editServer((int)(intptr_t)p);
        }, (void *)(intptr_t)i);
    if (s_serverN < hb::irc::kMaxServers) hb::dialog::addAction(body, "", "Add a server", [](void *) {
        hb::dialog::close(false);
        editServer(-1);
    }, nullptr);
}

char s_typed[128];
int s_typedServer = 0;

void cmdJoin()
{
    if (s_serverN == 0) return editServer(-1);
    s_typedServer = std::max(0, currentServer());
    s_typed[0] = 0;
    static const char *names[hb::irc::kMaxServers];
    for (int i = 0; i < s_serverN; ++i) names[i] = s_servers[i].name;
    lv_obj_t *body = hb::dialog::open("Join a channel, or chat with someone", 720, [](bool ok) {
        if (!ok || s_typed[0] == 0 || s_typedServer >= s_serverN) return;
        if (!hb::irc::isChannel(s_typed)) return openChat(s_typedServer, s_typed);
        command(s_typedServer, "", std::string("/join ") + s_typed);
    });
    lv_obj_t *first = hb::dialog::addText(body, "#channel or nick", s_typed, 64, false);
    if (s_serverN > 1) hb::dialog::addChoice(body, "On", names, s_serverN, s_typedServer, [](int32_t v) { s_typedServer = (int)v; });
    hb::dialog::focus(first);
}

// ---- an account ------------------------------------------------------------------------------------------------

char s_email[80], s_password[64], s_again[64];

void openRegister(const char *problem);

void openCode()
{
    s_typed[0] = 0;
    lv_obj_t *body = hb::dialog::open("Confirm the account", 760, [](bool ok) {
        if (!ok) return;
        if (const char *why = hb::irc::confirmAccount(s_typedServer, s_typed)) hb::shell::toast(why);
    });
    lv_obj_t *first = hb::dialog::addText(body, "Code from the email", s_typed, 64, false);
    hb::dialog::focus(first);
}

void registerDone(bool ok)
{
    const char *why = nullptr;
    bool nickServ = false;
    if (ok) {
        why = strcmp(s_password, s_again) != 0 ? "The two passwords differ" : hb::irc::registerAccount(s_typedServer, s_email, s_password, &nickServ);
        if (why == nullptr) {
            hb::irc::Server &s = s_servers[s_typedServer];
            snprintf(s.user, sizeof s.user, "%s", hb::irc::linkStatus(s_typedServer).nick);
            snprintf(s.password, sizeof s.password, "%s", s_password);
            storeServers();
            hb::irc::keepLogin(s_typedServer, s);
            hb::shell::toast("Asked for. The answer comes here; Ctrl+R again for the code");
            nickServ ? openChat(s_typedServer, "NickServ") : show(window(s_typedServer));
        }
    }
    explicit_bzero(s_password, sizeof s_password);
    explicit_bzero(s_again, sizeof s_again);
    if (why != nullptr) openRegister(why);
}

void openRegister(const char *problem)
{
    char t[120];
    snprintf(t, sizeof t, "Register %.32s on %s", hb::irc::linkStatus(s_typedServer).nick, s_servers[s_typedServer].name);
    lv_obj_t *body = hb::dialog::open(t, 820, registerDone);
    if (problem != nullptr) lv_obj_set_style_text_color(label(body, problem, Font::BodyBold), hb::theme::color(Role::Danger), 0);
    lv_obj_t *first = hb::dialog::addText(body, "Email", s_email, sizeof s_email, false);
    hb::dialog::addText(body, "New password", s_password, sizeof s_password, true);
    hb::dialog::addText(body, "Once more", s_again, sizeof s_again, true);
    hb::dialog::addAction(body, "", "I have a code to confirm", [](void *) {
        hb::dialog::close(false);
        openCode();
    }, nullptr);
    lv_obj_set_width(label(body, "The account is this nick. The password is saved with the server, not encrypted, and used at the next login.",
                           Font::Fine, true), LV_PCT(100));
    hb::dialog::refit();
    hb::dialog::focus(first);
}

void cmdRegister()
{
    s_typedServer = currentServer();
    if (s_typedServer < 0 || hb::irc::linkStatus(s_typedServer).phase != Phase::Up) return hb::shell::toast("Not connected");
    openRegister(nullptr);
}

// ---- people ----------------------------------------------------------------------------------------------------

char s_person[32];
std::string s_whois;

void mention(const char *nick)
{
    const bool start = s_entry.empty();
    lv_textarea_add_text(s_entry.line, (std::string(nick) + (start ? ": " : " ")).c_str());
}

void openPerson(int row)
{
    const Room *r = current();
    if (r == nullptr || row >= r->people.size()) return;
    snprintf(s_person, sizeof s_person, "%s", r->people.at(row).nick);
    focusPeople(false);
    lv_obj_t *body = hb::dialog::open(s_person, 560);
    hb::dialog::hideButtons();
    hb::dialog::addAction(body, "", "Private chat", [](void *) {
        hb::dialog::close(false);
        if (currentServer() >= 0) openChat(currentServer(), s_person);
    }, nullptr);
    hb::dialog::addAction(body, "", "Who is this?", [](void *) {
        hb::dialog::close(false);
        command(currentServer(), "", std::string("/whois ") + s_person);
    }, nullptr);
    hb::dialog::addAction(body, "", "Write the name", [](void *) {
        hb::dialog::close(false);
        mention(s_person);
    }, nullptr);
    hb::dialog::addAction(body, "", ignored(s_person) ? "Stop ignoring" : "Ignore", [](void *) {
        hb::dialog::close(false);
        ignore(s_person, !ignored(s_person));
    }, nullptr);
}

void cmdPeople()
{
    s_prefs.people = !s_prefs.people;
    savePrefs();
    if (!s_browse) drawChat(true);
}

void onTab()
{
    if (s_browse) return;
    const std::string all = s_entry.text();
    if (all.empty()) return focusPeople(!s_peopleList.active);
    const Room *r = current();
    if (r == nullptr) return;
    const bool again = !s_tabGiven.empty() && all.size() >= s_tabGiven.size() && all.compare(all.size() - s_tabGiven.size(), std::string::npos, s_tabGiven) == 0;
    size_t from;
    std::string last;
    if (again) {
        from = all.size() - s_tabGiven.size();
        last = s_tabGiven.substr(0, s_tabGiven.find_first_of(": "));
    } else {
        const size_t space = all.rfind(' ');
        from = space == std::string::npos ? 0 : space + 1;
        s_tabStart = all.substr(from);
    }
    if (s_tabStart.empty()) return;
    const std::string nick = r->people.complete(s_tabStart, last);
    if (nick.empty()) return;
    s_tabGiven = nick + (from == 0 ? ": " : " ");
    lv_textarea_set_text(s_entry.line, (all.substr(0, from) + s_tabGiven).c_str());
}

void cmdTopic()
{
    const Room *r = current();
    if (r == nullptr) return hb::shell::toast("Only a channel has a topic");
    lv_obj_t *body = hb::dialog::open(r->name, 860);
    hb::dialog::hideButtons();
    lv_obj_set_width(label(body, r->topic.empty() ? "No topic." : showable(r->topic).c_str(), Font::Body), LV_PCT(100));
    lv_obj_set_width(label(body, "/topic and new words change it, where you may.", Font::Fine, true), LV_PCT(100));
    hb::dialog::refit();
}

void cmdLeave()
{
    if (s_browse) return show(s_cur);
    if (s_cur < 0) return;
    const Conversation &c = s_book.at(s_cur);
    const int server = serverOf(c.network);
    if (c.kind == ChatKind::Console && server >= 0) return hb::shell::toast("Ctrl+Alt+S switches a server off or removes it");
    if (c.kind == ChatKind::Channel) {
        if (server >= 0) {
            keepChannel(server, c.name, false);
            hb::irc::type(server, c.name, "/part");
        }
        for (size_t i = 0; i < s_rooms.size(); ++i)
            if (strcasecmp(s_rooms[i].network, c.network) == 0 && hb::irc::sameName(s_rooms[i].name, c.name)) {
                s_rooms.erase(s_rooms.begin() + (int)i);
                break;
            }
    }
    s_book.remove(s_cur);  // its log stays on the card
    s_cur = -1;
    show(server >= 0 ? window(server) : s_book.size() > 0 ? 0 : -1);
}

void cmdSettings()
{
    static const char *const kOffOn[] = {"Hidden", "Shown"};
    lv_obj_t *body = hb::dialog::open("IRC settings", 760);
    hb::dialog::hideButtons();
    hb::dialog::addChoice(body, "Comings and goings", kOffOn, 2, s_prefs.comings, [](int32_t v) {
        s_prefs.comings = v == 1;
        savePrefs();
    });
    std::string who;
    for (const auto &n : s_prefs.ignored)
        if (n[0]) who += (who.empty() ? "" : ", ") + std::string(n);
    lv_obj_set_width(label(body, ("Ignored: " + (who.empty() ? "nobody" : who + ".  /unignore and a nick hears one again.")).c_str(), Font::Fine, true), LV_PCT(100));
    hb::dialog::refit();
}

void sendEntry()
{
    const std::string text = s_entry.text();
    if (text.find_first_not_of(' ') == std::string::npos) return;
    const int server = currentServer();
    if (s_cur < 0 || server < 0) return hb::shell::toast("Choose a conversation first");
    const Conversation &c = s_book.at(s_cur);
    if (text[0] == '/' || text[0] == '\\') {  // what is this screen's own to do
        const size_t space = text.find(' ');
        std::string cmd = text.substr(1, space == std::string::npos ? space : space - 1), rest = space == std::string::npos ? "" : text.substr(space + 1);
        while (!rest.empty() && rest.back() == ' ') rest.pop_back();
        for (char &ch : cmd) ch = (char)tolower((unsigned char)ch);
        if (cmd == "ignore" || cmd == "unignore") {
            s_entry.clear();
            return ignore(rest, cmd == "ignore");
        }
        if (cmd == "list" && rest.empty()) return cmdChannels();
        if (cmd == "query" && !rest.empty() && rest.find(' ') == std::string::npos) return openChat(server, rest.c_str());
    }
    // A message comes back as an event.
    if (command(server, c.kind == ChatKind::Console ? "" : c.name, text)) s_entry.clear();
}

// ---- what arrives ------------------------------------------------------------------------------------------------

void put(int conv, Message m)
{
    if (conv == s_cur && (int)s_book.at(conv).messages.size() >= hb::chat::kKept) s_drawnN = -1;  // the oldest go: draw it all
    const bool seen = s_visible && !s_browse && conv == s_cur && !hb::input::asleep();
    const std::string from = showable(m.from), text = showable(m.view());
    const bool quiet = m.id == kComing || s_book.at(conv).kind == ChatKind::Console;
    if (conv == s_cur && !s_book.at(conv).messages.empty() && s_book.at(conv).messages.back().utc > m.utc) s_drawnN = -1;  // goes in between
    if (s_book.add(conv, std::move(m), seen || quiet)) {
        char t[120];
        snprintf(t, sizeof t, "%s: %.60s", from.c_str(), text.c_str());
        hb::shell::toast(t);
    }
}

void toWindow(int server, const std::string &text, int64_t utc)
{
    if (text.empty()) return;
    Message m = hb::chat::make("*", text, utc != 0 ? utc : now());
    put(window(server), std::move(m));
}

void coming(const char *net, std::string_view channel, const std::string &text, int64_t utc, bool always = false)
{
    if (!s_prefs.comings && !always) return;
    const int i = s_book.find(net, channel);
    if (i < 0) return;
    Message m = hb::chat::make("*", text, utc != 0 ? utc : now());
    m.id = kComing;
    m.action = true;
    put(i, std::move(m));
}

void receive(int server, const Event &e)
{
    if (server >= s_serverN) return;
    const char *net = s_servers[server].name;
    switch (e.kind) {
        case Event::Ready: toWindow(server, "Connected as " + e.text, e.utc); return;
        case Event::Server: toWindow(server, e.text, e.utc); return;
        case Event::Error: {
            s_joining = false;
            const std::string t = (e.target.empty() ? "" : e.target + ": ") + e.text;
            toWindow(server, t, e.utc);
            if (s_visible) hb::shell::toast(t.c_str());
            return;
        }
        case Event::Names:
            if (Room *r = room(net, e.target)) r->people.names(e.text);
            return;
        case Event::NamesEnd:
            if (Room *r = room(net, e.target)) r->people.namesEnd();
            return;
        case Event::Channel:
            if (s_listing && server == s_listServer) s_channels.add(e.target, e.count, showable(e.text));
            return;
        case Event::ChannelsEnd:
            if (server == s_listServer) s_listing = false;
            return;
        case Event::Whois: s_whois += showable(e.text) + "\n"; return;
        case Event::WhoisEnd:
            if (s_visible && !hb::dialog::isOpen()) {
                lv_obj_t *body = hb::dialog::open(e.target.c_str(), 860);
                hb::dialog::hideButtons();
                lv_obj_set_width(label(body, s_whois.empty() ? "Nobody by that nick." : s_whois.c_str(), Font::Body), LV_PCT(100));
                hb::dialog::refit();
            }
            s_whois.clear();
            return;
        case Event::Mode:
            if (hb::irc::isChannel(e.target)) coming(net, e.target, e.from + " sets " + e.text, e.utc);
            else toWindow(server, "Your modes: " + e.text, e.utc);
            return;
        case Event::Topic: {
            Room *r = room(net, e.target);
            if (r == nullptr) return;
            r->topic = e.text;
            if (!e.from.empty()) coming(net, e.target, e.from + " changed the topic: " + e.text, e.utc, true);
            return;
        }
        case Event::Join:
            if (e.mine) {
                const int i = s_book.open(net, e.target, ChatKind::Channel, 0);
                Room *r = room(net, e.target, true);
                r->in = true;
                r->people.clear();
                keepChannel(server, e.target.c_str(), true);
                const bool idle = s_visible && !s_browse && !hb::dialog::isOpen() && s_entry.empty();
                if (s_visible && s_joining && !hb::dialog::isOpen()) show(i);
                else if (idle && (s_cur < 0 || (s_book.at(s_cur).kind == ChatKind::Console && serverOf(s_book.at(s_cur).network) == server))) show(i);
                s_joining = false;
                return;
            }
            if (Room *r = room(net, e.target)) r->people.add(e.from);
            coming(net, e.target, e.from + " joined", e.utc);
            return;
        case Event::Part: {
            Room *r = room(net, e.target);
            const std::string why = e.text.empty() ? "" : " (" + e.text + ")";
            if (e.mine) {
                if (r) {
                    r->in = false;
                    r->people.clear();
                }
                if (e.text.rfind("kicked by ", 0) != 0) keepChannel(server, e.target.c_str(), false);
                coming(net, e.target, "You left" + why, e.utc, true);
                return;
            }
            if (r) r->people.remove(e.from);
            coming(net, e.target, e.from + " left" + why, e.utc);
            return;
        }
        case Event::Quit:
            for (Room &r : s_rooms)
                if (strcasecmp(r.network, net) == 0 && r.people.remove(e.from))
                    coming(net, r.name, e.from + " quit" + (e.text.empty() ? "" : " (" + e.text + ")"), e.utc);
            return;
        case Event::Nick:
            for (Room &r : s_rooms)
                if (strcasecmp(r.network, net) == 0 && r.people.rename(e.from, e.text))
                    coming(net, r.name, (e.mine ? "You are" : e.from + " is") + " now " + e.text, e.utc);
            if (e.mine) toWindow(server, "You are now " + e.text, e.utc);
            return;
        case Event::Message:
        case Event::Action:
        case Event::Notice: break;
    }
    if (!e.mine && ignored(e.from)) return;
    if (e.target.empty() || e.target == "*") return;
    const bool channel = hb::irc::isChannel(e.target), action = e.kind == Event::Action;
    int i = s_book.find(net, e.target);
    if (i < 0) i = s_book.open(net, e.target, channel ? ChatKind::Channel : ChatKind::Direct, 0);
    Message m = hb::chat::make(action ? "*" : e.mine ? "me" : e.from, action ? e.from + " " + e.text : e.text, e.utc != 0 ? e.utc : now());
    m.mine = e.mine;
    m.action = action;
    m.state = e.mine ? State::Sent : State::Got;
    m.highlight = !m.mine && channel && hb::irc::mentions(e.text, hb::irc::linkStatus(server).nick);
    hb::chat::log::write(net, s_book.at(i).name, m);
    put(i, std::move(m));
}

// The conversation on the screen, brought up to date: only the new lines are made.
void refresh()
{
    if (s_browse || s_cur < 0) return;
    const auto &all = s_book.at(s_cur).messages;
    const int n = (int)all.size();
    if (n == s_drawnN) return;
    const bool bottom = lv_obj_get_scroll_bottom(s_col) < 40;
    if (s_drawnN <= 0 || n < s_drawnN || (bottom && n - s_first > kMostRows)) {
        if (bottom) s_first = std::max(0, n - kPage);
        const int32_t y = lv_obj_get_scroll_y(s_col);
        drawChat(bottom);
        if (!bottom) {
            lv_obj_update_layout(s_col);
            lv_obj_scroll_to_y(s_col, y, LV_ANIM_OFF);
        }
        return;
    }
    for (int i = s_drawnN; i < n; ++i) addRow(all[(size_t)i], i > 0 ? &all[(size_t)i - 1] : nullptr);
    s_drawnN = n;
    if (bottom) toBottom();
}

void tick(lv_timer_t *timer)
{
    static uint32_t slow = 0, filtered = 0;
    static Phase phases[hb::irc::kMaxServers] = {};
    bool any = false;
    int server;
    Event e;
    const int64_t t0 = esp_timer_get_time();
    while (esp_timer_get_time() - t0 < 12000 && hb::irc::next(&server, &e)) {
        receive(server, e);
        any = true;
    }
    lv_timer_set_period(timer, s_listing ? 50 : 200);
    if (!any && lv_tick_elaps(slow) < 1000) return;
    slow = lv_tick_get();
    for (int i = 0; i < s_serverN; ++i) {
        const hb::irc::LinkStatus l = hb::irc::linkStatus(i);
        if (l.phase == phases[i]) continue;
        if (phases[i] == Phase::Up) {  // gone: nobody is known to be anywhere
            for (Room &r : s_rooms)
                if (strcasecmp(r.network, s_servers[i].name) == 0) {
                    r.in = false;
                    r.people.clear();
                }
            if (s_listServer == i) s_listing = false;
        }
        if (l.phase == Phase::Retry || (l.phase == Phase::Connecting && phases[i] != Phase::Connecting)) toWindow(i, l.said, 0);
        phases[i] = l.phase;
        any = true;
    }
    if (!s_visible) return;
    showHint();
    if (!any) return;
    if (s_browse) {
        const bool ended = !s_listing && s_foundList.count == 0;
        if (s_listServer >= 0 && (ended || lv_tick_elaps(filtered) > 700)) {
            filtered = lv_tick_get();
            s_channels.filter(s_entry.text());
            hb::rows::set(s_foundList, s_channels.size(), s_foundList.selected);
            drawHead();
        }
    } else if (s_cur < 0 && s_book.size() > 0) {
        return show(0);
    } else {
        // The people's list coming or going changes the width of the lines.
        if (peopleShown() == lv_obj_has_flag(s_right, LV_OBJ_FLAG_HIDDEN)) s_drawnN = -1;
        drawPeople();
        drawHead();
        refresh();
    }
    drawList();
}

// ---- the app ---------------------------------------------------------------------------------------------------------

void typed()
{
    if (!s_browse) return;
    s_channels.filter(s_entry.text());
    hb::rows::set(s_foundList, s_channels.size(), 0);
    drawHead();
}

void enter()
{
    if (s_browse) hb::rows::key(s_foundList, kKeyEnter);
    else sendEntry();
}

void create(lv_obj_t *content)
{
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_ROW);
    s_list = plainBox(content);
    lv_obj_set_size(s_list, kListW, LV_PCT(100));
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_list, 10, 0);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_add_style(s_list, hb::theme::rule(), 0);
    lv_obj_set_style_border_side(s_list, LV_BORDER_SIDE_RIGHT, 0);
    hb::theme::scrollable(s_list);
    s_convs = new hb::focus::List([](const hb::focus::Item &it) { show(it.index); });

    lv_obj_t *mid = plainBox(content);
    lv_obj_set_height(mid, LV_PCT(100));
    lv_obj_set_flex_grow(mid, 1);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(mid, 12, 0);
    s_head = label(mid, "IRC", Font::BodyBold);
    lv_obj_set_size(s_head, LV_PCT(100), 38);
    lv_obj_set_style_pad_top(s_head, 8, 0);
    lv_label_set_long_mode(s_head, LV_LABEL_LONG_DOT);
    lv_obj_add_flag(s_head, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_head, [](lv_event_t *) { cmdTopic(); }, LV_EVENT_SHORT_CLICKED, nullptr);
    s_col = plainBox(mid);
    lv_obj_set_width(s_col, LV_PCT(100));
    lv_obj_set_flex_grow(s_col, 1);
    lv_obj_add_flag(s_col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_col, LV_DIR_VER);
    lv_obj_set_style_pad_right(s_col, 12, 0);  // the scrollbar's
    hb::theme::scrollable(s_col);
    lv_obj_add_event_cb(s_col, [](lv_event_t *) {
        if (lv_obj_get_scroll_y(s_col) <= 0) lv_async_call([](void *) { drawOlder(); }, nullptr);
    }, LV_EVENT_SCROLL_END, nullptr);
    s_foundList.rowH = 42;
    s_foundList.draw = drawFound;
    s_foundList.activate = joinFound;
    hb::rows::create(s_foundList, mid);
    lv_obj_set_width(s_foundList.obj, LV_PCT(100));
    lv_obj_set_flex_grow(s_foundList.obj, 1);
    lv_obj_add_flag(s_foundList.obj, LV_OBJ_FLAG_HIDDEN);
    s_hint = label(mid, "", Font::Fine, true);
    lv_obj_set_size(s_hint, LV_PCT(100), 26);
    lv_obj_set_style_pad_top(s_hint, 4, 0);
    lv_label_set_long_mode(s_hint, LV_LABEL_LONG_DOT);
    s_entry.typed = typed;
    s_entry.enter = enter;
    s_entry.moved = toBottom;
    s_entry.create(mid);

    s_right = plainBox(content);
    lv_obj_set_size(s_right, kPeopleW, LV_PCT(100));
    lv_obj_set_flex_flow(s_right, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_style(s_right, hb::theme::rule(), 0);
    lv_obj_set_style_border_side(s_right, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_pad_all(s_right, 10, 0);
    s_count = label(s_right, "", Font::Fine, true);
    lv_obj_set_size(s_count, LV_PCT(100), 28);
    s_peopleList.rowH = 34;
    s_peopleList.draw = drawPerson;
    s_peopleList.activate = openPerson;
    s_peopleList.active = false;
    hb::rows::create(s_peopleList, s_right);
    lv_obj_set_width(s_peopleList.obj, LV_PCT(100));
    lv_obj_set_flex_grow(s_peopleList.obj, 1);
    lv_obj_add_flag(s_right, LV_OBJ_FLAG_HIDDEN);
    browse(false);
}

void onShow()
{
    s_visible = true;
    if (s_browse) return showHint();
    const int unread = s_book.nextUnread(s_cur);
    show(s_cur >= 0 ? s_cur : unread >= 0 ? unread : s_book.size() > 0 ? 0 : -1);
}

void onHide()
{
    s_visible = false;
    ESP_LOGI(TAG, "slowest draw %d ms", s_slowestMs);
}

void onZoom(int level)
{
    s_zoom = level;
    if (s_entry.line != nullptr && !s_browse) drawChat(true);
}

void scrollBy(int dy)
{
    if (s_browse) {
        hb::rows::key(s_foundList, dy < 0 ? kKeyPageUp : kKeyPageDown);
        return;
    }
    const int32_t top = lv_obj_get_scroll_top(s_col), bottom = lv_obj_get_scroll_bottom(s_col);
    if (dy < 0 && top <= 0) return drawOlder();
    dy = std::clamp<int>(dy, -(int)std::max<int32_t>(top, 0), (int)std::max<int32_t>(bottom, 0));
    if (dy != 0) lv_obj_scroll_by(s_col, 0, -dy, LV_ANIM_OFF);
}

int page() { return (int)lv_obj_get_height(s_col) - 60; }

bool onKey(const hb::input::KeyEvent &ev)
{
    if (s_entry.line == nullptr || (ev.key.mods & (kCtrl | kAlt)) != 0) return false;
    const uint32_t c = ev.key.code;
    if (c != kKeyNext) s_tabGiven.clear();
    if (c == kKeyNext) {
        onTab();
        return true;
    }
    if (s_peopleList.active) {
        if (c == kKeyEsc) {
            focusPeople(false);
            return true;
        }
        if (hb::rows::key(s_peopleList, c)) return true;
        focusPeople(false);
    }
    switch (c) {
        case kKeyEnter: enter(); return true;
        case kKeyEsc:
            if (!s_entry.empty()) {
                s_entry.clear();
                typed();
            } else if (s_browse) {
                show(s_cur);
            }
            return true;
        case kKeyUp:
        case kKeyDown:
            if (s_browse) hb::rows::key(s_foundList, c);
            else scrollBy(c == kKeyDown ? 60 : -60);
            return true;
        case kKeyPageUp: scrollBy(-page()); return true;
        case kKeyPageDown: scrollBy(page()); return true;
        default: return s_entry.key(ev);
    }
}

const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_PLUS, "Join", cmdJoin, "Ctrl+N"},
    {LV_SYMBOL_LIST, "Channels", cmdChannels, "Ctrl+F"},
    {LV_SYMBOL_EYE_OPEN, "People", cmdPeople, "Alt+U"},
    {LV_SYMBOL_BELL, "Unread", cmdUnread, "Ctrl+J"},
};
constexpr uint8_t kBoth = kCtrl | kAlt;
const hb::shell::MenuItem kChatItems[] = {
    {"Send", "Enter", 0, 0, sendEntry},
    {"Join or start a chat...", "Ctrl+N", 'n', kCtrl, cmdJoin},
    {"Previous conversation", "Ctrl+Up", kKeyUp, kCtrl, [] { cmdMove(-1); }},
    {"Next conversation", "Ctrl+Down", kKeyDown, kCtrl, [] { cmdMove(1); }},
    {"Next unread", "Ctrl+J", 'j', kCtrl, cmdUnread},
    {"Paste", "Ctrl+V", 'v', kCtrl, [] { s_entry.paste(); }},
    {"Page up", "Ctrl+Alt+Up", kKeyUp, kBoth, [] { scrollBy(-page()); }},
    {"Page down", "Ctrl+Alt+Down", kKeyDown, kBoth, [] { scrollBy(page()); }},
    {"Leave / close", "Ctrl+W", 'w', kCtrl, cmdLeave},
};
const hb::shell::MenuItem kChannelItems[] = {
    {"Channel list", "Ctrl+F", 'f', kCtrl, cmdChannels},
    {"People shown", "Alt+U", 'u', kAlt, cmdPeople},
    {"Choose a person / finish a nick", "Tab", 0, 0, onTab},
    {"Topic", "Ctrl+I", 'i', kCtrl, cmdTopic},
};
const hb::shell::MenuItem kServerItems[] = {
    {"Servers...", "Ctrl+Alt+S", 's', kBoth, cmdServers},
    {"Register this nick...", "Ctrl+R", 'r', kCtrl, cmdRegister},
    {"Settings...", "Ctrl+,", ',', kCtrl, cmdSettings},
};
const hb::shell::Menu kMenus[] = {{"Chat", kChatItems, 9}, {"Channel", kChannelItems, 4}, {"Server", kServerItems, 3}};

const hb::shell::App kApp = {
    "irc", "IRC", HB_ICON_IRC, kTools, 4, kMenus, 3, create, onShow, onHide, onKey, nullptr, onZoom,
};

}  // namespace

const hb::shell::App *app() { return &kApp; }

void start()
{
    loadServers();
    hb::chat::log::start();
    static int server;
    for (server = 0; server < s_serverN; ++server) {
        window(server);
        hb::chat::log::readBack(s_servers[server].name, [](const char *name, Message m) {
            const char *net = s_servers[server].name;
            int c = s_book.find(net, name);
            if (c < 0) c = s_book.open(net, name, hb::irc::isChannel(name) ? ChatKind::Channel : ChatKind::Direct, 0);
            if (strcmp(m.from, "*") == 0) m.action = true;
            s_book.add(c, std::move(m), true);
        });
    }
    ESP_LOGI(TAG, "%d servers, %d conversations", s_serverN, s_book.size());
    hb::irc::setServers(s_servers, s_serverN);
    if (lvgl_port_lock(0)) {
        lv_timer_create(tick, 200, nullptr);
        lvgl_port_unlock();
    }
}

}  // namespace hb::app::irc
