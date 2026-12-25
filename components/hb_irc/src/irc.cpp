#include "hb_irc_link.h"

#include <fcntl.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <memory>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hb_net.h"

namespace hb::irc {

namespace {

const char *TAG = "irc";
constexpr uint32_t kStack = 12 * 1024;  // the TLS handshake; in PSRAM
constexpr size_t kBehind = 60;    // events the app has not taken: read no more until it has
constexpr size_t kMaxEvents = 400, kMaxLine = 8192 + 512;  // tags may be 8191 bytes
constexpr int64_t kSilentS = 120, kDeadS = 180;

struct Slot {
    Server cfg;
    std::unique_ptr<Client> client;  // while connected; under s_mutex
    LinkStatus status;               // under s_mutex
    bool dirty = false;              // under s_mutex: the settings changed
    bool left = false;               // under s_mutex: the user said /quit
    // The worker's own.
    esp_tls_t *tls = nullptr;
    int fd = -1;
    std::string in, out;
    int failures = 0;
    int64_t retryAt = 0, heard = 0, asked = 0, upAt = 0;
};

Slot s_slots[kMaxServers];
struct Got {
    int server;
    Event e;
};
std::deque<Got> s_events;  // under s_mutex
bool s_running = false;    // under s_mutex
SemaphoreHandle_t mutex()
{
    static SemaphoreHandle_t m = xSemaphoreCreateMutex();
    return m;
}
struct Lock {
    Lock() { xSemaphoreTake(mutex(), portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(mutex()); }
};

int64_t seconds() { return esp_timer_get_time() / 1000000; }

void say(Slot &s, Phase p, const char *text)
{
    Lock l;
    s.status.phase = p;
    snprintf(s.status.said, sizeof s.status.said, "%s", text);
}

void drop(Slot &s, const char *why)
{
    if (s.tls) esp_tls_conn_destroy(s.tls);
    s.tls = nullptr;
    s.fd = -1;
    s.in = std::string();
    s.out = std::string();
    Lock l;
    s.client.reset();
    if (why == nullptr) return;
    if (s.upAt != 0 && seconds() - s.upAt > 60) s.failures = 0;  // it had worked
    s.upAt = 0;
    const int wait = backoffSeconds(++s.failures);
    s.retryAt = seconds() + wait;
    s.status.phase = s.left ? Phase::Off : Phase::Retry;
    snprintf(s.status.said, sizeof s.status.said, "%s", s.left ? "You left this server" : why);
    ESP_LOGI(TAG, "%s; again in %d s", s.status.said, s.left ? -1 : wait);
}

void open(Slot &s)
{
    Server c;
    {
        Lock l;
        c = s.cfg;
    }
    say(s, Phase::Connecting, "Connecting");
    esp_tls_cfg_t cfg = {};
    cfg.timeout_ms = 10000;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.is_plain_tcp = !c.tls;
    s.tls = esp_tls_init();
    if (s.tls == nullptr) return drop(s, "Out of memory");
    if (esp_tls_conn_new_sync(c.host, (int)strlen(c.host), (int)c.port, &cfg, s.tls) != 1) {
        int code = 0, flags = 0;
        esp_tls_error_handle_t h = nullptr;
        esp_err_t e = esp_tls_get_error_handle(s.tls, &h) == ESP_OK ? esp_tls_get_and_clear_last_error(h, &code, &flags) : ESP_FAIL;
        ESP_LOGW(TAG, "connect: %s, tls -0x%x, flags 0x%x", esp_err_to_name(e), (unsigned)-code, (unsigned)flags);
        return drop(s, e == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME ? "The server's name was not found"
                       : flags != 0                                 ? "The server's certificate is not trusted"
                       : code != 0                                  ? "No secure connection - is TLS right for this port?"
                                                                    : "The server does not answer");
    }
    esp_tls_get_conn_sockfd(s.tls, &s.fd);
    fcntl(s.fd, F_SETFL, fcntl(s.fd, F_GETFL, 0) | O_NONBLOCK);
    Config cc;
    cc.nick = c.nick;
    cc.saslUser = c.user;
    cc.saslPassword = c.password;
    for (std::string_view all = c.channels; !all.empty();) {
        const size_t end = std::min(all.find_first_of(" ,"), all.size());
        if (end > 0) cc.channels.push_back((isChannel(all.substr(0, end)) ? "" : "#") + std::string(all.substr(0, end)));
        all.remove_prefix(std::min(end + 1, all.size()));
    }
    s.heard = s.upAt = seconds();
    s.asked = 0;
    Lock l;
    s.client = std::make_unique<Client>(std::move(cc));
    s.client->start();
}

// One round of a connected server.
void serve(Slot &s, int index)
{
    char buf[1024];
    bool behind;
    {
        Lock l;
        behind = s_events.size() >= kBehind;
    }
    if (behind) s.heard = seconds();  // it is we who are slow
    for (int k = 0; k < 4 && !behind; ++k) {  // then the others' turn
        const ssize_t n = esp_tls_conn_read(s.tls, buf, sizeof buf);
        if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE || (n < 0 && s.cfg.tls == false && errno == EAGAIN)) break;
        if (n <= 0) return drop(s, "The server closed the connection");
        s.in.append(buf, (size_t)n);
        s.heard = seconds();
    }
    const int64_t now = seconds();
    if (now - s.heard > kDeadS) return drop(s, "The server went silent");
    {
        Lock l;
        size_t from = 0;
        for (size_t nl; (nl = s.in.find('\n', from)) != std::string::npos; from = nl + 1) {
            size_t len = nl - from;
            if (len > 0 && s.in[nl - 1] == '\r') --len;
            s.client->receive(std::string_view(s.in).substr(from, len));
        }
        s.in.erase(0, from);
        if (s.in.size() > kMaxLine) s.in.clear();  // no line is this long
        for (Event &e : s.client->takeEvents()) {
            if (e.kind == Event::Error) snprintf(s.status.said, sizeof s.status.said, "%s", e.text.c_str());
            if (s_events.size() >= kMaxEvents) s_events.pop_front();
            s_events.push_back({index, std::move(e)});
        }
        for (const std::string &line : s.client->takeLines()) s.out += line + "\r\n";
        if (s.client->ready()) {
            if (s.status.phase != Phase::Up) ESP_LOGI(TAG, "server %d: logged in", index);
            s.status.phase = Phase::Up;
        }
        snprintf(s.status.nick, sizeof s.status.nick, "%s", s.client->nick().c_str());
    }
    if (now - s.heard > kSilentS && s.asked < s.heard) {
        s.asked = now;
        s.out += "PING :5herbet\r\n";
    }
    while (!s.out.empty()) {
        const ssize_t n = esp_tls_conn_write(s.tls, s.out.data(), s.out.size());
        if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE || (n < 0 && s.cfg.tls == false && errno == EAGAIN)) break;
        if (n <= 0) return drop(s, "The connection was lost");
        s.out.erase(0, (size_t)n);
    }
}

void worker(void *)
{
    for (;;) {
        bool any = false;
        const bool wifi = hb::net::status().state == hb::net::State::Connected;
        for (int i = 0; i < kMaxServers; ++i) {
            Slot &s = s_slots[i];
            bool dirty, on;
            {
                Lock l;
                dirty = s.dirty;
                s.dirty = false;
                on = s.cfg.on && s.cfg.host[0] != 0 && !s.left;
            }
            if (dirty) {
                s.failures = 0;
                s.retryAt = 0;
            }
            if (s.tls && (dirty || !on || !wifi)) {
                if (wifi) esp_tls_conn_write(s.tls, "QUIT\r\n", 6);
                drop(s, nullptr);
                say(s, wifi ? Phase::Off : Phase::Waiting, on ? "" : "Not connected");
            }
            if (!on) continue;
            any = true;
            if (s.tls) serve(s, i);
            else if (!wifi) say(s, Phase::Waiting, "Waiting for Wi-Fi");
            else if (time(nullptr) < 1700000000) say(s, Phase::Waiting, "Waiting for the clock");  // certificates need it
            else if (seconds() >= s.retryAt) open(s);
        }
        if (!any) {
            Lock l;
            bool again = false;
            for (const Slot &s : s_slots) again |= s.dirty;
            if (!again) {
                s_running = false;
                break;
            }
        }
        // Until something arrives; 100 ms at most, for what the user types.
        fd_set r;
        FD_ZERO(&r);
        int top = -1;
        for (const Slot &s : s_slots)
            if (s.fd >= 0) {
                FD_SET(s.fd, &r);
                top = std::max(top, s.fd);
            }
        timeval tv = {0, 100000};
        {
            Lock l;
            if (s_events.size() >= kBehind) top = -2;
        }
        if (top == -2) vTaskDelay(pdMS_TO_TICKS(50));  // select would not wait
        else if (top < 0) vTaskDelay(pdMS_TO_TICKS(500));
        else select(top + 1, &r, nullptr, nullptr, &tv);
    }
    ESP_LOGI(TAG, "worker done, stack left %u", (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    vTaskDeleteWithCaps(nullptr);
}

bool sameLogin(const Server &a, const Server &b)
{
    return a.on == b.on && a.tls == b.tls && a.port == b.port && strcmp(a.host, b.host) == 0 && strcmp(a.nick, b.nick) == 0 &&
           strcmp(a.user, b.user) == 0 && strcmp(a.password, b.password) == 0;
}

}  // namespace

static void wakeWorker();  // under s_mutex

void setServers(const Server *list, int n)
{
    Lock l;
    for (int i = 0; i < kMaxServers; ++i) {
        Slot &s = s_slots[i];
        const Server now = i < n ? list[i] : Server();
        if (!sameLogin(s.cfg, now)) {
            s.dirty = true;
            s.left = false;
            s.status = LinkStatus();
        }
        s.cfg = now;
    }
    wakeWorker();
}

void reconnect(int server)
{
    if (server < 0 || server >= kMaxServers) return;
    Lock l;
    s_slots[server].dirty = true;
    s_slots[server].left = false;
    wakeWorker();
}

static void wakeWorker()
{
    bool any = false;
    for (const Slot &s : s_slots) any |= s.cfg.on && s.cfg.host[0] != 0 && !s.left;
    if (!any || s_running) return;
    s_running = true;
    // Idle priority (AGENTS §5: it decrypts); its stack in PSRAM, it writes no flash.
    if (xTaskCreatePinnedToCoreWithCaps(worker, "irc", kStack, nullptr, tskIDLE_PRIORITY, nullptr, tskNO_AFFINITY,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        s_running = false;
        ESP_LOGE(TAG, "no memory for the worker");
    }
}

LinkStatus linkStatus(int server)
{
    if (server < 0 || server >= kMaxServers) return LinkStatus();
    Lock l;
    return s_slots[server].status;
}

bool next(int *server, Event *out)
{
    Lock l;
    if (s_events.empty()) return false;
    *server = s_events.front().server;
    *out = std::move(s_events.front().e);
    s_events.pop_front();
    return true;
}

const char *type(int server, std::string_view target, std::string_view text)
{
    if (server < 0 || server >= kMaxServers) return "Not connected";
    Lock l;
    Slot &s = s_slots[server];
    if (!s.client) return "Not connected";
    const char *why = s.client->type(target, text);
    if (why == nullptr && text.size() >= 5 && (text[0] == '/' || text[0] == '\\') && strncasecmp(text.data() + 1, "quit", 4) == 0 &&
        (text.size() == 5 || text[5] == ' '))
        s.left = true;
    return why;
}

const char *registerAccount(int server, std::string_view email, std::string_view password, bool *nickServ)
{
    if (server < 0 || server >= kMaxServers) return "Not connected";
    Lock l;
    Slot &s = s_slots[server];
    if (!s.client) return "Not connected";
    if (!s.cfg.tls) return "Turn on TLS for this server first: others could read the password";
    return s.client->registerAccount(email, password, nickServ);
}

const char *confirmAccount(int server, std::string_view code)
{
    if (server < 0 || server >= kMaxServers) return "Not connected";
    Lock l;
    return s_slots[server].client ? s_slots[server].client->confirmAccount(code) : "Not connected";
}

void keepLogin(int server, const Server &now)
{
    if (server < 0 || server >= kMaxServers) return;
    Lock l;
    s_slots[server].cfg = now;
}

}  // namespace hb::irc
