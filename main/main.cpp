// 5herbet — bootstrap and wiring only (docs/PROJECT.md §4.1, boot order §4.4).

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "hb_alerts.h"
#include "hb_agenda_query.h"
#include "hb_app_agenda.h"
#include "hb_app_books.h"
#include "hb_app_calc.h"
#include "hb_app_files.h"
#include "hb_app_habits.h"
#include "hb_app_irc.h"
#include "hb_app_pictures.h"
#include "hb_app_feeds.h"
#include "hb_app_listen.h"
#include "hb_app_record.h"
#include "hb_app_sheet.h"
#include "hb_app_ssh.h"
#include "hb_app_time.h"
#include "hb_app_word.h"
#include "hb_app_system.h"
#include "hb_audio.h"
#include "hb_board.h"
#include "hb_clock.h"
#include "hb_console.h"
#include "hb_icons.h"
#include "hb_input.h"
#include "hb_palette.h"
#include "hb_theme.h"
#include "hb_json.h"
#include "hb_keymap.h"
#include "hb_net.h"
#include "hb_schedule_store.h"
#include "hb_settings.h"
#include "hb_shell.h"
#include "hb_store.h"
#include "hb_usb.h"
#include "hb_web.h"
#include "hb_web_apps.h"
#include "dev_testimg.h"
#include "dev_fetch.h"
#include "dev_feeds.h"
#include "hb_feeds_store.h"
#include "dev_put.h"
#include "dev_ssh.h"
#include "home_wiring.h"
#include "hb_open.h"
#include "power_wiring.h"
#include "schedule_wiring.h"
#include "storage_wiring.h"
#include "sysreport.h"

static const char *TAG = "5herbet";

namespace wiring {
// The dashboard's Headlines widget reads Feeds' newest unread (no app
// includes another: the two Headline types are copied here).
static int headlines(hb::app::system::Headline *out, int max, size_t *unread)
{
    hb::app::feeds::Headline h[hb::app::feeds::kMaxHeadlines];
    const int n = hb::app::feeds::headlines(h, max, unread);
    for (int i = 0; i < n; ++i) {
        snprintf(out[i].title, sizeof out[i].title, "%.95s", h[i].title);
        snprintf(out[i].feed, sizeof out[i].feed, "%.47s", h[i].feed);
        out[i].dateUtc = h[i].dateUtc;
    }
    return n;
}
}  // namespace wiring

// Documents lists the apps until the dashboard (DECISIONS 2026-10-17).
static const hb::app::system::Entry kEntries[] = {
    {HB_ICON_AGENDA, "Agenda", "the diary and its lists", "agenda"},
    {HB_ICON_TIME, "Time", "world clock, alarms", "time"},
    {HB_ICON_WORD, "Word", "documents and files", "word"},
    {HB_ICON_HABITS, "Habits", "daily habits", "habits"},
    {HB_ICON_FEEDS, "Feeds", "news", "feeds"},
    {HB_ICON_LISTEN, "Listen", "music", "listen"},
};

// `pattern`: a full-screen colour test chart in RAW sRGB (no panel correction),
// for photographing next to tools/colour-chart.py's PNG. Layout: 6 rows of 120
// px — grey ramp (16), R G B C M Y W K, red / green / blue ramps (8), then the
// Backlit theme's 12 design colours. `pattern corr` runs every colour through
// the current panel correction. Tap or `pattern off` to close.
static lv_obj_t *s_chart = nullptr;

static void chartClose()
{
    if (s_chart != nullptr) lv_obj_delete(s_chart);
    s_chart = nullptr;
}

static void cmdPattern(const char *args)
{
    chartClose();
    if (strcmp(args, "off") == 0) return;
    static const uint32_t kPrim[8] = {0xFF0000, 0x00FF00, 0x0000FF, 0x00FFFF, 0xFF00FF, 0xFFFF00, 0xFFFFFF, 0x000000};
    uint32_t rows[6][16] = {};
    int counts[6] = {16, 8, 8, 8, 8, 12};
    for (int i = 0; i < 16; ++i) rows[0][i] = (uint32_t)(i * 17) * 0x010101;
    for (int i = 0; i < 8; ++i) {
        const uint32_t v = (uint32_t)(i * 255 / 7);
        rows[1][i] = kPrim[i];
        rows[2][i] = v << 16;
        rows[3][i] = v << 8;
        rows[4][i] = v;
    }
    const bool corr = strcmp(args, "corr") == 0;
    const auto &pal = hb::palette::get(hb::palette::Theme::Backlit);
    for (int i = 0; i < 12; ++i) rows[5][i] = pal.rgb[i];
    if (corr)
        for (auto &row : rows)
            for (auto &c : row) c = hb::palette::correct(c, hb::theme::correction());
    s_chart = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_chart);
    lv_obj_set_size(s_chart, 1280, 720);
    lv_obj_add_flag(s_chart, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_chart, [](lv_event_t *) { lv_async_call([](void *) { chartClose(); }, nullptr); },
                        LV_EVENT_CLICKED, nullptr);
    for (int r = 0; r < 6; ++r) {
        for (int i = 0; i < counts[r]; ++i) {
            const int x0 = 1280 * i / counts[r], x1 = 1280 * (i + 1) / counts[r];
            lv_obj_t *o = lv_obj_create(s_chart);
            lv_obj_remove_style_all(o);
            lv_obj_set_pos(o, x0, r * 120);
            lv_obj_set_size(o, x1 - x0, 120);
            lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(o, lv_color_hex(rows[r][i]), 0);
        }
    }
    ESP_LOGI(TAG, "pattern: raw chart shown (tap to close)");
}

// `key <code> [mods]`: inject a key press + release (scripted UI checks).
// Codes are hb_keymap's (Unicode or LV_KEY_*); mods 1 = Ctrl, 4 = Alt.
// `play <path> [ms]`, `play pause|resume|stop|status`, `play seek <±ms>`:
// the audio stream, for checks (docs/apps/listen.md).
static void cmdPlay(const char *args)
{
    char a[160] = {};
    long n = 0;
    if (sscanf(args, "seek %ld", &n) == 1) {
        hb::audio::seekBy((int32_t)n);
    } else if (strcmp(args, "pause") == 0) {
        hb::audio::pause(true);
    } else if (strcmp(args, "resume") == 0) {
        hb::audio::pause(false);
    } else if (strcmp(args, "stop") == 0) {
        hb::audio::stop();
    } else if (strcmp(args, "status") != 0 && sscanf(args, "%159s %ld", a, &n) >= 1) {
        const esp_err_t err = hb::audio::play(a, (uint32_t)(n < 0 ? 0 : n), 60);
        if (err != ESP_OK) ESP_LOGE(TAG, "play %s: %s", a, esp_err_to_name(err));
    }
    const hb::audio::PlayStatus st = hb::audio::playStatus();
    ESP_LOGI(TAG, "play: state %d pos %u / %u ms%s%s%s %s", (int)st.state, (unsigned)st.posMs, (unsigned)st.lenMs,
             st.loading ? " loading" : "", st.ended ? " ended" : "", st.failed ? " failed" : "", st.path);
}

static void cmdKey(const char *args)
{
    unsigned code = 0, mods = 0;
    if (sscanf(args, "%u %u", &code, &mods) < 1) return;
    hb::input::KeyEvent ev;
    ev.key.code = code;
    ev.key.mods = (uint8_t)mods;
    ev.source = hb::input::Source::Injected;
    ev.pressed = true;
    hb::input::post(ev);
    ev.pressed = false;
    hb::input::post(ev);
}

// `touch tap|dbl|long X Y`, `touch drag X1 Y1 X2 Y2 [ms]`: a scripted touch
// in screen coordinates, read by the touch device in place of the controller.
// For checks only.
static void cmdTouch(const char *args)
{
    char what[8] = {};
    int x = 0, y = 0, x2 = 0, y2 = 0, ms = 400;
    const int n = sscanf(args, "%7s %d %d %d %d %d", what, &x, &y, &x2, &y2, &ms);
    if (n < 3) {
        ESP_LOGW(TAG, "touch: tap|dbl|long X Y, or drag X1 Y1 X2 Y2 [ms]");
        return;
    }
    using S = hb::board::TouchStep;
    const int16_t sx = (int16_t)x, sy = (int16_t)y;
    if (strcmp(what, "tap") == 0) {
        const S s[] = {{sx, sy, true, 80}, {sx, sy, false, 50}};
        hb::board::injectTouch(s, 2);
    } else if (strcmp(what, "dbl") == 0) {
        const S s[] = {{sx, sy, true, 70}, {sx, sy, false, 90}, {sx, sy, true, 70}, {sx, sy, false, 50}};
        hb::board::injectTouch(s, 4);
    } else if (strcmp(what, "long") == 0) {
        const S s[] = {{sx, sy, true, 900}, {sx, sy, false, 50}};
        hb::board::injectTouch(s, 2);
    } else if (strcmp(what, "drag") == 0 && n >= 5) {
        constexpr int kMoves = 20;
        S s[kMoves + 3];
        s[0] = {sx, sy, true, 60};
        for (int i = 1; i <= kMoves; ++i)
            s[i] = {(int16_t)(x + (x2 - x) * i / kMoves), (int16_t)(y + (y2 - y) * i / kMoves), true,
                    (uint16_t)(ms / kMoves)};
        s[kMoves + 1] = {(int16_t)x2, (int16_t)y2, true, 60};
        s[kMoves + 2] = {(int16_t)x2, (int16_t)y2, false, 50};
        hb::board::injectTouch(s, kMoves + 3);
    } else {
        ESP_LOGW(TAG, "touch: unknown gesture '%s'", what);
    }
}

// `mic [gain dB] [tone]`: 500 ms of each TDM slot's level, at that input
// gain; with `tone`, while the speaker plays 1 kHz (which slot is the
// speaker's reference, which are the mics). For checks only.
static void cmdMic(const char *args)
{
    float gain = -1;
    char word[8] = {};
    sscanf(args, "%f %7s", &gain, word);
    if (gain >= 0) hb::board::setMicGain(gain);
    if (strcmp(word, "tone") == 0)
        xTaskCreate([](void *) {
            hb::board::playTestTone(40);
            hb::board::playTestTone(40);
            hb::board::playTestTone(40);
            vTaskDelete(nullptr);
        }, "tone", 4096, nullptr, 5, nullptr);
    hb::board::logMicLevel();
}

// `type <text>`: injects the text as key presses (\\n = Enter, \\t = Tab),
// one character per 25 ms LVGL timer tick: commands run on the LVGL task, so
// sleeping here would stall the very UI being typed into. For checks only.
static char s_typeBuf[1024];
static size_t s_typeHead = 0, s_typeLen = 0;
static lv_timer_t *s_typeTimer = nullptr;

static void typeTick(lv_timer_t *t)
{
    if (s_typeHead >= s_typeLen) {
        s_typeHead = s_typeLen = 0;
        lv_timer_pause(t);
        return;
    }
    uint32_t code = (unsigned char)s_typeBuf[s_typeHead++];
    if (code == '\\' && s_typeHead < s_typeLen &&
        (s_typeBuf[s_typeHead] == 'n' || s_typeBuf[s_typeHead] == 't')) {
        code = s_typeBuf[s_typeHead++] == 'n' ? 10 : 9;
    }
    hb::input::KeyEvent ev;
    ev.key.code = code;
    ev.source = hb::input::Source::Injected;
    ev.pressed = true;
    hb::input::post(ev);
    ev.pressed = false;
    hb::input::post(ev);
}

static void cmdType(const char *args)
{
    const size_t n = strlen(args);
    if (s_typeLen + n > sizeof s_typeBuf) {
        ESP_LOGW(TAG, "type: buffer full");
        return;
    }
    memcpy(s_typeBuf + s_typeLen, args, n);
    s_typeLen += n;
    if (s_typeTimer == nullptr) s_typeTimer = lv_timer_create(typeTick, 25, nullptr);
    lv_timer_resume(s_typeTimer);
}

// `wifi`: status and the last scan. `wifi scan`, `wifi join <ssid> [password]`,
// `wifi forget <ssid>`, `wifi on|off`, `wifi ntp`. For checks only.
static void cmdWifi(const char *args)
{
    char a[33] = {}, b[65] = {};
    const int n = sscanf(args, "join %32s %64s", a, b);
    if (n >= 1) {
        hb::net::requestJoin(a, n == 2 ? b : "");
    } else if (sscanf(args, "forget %32s", a) == 1) {
        hb::net::requestForget(a);
    } else if (strncmp(args, "scan", 4) == 0) {
        hb::net::requestScan();
    } else if (strcmp(args, "on") == 0 || strcmp(args, "off") == 0) {
        hb::net::setEnabled(args[1] == 'n');
    } else if (strcmp(args, "ntp") == 0) {
        hb::net::requestSyncTime();
    }
    const hb::net::Status s = hb::net::status();
    ESP_LOGI(TAG, "wifi: %s, ssid \"%s\" ip %s rssi %d, chip %s, saved %d, list %d, ntp %d, error \"%s\"",
             hb::net::stateName(s.state), s.ssid, s.ip, s.rssi, s.chip, s.saved, (int)s.list, (int)s.ntpSynced,
             s.lastError);
    hb::net::ScanEntry scan[24];
    const int k = hb::net::scanResults(scan, 24);
    for (int i = 0; i < k; ++i)
        ESP_LOGI(TAG, "  %4d dBm %s%s %s", scan[i].rssi, scan[i].secured ? "L" : " ", scan[i].saved ? "S" : " ",
                 scan[i].ssid);
}

// `clock`: source, UTC and local time. `clock set <utc>` offers a time as
// set by hand; `clock zone <IANA>` changes the home zone. For checks only.
static void cmdClock(const char *args)
{
    using namespace hb::time;
    char iana[64];
    long long utc = 0;
    if (sscanf(args, "set %lld", &utc) == 1) {
        clockSet(Source::User, utc);
    } else if (sscanf(args, "zone %63s", iana) == 1) {
        setHomeZone(iana);
    }
    const time_t now = time(nullptr);
    struct tm l;
    localtime_r(&now, &l);
    char date[16], hm[16];
    formatDate(date, sizeof(date), l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, dateOrder());
    formatTime(hm, sizeof(hm), l.tm_hour, l.tm_min, clock24h());
    int64_t rtc = 0;
    const esp_err_t rtcErr = hb::board::rtcRead(&rtc);
    ESP_LOGI(TAG, "clock: source %s, UTC %lld, local %s %s (%s), RTC %s %lld", sourceName(clockSource()),
             (long long)now, date, hm, homeZone().iana, rtcErr == ESP_OK ? "ok" : esp_err_to_name(rtcErr),
             (long long)rtc);
}

extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "5herbet M6 — agenda, time, dashboard");
    hb::sysreport::logChip();

    hb::json::initPsram();  // before any parse (LESSONS E28)
    hb::settings::init();   // 1. settings first (PROJECT.md §4.4)

    if (hb::board::initBus() == ESP_OK) {  // 2. board
        hb::board::logI2cScan();
        hb::board::logPower();
        hb::time::clockInit();  // 1/5. zone, then the RTC as a clock source
        wiring::powerBoot();    // switched on by the RTC alarm? then it starts locked
        if (hb::board::initDisplay() == ESP_OK && hb::input::start(hb::board::display()) == ESP_OK) {
            hb::app::system::setEntries(kEntries, sizeof(kEntries) / sizeof(kEntries[0]));
            // The bar (DECISIONS 2026-10-17): System first, Extras last, the
            // pinned apps between (default Agenda, Time, Word, Files);
            // the rest in Extras, in this order.
            hb::shell::setSystemApp(hb::app::system::app());
            hb::shell::registerApp(hb::app::agenda::app());
            hb::shell::registerApp(hb::app::time::app());
            hb::shell::registerApp(hb::app::word::app());
            hb::shell::registerApp(hb::app::files::app());
            hb::shell::registerApp(hb::app::habits::app());
            hb::shell::registerApp(hb::app::pictures::app());
            hb::shell::registerApp(hb::app::feeds::app());
            hb::shell::registerApp(hb::app::books::app());
            hb::shell::registerApp(hb::app::listen::app());
            hb::shell::registerApp(hb::app::calc::app());
            hb::shell::registerApp(hb::app::sheet::app());
            hb::shell::registerApp(hb::app::record::app());
            hb::shell::registerApp(hb::app::ssh::app());
            hb::shell::registerApp(hb::app::irc::app());
            // WEB while Web access runs (the device is open on the network).
            hb::shell::setStatusMark([]() -> const char * {
                const char *web = hb::web::statusMark();
                return web != nullptr ? web : "";
            });
            // Web desk: Word saves and closes its document, Sheet reads its file again after.
            hb::app::system::setDeskHooks([] { hb::app::word::releasePath(hb::store::kHome); },
                                          hb::app::sheet::reloadIfChanged);
            // The device boots and wakes to System's dashboard (PROJECT.md
            // §13 #8, docs/apps/dashboard.md).
            hb::app::word::init();
            // Who opens which file (hb_open.h). The first
            // of a type is its default.
            static const char *const kSheetTypes[] = {"csv"};  // before Word: Sheet is a .csv's default
            hb::open::registerHandler({"sheet", "Open in Sheet", kSheetTypes, 1, hb::app::sheet::openPath,
                                       hb::app::sheet::releasePath});
            static const char *const kWordTypes[] = {
                "md", "markdown", "txt", "text", "log", "c", "h", "cpp", "hpp", "cc", "ino", "py", "js", "ts",
                "json", "sh", "bash", "ini", "toml", "conf", "cfg", "yml", "yaml", "csv", "xml", "html", "css"};
            hb::open::registerHandler({"word", "Open in Word", kWordTypes,
                                       (int)(sizeof kWordTypes / sizeof kWordTypes[0]),
                                       [](const char *path, bool ro) { hb::app::word::openPath(path, ro); },
                                       hb::app::word::releasePath});
            // After Word: a .xml opens in Word, and Open with... offers Feeds.
            static const char *const kOpmlTypes[] = {"opml", "xml"};
            hb::open::registerHandler({"feeds", "Import into Feeds", kOpmlTypes, 2, hb::app::feeds::importPath,
                                       nullptr});
            static const char *const kPictureTypes[] = {"jpg", "jpeg", "png", "gif", "bmp"};
            hb::open::registerHandler({"pictures", "Open in Pictures", kPictureTypes,
                                       (int)(sizeof kPictureTypes / sizeof kPictureTypes[0]),
                                       hb::app::pictures::openPath, hb::app::pictures::releasePath});
            static const char *const kSoundTypes[] = {"wav"};
            hb::open::registerHandler({"record", "Play in Record", kSoundTypes, 1, hb::app::record::openPath,
                                       hb::app::record::releasePath});
            static const char *const kBookTypes[] = {"epub"};
            hb::open::registerHandler({"books", "Read in Books", kBookTypes, 1, hb::app::books::openPath,
                                       hb::app::books::releasePath});
            hb::app::books::setJournal(hb::app::word::journalAppend);  // a quoted passage
            // Memos and Agenda items (DECISIONS 2026-12-20): Record attaches to
            // today's entries / to-dos; an Agenda item records and plays its own.
            hb::app::record::setAttachLinks({
                hb::app::word::journalAppend,
                [](hb::app::record::AttachItem *out, int max) {
                    struct Ctx {
                        hb::app::record::AttachItem *out;
                        int max, n;
                    } c{out, max, 0};
                    hb::time::scheduleRead(
                        [](const hb::time::Books &b, void *p) {
                            auto *c = static_cast<Ctx *>(p);
                            hb::time::Rows rows;
                            hb::time::queryDays(b.entries, b.todos, b.today, b.today, b.home, b.homeZone, &rows);
                            for (const hb::time::AgendaRow &r : rows) {
                                if (c->n >= c->max) break;
                                if (r.kind == hb::time::AgendaRow::Kind::Todo && r.done) continue;
                                bool seen = false;  // an entry over midnight shows twice
                                for (int k = 0; k < c->n; ++k) seen |= strcmp(c->out[k].id, r.id) == 0;
                                if (seen) continue;
                                hb::app::record::AttachItem &it = c->out[c->n++];
                                snprintf(it.id, sizeof it.id, "%s", r.id);
                                snprintf(it.title, sizeof it.title, "%s", r.title);
                                if (r.kind == hb::time::AgendaRow::Kind::Todo) snprintf(it.when, sizeof it.when, "To-do");
                                else if (r.allDay || r.startLocal < 0) snprintf(it.when, sizeof it.when, "All day");
                                else snprintf(it.when, sizeof it.when, "%02d:%02d", (int)(r.startLocal / 60) % 24, (int)(r.startLocal % 60));
                            }
                        },
                        &c);
                    return c.n;
                },
                hb::time::scheduleAttachFile,
            });
            hb::app::agenda::setMemoLinks({
                [](const char *path) { hb::app::record::openPath(path, false); },
                [](const char *id) {
                    char path[320];
                    if (!hb::app::record::startMemoFor(path, sizeof path)) return false;
                    if (!hb::time::scheduleAttachFile(id, path)) {
                        hb::shell::toast("Recording - but it could not be attached (the item is read-only or full)");
                        return false;
                    }
                    return true;
                },
            });
            // MP3 plays in Listen; a WAV may too (Record stays its default).
            static const char *const kMusicTypes[] = {"mp3", "wav"};
            hb::open::registerHandler({"listen", "Play in Listen", kMusicTypes, 2, hb::app::listen::openPath,
                                       hb::app::listen::releasePath});
            // The day's journal on Agenda's Day page (no app includes another).
            hb::app::agenda::setJournalLinks({
                [](const hb::time::LocalDate &d, hb::app::agenda::JournalLine *out, int max) {
                    static hb::word::JournalEntry entries[16];
                    const int n = hb::app::word::journalRead(d.year, d.month, d.day, entries, max < 16 ? max : 16);
                    for (int i = 0; i < n; ++i) {
                        memcpy(out[i].time, entries[i].time, sizeof out[i].time);
                        memcpy(out[i].text, entries[i].text, sizeof out[i].text);
                    }
                    return n;
                },
                [](const hb::time::LocalDate &d, bool newEntry) {
                    hb::app::word::journalOpen(d.year, d.month, d.day, newEntry);
                },
            });
            hb::shell::setGlobalShortcut('q', hb::keymap::kCtrl, hb::app::word::capture, "Ctrl+Q",
                                         "Capture: today's journal in Word, under a new time heading");
            hb::shell::setGlobalShortcut('m', hb::keymap::kAlt, hb::app::record::quickMemo, "Alt+M",
                                         "Quick voice memo: start, then stop and save (Record plays it)");
            hb::shell::start();  // 8. shell
            hb::console::add("capture", wiring::cmdCapture);
            hb::console::add("key", cmdKey);
            hb::console::add("play", cmdPlay);
            hb::console::add("keylog", [](const char *a) { hb::input::setKeyLog(strcmp(a, "off") != 0); });
            hb::console::add("type", cmdType);
            hb::console::add("touch", cmdTouch);
            hb::console::add("put", wiring::cmdPut);
            // Web access by hand, for tests (docs/apps/web.md §10): start, stop, status.
            hb::console::add("web", [](const char *a) {
                if (strcmp(a, "start") == 0) hb::web::requestStart();
                else if (strcmp(a, "desk") == 0) {
                    hb::board::LvglLock l;
                    hb::app::system::openDesk();
                } else if (strcmp(a, "stop") == 0) hb::web::requestStop();
                const hb::web::Status s = hb::web::status();
                ESP_LOGI("web", "%s, wanted %d, %s%s, stack free %u B, %s", s.state == hb::web::State::Running ? "running" : "stopped",
                         (int)s.wanted, s.connected ? "http://" : "no address", s.ip, (unsigned)s.stackFree,
                         s.uploading ? "uploading" : (s.lastError[0] ? s.lastError : s.lastResult));
            });
            hb::console::add("fetch", wiring::cmdFetch);
            hb::console::add("feeds", wiring::cmdFeeds);
            hb::console::add("mic", cmdMic);
            hb::console::add("get", wiring::cmdGet);
            // `tone N [volume]`: an alert tone through hb_audio, from a task
            // (mixed over playback, beside a recording). For checks only.
            hb::console::add("tone", [](const char *a) {
                static int tone, vol;
                tone = 0;
                vol = 40;
                sscanf(a, "%d %d", &tone, &vol);
                xTaskCreate([](void *) {
                    hb::audio::playTone(tone, vol);
                    vTaskDelete(nullptr);
                }, "tone", 4096, nullptr, 4, nullptr);
            });
            hb::console::add("testimg", wiring::cmdTestImages);
            // `files <path>`: Files at that folder (checks navigate without guessing keys).
            hb::console::add("files", [](const char *a) { hb::app::files::showFolder(a[0] ? a : hb::store::kHome); });
            hb::console::add("pattern", cmdPattern);
            // `sleep`: screen off now, as the timeout would (wake-rule checks).
            hb::console::add("sleep", [](const char *) { hb::shell::sleepNow(); });
            // Where the dashboard's tiles lead (no app includes another).
            hb::app::time::setTonePreview(wiring::previewTone);
            hb::app::system::setLinks({hb::app::agenda::showDay, hb::app::agenda::showLists,
                                       hb::app::habits::show, hb::app::time::showWorld,
                                       hb::app::time::showAlarms, hb::app::time::showTimers,
                                       wiring::headlines, hb::app::feeds::openHeadline,
                                       hb::app::feeds::revision});
            // `dash demo` / `dash off`: sample data on the dashboard, RAM only.
            hb::console::add("dash", [](const char *a) { hb::app::system::setDashboardDemo(strncmp(a, "demo", 4) == 0); });
            hb::console::add("clock", cmdClock);
            hb::console::add("wifi", cmdWifi);
            hb::console::add("sched", wiring::cmdSched);
            hb::console::add("power", wiring::cmdPower);
            // `lock`: the bag lock, as Ctrl+L (checks without a keyboard).
            hb::console::add("lock", [](const char *) { hb::shell::bagLock(); });
            // `usb on|off|ls [/usb/dir]|get PATH|put PATH|stop` (docs/apps/usb-drives.md §11).
            hb::console::add("usb", [](const char *a) {
                hb::json::Vec<hb::copyplan::Text> from;
                if (strcmp(a, "on") == 0) hb::usb::powerOn();
                else if (strcmp(a, "off") == 0) hb::usb::eject();
                else if (strcmp(a, "stop") == 0) hb::usb::stopCopy();
                else if (strcmp(a, "port") == 0) hb::usb::logPort();
                else if (strncmp(a, "get ", 4) == 0) from.emplace_back(a + 4), hb::usb::copy(from, hb::store::kDownloads);
                else if (strncmp(a, "put ", 4) == 0) from.emplace_back(a + 4), hb::usb::copy(from, hb::copyplan::kDrive);
                else if (strncmp(a, "ls", 2) == 0) {
                    bool failed = false;
                    if (!hb::usb::listing(a[2] == ' ' ? a + 3 : "/usb", [](const hb::store::DirEntry &e, void *) {
                            ESP_LOGI("usb", "%10u %s%s", (unsigned)e.size, e.name, e.dir ? "/" : "");
                        }, nullptr, &failed)) ESP_LOGI("usb", "being read: ask again");
                }
                const hb::usb::Status s = hb::usb::status();
                ESP_LOGI("usb", "phase %d, %s, copying %d, %u of %u KB, asking %d", (int)s.phase, s.name, s.copying,
                         (unsigned)(s.done / 1024), (unsigned)(s.bytes / 1024), s.asking);
            });
            hb::console::add("ssh", wiring::cmdSsh);
            hb::console::add("mem", [](const char *) { hb::sysreport::logMemory(); });
            // `bench`: forced redraws of the full screen, half and a list row (LESSONS D22).
            hb::console::add("bench", [](const char *) { hb::board::logRefreshBenchmark(); });
            hb::console::start();
        }
    }
    wiring::startStorage();  // 4. storage: the card, or the Tab5's memory
    hb::webapps::finishRestore();  // a backup sent from the browser takes its place, before any store opens
    wiring::prepareHome();  // /sd/Home, and the one-time move of the old word/ folder
    // The shortcut list as a file in Documents (DECISIONS 2026-12-19): rewritten
    // only when the menus changed, here on the main task (never the UI's), once Home is ready.
    if (hb::store::available()) {
        static const char *kKeysFile = "/sd/Home/Documents/Keyboard shortcuts.md";
        const std::string md = hb::shell::shortcutsMarkdown();
        hb::store::Buffer old;
        size_t oldLen = 0;
        const bool same = hb::store::readAll(kKeysFile, &old, &oldLen, 64 * 1024) == ESP_OK &&
                          oldLen == md.size() && memcmp(old.get(), md.data(), oldLen) == 0;
        if (!same) {
            const esp_err_t e = hb::store::writeAtomic(kKeysFile, md.data(), md.size());
            ESP_LOGI(TAG, "shortcut list written (%u bytes): %s", (unsigned)md.size(), esp_err_to_name(e));
        }
    }
    if (hb::board::audioInit() != ESP_OK) ESP_LOGE(TAG, "audio: codec not up — alerts will be silent");
    if (hb::audio::start() != ESP_OK) ESP_LOGE(TAG, "audio: service not up — alerts will be silent");

    // 5. the schedule (recovery pass, load), self-test if asked, then the daemon.
    hb::time::scheduleStart();
    wiring::connectSchedule();
    wiring::connectPower();  // the RTC wake for the next reminder; power-off while locked
    if (hb::store::exists("/sd/5herbet/SELFTEST")) hb::time::scheduleSelfTest();
    hb::feeds::start();      // Feeds: feeds.json and the items files (docs/apps/feeds.md §6)
    hb::app::sheet::start();  // Sheet: the draft, the save hook (docs/apps/sheet.md §6)
    hb::app::calc::start();   // Calc: the tape (docs/apps/calc.md §6)
    hb::app::books::start();  // Books: where each book was left (docs/apps/books.md §6)
    hb::app::ssh::start();    // SSH: the Tab5's key, its public half on the card (docs/apps/ssh.md §6)
    hb::app::irc::start();   // its logs, the servers (docs/apps/irc.md)
    // The battery reading is refreshed on the daemon's tick, at most every
    // 10 s, so the status line's read on the UI task is a copy, not I2C.
    hb::alerts::addTickHook([](int64_t now) {
        static int64_t last = 0;
        if (now - last >= 10 || now < last) {
            last = now;
            (void)hb::board::refreshPower();
        }
    });
    hb::webapps::init();  // Web desk's page and requests (docs/apps/web-apps.md)
    hb::web::init();  // Web access: its code, its tick hook; started only by the user (docs/apps/web.md)
    hb::alerts::start();

    hb::input::startTab5Keyboard();  // 7. input

    // 9. network on its own worker; SNTP reaches the clock through a hook.
    hb::net::setTimeHook([](int64_t utc) { hb::time::clockSet(hb::time::Source::Ntp, utc); });
    hb::net::start();

    hb::app::system::storageNotice();  // a card it cannot read, or files to copy to one
    vTaskDelay(pdMS_TO_TICKS(1500));
    hb::sysreport::logMemory();  // 10. memory + stack headroom

    // 11. 5 V to Port A and the M5-Bus last, when Wi-Fi has joined or after 10 s
    // without it, so that whatever is plugged in there does not start together
    // with the Wi-Fi (LESSONS 80).
    for (int i = 0; i < 100 && hb::net::status().state != hb::net::State::Connected; ++i) vTaskDelay(pdMS_TO_TICKS(100));
    vTaskDelay(pdMS_TO_TICKS(500));
    hb::board::setExt5V(true);

    // Heartbeat: one line every 10 s keeps the dev machine's VM USB link
    // feeding the log (docs/DECISIONS.md 2026-10-16).
    for (int s = 10;; s += 10) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        ESP_LOGI(TAG, "alive %d s, internal free %u KB", s,
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    }
}
