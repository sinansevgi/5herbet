// Control-panel pages for M4: Wi-Fi, International, Time & date
// (docs/apps/system.md). Apps never touch hardware: everything goes through
// hb_net (service) and hb_time (domain).

#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "hb_cities.h"
#include "hb_clock.h"
#include "hb_dialog.h"
#include "hb_geo.h"
#include "hb_net.h"
#include "hb_settings.h"
#include "hb_shell.h"
#include "hb_widgets.h"
#include "hb_tz.h"
#include "hb_zone_convert.h"
#include "pages.h"

namespace hb::app::system {

using namespace hb::time;

// A page's live fields refresh once a second from an LVGL timer that dies
// with the page (the timer is deleted when the dialog body is).
lv_timer_t *refreshWhileOpen(lv_obj_t *body, lv_timer_cb_t cb, uint32_t periodMs)
{
    lv_timer_t *t = lv_timer_create(cb, periodMs, nullptr);
    lv_obj_add_event_cb(
        body, [](lv_event_t *e) { lv_timer_delete(static_cast<lv_timer_t *>(lv_event_get_user_data(e))); },
        LV_EVENT_DELETE, t);
    return t;
}

// ---- Wi-Fi ---------------------------------------------------------------------

static lv_obj_t *s_wifiStatus = nullptr;
static lv_obj_t *s_wifiDetail = nullptr;

static void wifiStatusText(char *status, size_t sn, char *detail, size_t dn)
{
    const hb::net::Status s = hb::net::status();
    detail[0] = '\0';
    switch (s.state) {
    case hb::net::State::Connected:
        snprintf(status, sn, "Connected to %s", s.ssid);
        snprintf(detail, dn, "%s, %d dBm%s", s.ip, s.rssi, s.ntpSynced ? ", time from NTP" : "");
        break;
    case hb::net::State::Connecting: snprintf(status, sn, "Joining %s ...", s.ssid); break;
    case hb::net::State::Idle:
        snprintf(status, sn, "%s", s.scanning ? "Looking for networks ..." : "Not connected");
        snprintf(detail, dn, "%s", s.lastError);
        break;
    default: snprintf(status, sn, "%s", hb::net::stateName(s.state)); break;
    }
}

static void wifiRefresh(lv_timer_t *)
{
    char st[64], de[64];
    wifiStatusText(st, sizeof(st), de, sizeof(de));
    if (s_wifiStatus) lv_label_set_text(s_wifiStatus, st);
    if (s_wifiDetail) lv_label_set_text(s_wifiDetail, de);
}

static void networksPage(void *);
static void savedPage(void *);
static void backToWifi(bool) { wifiPage(nullptr); }

void wifiPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Wi-Fi", 860, backToPanel);
    const hb::net::Status s = hb::net::status();
    static const char *const kOnOff[] = {"Off", "On"};
    hb::dialog::addChoice(body, "Wi-Fi", kOnOff, 2, s.state == hb::net::State::Off ? 0 : 1,
                          [](int32_t on) { hb::net::setEnabled(on != 0); });
    char st[64], de[64];
    wifiStatusText(st, sizeof(st), de, sizeof(de));
    s_wifiStatus = hb::dialog::addInfo(body, "Status", st);
    s_wifiDetail = hb::dialog::addInfo(body, "", de);
    hb::dialog::addAction(body, "Networks", "Scan and join ...", networksPage, nullptr);

    char saved[64];
    switch (s.list) {
    case hb::net::ListState::NoCard: snprintf(saved, sizeof(saved), "No card - only the last network is kept"); break;
    case hb::net::ListState::Refused: snprintf(saved, sizeof(saved), "%d (file from newer firmware: read-only)", s.saved); break;
    default: snprintf(saved, sizeof(saved), "%d on the card", s.saved); break;
    }
    hb::dialog::addInfo(body, "Saved networks", saved);
    if (s.saved > 0) hb::dialog::addAction(body, "", "Forget a network ...", savedPage, nullptr);

    static const char *const kAntenna[] = {"Internal", "External"};
    hb::dialog::addChoice(body, "Antenna", kAntenna, 2, hb::settings::get(hb::settings::Key::AntennaExt),
                          [](int32_t ext) { hb::net::setExternalAntenna(ext != 0); });
    char chip[48];
    snprintf(chip, sizeof(chip), "ESP32-C6, esp-hosted %s", s.chip[0] ? s.chip : "?");
    hb::dialog::addInfo(body, "Wi-Fi chip", chip);

    lv_obj_add_event_cb(
        body,
        [](lv_event_t *) {
            s_wifiStatus = nullptr;
            s_wifiDetail = nullptr;
        },
        LV_EVENT_DELETE, nullptr);
    refreshWhileOpen(body, wifiRefresh);
}

// Networks in range: tap one to join it.

static hb::net::ScanEntry s_seen[24];
static int s_seenCount = 0;
static lv_obj_t *s_netList = nullptr;
static lv_obj_t *s_netNote = nullptr;
static bool s_wasScanning = false;
static char s_joinSsid[33];
static char s_joinPassword[65];

static void joinDone(bool ok)
{
    if (ok && s_joinPassword[0] != '\0') {
        hb::net::requestJoin(s_joinSsid, s_joinPassword);
        hb::shell::toast("Joining ...");
    }
    s_joinPassword[0] = '\0';  // never kept in the UI
    wifiPage(nullptr);
}

static void joinRow(void *p)
{
    const hb::net::ScanEntry &e = s_seen[(intptr_t)p];
    if (e.saved) {
        hb::net::requestJoinSaved(e.ssid);
    } else if (!e.secured) {
        hb::net::requestJoin(e.ssid, "");
    } else {
        snprintf(s_joinSsid, sizeof(s_joinSsid), "%s", e.ssid);
        s_joinPassword[0] = '\0';
        char title[64];
        snprintf(title, sizeof(title), "Join %s", e.ssid);
        lv_obj_t *body = hb::dialog::open(title, 760, joinDone);
        hb::dialog::addText(body, "Password", s_joinPassword, sizeof(s_joinPassword), true);
        return;
    }
    hb::shell::toast("Joining ...");
    wifiPage(nullptr);
}

// The note row takes no space when there is nothing to say.
static void setNote(const char *text)
{
    lv_obj_t *row = lv_obj_get_parent(s_netNote);
    if (text == nullptr) {
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_label_set_text(s_netNote, text);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_HIDDEN);
}

static void fillNetworks()
{
    lv_obj_clean(s_netList);
    s_seenCount = hb::net::scanResults(s_seen, 24);
    for (int i = 0; i < s_seenCount && i < 8; ++i) {
        char meta[16];
        snprintf(meta, sizeof(meta), "%d dBm", s_seen[i].rssi);
        hb::widgets::listAddRow(s_netList, LV_SYMBOL_WIFI, s_seen[i].ssid,
                                s_seen[i].saved ? "saved" : s_seen[i].secured ? "password" : "open", meta, joinRow,
                                (void *)(intptr_t)i);
    }
    setNote(s_seenCount ? nullptr : "No networks found.");
    // Keyboard focus on the strongest network, not on "Scan again".
    if (lv_obj_get_child_count(s_netList) > 0) lv_group_focus_obj(lv_obj_get_child(s_netList, 0));
}

static void networksRefresh(lv_timer_t *)
{
    const bool scanning = hb::net::status().scanning;
    if (s_wasScanning && !scanning) fillNetworks();
    if (scanning && !s_wasScanning && s_seenCount == 0) setNote("Looking for networks ...");
    s_wasScanning = scanning;
}

static void networksPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Networks", 860, backToWifi);
    hb::dialog::hideButtons();
    s_netNote = hb::dialog::addInfo(body, "", "");
    s_netList = hb::widgets::listCreate(body, hb::dialog::group(), 1);
    lv_obj_set_height(s_netList, 330);  // scrolls; the dialog must fit above the app bar
    hb::dialog::addAction(body, "", "Scan again", [](void *) { hb::net::requestScan(); }, nullptr);
    fillNetworks();
    s_wasScanning = false;
    hb::net::requestScan();
    lv_obj_add_event_cb(
        body,
        [](lv_event_t *) {
            s_netList = nullptr;
            s_netNote = nullptr;
        },
        LV_EVENT_DELETE, nullptr);
    refreshWhileOpen(body, networksRefresh);
}

// Saved networks: tap one to forget it (after a confirmation).

static char s_saved[16][33];
static char s_forget[33];

static void forgetDone(bool ok)
{
    if (ok) {
        hb::net::requestForget(s_forget);
        hb::shell::toast("Forgotten");
    }
    wifiPage(nullptr);
}

static void savedPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Forget a network", 760, backToWifi);
    hb::dialog::hideButtons();
    lv_obj_t *list = hb::widgets::listCreate(body, hb::dialog::group(), 1);
    lv_obj_set_height(list, 380);
    const int n = hb::net::savedSsids(s_saved, 16);
    for (int i = 0; i < n; ++i) {
        hb::widgets::listAddRow(list, LV_SYMBOL_WIFI, s_saved[i], "", "", [](void *p) {
            snprintf(s_forget, sizeof(s_forget), "%s", s_saved[(intptr_t)p]);
            lv_obj_t *b = hb::dialog::open("Forget network?", 640, forgetDone);
            hb::dialog::addInfo(b, "", s_forget);
            hb::dialog::addInfo(b, "", "Its password is removed from the card.");
        }, (void *)(intptr_t)i);
    }
}

// ---- International -------------------------------------------------------------

// tzdata's regions (the full zone list, DECISIONS 2026-10-18).
static const char *const kRegions[] = {"UTC",     "Europe",   "Africa",  "Asia",       "Americas",
                                       "Pacific", "Australia", "Atlantic", "Indian",    "Antarctica"};
static void backToInternational(bool) { internationalPage(nullptr); }

static void offsetText(char *buf, size_t n, int32_t off);

static void citiesPage(void *p)
{
    const char *region = kRegions[(intptr_t)p];
    char title[48];
    snprintf(title, sizeof(title), "Home zone - %s", region);
    lv_obj_t *body = hb::dialog::open(title, 1000, backToInternational);
    hb::dialog::hideButtons();
    lv_obj_t *list = hb::widgets::listCreate(body, hb::dialog::group(), 3);
    lv_obj_set_height(list, 400);
    const time_t now = ::time(nullptr);
    for (int i = 0; i < kZoneCount; ++i) {
        if (strcmp(kZones[i].region, region) != 0) continue;
        const bool home = &kZones[i] == &homeZone();
        hb::time::Tz tz;
        char off[16] = {};
        if (hb::time::parseTz(kZones[i].posix, &tz)) offsetText(off, sizeof off, hb::time::tzOffset(tz, now));
        hb::widgets::listAddRow(list, home ? LV_SYMBOL_OK : nullptr, kZones[i].city, off, nullptr, [](void *z) {
            setHomeZone(kZones[(intptr_t)z].iana);
            internationalPage(nullptr);
        }, (void *)(intptr_t)i);
    }
}

static void regionsPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Home zone", 760, backToInternational);
    hb::dialog::hideButtons();
    lv_obj_t *list = hb::widgets::listCreate(body, hb::dialog::group(), 2);
    lv_obj_set_height(list, 400);
    for (int i = 0; i < (int)(sizeof(kRegions) / sizeof(kRegions[0])); ++i) {
        const bool home = strcmp(homeZone().region, kRegions[i]) == 0;
        hb::widgets::listAddRow(list, home ? LV_SYMBOL_OK : nullptr, kRegions[i], "", "", citiesPage,
                                (void *)(intptr_t)i);
    }
}

static void offsetText(char *buf, size_t n, int32_t off)
{
    const char sign = off < 0 ? '-' : '+';
    if (off < 0) off = -off;
    if (off % 3600) snprintf(buf, n, "UTC%c%d:%02d", sign, (int)(off / 3600), (int)(off % 3600 / 60));
    else snprintf(buf, n, "UTC%c%d", sign, (int)(off / 3600));
}

void internationalPage(void *)
{
    lv_obj_t *body = hb::dialog::open("International", 860, backToPanel);
    const time_t now = ::time(nullptr);
    char zone[64], off[16];
    offsetText(off, sizeof(off), homeOffset(now));
    snprintf(zone, sizeof(zone), "%s (%s)", homeZone().city, off);
    hb::dialog::addAction(body, "Home zone", zone, regionsPage, nullptr);

    static const char *const kClock[] = {"24-hour", "12-hour"};
    hb::dialog::addChoice(body, "Clock", kClock, 2, clock24h() ? 0 : 1,
                          [](int32_t i) { hb::settings::set(hb::settings::Key::Clock24h, i == 0 ? 1 : 0); });
    // The date order shown with today's date, so the choice is concrete.
    static char kDates[3][16];
    static const char *const kDatePtrs[] = {kDates[0], kDates[1], kDates[2]};
    struct tm l;
    localtime_r(&now, &l);
    for (int i = 0; i < 3; ++i)
        formatDate(kDates[i], sizeof(kDates[i]), l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, static_cast<DateOrder>(i));
    hb::dialog::addChoice(body, "Date", kDatePtrs, 3, (int)dateOrder(),
                          [](int32_t i) { hb::settings::set(hb::settings::Key::DateOrder, i); });
    static const char *const kWeek[] = {"Monday", "Sunday", "Saturday"};
    hb::dialog::addChoice(body, "Week starts on", kWeek, 3, (int)weekStart(),
                          [](int32_t i) { hb::settings::set(hb::settings::Key::WeekStart, i); });
    static const char *const kDecimal[] = {"12.5", "12,5"};
    hb::dialog::addChoice(body, "Decimals (Sheet)", kDecimal, 2, (int)hb::settings::get(hb::settings::Key::DecimalComma),
                          [](int32_t i) { hb::settings::set(hb::settings::Key::DecimalComma, i); });
}

// ---- Time & date -----------------------------------------------------------------

static lv_obj_t *s_tLocal = nullptr, *s_tUtc = nullptr, *s_tSource = nullptr;

static void timeTexts(char *local, char *utc, char *source, size_t n)
{
    static const char *const kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    const time_t now = ::time(nullptr);
    struct tm l, u;
    localtime_r(&now, &l);
    gmtime_r(&now, &u);
    char d[16], t[16];
    formatDate(d, sizeof(d), l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, dateOrder());
    formatTime(t, sizeof(t), l.tm_hour, l.tm_min, clock24h());
    snprintf(local, n, "%s %s  %s", kDays[l.tm_wday], d, t);
    snprintf(utc, n, "%02d:%02d", u.tm_hour, u.tm_min);
    const Source s = clockSource();
    if (!trusted(s)) {
        snprintf(source, n, "not set - set it by hand or join a network");
        return;
    }
    const int64_t ago = (int64_t)now - clockLastSetUtc();
    if (ago < 120) snprintf(source, n, "%s, just now", sourceName(s));
    else if (ago < 7200) snprintf(source, n, "%s, %d min ago", sourceName(s), (int)(ago / 60));
    else snprintf(source, n, "%s, %d h ago", sourceName(s), (int)(ago / 3600));
}

static void timeRefresh(lv_timer_t *)
{
    char a[64], b[64], c[64];
    timeTexts(a, b, c, sizeof(a));
    if (s_tLocal) lv_label_set_text(s_tLocal, a);
    if (s_tUtc) lv_label_set_text(s_tUtc, b);
    if (s_tSource) lv_label_set_text(s_tSource, c);
}

static char s_setDate[16], s_setTime[16];

static bool parseSetTime(int *y, int *mo, int *d, int *h, int *mi)
{
    int a = 0, b = 0, c = 0;
    if (sscanf(s_setDate, "%d%*[./-]%d%*[./-]%d", &a, &b, &c) != 3) return false;
    *d = a; *mo = b; *y = c;  // D.M.Y unless the order says otherwise
    switch (dateOrder()) {
    case DateOrder::DMY: break;
    case DateOrder::MDY: *mo = a; *d = b; *y = c; break;
    case DateOrder::YMD: *y = a; *mo = b; *d = c; break;
    }
    if (sscanf(s_setTime, "%d:%d", h, mi) != 2) return false;
    if (*mo < 1 || *mo > 12 || *d < 1 || *d > 31 || *h < 0 || *h > 23 || *mi < 0 || *mi > 59) return false;
    int ry, rm, rd;  // 31.02. must not become 03.03.
    civilFromDays(daysFromCivil(*y, *mo, *d), &ry, &rm, &rd);
    return ry == *y && rm == *mo && rd == *d;
}

static void setTimeDone(bool ok)
{
    if (ok) {
        int y = 0, mo = 0, d = 0, h = 0, mi = 0;
        if (!parseSetTime(&y, &mo, &d, &h, &mi)) {
            hb::shell::toast("Not a date and time");
        } else if (!clockSet(Source::User, homeLocalToUtc(y, mo, d, h, mi, 0))) {
            hb::shell::toast("Earlier than this firmware - not set");
        } else {
            hb::shell::toast("Clock set");
        }
    }
    timePage(nullptr);
}

static void setTimePage(void *)
{
    const time_t now = ::time(nullptr);
    struct tm l;
    localtime_r(&now, &l);
    formatDate(s_setDate, sizeof(s_setDate), l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, dateOrder());
    snprintf(s_setTime, sizeof(s_setTime), "%02d:%02d", l.tm_hour, l.tm_min);
    lv_obj_t *body = hb::dialog::open("Set time", 760, setTimeDone);
    static const char *const kHint[] = {"Date (D.M.Y)", "Date (M/D/Y)", "Date (Y-M-D)"};
    hb::dialog::addText(body, kHint[(int)dateOrder()], s_setDate, sizeof(s_setDate), false);
    hb::dialog::addText(body, "Time (24 h)", s_setTime, sizeof(s_setTime), false);
    char zone[64];
    snprintf(zone, sizeof(zone), "In %s. A network time replaces it.", homeZone().city);
    hb::dialog::addInfo(body, "", zone);
}

void timePage(void *)
{
    lv_obj_t *body = hb::dialog::open("Time & date", 860, backToPanel);
    char a[64], b[64], c[64];
    timeTexts(a, b, c, sizeof(a));
    s_tLocal = hb::dialog::addInfo(body, "Local", a);
    s_tUtc = hb::dialog::addInfo(body, "UTC", b);
    hb::dialog::addInfo(body, "Home zone", homeZone().iana);
    s_tSource = hb::dialog::addInfo(body, "Clock from", c);
    hb::dialog::addAction(body, "", "Set time ...", setTimePage, nullptr);
    hb::dialog::addAction(body, "", "Sync from network now", [](void *) {
        if (hb::net::status().state == hb::net::State::Connected) {
            hb::net::requestSyncTime();
            hb::shell::toast("Asking the network ...");
        } else {
            hb::shell::toast("Not connected");
        }
    }, nullptr);
    lv_obj_add_event_cb(
        body,
        [](lv_event_t *) {
            s_tLocal = s_tUtc = s_tSource = nullptr;
        },
        LV_EVENT_DELETE, nullptr);
    refreshWhileOpen(body, timeRefresh);
}

}  // namespace hb::app::system
