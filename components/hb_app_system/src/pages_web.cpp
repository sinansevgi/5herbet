// Control panel > Web access (docs/apps/web.md §3): start and stop the file
// server, its address and code, the upload in progress. Reads copies of
// hb_web's state only (no I/O on the UI task).

#include <cstdio>
#include <cstring>

#include "hb_app_system.h"
#include "hb_dialog.h"
#include "hb_net.h"
#include "hb_shell.h"
#include "hb_web.h"
#include "pages.h"

namespace hb::app::system {

static lv_obj_t *s_button = nullptr;  // the Start / Stop action
static lv_obj_t *s_state = nullptr;
static lv_obj_t *s_address = nullptr;
static lv_obj_t *s_code = nullptr;
static lv_obj_t *s_transfer = nullptr;

static void stateText(const hb::web::Status &s, char *out, size_t n)
{
    if (s.state == hb::web::State::Failed && !s.wanted) snprintf(out, n, "Not running - %s", s.lastError);
    else if (s.wanted && s.state != hb::web::State::Running) snprintf(out, n, "Starting ...");
    else if (!s.wanted && s.state == hb::web::State::Running) snprintf(out, n, "Stopping ...");
    else if (s.state == hb::web::State::Running) snprintf(out, n, "%s", s.uploading ? "Running - receiving a file" : "Running");
    else snprintf(out, n, "Stopped");
}

static void transferText(const hb::web::Status &s, char *out, size_t n)
{
    if (s.uploading)
        snprintf(out, n, "%s  %u of %u MB, %u KB/s", s.file, (unsigned)(s.done >> 20), (unsigned)(s.total >> 20),
                 (unsigned)s.kbps);
    else if (s.lastError[0] != '\0') snprintf(out, n, "Failed: %s", s.lastError);
    else if (s.lastResult[0] != '\0') snprintf(out, n, "Last: %s, %u KB/s", s.lastResult, (unsigned)s.kbps);
    else snprintf(out, n, "-");
}

static void refresh(lv_timer_t *)
{
    if (s_state == nullptr) return;
    const hb::web::Status s = hb::web::status();
    char t[112];
    stateText(s, t, sizeof t);
    lv_label_set_text(s_state, t);
    if (s.connected) snprintf(t, sizeof t, "http://%s/", s.ip);
    else snprintf(t, sizeof t, "Not connected to Wi-Fi - no address");
    lv_label_set_text(s_address, t);
    snprintf(t, sizeof t, "%.3s %.3s", s.code, s.code + 3);
    lv_label_set_text(s_code, t);
    transferText(s, t, sizeof t);
    lv_label_set_text(s_transfer, t);
    lv_obj_t *l = lv_obj_get_child(s_button, 0);
    const char *face = s.wanted ? "Stop" : "Start";
    if (l != nullptr && strcmp(lv_label_get_text(l), face) != 0) lv_label_set_text(l, face);
}

static void toggle(void *)
{
    if (hb::web::status().wanted) hb::web::requestStop();
    else hb::web::requestStart();
    refresh(nullptr);
}

static void askNewCode(void *)
{
    lv_obj_t *body = hb::dialog::open("New code", 760, [](bool ok) {
        if (ok) {
            hb::web::newCode();
            hb::shell::toast("New code made");
        }
        webPage(nullptr);
    });
    hb::dialog::addInfo(body, "", "Browsers signed in now must enter the new code.");
}

void webPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Web access", 860, backToPanel);
    s_button = hb::dialog::addAction(body, "Server", "Start", toggle, nullptr);
    s_state = hb::dialog::addInfo(body, "Status", "");
    s_address = hb::dialog::addInfo(body, "Address", "");
    s_code = hb::dialog::addInfo(body, "Code", "");
    hb::dialog::addAction(body, "", "New code ...", askNewCode, nullptr);
    s_transfer = hb::dialog::addInfo(body, "Transfer", "");
    // Short lines: an info row does not wrap (the first draft was clipped).
    hb::dialog::addInfo(body, "", "Open the address in a browser on this network to upload,");
    hb::dialog::addInfo(body, "", "download and delete the files in Home. Runs until Stop;");
    hb::dialog::addInfo(body, "", "anyone with the code can change those files.");
    hb::dialog::hideButtons();
    lv_obj_add_event_cb(
        body,
        [](lv_event_t *) {
            s_button = s_state = s_address = s_code = s_transfer = nullptr;
        },
        LV_EVENT_DELETE, nullptr);
    refresh(nullptr);
    refreshWhileOpen(body, refresh, 400);
}

// ---- Web desk (docs/apps/web-apps.md): the whole screen, until Stop -----------------

static void (*s_enter)() = nullptr;
static void (*s_leave)() = nullptr;
static lv_obj_t *s_desk = nullptr;  // the mode's dialog body
static lv_obj_t *s_dAddress = nullptr, *s_dCode = nullptr, *s_dState = nullptr;
static lv_obj_t *s_dNet = nullptr, *s_dNetButton = nullptr;
static lv_timer_t *s_dTimer = nullptr;

void setDeskHooks(void (*enter)(), void (*leave)())
{
    s_enter = enter;
    s_leave = leave;
}

static void setText(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}

static void deskScreen();

static void deskRefresh(lv_timer_t *)
{
    const hb::web::Status s = hb::web::status();
    if (!s.wanted) {  // Stop, or it could not start
        lv_timer_delete(s_dTimer);
        s_dTimer = nullptr;
        if (s_desk != nullptr) hb::dialog::close(false);
        hb::shell::setTakeover(false);
        hb::net::setHotspot(false);
        if (s_leave != nullptr) s_leave();
        hb::shell::toast(s.state == hb::web::State::Failed ? s.lastError : "Web desk stopped");
        return;
    }
    if (s_desk == nullptr) deskScreen();  // another dialog took its place
    char t[112];
    const hb::net::Status n = hb::net::status();
    const bool own = n.state == hb::net::State::Hotspot;
    if (s.connected) snprintf(t, sizeof t, "http://%s/", s.ip);
    else snprintf(t, sizeof t, "Not connected to Wi-Fi - no address");
    setText(s_dAddress, t);
    if (own) snprintf(t, sizeof t, "Join %s, password %s", n.ssid, n.hotspotPassword);
    else if (s.connected) snprintf(t, sizeof t, "%s", n.ssid);
    else snprintf(t, sizeof t, "%s", n.lastError[0] ? n.lastError : hb::net::stateName(n.state));
    setText(s_dNet, t);
    if (lv_obj_t *l = lv_obj_get_child(s_dNetButton, 0)) setText(l, own ? "Back to the home Wi-Fi" : "Use the Tab5's own hotspot");
    snprintf(t, sizeof t, "%.3s %.3s", s.code, s.code + 3);
    setText(s_dCode, t);
    if (s.state != hb::web::State::Running || s.mode != hb::web::Mode::Desk) snprintf(t, sizeof t, "Starting ...");
    else if (s.uploading) transferText(s, t, sizeof t);
    else snprintf(t, sizeof t, "%s", s.signedIn ? "Signed in" : "Waiting for the code");
    setText(s_dState, t);
}

static void deskScreen()
{
    lv_obj_t *body = hb::dialog::open("Web desk", 860, nullptr);
    hb::dialog::setEscapable(false);
    hb::dialog::hideButtons();
    hb::dialog::setOpaque();
    // First: it has the focus.
    hb::dialog::addAction(body, "Server", "Stop", [](void *) { hb::web::requestStop(); }, nullptr);
    s_dAddress = hb::dialog::addInfo(body, "Address", "");
    s_dCode = hb::dialog::addInfo(body, "Code", "");
    s_dState = hb::dialog::addInfo(body, "Browser", "");
    s_dNet = hb::dialog::addInfo(body, "Network", "");
    s_dNetButton = hb::dialog::addAction(body, "", "Use the Tab5's own hotspot", [](void *) {
        hb::net::setHotspot(hb::net::status().state != hb::net::State::Hotspot);
    }, nullptr);
    hb::dialog::addInfo(body, "", "The Tab5 is used from the browser until Stop.");
    hb::dialog::addInfo(body, "", "Reminders and alarms still ring here.");
    hb::dialog::refit();
    s_desk = body;
    lv_obj_add_event_cb(body, [](lv_event_t *e) {
        if (s_desk == lv_event_get_target_obj(e)) s_desk = nullptr;
    }, LV_EVENT_DELETE, nullptr);
}

void openDesk()
{
    if (s_dTimer != nullptr) return;
    if (s_enter != nullptr) s_enter();
    hb::web::requestStart(hb::web::Mode::Desk);
    hb::shell::setTakeover(true);
    deskScreen();
    s_dTimer = lv_timer_create(deskRefresh, 400, nullptr);
    deskRefresh(nullptr);
}

void deskPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Web desk", 860, backToPanel);
    hb::dialog::addAction(body, "Web desk", "Start", [](void *) { openDesk(); }, nullptr);
    hb::dialog::addInfo(body, "", "Calendar, to-dos, notes, documents and sheets in a");
    hb::dialog::addInfo(body, "", "browser. The Tab5 shows only this until you press Stop.");
    hb::dialog::addInfo(body, "", "To move files only, use Web access.");
    hb::dialog::hideButtons();
}

}  // namespace hb::app::system
