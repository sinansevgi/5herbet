// hb_net platform: the worker task, esp-hosted / esp_wifi calls, files and
// NVS. List logic (parse, remember, pick) is wifi_list.cpp's.

#include "hb_net.h"

#include <sys/time.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_hosted.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hb_board.h"
#include "hb_settings.h"
#include "hb_store.h"
#include "hb_wifi_list.h"

namespace hb::net {

static const char *TAG = "net";
static const char *kListPath = "/sd/5herbet/net/wifi.json";
static const char *kNvsLast = "wifi_last";  // the last network that connected (Network struct)

constexpr int kMaxScan = 24;
constexpr uint32_t kChipRetryMs = 60000;
constexpr uint32_t kConnectTimeoutMs = 20000;
static const uint32_t kBackoffS[] = {5, 10, 30, 60, 120, 300};

// ---- requests to the worker ----------------------------------------------

enum class Cmd : uint8_t {
    Scan,
    Join,
    Forget,
    Enable,
    Disable,
    SyncTime,
    HotspotOn,
    HotspotOff,
    // from esp_event / SNTP
    EvScanDone,
    EvConnected,
    EvDisconnected,
    EvGotIp,
    EvNtpTime,
};

struct Msg {
    Cmd cmd;
    int32_t arg;  // disconnect reason; Join: 1 = use the saved password
    int64_t utc;  // NTP time
    char ssid[33];
    char password[65];
};

// ---- state (s_mutex guards s_status, s_scan, s_list for readers) -----------

static SemaphoreHandle_t s_mutex = nullptr;
static QueueHandle_t s_queue = nullptr;
static Status s_status;
static ScanEntry s_scan[kMaxScan];
static int s_scanCount = 0;
static WifiList s_list;  // worker writes, readers copy under s_mutex
static Network s_last = {};  // NVS: last connected
static Listener s_listeners[4] = {};
static TimeHook s_timeHook = nullptr;

// Worker-only
static bool s_wifiUp = false;
static bool s_sntpUp = false;
static Network s_candidate = {};       // what we are joining
static bool s_userJoin = false;        // the candidate came from the user (not auto-join)
static bool s_wantDisconnect = false;  // we asked for the disconnect
static int s_backoff = 0;
static TickType_t s_retryAt = 0;       // 0 = no auto-join pending
static TickType_t s_connectDeadline = 0;
static bool s_hotspot = false;

const char *stateName(State s)
{
    switch (s) {
    case State::Off: return "off";
    case State::NoChip: return "Wi-Fi chip not answering";
    case State::Starting: return "starting";
    case State::Idle: return "not connected";
    case State::Connecting: return "connecting";
    case State::Connected: return "connected";
    case State::Hotspot: return "own hotspot";
    }
    return "?";
}

static void notify()
{
    for (Listener fn : s_listeners)
        if (fn) fn();
}

template <typename F>
static void update(F &&f)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    f(s_status);
    xSemaphoreGive(s_mutex);
    notify();
}

static void setState(State st, const char *err = nullptr)
{
    update([&](Status &s) {
        s.state = st;
        if (err) snprintf(s.lastError, sizeof(s.lastError), "%s", err);
        if (st != State::Connected) {
            s.ip[0] = '\0';
            s.rssi = 0;
        }
        if (st != State::Connected && st != State::Connecting) s.ssid[0] = '\0';
        s.hotspotPassword[0] = '\0';
    });
    ESP_LOGI(TAG, "%s%s%s", stateName(st), err ? ": " : "", err ? err : "");
}

static void post(const Msg &m)
{
    if (s_queue == nullptr || xQueueSend(s_queue, &m, 0) != pdTRUE) ESP_LOGW(TAG, "request %d dropped", (int)m.cmd);
}

static void postCmd(Cmd c)
{
    Msg m = {};
    m.cmd = c;
    post(m);
}

// ---- the saved list --------------------------------------------------------

static void loadList()
{
    WifiList list;
    ListState ls = ListState::NoCard;
    if (hb::store::prepareDir("net") == ESP_OK) {
        hb::store::Buffer buf;
        size_t len = 0;
        const esp_err_t err = hb::store::readAll(kListPath, &buf, &len, 64 * 1024);
        ls = ListState::Ok;
        if (err == ESP_OK) {
            int skipped = 0;
            const Load r = parseWifiList(buf.get(), len, &list, &skipped);
            if (r == Load::Malformed) {
                struct timeval tv;
                gettimeofday(&tv, nullptr);
                hb::store::quarantine(kListPath, tv.tv_sec);
                ls = ListState::Quarantined;
            } else if (r == Load::NewerSchema) {
                ESP_LOGW(TAG, "%s is from newer firmware: using it read-only", kListPath);
                ls = ListState::Refused;
            }
            if (skipped) ESP_LOGW(TAG, "%s: skipped %d unusable entr%s", kListPath, skipped, skipped == 1 ? "y" : "ies");
        } else if (err != ESP_ERR_NOT_FOUND) {
            ESP_LOGE(TAG, "%s unreadable (%s): saved networks unavailable", kListPath, esp_err_to_name(err));
            ls = ListState::Refused;  // never overwrite what we could not read
        }
    }
    size_t n = sizeof(s_last);
    if (hb::settings::getBlob(kNvsLast, &s_last, &n) != ESP_OK || n != sizeof(s_last)) s_last = {};
    s_last.ssid[sizeof(s_last.ssid) - 1] = '\0';
    s_last.password[sizeof(s_last.password) - 1] = '\0';

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_list = list;
    s_status.list = ls;
    s_status.saved = list.count;
    xSemaphoreGive(s_mutex);
    ESP_LOGI(TAG, "saved networks: %d on card (%s), last connected \"%s\"", list.count,
             ls == ListState::NoCard ? "no card" : ls == ListState::Ok ? "ok"
                                                 : ls == ListState::Quarantined ? "malformed, kept as .bad"
                                                                                 : "read-only",
             s_last.ssid);
}

static void saveList()
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const ListState ls = s_status.list;
    const WifiList copy = s_list;
    s_status.saved = s_list.count;
    xSemaphoreGive(s_mutex);
    if (ls == ListState::NoCard || ls == ListState::Refused) return;
    hb::json::Text text = serialiseWifiList(copy);
    if (!text) {
        ESP_LOGE(TAG, "saved networks: out of memory");
        return;
    }
    if (hb::store::writeAtomic(kListPath, text.get(), strlen(text.get())) == ESP_OK) {
        if (ls == ListState::Quarantined) {
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            s_status.list = ListState::Ok;
            xSemaphoreGive(s_mutex);
        }
    } else {
        update([](Status &s) { snprintf(s.lastError, sizeof(s.lastError), "saved networks not written"); });
    }
}

// ---- Wi-Fi -----------------------------------------------------------------

static void onWifiEvent(void *, esp_event_base_t base, int32_t id, void *data)
{
    Msg m = {};
    if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        m.cmd = Cmd::EvScanDone;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        m.cmd = Cmd::EvConnected;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        m.cmd = Cmd::EvDisconnected;
        m.arg = static_cast<wifi_event_sta_disconnected_t *>(data)->reason;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        m.cmd = Cmd::EvGotIp;
    } else {
        return;
    }
    post(m);
}

// esp-hosted's constructor only prepares the SDIO link; the C6 is contacted
// by esp_hosted_connect_to_slave() (which esp_wifi_init() would otherwise
// call first thing). It blocks until the C6 answers or esp-hosted gives up,
// so it runs here, on the worker, never on the UI task.
static bool connectChip()
{
    if (esp_hosted_connect_to_slave() != ESP_OK) return false;
    esp_hosted_coprocessor_fwver_t v = {};
    if (esp_hosted_get_coprocessor_fwversion(&v) != ESP_OK) return false;
    update([&](Status &s) {
        snprintf(s.chip, sizeof(s.chip), "%u.%u.%u", (unsigned)v.major1, (unsigned)v.minor1, (unsigned)v.patch1);
    });
    ESP_LOGI(TAG, "C6 esp-hosted %u.%u.%u", (unsigned)v.major1, (unsigned)v.minor1, (unsigned)v.patch1);
    return true;
}

static bool bringUp()
{
    static bool netifDone = false;
    if (!netifDone) {
        const esp_err_t ni = esp_netif_init();
        if (ni != ESP_OK && ni != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "netif init: %s", esp_err_to_name(ni));
            return false;
        }
        const esp_err_t e = esp_event_loop_create_default();
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "event loop: %s", esp_err_to_name(e));
            return false;
        }
        esp_netif_create_default_wifi_sta();
        esp_netif_create_default_wifi_ap();
        esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, onWifiEvent, nullptr, nullptr);
        esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onWifiEvent, nullptr, nullptr);
        netifDone = true;
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err == ESP_OK) err = esp_wifi_set_storage(WIFI_STORAGE_RAM);  // credentials are ours (DECISIONS 2026-10-17)
    if (err == ESP_OK) err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi bring-up failed: %s", esp_err_to_name(err));
        esp_wifi_deinit();
        return false;
    }
    s_wifiUp = true;
    return true;
}

static void startScan()
{
    wifi_scan_config_t sc = {};
    sc.show_hidden = false;
    const esp_err_t err = esp_wifi_scan_start(&sc, false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan: %s", esp_err_to_name(err));
        return;
    }
    update([](Status &s) { s.scanning = true; });
}

static void connectTo(const Network &n, bool fromUser)
{
    wifi_config_t wc = {};
    memcpy(wc.sta.ssid, n.ssid, strlen(n.ssid));
    memcpy(wc.sta.password, n.password, strlen(n.password));
    wc.sta.threshold.authmode = n.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;
    wc.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;

    // Leave whatever we are on first; its disconnect event is ours.
    s_wantDisconnect = true;
    esp_wifi_disconnect();
    s_candidate = n;
    s_userJoin = fromUser;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (err == ESP_OK) err = esp_wifi_connect();
    if (err != ESP_OK) {
        setState(State::Idle, esp_err_to_name(err));
        return;
    }
    s_connectDeadline = xTaskGetTickCount() + pdMS_TO_TICKS(kConnectTimeoutMs);
    update([&](Status &s) {
        s.state = State::Connecting;
        snprintf(s.ssid, sizeof(s.ssid), "%s", n.ssid);
        s.lastError[0] = '\0';
    });
    ESP_LOGI(TAG, "joining \"%s\"%s", n.ssid, fromUser ? "" : " (auto)");
}

static void scheduleRetry()
{
    const int i = std::min<int>(s_backoff, (int)(sizeof(kBackoffS) / sizeof(kBackoffS[0])) - 1);
    s_retryAt = xTaskGetTickCount() + pdMS_TO_TICKS(kBackoffS[i] * 1000);
    ++s_backoff;
    ESP_LOGI(TAG, "auto-join again in %u s", (unsigned)kBackoffS[i]);
}

// After a scan: join the strongest known network in range (the saved list,
// plus the NVS last-connected one, which matters with no card).
static void autoJoin()
{
    if (s_status.state == State::Connected || s_status.state == State::Connecting) return;
    WifiList known;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    known = s_list;
    Seen seen[kMaxScan];
    for (int i = 0; i < s_scanCount; ++i) seen[i] = {s_scan[i].ssid, s_scan[i].rssi};
    const int n = s_scanCount;
    xSemaphoreGive(s_mutex);
    if (s_last.ssid[0] && findNetwork(known, s_last.ssid) < 0) {
        // Last connected but not on the card: least preferred (end of the list).
        if (known.count < kMaxNetworks) known.nets[known.count++] = s_last;
    }
    const int pick = pickNetwork(known, seen, n);
    if (pick >= 0) {
        connectTo(known.nets[pick], false);
    } else if (known.count > 0) {
        scheduleRetry();
    }
}

static const char *reasonText(int reason)
{
    switch (reason) {
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
        return "wrong password?";
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return "network not found";
    case WIFI_REASON_BEACON_TIMEOUT:
        return "signal lost";
    case WIFI_REASON_CONNECTION_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_ASSOC_EXPIRE:
        return "could not connect";
    default:
        return nullptr;
    }
}

static void startSntp()
{
    if (s_sntpUp) {
        esp_sntp_restart();
        return;
    }
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    cfg.start = true;
    if (esp_netif_sntp_init(&cfg) == ESP_OK) {
        s_sntpUp = true;
        ESP_LOGI(TAG, "SNTP started (pool.ntp.org, every %u min)", (unsigned)(CONFIG_LWIP_SNTP_UPDATE_DELAY / 60000));
    }
}

// ---- the Tab5's own network -------------------------------------------------------

// The same password each time, so a phone that joined once joins again.
static void hotspotPassword(char out[16])
{
    static const char kLetters[] = "abcdefghjkmnpqrstuvwxyz23456789";  // none that look alike
    static const char *kKey = "ap_pass";
    size_t len = 10;
    if (hb::settings::getBlob(kKey, out, &len) != ESP_OK || len != 10) {
        for (int i = 0; i < 10; ++i) out[i] = kLetters[esp_random() % (sizeof kLetters - 1)];
        hb::settings::setBlob(kKey, out, 10);
    }
    out[10] = '\0';
}

static void hotspotOn()
{
    if (s_hotspot) return;
    if (!s_wifiUp && (!connectChip() || !bringUp())) {
        setState(State::NoChip, "the hotspot did not start");
        return;
    }
    s_retryAt = s_connectDeadline = 0;
    if (s_status.state == State::Connected || s_status.state == State::Connecting) {
        s_wantDisconnect = true;
        esp_wifi_disconnect();
    }
    char pass[16];
    hotspotPassword(pass);
    wifi_config_t wc = {};
    memcpy(wc.ap.ssid, "5herbet", 7);
    wc.ap.ssid_len = 7;
    memcpy(wc.ap.password, pass, strlen(pass));
    wc.ap.channel = 6;
    wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    wc.ap.max_connection = 2;
    wc.ap.pmf_cfg.capable = true;
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &wc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "hotspot: %s", esp_err_to_name(err));
        esp_wifi_set_mode(WIFI_MODE_STA);
        setState(State::Idle, "the hotspot did not start");
        scheduleRetry();
        return;
    }
    s_hotspot = true;
    esp_netif_ip_info_t ip = {};
    esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"), &ip);
    setState(State::Hotspot);
    update([&](Status &s) {
        snprintf(s.ssid, sizeof s.ssid, "5herbet");
        snprintf(s.ip, sizeof s.ip, IPSTR, IP2STR(&ip.ip));
        snprintf(s.hotspotPassword, sizeof s.hotspotPassword, "%s", pass);
        s.lastError[0] = '\0';
    });
    ESP_LOGI(TAG, "hotspot \"5herbet\" at " IPSTR, IP2STR(&ip.ip));
}

static void hotspotOff()
{
    if (!s_hotspot) return;
    s_hotspot = false;
    esp_wifi_set_mode(WIFI_MODE_STA);
    s_wantDisconnect = false;
    setState(State::Idle);
    s_backoff = 0;
    if (hb::settings::get(hb::settings::Key::WifiOn)) startScan();  // its end runs auto-join
    else postCmd(Cmd::Disable);
}

static void handle(const Msg &m)
{
    // Joining and scanning wait until the hotspot is off again.
    if (s_hotspot && (m.cmd == Cmd::Scan || m.cmd == Cmd::Join || m.cmd == Cmd::EvScanDone || m.cmd == Cmd::EvDisconnected ||
                      m.cmd == Cmd::EvGotIp || m.cmd == Cmd::Enable)) {
        if (m.cmd == Cmd::EvScanDone) update([](Status &s) { s.scanning = false; });
        return;
    }
    switch (m.cmd) {
    case Cmd::Scan:
        if (s_wifiUp) startScan();
        break;
    case Cmd::Join: {
        if (!s_wifiUp) break;
        Network n = {};
        snprintf(n.ssid, sizeof(n.ssid), "%s", m.ssid);
        snprintf(n.password, sizeof(n.password), "%s", m.password);
        if (m.arg == 1) {  // a saved network: its password is ours, not the UI's
            xSemaphoreTake(s_mutex, portMAX_DELAY);
            const int i = findNetwork(s_list, m.ssid);
            if (i >= 0) n = s_list.nets[i];
            xSemaphoreGive(s_mutex);
            if (i < 0 && strcmp(s_last.ssid, m.ssid) == 0) n = s_last;
        }
        s_retryAt = 0;
        connectTo(n, true);
        break;
    }
    case Cmd::Forget: {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        const bool removed = forgetNetwork(s_list, m.ssid);
        xSemaphoreGive(s_mutex);
        if (removed) saveList();
        if (strcmp(s_last.ssid, m.ssid) == 0) {
            s_last = {};
            hb::settings::eraseKey(kNvsLast);
        }
        if (strcmp(s_status.ssid, m.ssid) == 0) {
            s_wantDisconnect = true;
            esp_wifi_disconnect();
            setState(State::Idle);
        }
        ESP_LOGI(TAG, "forgot \"%s\"", m.ssid);
        notify();
        break;
    }
    case Cmd::HotspotOn:
        hotspotOn();
        break;
    case Cmd::HotspotOff:
        hotspotOff();
        break;
    case Cmd::Disable:
        s_hotspot = false;
        if (s_wifiUp) {
            s_wantDisconnect = true;
            esp_wifi_disconnect();
            esp_wifi_stop();
            esp_wifi_deinit();
            s_wifiUp = false;
        }
        s_retryAt = 0;
        setState(State::Off);
        break;
    case Cmd::Enable:
        if (s_wifiUp) break;
        setState(State::Starting);
        if (!connectChip()) {
            setState(State::NoChip);
            s_retryAt = xTaskGetTickCount() + pdMS_TO_TICKS(kChipRetryMs);
            break;
        }
        if (!bringUp()) {
            setState(State::Idle, "Wi-Fi did not start");
            break;
        }
        setState(State::Idle);
        s_backoff = 0;
        startScan();
        break;
    case Cmd::SyncTime:
        if (s_status.state == State::Connected) startSntp();
        break;
    case Cmd::EvScanDone: {
        uint16_t n = kMaxScan;
        wifi_ap_record_t *recs =
            static_cast<wifi_ap_record_t *>(heap_caps_calloc(kMaxScan, sizeof(wifi_ap_record_t), MALLOC_CAP_SPIRAM));
        if (recs == nullptr || esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) n = 0;
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        s_scanCount = 0;
        for (int i = 0; i < n; ++i) {
            if (recs[i].ssid[0] == 0) continue;
            bool dup = false;  // one row per SSID: the strongest (records come sorted)
            for (int j = 0; j < s_scanCount && !dup; ++j) dup = strcmp(s_scan[j].ssid, (const char *)recs[i].ssid) == 0;
            if (dup) continue;
            ScanEntry &e = s_scan[s_scanCount++];
            snprintf(e.ssid, sizeof(e.ssid), "%s", (const char *)recs[i].ssid);
            e.rssi = recs[i].rssi;
            e.secured = recs[i].authmode != WIFI_AUTH_OPEN && recs[i].authmode != WIFI_AUTH_OWE;
            e.saved = findNetwork(s_list, e.ssid) >= 0 || strcmp(e.ssid, s_last.ssid) == 0;
        }
        s_status.scanning = false;
        const int count = s_scanCount;
        xSemaphoreGive(s_mutex);
        heap_caps_free(recs);
        ESP_LOGI(TAG, "scan: %d networks", count);
        notify();
        autoJoin();
        break;
    }
    case Cmd::EvConnected:
        break;  // wait for the address
    case Cmd::EvGotIp: {
        s_connectDeadline = 0;
        s_backoff = 0;
        s_retryAt = 0;
        wifi_ap_record_t ap = {};
        esp_wifi_sta_get_ap_info(&ap);
        esp_netif_ip_info_t ip = {};
        esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"), &ip);
        update([&](Status &s) {
            s.state = State::Connected;
            snprintf(s.ssid, sizeof(s.ssid), "%s", s_candidate.ssid);
            snprintf(s.ip, sizeof(s.ip), IPSTR, IP2STR(&ip.ip));
            s.rssi = ap.rssi;
            s.lastError[0] = '\0';
        });
        ESP_LOGI(TAG, "connected to \"%s\", %s, %d dBm", s_candidate.ssid, s_status.ip, (int)ap.rssi);
        // Remember it: front of the card's list, and in NVS as the last one.
        xSemaphoreTake(s_mutex, portMAX_DELAY);
        rememberNetwork(s_list, s_candidate.ssid, s_candidate.password);
        xSemaphoreGive(s_mutex);
        saveList();
        if (memcmp(&s_last, &s_candidate, sizeof(s_last)) != 0) {
            s_last = s_candidate;
            hb::settings::setBlob(kNvsLast, &s_last, sizeof(s_last));
        }
        startSntp();
        break;
    }
    case Cmd::EvDisconnected: {
        if (s_wantDisconnect) {
            s_wantDisconnect = false;
            break;
        }
        const char *why = reasonText(m.arg);
        char err[48];
        snprintf(err, sizeof(err), "%s (reason %d)", why ? why : "disconnected", (int)m.arg);
        const bool wasUser = s_userJoin && s_status.state == State::Connecting;
        s_connectDeadline = 0;
        setState(State::Idle, err);
        if (wasUser) {
            s_userJoin = false;  // a failed join by hand is reported, not retried
        } else if (s_wifiUp) {
            scheduleRetry();
        }
        break;
    }
    case Cmd::EvNtpTime:
        update([](Status &s) { s.ntpSynced = true; });
        if (s_timeHook) s_timeHook(m.utc);
        break;
    }
}

static void worker(void *)
{
    loadList();
    hb::board::setExternalAntenna(hb::settings::get(hb::settings::Key::AntennaExt) != 0);
    if (hb::settings::get(hb::settings::Key::WifiOn)) {
        postCmd(Cmd::Enable);
    } else {
        setState(State::Off);
    }
    for (;;) {
        TickType_t wait = portMAX_DELAY;
        const TickType_t now = xTaskGetTickCount();
        for (TickType_t at : {s_retryAt, s_connectDeadline})
            if (at) wait = std::min<TickType_t>(wait, at > now ? at - now : 0);
        Msg m;
        if (xQueueReceive(s_queue, &m, wait) == pdTRUE) {
            handle(m);
            continue;
        }
        const TickType_t t = xTaskGetTickCount();
        if (s_connectDeadline && t >= s_connectDeadline) {
            s_connectDeadline = 0;
            ESP_LOGW(TAG, "join \"%s\" timed out", s_candidate.ssid);
            s_wantDisconnect = true;
            esp_wifi_disconnect();
            const bool wasUser = s_userJoin;
            s_userJoin = false;
            setState(State::Idle, "timed out");
            if (!wasUser) scheduleRetry();
        }
        if (s_retryAt && t >= s_retryAt) {
            s_retryAt = 0;
            if (s_status.state == State::NoChip) {
                postCmd(Cmd::Enable);
            } else if (s_wifiUp && s_status.state == State::Idle) {
                startScan();  // the scan's end runs auto-join
            }
        }
    }
}

// ---- public ----------------------------------------------------------------

void start()
{
    if (s_queue) return;
    s_mutex = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(8, sizeof(Msg));
    // Internal-RAM stack: this task writes NVS and the SD card (LESSONS E29).
    // 5.9 KB used once an NTP set had run on it (the boot report comes before
    // the first set): used + 1 KB (DECISIONS 2026-10-17, M5 as built).
    xTaskCreatePinnedToCore(worker, "net", 7168, nullptr, 4, nullptr, tskNO_AFFINITY);
}

// The readers are safe before start(): the shell's status line asks at boot,
// before main starts the network (a NULL mutex asserted in a reset loop).
Status status()
{
    if (s_mutex == nullptr) {
        Status s;
        s.state = hb::settings::get(hb::settings::Key::WifiOn) ? State::Starting : State::Off;
        return s;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    Status s = s_status;
    xSemaphoreGive(s_mutex);
    return s;
}

int scanResults(ScanEntry *out, int max)
{
    if (s_mutex == nullptr) return 0;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const int n = std::min(max, s_scanCount);
    std::copy(s_scan, s_scan + n, out);
    xSemaphoreGive(s_mutex);
    return n;
}

int savedSsids(char (*out)[33], int max)
{
    if (s_mutex == nullptr) return 0;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const int n = std::min(max, s_list.count);
    for (int i = 0; i < n; ++i) memcpy(out[i], s_list.nets[i].ssid, sizeof(out[i]));
    xSemaphoreGive(s_mutex);
    return n;
}

void requestScan() { postCmd(Cmd::Scan); }
void requestSyncTime() { postCmd(Cmd::SyncTime); }

void requestJoin(const char *ssid, const char *password)
{
    Msg m = {};
    m.cmd = Cmd::Join;
    snprintf(m.ssid, sizeof(m.ssid), "%s", ssid);
    snprintf(m.password, sizeof(m.password), "%s", password ? password : "");
    post(m);
}

void requestJoinSaved(const char *ssid)
{
    Msg m = {};
    m.cmd = Cmd::Join;
    m.arg = 1;
    snprintf(m.ssid, sizeof(m.ssid), "%s", ssid);
    post(m);
}

void requestForget(const char *ssid)
{
    Msg m = {};
    m.cmd = Cmd::Forget;
    snprintf(m.ssid, sizeof(m.ssid), "%s", ssid);
    post(m);
}

void setEnabled(bool on)
{
    hb::settings::set(hb::settings::Key::WifiOn, on ? 1 : 0);
    postCmd(on ? Cmd::Enable : Cmd::Disable);
}

void setHotspot(bool on) { postCmd(on ? Cmd::HotspotOn : Cmd::HotspotOff); }

void setExternalAntenna(bool external)
{
    hb::settings::set(hb::settings::Key::AntennaExt, external ? 1 : 0);
    hb::board::setExternalAntenna(external);
}

void onChange(Listener fn)
{
    for (Listener &slot : s_listeners) {
        if (slot == nullptr) {
            slot = fn;
            return;
        }
    }
    ESP_LOGE(TAG, "no free listener slot");
}

void setTimeHook(TimeHook fn) { s_timeHook = fn; }

}  // namespace hb::net

// lwIP's SNTP would set the system clock itself (sntp.c, weak). Ours hands the
// time to the worker instead, so hb_time's trust rules decide and the RTC is
// written (DECISIONS 2026-10-17). Runs on the lwIP task: queue only.
extern "C" void sntp_sync_time(struct timeval *tv)
{
    sntp_set_sync_status(SNTP_SYNC_STATUS_COMPLETED);
    hb::net::Msg m = {};
    m.cmd = hb::net::Cmd::EvNtpTime;
    m.utc = tv->tv_sec;
    hb::net::post(m);
}
