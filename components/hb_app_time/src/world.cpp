// Time: the World view — Home and City panels, the map, facts, pinned clocks,
// the city finder (docs/apps/time.md "World").

#include <cmath>
#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "hb_clock.h"
#include "hb_dialog.h"
#include "hb_geo.h"
#include "hb_keymap.h"
#include "time_ui.h"

namespace hb::app::time {

using namespace hb::keymap;
using namespace hb::time;

constexpr int kPanelW = 360, kMapX = 368, kMapY = 8;

// What the once-a-second tick updates.
struct Clock {
    lv_obj_t *time = nullptr, *date = nullptr, *sun = nullptr;
    Tz tz;
    double lat = 0, lon = 0;
    bool place = false;  // lat/lon known
};
static Clock s_panels[2];          // Home, City
static Clock s_pins[kMaxPinned];   // the pinned clocks (time label only)
static int s_lastMinute = -1;
static lv_obj_t *s_canvas = nullptr;
static uint16_t *s_mapBuf = nullptr;  // PSRAM, 720 x 360 RGB565
static int s_mapMinute = -1;
static uint32_t s_mapGeneration = 0;

static Tz tzOf(const Zone &z)
{
    Tz tz;
    parseTz(z.posix, &tz);
    return tz;
}

const City *homeCity()
{
    if (const City *c = cityBySlug(g.world.home)) {
        // Only while it still is the home zone (International may have changed it).
        if (std::strcmp(cityZone(*c).iana, homeZone().iana) == 0) return c;
    }
    return cityForZone(homeZone().iana);
}

const City *chosenCity()
{
    if (const City *c = cityBySlug(g.world.city)) return c;
    if (g.world.pinnedCount > 0)
        if (const City *c = cityBySlug(g.world.pinned[0])) return c;
    const City *home = homeCity();
    return cityBySlug(home != nullptr && std::strcmp(home->slug, "london-gb") == 0 ? "new-york-us" : "london-gb");
}

// ---- changing the choices --------------------------------------------------------------------

static void setCity(const City *c)
{
    if (c == nullptr) return;
    if (!scheduleEditTimers(
            [](TimeState &s, int64_t, const LocalDate &, void *p) {
                copyUtf8(s.world.city, sizeof s.world.city, static_cast<const City *>(p)->slug);
                s.dirty = true;
            },
            (void *)c))
        hb::shell::toast("Not saved - time/state.json is read-only");
    else
        requestRebuild();
}

static void setHome(const City *c)
{
    if (c == nullptr) return;
    setHomeZone(cityZone(*c).iana);  // the device's zone, as International sets it
    scheduleEditTimers(
        [](TimeState &s, int64_t, const LocalDate &, void *p) {
            copyUtf8(s.world.home, sizeof s.world.home, static_cast<const City *>(p)->slug);
            s.dirty = true;
        },
        (void *)c);
    char msg[96];
    snprintf(msg, sizeof msg, "Home is now %s (%s)", c->name, cityZone(*c).iana);
    hb::shell::toast(msg);
    requestRebuild();
}

void pinCity()
{
    const City *c = chosenCity();
    if (c == nullptr) return;
    bool pinned = false;
    for (int i = 0; i < g.world.pinnedCount; ++i) pinned |= std::strcmp(g.world.pinned[i], c->slug) == 0;
    if (!pinned && g.world.pinnedCount == kMaxPinned) {
        hb::shell::toast("Four clocks are pinned - unpin one first");
        return;
    }
    scheduleEditTimers([](TimeState &s, int64_t, const LocalDate &, void *p) { worldPin(s, static_cast<const City *>(p)->slug); },
                       (void *)c);
    hb::shell::toast(pinned ? "Unpinned" : "Pinned");
    requestRebuild();
}

void swapCities()
{
    const City *home = homeCity(), *city = chosenCity();
    if (home == nullptr || city == nullptr) return;
    setHome(city);
    setCity(home);
}

// ---- the map ---------------------------------------------------------------------------------

// Land in a 50 % dither; night darkens both: ocean 25 %, land 75 % (PROJECT.md
// §5.3: texture by dithering, two theme colours only).
static void renderMap(int64_t now)
{
    if (s_mapBuf == nullptr) return;
    const uint16_t ink = lv_color_to_u16(hb::theme::color(hb::theme::Role::Ink));
    const uint16_t bg = lv_color_to_u16(hb::theme::color(hb::theme::Role::Bg));
    double slat, slon;
    subsolarPoint(now, &slat, &slon);
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    const double sd = std::sin(slat * kDeg), cd = std::cos(slat * kDeg);
    const double horizon = std::sin(-0.833 * kDeg);
    static float cosH[kMapW];
    for (int x = 0; x < kMapW; ++x) cosH[x] = (float)std::cos((mapLon(x) - slon) * kDeg);
    for (int y = 0; y < kMapH; ++y) {
        const double lat = mapLat(y) * kDeg;
        const float a = (float)(std::sin(lat) * sd), b = (float)(std::cos(lat) * cd);
        uint16_t *row = s_mapBuf + (size_t)y * kMapW;
        for (int x = 0; x < kMapW; ++x) {
            const bool night = a + b * cosH[x] < (float)horizon;
            const bool land = landAt(x, y);
            bool dot;
            if (land) dot = night ? !((x & 1) && (y & 1)) : ((x + y) & 1) == 0;
            else dot = night && !(x & 1) && !(y & 1);
            row[x] = dot ? ink : bg;
        }
    }
    s_mapGeneration = hb::theme::generation();
    if (s_canvas != nullptr) lv_obj_invalidate(s_canvas);
}

static void marker(lv_obj_t *parent, const City *c, int size, bool square)
{
    if (c == nullptr) return;
    lv_obj_t *m = plainBox(parent);
    lv_obj_set_size(m, size, size);
    lv_obj_add_style(m, hb::theme::inkFill(), 0);
    lv_obj_set_style_border_width(m, size >= 12 ? 3 : 2, 0);
    lv_obj_set_style_border_color(m, hb::theme::color(hb::theme::Role::Bg), 0);
    if (!square) lv_obj_set_style_radius(m, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_pos(m, kMapX + mapX(c->lon()) - size / 2, kMapY + mapY(c->lat()) - size / 2);
    lv_obj_remove_flag(m, LV_OBJ_FLAG_CLICKABLE);
}

static void mapClicked(lv_event_t *e)
{
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const double lon = mapLon((int)(p.x - a.x1)), lat = mapLat((int)(p.y - a.y1));
    setCity(&nearestCity(lat, lon));
}

// ---- panels ----------------------------------------------------------------------------------

static void localNow(const Tz &tz, int64_t now, LocalDate *d, WallMinutes *m)
{
    const int64_t l = now + tzOffset(tz, now);
    const int64_t days = l >= 0 ? l / 86400 : (l - 86399) / 86400;
    *d = LocalDate::fromDays(days);
    *m = (WallMinutes)((l - days * 86400) / 60);
}

static void updateClock(Clock &c, int64_t now)
{
    LocalDate d;
    WallMinutes m;
    localNow(c.tz, now, &d, &m);
    char buf[64];
    fmtTime(buf, sizeof buf, m);
    if (c.time != nullptr) lv_label_set_text(c.time, buf);
    if (c.date != nullptr) {
        static const char *const kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        snprintf(buf, sizeof buf, "%s %d %s", dayName(weekday(d)), d.day, kMonths[d.month - 1]);
        lv_label_set_text(c.date, buf);
    }
    if (c.sun != nullptr && c.place) {
        const SunTimes s = sunTimes(d, c.lat, c.lon, tzOffset(c.tz, now));
        if (s.kind == SunTimes::Kind::PolarDay) {
            lv_label_set_text(c.sun, "Sun: no sunset today");
        } else if (s.kind == SunTimes::Kind::PolarNight) {
            lv_label_set_text(c.sun, "Sun: no sunrise today");
        } else {
            LocalDate dd;
            WallMinutes rise, set;
            localNow(c.tz, s.riseUtc, &dd, &rise);
            localNow(c.tz, s.setUtc, &dd, &set);
            char r[16], st[16];
            fmtTime(r, sizeof r, rise);
            fmtTime(st, sizeof st, set);
            snprintf(buf, sizeof buf, "Sunrise %s   Sunset %s", r, st);
            lv_label_set_text(c.sun, buf);
        }
    }
}

static void panel(lv_obj_t *parent, int y, int h, const char *title, const City *c, const Zone &zone, Kind kind,
                  Clock &clk)
{
    lv_obj_t *p = plainBox(parent);
    lv_obj_set_pos(p, 8, y);
    lv_obj_set_size(p, kPanelW - 8, h);
    lv_obj_add_style(p, hb::theme::rule(), 0);
    lv_obj_set_style_radius(p, 6, 0);

    lv_obj_t *head = plainBox(p);
    lv_obj_set_pos(head, 2, 2);  // inside the panel's frame
    lv_obj_set_size(head, kPanelW - 14, 38);  // clear of the frame and its rounded corners
    lv_obj_add_style(head, hb::theme::recessed(), 0);
    lv_obj_t *t = label(head, title, Font::BodyBold);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, 12, 0);

    clk = Clock{};
    clk.tz = tzOf(zone);
    if (kind == kHome) {
        SavedGpsFix fix{};
        const bool haveFix = g_hereSource != nullptr && g_hereSource(&fix);
        clk.place = resolveHomeSunPlace(haveFix, fix, g.now, c != nullptr, c != nullptr ? c->lat() : 0.0,
                                        c != nullptr ? c->lon() : 0.0, &clk.lat, &clk.lon);
    } else if (c != nullptr) {
        clk.lat = c->lat();
        clk.lon = c->lon();
        clk.place = true;
    }
    lv_obj_t *dial = hb::widgets::clockCreate(p, 104);
    hb::widgets::clockSetZone(dial, zone.posix);
    lv_obj_set_pos(dial, kPanelW - 8 - 104 - 10, 46);
    clk.time = label(p, "", Font::Hero);
    lv_obj_set_pos(clk.time, 14, 50);
    clk.date = label(p, "", Font::Body);
    lv_obj_set_pos(clk.date, 16, 110);
    clk.sun = label(p, "", Font::Fine, true);
    lv_obj_set_pos(clk.sun, 16, 154);  // below the dial
    updateClock(clk, g.now);

    // The framed city box: Enter (or a tap) opens the finder.
    lv_obj_t *box = plainBox(p);
    lv_obj_set_pos(box, 12, h - 112);
    lv_obj_set_size(box, kPanelW - 32, 96);
    lv_obj_add_style(box, hb::theme::rule(), 0);
    lv_obj_set_style_pad_all(box, 10, 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *name = label(box, c != nullptr ? c->name : zone.city, Font::Title);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_set_width(name, kPanelW - 56);
    label(box, c != nullptr ? c->country : zone.iana, Font::Body, true);
    g_focus->add(box, kind);
}

void buildWorld(lv_obj_t *parent)
{
    const int h = lv_obj_get_content_height(g.root);
    const City *home = homeCity(), *city = chosenCity();
    const Zone &homeZ = home != nullptr ? cityZone(*home) : homeZone();
    const Zone &cityZ = city != nullptr ? cityZone(*city) : homeZone();
    const int ph = (h - 24) / 2;
    panel(parent, 8, ph, "Home", home, homeZ, kHome, s_panels[0]);
    panel(parent, 16 + ph, ph, "City", city, cityZ, kCity, s_panels[1]);

    // The map, its markers, its focus frame.
    if (s_mapBuf == nullptr)
        s_mapBuf = static_cast<uint16_t *>(heap_caps_malloc((size_t)kMapW * kMapH * 2, MALLOC_CAP_SPIRAM));
    s_canvas = lv_canvas_create(parent);
    if (s_mapBuf != nullptr) lv_canvas_set_buffer(s_canvas, s_mapBuf, kMapW, kMapH, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(s_canvas, kMapX, kMapY);
    lv_obj_set_style_outline_color(s_canvas, hb::theme::color(hb::theme::Role::Ink), 0);
    lv_obj_set_style_outline_width(s_canvas, 4, LV_STATE_CHECKED);
    lv_obj_set_style_outline_pad(s_canvas, 2, 0);
    lv_obj_add_event_cb(s_canvas, mapClicked, LV_EVENT_CLICKED, nullptr);
    g_focus->add(s_canvas, kMap);
    lv_obj_add_event_cb(s_canvas, [](lv_event_t *) { s_canvas = nullptr; }, LV_EVENT_DELETE, nullptr);
    const int minute = (int)(g.now / 60);
    if (minute != s_mapMinute || s_mapGeneration != hb::theme::generation()) {
        renderMap(g.now);
        s_mapMinute = minute;
    }
    for (int i = 0; i < g.world.pinnedCount; ++i) marker(parent, cityBySlug(g.world.pinned[i]), 8, false);
    marker(parent, city, 14, true);
    marker(parent, home, 14, false);

    // Facts under the map: dialling code, offset, distance.
    lv_obj_t *facts = plainBox(parent);
    lv_obj_set_pos(facts, kMapX, kMapY + kMapH + 8);
    lv_obj_set_size(facts, kMapW, 44);
    lv_obj_add_style(facts, hb::theme::rule(), 0);
    lv_obj_set_style_border_side(facts, LV_BORDER_SIDE_BOTTOM, 0);
    char buf[64];
    snprintf(buf, sizeof buf, "Dial +%s", city != nullptr ? city->dial : "-");
    lv_obj_t *dial = label(facts, buf, Font::BodyBold);
    lv_obj_align(dial, LV_ALIGN_LEFT_MID, 8, 0);
    fmtOffset(buf, sizeof buf, tzOffset(s_panels[1].tz, g.now) - tzOffset(s_panels[0].tz, g.now));
    lv_obj_t *off = label(facts, buf, Font::BodyBold);
    lv_obj_align(off, LV_ALIGN_CENTER, -40, 0);
    if (home != nullptr && city != nullptr) {
        const long km = std::lround(distanceKm(home->lat(), home->lon(), city->lat(), city->lon()));
        if (km >= 1000) snprintf(buf, sizeof buf, "Distance %ld,%03ld km", km / 1000, km % 1000);
        else snprintf(buf, sizeof buf, "Distance %ld km", km);
    } else {
        snprintf(buf, sizeof buf, "Distance -");
    }
    lv_obj_t *dist = label(facts, buf, Font::BodyBold);
    lv_obj_align(dist, LV_ALIGN_RIGHT_MID, -8, 0);

    // Pinned clocks.
    const int py = kMapY + kMapH + 60, pw = kMapW / kMaxPinned;
    if (g.world.pinnedCount == 0) {
        lv_obj_t *hint = label(parent, "Ctrl+P pins the City here - up to four clocks.", Font::Body, true);
        lv_obj_set_pos(hint, kMapX + 8, py + 20);
    }
    for (int i = 0; i < g.world.pinnedCount; ++i) {
        const City *c = cityBySlug(g.world.pinned[i]);
        lv_obj_t *cell = plainBox(parent);
        lv_obj_set_pos(cell, kMapX + i * pw, py);
        lv_obj_set_size(cell, pw - 8, h - py - 8);
        lv_obj_set_style_pad_all(cell, 8, 0);
        lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
        label(cell, c != nullptr ? c->name : g.world.pinned[i], Font::BodyBold);
        s_pins[i] = Clock{};
        s_pins[i].tz = c != nullptr ? tzOf(cityZone(*c)) : g.home;
        s_pins[i].time = label(cell, "", Font::Heading);
        fmtOffset(buf, sizeof buf, tzOffset(s_pins[i].tz, g.now) - tzOffset(s_panels[0].tz, g.now));
        label(cell, buf, Font::Body, true);
        updateClock(s_pins[i], g.now);
        g_focus->add(cell, kPin, i);
    }
    for (int i = g.world.pinnedCount; i < kMaxPinned; ++i) s_pins[i] = Clock{};
    s_lastMinute = minute;
}

void worldTick()
{
    const int64_t now = nowMs() / 1000;
    const int minute = (int)(now / 60);
    if (minute == s_lastMinute && s_mapGeneration == hb::theme::generation()) return;
    s_lastMinute = minute;
    const City *home = homeCity();
    SavedGpsFix fix{};
    const bool haveFix = g_hereSource != nullptr && g_hereSource(&fix);
    s_panels[0].place = resolveHomeSunPlace(haveFix, fix, now, home != nullptr, home != nullptr ? home->lat() : 0.0,
                                            home != nullptr ? home->lon() : 0.0, &s_panels[0].lat, &s_panels[0].lon);
    for (Clock &c : s_panels) updateClock(c, now);
    for (Clock &c : s_pins)
        if (c.time != nullptr) updateClock(c, now);
    if (minute != s_mapMinute || s_mapGeneration != hb::theme::generation()) {
        renderMap(now);  // the terminator moves: once a minute, only the map
        s_mapMinute = minute;
    }
}

// The nearest city in a direction on the map (arrows on the focused map).
static void moveCity(int dx, int dy)
{
    const City *from = chosenCity();
    if (from == nullptr) return;
    const int fx = mapX(from->lon()), fy = mapY(from->lat());
    const City *best = nullptr;
    long bestD = 0;
    for (int i = 0; i < kCityCount; ++i) {
        const City &c = kCities[i];
        const int ex = mapX(c.lon()) - fx, ey = mapY(c.lat()) - fy;
        const int along = ex * dx + ey * dy, across = ex * dy - ey * dx;
        if (along <= 0 || std::abs(across) > along) continue;  // a 90-degree cone
        const long d = (long)ex * ex + (long)ey * ey;
        if (best == nullptr || d < bestD) {
            best = &c;
            bestD = d;
        }
    }
    if (best != nullptr) setCity(best);
}

// Arrows step between the stops; on the focused map they move the City to
// the nearest city that way instead (Tab and Esc leave the map).
bool worldKey(uint32_t code)
{
    const hb::focus::Item *it = g_focus->focused();
    const bool onMap = it != nullptr && it->kind == kMap;
    int dx = 0, dy = 0;
    switch (code) {
        case kKeyEnter: g_focus->activateCurrent(); return true;
        case kKeyNext: g_focus->step(1); return true;
        case kKeyPrev: g_focus->step(-1); return true;
        case kKeyEsc:
            if (onMap) g_focus->focus(g_focus->find(kCity));
            return true;
        case kKeyRight: dx = 1; break;
        case kKeyLeft: dx = -1; break;
        case kKeyDown: dy = 1; break;
        case kKeyUp: dy = -1; break;
        default: break;
    }
    if (dx != 0 || dy != 0) {
        if (onMap) moveCity(dx, dy);
        else g_focus->step(dx + dy > 0 ? 1 : -1);
        return true;
    }
    if ((code >= 'a' && code <= 'z') || (code >= 'A' && code <= 'Z')) {  // type to search
        openFinder(it != nullptr && it->kind == kHome, code);
        return true;
    }
    return false;
}

// ---- the finder -------------------------------------------------------------------------------

static char s_query[32];
static bool s_asHome = false;
static lv_obj_t *s_results = nullptr;
static const City *s_found[24];
static size_t s_foundCount = 0;

static void choose(const City *c)
{
    hb::dialog::close(false);
    if (s_asHome) setHome(c);
    else setCity(c);
}

static void refreshResults()
{
    if (s_results == nullptr) return;
    lv_obj_clean(s_results);
    s_foundCount = searchCities(s_query, s_found, sizeof s_found / sizeof s_found[0]);
    const int32_t homeOff = tzOffset(g.home, g.now);
    for (size_t i = 0; i < s_foundCount; ++i) {
        const City *c = s_found[i];
        char off[16];
        fmtOffset(off, sizeof off, tzOffset(tzOf(cityZone(*c)), g.now) - homeOff);
        hb::widgets::listAddRow(s_results, nullptr, c->name, c->country, off,
                                [](void *p) { lv_async_call([](void *q) { choose(static_cast<const City *>(q)); }, p); },
                                (void *)c);
    }
}

void openFinder(bool asHome, uint32_t firstChar)
{
    s_asHome = asHome;
    s_query[0] = '\0';
    if (firstChar >= 32 && firstChar < 127) {
        s_query[0] = (char)firstChar;
        s_query[1] = '\0';
    }
    lv_obj_t *body = hb::dialog::open(asHome ? "Set home city" : "Find a city", 820, [](bool ok) {
        // Enter in the search field: the first result.
        if (ok && s_foundCount > 0) {
            const City *c = s_found[0];
            if (s_asHome) setHome(c);
            else setCity(c);
        }
    });
    lv_obj_t *field = hb::dialog::addText(body, "City", s_query, sizeof s_query, false, refreshResults);
    s_results = hb::widgets::listCreate(body, hb::dialog::group(), 1);
    lv_obj_set_height(s_results, 330);
    lv_obj_add_event_cb(s_results, [](lv_event_t *) { s_results = nullptr; }, LV_EVENT_DELETE, nullptr);
    refreshResults();
    if (!asHome) {
        hb::dialog::addButton("[Ctrl+O] Set as Home", [](void *) {
            if (s_foundCount > 0) {
                s_asHome = true;
                choose(s_found[0]);
            }
        }, nullptr);
        hb::dialog::setKeyHandler([](uint32_t c, uint8_t m) {
            if (m != kCtrl || c != 'o' || s_foundCount == 0) return false;
            s_asHome = true;
            lv_async_call([](void *) { choose(s_found[0]); }, nullptr);
            return true;
        });
    }
    hb::dialog::focus(field);
    if (lv_obj_t *ta = field) lv_textarea_set_cursor_pos(ta, LV_TEXTAREA_CURSOR_LAST);
}

}  // namespace hb::app::time
