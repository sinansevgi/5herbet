#include "hb_app_system.h"


#include <cstdio>
#include <ctime>

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "hb_board.h"
#include "hb_dialog.h"
#include "hb_icons.h"
#include "hb_input.h"
#include "hb_lock.h"
#include "hb_settings.h"
#include "hb_theme.h"
#include "hb_widgets.h"
#include "dashboard.h"
#include "pages.h"

namespace hb::app::system {

using hb::settings::Key;
using hb::theme::Font;
using namespace hb::keymap;

static const Entry *s_entries = nullptr;
static int s_entryCount = 0;
static lv_group_t *s_group = nullptr;
static lv_obj_t *s_list = nullptr;

void setEntries(const Entry *entries, int count)
{
    s_entries = entries;
    s_entryCount = count;
}


// ---- Settings pages (docs/apps/system.md) -------------------------------------

void backToPanel(bool) { openControlPanel(); }

static void screenPage(void *);

// Panel colour correction (DECISIONS 2026-10-17, 2026-10-18): the measured
// profile by default; tuned by eye against swatches of every style. "Raw"
// switches it off to compare.
static void applyCorrection(Key k, int32_t v)
{
    hb::settings::set(k, v);
    hb::theme::setCorrection(hb::shell::correctionFromSettings());
}

static void colourPage(void *);

static void resetCorrection(void *)
{
    const hb::palette::Correction m = hb::palette::kMeasured;
    hb::settings::set(Key::PanelOn, 1);
    hb::settings::set(Key::PanelGainR, m.r);
    hb::settings::set(Key::PanelGainG, m.g);
    hb::settings::set(Key::PanelGainB, m.b);
    hb::settings::set(Key::PanelGamma, m.gamma);
    hb::settings::set(Key::PanelSat, m.sat);
    hb::settings::set(Key::PanelLift, m.lift);
    hb::theme::setCorrection(hb::shell::correctionFromSettings());
    colourPage(nullptr);  // the sliders show the values again
}

static void colourPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Match the panel", 900, [](bool) { screenPage(nullptr); });
    static const char *const kOnOff[] = {"Raw (off)", "Corrected"};
    hb::dialog::addChoice(body, "Correction", kOnOff, 2, hb::settings::get(Key::PanelOn),
                          [](int32_t v) { applyCorrection(Key::PanelOn, v); });
    hb::dialog::addSlider(body, "Red", 0, 100, hb::settings::get(Key::PanelGainR),
                          [](int32_t v) { applyCorrection(Key::PanelGainR, v); }, 2);
    hb::dialog::addSlider(body, "Green", 0, 100, hb::settings::get(Key::PanelGainG),
                          [](int32_t v) { applyCorrection(Key::PanelGainG, v); }, 2);
    hb::dialog::addSlider(body, "Blue", 0, 100, hb::settings::get(Key::PanelGainB),
                          [](int32_t v) { applyCorrection(Key::PanelGainB, v); }, 2);
    hb::dialog::addSlider(body, "Gamma x100", 100, 200, hb::settings::get(Key::PanelGamma),
                          [](int32_t v) { applyCorrection(Key::PanelGamma, v); }, 5);
    hb::dialog::addSlider(body, "Saturation %", 50, 150, hb::settings::get(Key::PanelSat),
                          [](int32_t v) { applyCorrection(Key::PanelSat, v); }, 5);
    hb::dialog::addSlider(body, "Black lift", 0, 32, hb::settings::get(Key::PanelLift),
                          [](int32_t v) { applyCorrection(Key::PanelLift, v); }, 1);
    hb::dialog::addAction(body, "", "Reset to the measured profile", resetCorrection, nullptr);
    // One swatch per style the UI draws with (they follow the correction).
    lv_obj_t *row = lv_obj_create(body);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 90);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 10, 0);
    lv_style_t *styles[] = {hb::theme::field(), hb::theme::recessed(), hb::theme::raised(), hb::theme::selected(),
                            hb::theme::accent(), hb::theme::inkFill()};
    static const char *const kNames[] = {"Field", "Well", "Raised", "Select", "Accent", "Ink"};
    for (int i = 0; i < 6; ++i) {
        lv_obj_t *sw = lv_obj_create(row);
        lv_obj_remove_style_all(sw);
        lv_obj_add_style(sw, styles[i], 0);
        lv_obj_add_style(sw, hb::theme::rule(), 0);
        lv_obj_set_size(sw, 120, 80);
        lv_obj_t *l = lv_label_create(sw);
        lv_label_set_text(l, kNames[i]);
        lv_obj_set_style_text_font(l, hb::theme::font(Font::Fine), 0);
        lv_obj_center(l);
    }
    lv_obj_t *t = lv_label_create(body);
    lv_label_set_text(t, "Body text: The quick brown fox jumps over 0123456789");
    lv_obj_t *m = lv_label_create(body);
    lv_label_set_text(m, "Secondary text 0123456789");
    lv_obj_add_style(m, hb::theme::muted(), 0);
}

static void screenPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Screen", 760, backToPanel);
    hb::dialog::addSlider(body, "Brightness", 5, 100, hb::settings::get(Key::Brightness), [](int32_t v) {
        hb::settings::set(Key::Brightness, v);
        hb::shell::applyScreenSettings();
    });
    static const char *const kSleep[] = {"Never", "1 min", "2 min", "5 min", "10 min"};
    static const int32_t kSleepSec[] = {0, 60, 120, 300, 600};
    int sel = 2;
    for (int i = 0; i < 5; ++i)
        if (kSleepSec[i] == hb::settings::get(Key::SleepSeconds)) sel = i;
    hb::dialog::addChoice(body, "Switch off after", kSleep, 5, sel,
                          [](int32_t i) { hb::settings::set(Key::SleepSeconds, kSleepSec[i]); });
    // Bag lock (Ctrl+L): when the locked device powers itself off. The RTC
    // switches it back on for the next reminder (hb_power_plan.h).
    static const char *const kLockOff[] = {"Never", "At once", "5 min", "30 min", "2 h"};
    hb::dialog::addChoice(body, "Locked: power off", kLockOff, 5, hb::settings::get(Key::LockOff),
                          [](int32_t i) { hb::settings::set(Key::LockOff, i); });
    constexpr int kThemeCount = static_cast<int>(hb::theme::Theme::Count);
    static const char *themes[kThemeCount];
    for (int i = 0; i < kThemeCount; ++i) themes[i] = hb::palette::name(static_cast<hb::theme::Theme>(i));
    hb::dialog::addChoice(body, "Theme", themes, kThemeCount, hb::settings::get(Key::Theme), [](int32_t i) {
        hb::settings::set(Key::Theme, i);
        hb::theme::set(static_cast<hb::theme::Theme>(i));
    });
    hb::dialog::addAction(body, "Colour", "Match the panel ...", colourPage, nullptr);
    static const char *const kWake[] = {"Dashboard after 10 min", "Always the dashboard", "Where I was"};
    hb::dialog::addChoice(body, "Wake to", kWake, 3, hb::settings::get(Key::WakeDash),
                          [](int32_t i) { hb::settings::set(Key::WakeDash, i); });
    static const char *const kFaces[] = {"Analog", "Digital"};
    hb::dialog::addChoice(body, "Clock", kFaces, 2, hb::settings::get(Key::ClockFace), [](int32_t i) {
        hb::settings::set(Key::ClockFace, i);
        hb::shell::applyClockFace();
    });
}

static void soundPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Sound", 760, backToPanel);
    hb::dialog::addSlider(body, "Volume", 0, 100, hb::settings::get(Key::Volume),
                          [](int32_t v) { hb::settings::set(Key::Volume, v); });
    static const char *const kOnOff[] = {"Off", "On"};
    hb::dialog::addChoice(body, "Key click", kOnOff, 2, hb::settings::get(Key::KeyClick),
                          [](int32_t i) { hb::settings::set(Key::KeyClick, i); });
    hb::dialog::addChoice(body, "System sounds", kOnOff, 2, hb::settings::get(Key::SystemSounds),
                          [](int32_t i) { hb::settings::set(Key::SystemSounds, i); });
    hb::dialog::addInfo(body, "", "Sounds play from M4 on; settings are kept now.");
}

static void applyRepeat()
{
    hb::input::setRepeat((uint32_t)hb::settings::get(Key::RepeatDelayMs),
                         (uint32_t)hb::settings::get(Key::RepeatRateMs));
}

static void keyboardPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Keyboard", 760, backToPanel);
    hb::dialog::addInfo(body, "Tab5 Keyboard", hb::input::tab5KeyboardConnected() ? "connected" : "not connected");
    hb::dialog::addSlider(body, "Repeat delay (ms)", 250, 1000, hb::settings::get(Key::RepeatDelayMs),
                          [](int32_t v) {
                              hb::settings::set(Key::RepeatDelayMs, v);
                              applyRepeat();
                          }, 50);
    hb::dialog::addSlider(body, "Repeat every (ms)", 30, 200, hb::settings::get(Key::RepeatRateMs),
                          [](int32_t v) {
                              hb::settings::set(Key::RepeatRateMs, v);
                              applyRepeat();
                          }, 10);
}

static void aboutPage(void *)
{
    lv_obj_t *body = hb::dialog::open("About", 760, backToPanel);
    hb::dialog::addInfo(body, "Firmware", esp_app_get_description()->version);
    hb::dialog::addInfo(body, "Device", "M5Stack Tab5 - ESP32-P4 v1.3, ST7121");
    char buf[64];
    snprintf(buf, sizeof(buf), "%u KB free, %u KB largest",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
    hb::dialog::addInfo(body, "Internal memory", buf);
    snprintf(buf, sizeof(buf), "%u KB free", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    hb::dialog::addInfo(body, "PSRAM", buf);
    float v = 0, mA = 0;
    if (hb::board::readPower(&v, &mA) == ESP_OK) {
        snprintf(buf, sizeof(buf), "%.2f V, %+.0f mA", v, mA);
        hb::dialog::addInfo(body, "Battery", buf);
    }
    hb::dialog::addInfo(body, "Settings", hb::settings::persistent() ? "saved in NVS" : "NOT saved (NVS unavailable)");
}

static void lockPage(void *)
{
    lv_obj_t *body = hb::dialog::open("Lock", 760, backToPanel);
    static const char *const kOnOff[] = {"Off", "On"};
    hb::dialog::addChoice(body, "PIN lock", kOnOff, 2, hb::lock::enabled() ? 1 : 0, [](int32_t on) {
        // Opening the PIN dialog from inside this field's own event would
        // delete the field mid-event: defer it.
        lv_async_call(
            [](void *p) {
                auto after = [](bool) { openControlPanel(); };
                if (p != nullptr) hb::lock::choosePin(after);
                else hb::lock::disableWithPin(after);
            },
            on ? (void *)1 : nullptr);
    });
    hb::dialog::addInfo(body, "", "Asks on wake. No encryption: the card stays readable on a PC.");
    hb::dialog::addInfo(body, "", "Ctrl+L locks keys and screen in every app; Ctrl+U twice unlocks, then the PIN is asked.");
}

// ---- Control panel: an icon grid in a framed dialog (Psion screenshot 3) -------

void openControlPanel()
{
    lv_obj_t *body = hb::dialog::open("Control panel", 860);
    lv_obj_t *grid = hb::widgets::gridCreate(body, hb::dialog::group(), 4, 190, 140);
    hb::widgets::gridAdd(grid, LV_SYMBOL_IMAGE, "Screen", screenPage, nullptr);
    hb::widgets::gridAdd(grid, LV_SYMBOL_VOLUME_MAX, "Sound", soundPage, nullptr);
    hb::widgets::gridAdd(grid, LV_SYMBOL_KEYBOARD, "Keyboard", keyboardPage, nullptr);
    hb::widgets::gridAdd(grid, HB_ICON_TIME, "Time & date", timePage, nullptr);
    hb::widgets::gridAdd(grid, LV_SYMBOL_WIFI, "Wi-Fi", wifiPage, nullptr);
    hb::widgets::gridAdd(grid, LV_SYMBOL_UPLOAD, "Web access", webPage, nullptr);
    hb::widgets::gridAdd(grid, LV_SYMBOL_DRIVE, "Web desk", deskPage, nullptr);
    hb::widgets::gridAdd(grid, HB_ICON_INTERNATIONAL, "International", internationalPage, nullptr);
    hb::widgets::gridAdd(grid, HB_ICON_AGENDA, "Dashboard", [](void *) { dash::customise(backToPanel); }, nullptr);
    hb::widgets::gridAdd(grid, LV_SYMBOL_LIST, "App bar", [](void *) { hb::shell::openAppBarPage(backToPanel); },
                         nullptr);
    hb::widgets::gridAdd(grid, LV_SYMBOL_SD_CARD, "Storage", storagePage, nullptr);
    hb::widgets::gridAdd(grid, LV_SYMBOL_EYE_CLOSE, "Lock", lockPage, nullptr);
    hb::widgets::gridAdd(grid, LV_SYMBOL_SETTINGS, "About", aboutPage, nullptr);
    hb::dialog::hideButtons();
}

// ---- Files: the Files app (M7) ------------------------------------------------------

static void filesPage() { hb::shell::switchToApp("files"); }

// The generated list (all apps' menus and the global keys), as Alt+H shows it.
static void shortcutsPage() { hb::shell::openShortcuts(); }


// ---- Documents (root view) --------------------------------------------------------

static void openEntry(void *ud) { hb::shell::switchToApp(static_cast<const char *>(ud)); }

static lv_obj_t *s_docs = nullptr;  // Documents: a view pushed over the dashboard

static void showDocuments()
{
    dash::hide();
    lv_obj_remove_flag(s_docs, LV_OBJ_FLAG_HIDDEN);
    hb::shell::setViewTitle("Documents");
}

static void showDashboard()
{
    lv_obj_add_flag(s_docs, LV_OBJ_FLAG_HIDDEN);
    hb::shell::setViewTitle("Dashboard");
    dash::show();
}

static void create(lv_obj_t *content)
{
    s_group = lv_group_create();
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    dash::create(content);
    s_docs = lv_obj_create(content);
    lv_obj_remove_style_all(s_docs);
    lv_obj_set_size(s_docs, LV_PCT(100), LV_PCT(100));
    lv_obj_add_style(s_docs, hb::theme::field(), 0);
    content = s_docs;

    // The vertical "Documents" tab (Psion screenshot 2): a strip at the left
    // edge with the word turned 90°.
    lv_obj_t *strip = lv_obj_create(content);
    lv_obj_remove_style_all(strip);
    lv_obj_add_style(strip, hb::theme::selected(), 0);
    lv_obj_set_pos(strip, 0, 0);
    lv_obj_set_size(strip, 44, hb::shell::kContentH);
    lv_obj_remove_flag(strip, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *tab = lv_label_create(strip);
    lv_label_set_text(tab, "Documents");
    lv_obj_set_style_text_font(tab, hb::theme::font(Font::BodyBold), 0);
    lv_obj_update_layout(tab);
    lv_obj_set_style_transform_pivot_x(tab, 0, 0);
    lv_obj_set_style_transform_pivot_y(tab, 0, 0);
    lv_obj_set_style_transform_rotation(tab, -900, 0);  // reads bottom-to-top
    lv_obj_set_pos(tab, 10, hb::shell::kContentH / 2 + lv_obj_get_width(tab) / 2);

    lv_obj_t *area = lv_obj_create(content);
    lv_obj_remove_style_all(area);
    lv_obj_set_pos(area, 56, 0);
    lv_obj_set_size(area, hb::shell::kContentW - 56, hb::shell::kContentH);
    s_list = hb::widgets::listCreate(area, s_group, 2);
    lv_obj_update_layout(s_list);
    for (int i = 0; i < s_entryCount; ++i) {
        hb::widgets::listAddRow(s_list, s_entries[i].symbol, s_entries[i].name, s_entries[i].detail, nullptr,
                                openEntry, (void *)s_entries[i].id);
    }
    hb::widgets::listAddRow(s_list, LV_SYMBOL_DRIVE, "Files", "the SD card", nullptr,
                            [](void *) { filesPage(); }, nullptr);
    applyRepeat();
    lv_obj_add_flag(s_docs, LV_OBJ_FLAG_HIDDEN);  // the dashboard is the root view
}

static bool docsShown() { return s_docs != nullptr && !lv_obj_has_flag(s_docs, LV_OBJ_FLAG_HIDDEN); }

// The dashboard every time System comes to the front (and after a long
// sleep — the shell switches here).
static void onShow() { showDashboard(); }
static void onHide() { dash::hide(); }

static bool onKey(const hb::input::KeyEvent &ev)
{
    if (ev.key.mods != 0) return false;
    if (docsShown()) {
        if (ev.key.code == hb::keymap::kKeyEsc) {
            showDashboard();
            return true;
        }
        return false;  // the Documents list (its LVGL group)
    }
    if (ev.key.code == hb::keymap::kKeyEsc) return true;  // the root: Esc does nothing
    return dash::key(ev.key.code);
}

static lv_group_t *group() { return s_group; }
static void onZoom(int level) { hb::widgets::listSetZoom(s_list, level); }

static const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_LIST, "Documents", showDocuments, "Ctrl+D"},
    {LV_SYMBOL_SETTINGS, "Control", openControlPanel, "Ctrl+P"},
    {LV_SYMBOL_EDIT, "New note", [] {
         showDashboard();
         dash::newNote();
     }, "Ctrl+N"},
    {LV_SYMBOL_POWER, "Power", dash::askPowerOff, "Ctrl+O"},
};

static const hb::shell::MenuItem kFile[] = {
    {"New note", "Ctrl+N", 'n', kCtrl, [] {
         showDashboard();
         dash::newNote();
     }},
    {"Delete note", "Ctrl+X", 'x', kCtrl, dash::deleteFocusedNote},
    {"Documents", "Ctrl+D", 'd', kCtrl, showDocuments},
    {"Browse files...", "Ctrl+B", 'b', kCtrl, filesPage},
};
static const hb::shell::MenuItem kView[] = {
    {"Dashboard widgets...", "Ctrl+E", 'e', kCtrl, [] {
         showDashboard();
         dash::customise(nullptr);
     }},
    {"Toolbar on/off", "Ctrl+T", 0, 0, [] { hb::shell::setToolbarVisible(!hb::shell::toolbarVisible()); }},
    {"Zoom in", "Ctrl++", 0, 0, nullptr},
    {"Zoom out", "Ctrl+-", 0, 0, nullptr},
};
static const hb::shell::MenuItem kTools2[] = {
    {"Control panel...", "Ctrl+P", 'p', kCtrl, openControlPanel},
    {"Web access...", "Ctrl+W", 'w', kCtrl, [] { webPage(nullptr); }},  // docs/apps/web.md
    {"Web desk...", "Ctrl+R", 'r', kCtrl, [] { deskPage(nullptr); }},    // docs/apps/web-apps.md
    {"Lock keys and screen", "Ctrl+L", 0, 0, hb::shell::bagLock},  // the shell handles the key, in every app
    {"Sleep", "Ctrl+S", 's', kCtrl, hb::shell::sleepNow},
    {"Power off...", "Ctrl+O", 'o', kCtrl, dash::askPowerOff},
};
static const hb::shell::MenuItem kHelp[] = {
    {"Keyboard shortcuts...", "Ctrl+H", 'h', kCtrl, shortcutsPage},
};
static const hb::shell::Menu kMenus[] = {
    {"File", kFile, 4},
    {"View", kView, 4},
    {"Tools", kTools2, 6},
    {"Help", kHelp, 1},
};

static const hb::shell::App kApp = {
    "system", "System", LV_SYMBOL_HOME, kTools, 4, kMenus, 4, create, onShow, onHide, onKey, group, onZoom,
};

const hb::shell::App *app() { return &kApp; }

}  // namespace hb::app::system
