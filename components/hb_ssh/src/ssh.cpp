#include "hb_ssh.h"
#include "hb_net.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <strings.h>
#include <unistd.h>

#include <cerrno>
#include <new>

#define LIBSSH_STATIC 1
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "libssh/libssh.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"

namespace hb::ssh {

namespace {

const char *TAG = "ssh";
constexpr size_t kIn = 32 * 1024, kOut = 4 * 1024, kStack = 24 * 1024;
constexpr int64_t kWifiGapUs = 8 * 1000000;
constexpr long kTimeoutS = 10;

struct Session {
    Host host;
    char key[600] = "";
    char command[128] = "";
    char typed[64] = "";
    int cols = 80, rows = 24;
};
Session *s = nullptr;            // the worker's while it runs; the asks go through s_mutex
SemaphoreHandle_t s_mutex = nullptr, s_answered = nullptr;
StreamBufferHandle_t s_in = nullptr, s_out = nullptr;
Status s_status;
int64_t s_openAt = 0;
std::atomic<bool> s_running{false}, s_stop{false}, s_trusted{false}, s_gaveUp{false};
std::atomic<uint32_t> s_size{0};  // cols << 16 | rows, 0 = no change

struct Lock {
    Lock() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(s_mutex); }
};

void phase(Phase p)
{
    Lock l;
    s_status.phase = p;
}

void closed(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void closed(const char *fmt, ...)
{
    char t[sizeof(Status::said)];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    ESP_LOGI(TAG, "closed: %s", t);
    Lock l;
    snprintf(s_status.said, sizeof s_status.said, "%s", t);
}

bool waitForAnswer()
{
    while (!s_stop)
        if (xSemaphoreTake(s_answered, pdMS_TO_TICKS(200)) == pdTRUE) return true;
    return false;
}

// R5: a host is trusted the first time by the user, and never again silently.
bool hostKeyOk(ssh_session ses)
{
    ssh_key key = nullptr;
    unsigned char *hash = nullptr;
    size_t len = 0;
    char *text = nullptr;
    if (ssh_get_server_publickey(ses, &key) == SSH_OK && ssh_get_publickey_hash(key, SSH_PUBLICKEY_HASH_SHA256, &hash, &len) == 0)
        text = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, hash, len);
    char print[sizeof(Status::fingerprint)] = "";
    if (text != nullptr) snprintf(print, sizeof print, "%s", text);
    ESP_LOGI(TAG, "host key %s %s", key ? ssh_key_type_to_char(ssh_key_type(key)) : "?", print);
    ssh_string_free_char(text);
    if (hash) ssh_clean_pubkey_hash(&hash);
    if (key) ssh_key_free(key);
    if (print[0] == 0) {
        closed("The host showed no key that can be checked");
        return false;
    }
    const KeyCheck check = checkKey(s->host, print);
    {
        Lock l;
        snprintf(s_status.fingerprint, sizeof s_status.fingerprint, "%s", print);
        s_status.keyChanged = check == KeyCheck::Changed;
    }
    if (check == KeyCheck::Same) return true;
    if (check == KeyCheck::Changed) {
        closed("The host key of %s has changed - this could be an attack. Not connected", s->host.name);
        return false;
    }
    phase(Phase::AskHostKey);
    if (!waitForAnswer() || !s_trusted) {
        closed("Not connected: its key was not trusted");
        return false;
    }
    phase(Phase::Connecting);
    return true;
}

// Servers with PAM ask for the password as a question of theirs.
int answerPrompts(ssh_session ses, const char *password)
{
    int rc = ssh_userauth_kbdint(ses, nullptr, nullptr);
    for (int round = 0; rc == SSH_AUTH_INFO && round < 5; ++round) {
        const int n = ssh_userauth_kbdint_getnprompts(ses);
        for (int i = 0; i < n; ++i) ssh_userauth_kbdint_setanswer(ses, (unsigned)i, password);
        rc = ssh_userauth_kbdint(ses, nullptr, nullptr);
    }
    return rc;
}

bool logIn(ssh_session ses)
{
    int rc = ssh_userauth_none(ses, nullptr);
    if (rc == SSH_AUTH_SUCCESS) return true;
    if (rc == SSH_AUTH_ERROR) {
        closed("%.140s", ssh_get_error(ses));
        return false;
    }
    if (s->host.useKey) {
        ssh_key key = nullptr;
        if (s->key[0] == 0 || ssh_pki_import_privkey_base64(s->key, nullptr, nullptr, nullptr, &key) != SSH_OK) {
            closed("The Tab5 has no key yet: make one in the host's dialog");
            return false;
        }
        rc = ssh_userauth_publickey(ses, nullptr, key);
        ssh_key_free(key);
        if (rc != SSH_AUTH_SUCCESS)
            closed("%s did not accept this Tab5's key for %s: is it in that user's ~/.ssh/authorized_keys?", s->host.name, s->host.user);
        return rc == SSH_AUTH_SUCCESS;
    }
    const int ways = ssh_userauth_list(ses, nullptr);
    char pass[sizeof(Session::typed)];
    snprintf(pass, sizeof pass, "%s", s->host.password);
    bool ok = false;
    for (int tries = 0; tries < 3 && !ok; ++tries) {
        if (pass[0] == 0) {
            phase(Phase::AskPassword);
            if (!waitForAnswer() || s_gaveUp) {
                closed("Not connected");
                return false;
            }
            Lock l;
            snprintf(pass, sizeof pass, "%s", s->typed);
            explicit_bzero(s->typed, sizeof s->typed);
            s_status.phase = Phase::Connecting;
        }
        rc = SSH_AUTH_DENIED;
        if (ways & SSH_AUTH_METHOD_PASSWORD) rc = ssh_userauth_password(ses, nullptr, pass);
        if (rc != SSH_AUTH_SUCCESS && (ways & SSH_AUTH_METHOD_INTERACTIVE)) rc = answerPrompts(ses, pass);
        ok = rc == SSH_AUTH_SUCCESS;
        explicit_bzero(pass, sizeof pass);
        if (rc == SSH_AUTH_ERROR) break;
    }
    if (!ok) closed("The password was not accepted");
    return ok;
}

// The terminal's modes (RFC 4254 §8: code, value). libssh would send those of a
// terminal it runs in; there is none here, and what it made up had no ONLCR:
// each line started where the last one ended. The rest is the host's default.
constexpr unsigned char kModes[] = {
    3,  0, 0, 0, 127,  // VERASE: Backspace sends DEL
    36, 0, 0, 0, 1,    // ICRNL
    42, 0, 0, 0, 1,    // IUTF8
    50, 0, 0, 0, 1,    // ISIG
    51, 0, 0, 0, 1,    // ICANON
    53, 0, 0, 0, 1,    // ECHO
    54, 0, 0, 0, 1,    // ECHOE
    70, 0, 0, 0, 1,    // OPOST
    72, 0, 0, 0, 1,    // ONLCR
    0,
};

void pump(ssh_session ses, ssh_channel ch)
{
    auto *buf = static_cast<char *>(heap_caps_malloc(4096, MALLOC_CAP_SPIRAM));
    if (buf == nullptr) return closed("Out of memory");
    bool ours = false, noWifi = false;
    int64_t offSince = 0;
    while (true) {
        if (s_stop) {
            ours = true;
            break;
        }
        // The socket itself learns of lost Wi-Fi minutes later. A short gap is ridden out.
        if (hb::net::status().state == hb::net::State::Connected) offSince = 0;
        else if (offSince == 0) offSince = esp_timer_get_time();
        else if (esp_timer_get_time() - offSince > kWifiGapUs) {
            noWifi = true;
            break;
        }
        if (const uint32_t size = s_size.exchange(0); size != 0) ssh_channel_change_pty_size(ch, (int)(size >> 16), (int)(size & 0xFFFF));
        size_t n = xStreamBufferReceive(s_out, buf, 1024, 0);
        if (n > 0) {
            if (ssh_channel_write(ch, buf, (uint32_t)n) == SSH_ERROR) break;
            Lock l;
            s_status.sent += (uint32_t)n;
        }
        // Reads only what the UI has room for: the host waits, nothing is lost.
        const size_t room = xStreamBufferSpacesAvailable(s_in);
        if (room < 4096) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        int got = ssh_channel_read_timeout(ch, buf, 4096, 0, 20);
        if (got == 0 || got == SSH_AGAIN) {
            const int err = ssh_channel_read_nonblocking(ch, buf, 4096, 1);
            if (err > 0) got = err;
        }
        if (got > 0) {
            xStreamBufferSend(s_in, buf, (size_t)got, 0);
            Lock l;
            s_status.received += (uint32_t)got;
            continue;
        }
        if (got == SSH_ERROR || ssh_channel_is_eof(ch) || ssh_channel_is_closed(ch) || !ssh_is_connected(ses)) break;
    }
    heap_caps_free(buf);
    if (ours) closed("Disconnected");
    // A cut connection closes the channel too: only a session still up was logged out of.
    else if (!noWifi && ssh_is_connected(ses) && (ssh_channel_is_eof(ch) || ssh_channel_is_closed(ch))) closed("Logged out");
    else closed(noWifi || hb::net::status().state != hb::net::State::Connected ? "Wi-Fi was lost" : "The connection was lost");
}

// Our own connection, handed to libssh: its own way calls getnameinfo(), whose
// ESP-IDF port refuses what it asks. Also a plain sentence for each failure.
int dial()
{
    char port[8];
    snprintf(port, sizeof port, "%u", (unsigned)s->host.port);
    addrinfo hints = {}, *list = nullptr;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(s->host.address, port, &hints, &list) != 0 || list == nullptr) {
        closed("There is no machine called %.60s on this network", s->host.address);
        return -1;
    }
    int fd = -1, err = 0;
    for (const addrinfo *a = list; a != nullptr && fd < 0 && !s_stop; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        err = ::connect(fd, a->ai_addr, a->ai_addrlen) == 0 ? 0 : errno;
        for (int64_t until = esp_timer_get_time() + kTimeoutS * 1000000; err == EINPROGRESS && !s_stop;) {
            fd_set w;
            FD_ZERO(&w);
            FD_SET(fd, &w);
            timeval tv = {0, 200000};
            if (select(fd + 1, nullptr, &w, nullptr, &tv) > 0) {
                socklen_t n = sizeof err;
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &n);
            } else if (esp_timer_get_time() > until) {
                err = ETIMEDOUT;
            }
        }
        if (err != 0 || s_stop) {
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(list);
    if (s_stop) closed("Not connected");
    else if (fd < 0) closed(err == ECONNREFUSED || err == ECONNRESET ? "%s is there, but takes no SSH on port %u" : "%s does not answer (port %u)", s->host.name, (unsigned)s->host.port);
    if (fd >= 0) {
        const int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);  // each key at once
        // A host that vanished is noticed after a minute, not never.
        const int idle = 30, every = 10, times = 3;
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof every);
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &times, sizeof times);
    }
    return fd;
}

void run()
{
    const int64_t t0 = esp_timer_get_time();
    const int fd = dial();
    if (fd < 0) return;
    ssh_session ses = ssh_new();
    if (ses == nullptr) {
        close(fd);
        return closed("Out of memory");
    }
    const unsigned port = s->host.port;
    const long timeout = kTimeoutS;
    const int no = 0;
    ssh_options_set(ses, SSH_OPTIONS_PROCESS_CONFIG, &no);  // there is no ~/.ssh here
    ssh_options_set(ses, SSH_OPTIONS_HOST, s->host.address);
    ssh_options_set(ses, SSH_OPTIONS_PORT, &port);
    ssh_options_set(ses, SSH_OPTIONS_USER, s->host.user);
    ssh_options_set(ses, SSH_OPTIONS_TIMEOUT, &timeout);
    ssh_options_set(ses, SSH_OPTIONS_FD, &fd);
    ssh_channel ch = nullptr;
    do {
        const int connected = ssh_connect(ses);
        char why[100];  // before the next call replaces it
        snprintf(why, sizeof why, "%s", ssh_get_error(ses));
        // libssh never closes a caller's socket on a normal end, but does on some
        // errors. Taken back as its own, it closes it exactly once on every path.
        ssh_options_set(ses, SSH_OPTIONS_FD, nullptr);
        if (connected != SSH_OK) {
            ESP_LOGW(TAG, "connect: %s", why);
            closed("%s does not speak SSH as we do: %.80s", s->host.name, why);
            break;
        }
        const int64_t t1 = esp_timer_get_time();
        ESP_LOGI(TAG, "%s: %s, cipher %s, key exchange %s, %d ms", s->host.address, ssh_get_serverbanner(ses), ssh_get_cipher_in(ses),
                 ssh_get_kex_algo(ses), (int)((t1 - t0) / 1000));
        if (!hostKeyOk(ses)) break;
        const int64_t t2 = esp_timer_get_time();
        if (!logIn(ses)) break;
        ESP_LOGI(TAG, "logged in, %d ms", (int)((esp_timer_get_time() - t2) / 1000));
        ch = ssh_channel_new(ses);
        bool ok = ch != nullptr && ssh_channel_open_session(ch) == SSH_OK;
        if (ok && s->command[0]) ok = ssh_channel_request_exec(ch, s->command) == SSH_OK;
        else if (ok) ok = ssh_channel_request_pty_size_modes(ch, "xterm", s->cols, s->rows, kModes, sizeof kModes) == SSH_OK && ssh_channel_request_shell(ch) == SSH_OK;
        if (!ok) {
            closed("Logged in, but no shell: %.90s", ssh_get_error(ses));
            break;
        }
        s_openAt = esp_timer_get_time();
        phase(Phase::Open);
        pump(ses, ch);
    } while (false);
    if (ch != nullptr) {
        ssh_channel_close(ch);
        ssh_channel_free(ch);
    }
    ssh_disconnect(ses);
    ssh_free(ses);
}

void worker(void *)
{
    run();
    ESP_LOGI(TAG, "session over: %u bytes in, %u out, worker stack free %u B, internal free %u KB", (unsigned)s_status.received,
             (unsigned)s_status.sent, (unsigned)uxTaskGetStackHighWaterMark(nullptr),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
    {
        Lock l;
        explicit_bzero(s->key, sizeof s->key);
        explicit_bzero(s->typed, sizeof s->typed);
        explicit_bzero(s->host.password, sizeof s->host.password);
        s_status.phase = Phase::Closed;
    }
    s_running = false;
    vTaskDeleteWithCaps(nullptr);
}

bool begin()
{
    if (s != nullptr) return true;
    s_mutex = xSemaphoreCreateMutex();
    s_answered = xSemaphoreCreateBinary();
    s_in = xStreamBufferCreateWithCaps(kIn, 1, MALLOC_CAP_SPIRAM);
    s_out = xStreamBufferCreateWithCaps(kOut, 1, MALLOC_CAP_SPIRAM);
    void *m = heap_caps_malloc(sizeof(Session), MALLOC_CAP_SPIRAM);
    // libssh wants a home folder for files it would read (~/.ssh); there is none.
    setenv("HOME", "/none", 1);
    if (!s_mutex || !s_answered || !s_in || !s_out || !m || ssh_init() != SSH_OK) return false;
    s = new (m) Session();
    return true;
}

}  // namespace

Status status()
{
    if (s == nullptr) return Status();
    Lock l;
    Status st = s_status;
    if (st.phase == Phase::Open) st.openMs = (uint32_t)((esp_timer_get_time() - s_openAt) / 1000);
    return st;
}

bool connect(const Host &host, const char *key, int cols, int rows, const char *command)
{
    if (s_running || !begin()) return false;
    xStreamBufferReset(s_in);
    xStreamBufferReset(s_out);
    xSemaphoreTake(s_answered, 0);
    *s = Session();
    s->host = host;
    snprintf(s->key, sizeof s->key, "%s", key ? key : "");
    snprintf(s->command, sizeof s->command, "%s", command ? command : "");
    s->cols = cols;
    s->rows = rows;
    s_stop = s_trusted = s_gaveUp = false;
    s_size = 0;
    {
        Lock l;
        s_status = Status();
        s_status.phase = Phase::Connecting;
    }
    s_running = true;
    // Idle priority (AGENTS §5: it decrypts); its stack in PSRAM, it writes no flash.
    if (xTaskCreatePinnedToCoreWithCaps(worker, "ssh", kStack, nullptr, tskIDLE_PRIORITY, nullptr, tskNO_AFFINITY,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        s_running = false;
        Lock l;
        s_status.phase = Phase::Closed;
        snprintf(s_status.said, sizeof s_status.said, "Out of memory");
    }
    return true;
}

void trust(bool yes)
{
    if (status().phase != Phase::AskHostKey) return;
    s_trusted = yes;
    xSemaphoreGive(s_answered);
}

void password(const char *text)
{
    if (status().phase != Phase::AskPassword) return;
    s_gaveUp = text == nullptr;
    if (text != nullptr) {
        Lock l;
        snprintf(s->typed, sizeof s->typed, "%s", text);
    }
    xSemaphoreGive(s_answered);
}

void disconnect() { s_stop = true; }

size_t read(char *buf, size_t n) { return s_in ? xStreamBufferReceive(s_in, buf, n, 0) : 0; }

size_t write(const char *buf, size_t n)
{
    if (s_out == nullptr || status().phase != Phase::Open) return 0;
    return xStreamBufferSend(s_out, buf, n, 0);
}

void resize(int cols, int rows) { s_size = (uint32_t)cols << 16 | (uint32_t)rows; }

bool makeKey(char *priv, size_t privLen, char *pub, size_t pubLen)
{
    if (!begin()) return false;
    ssh_key key = nullptr;
    char *a = nullptr, *b = nullptr;
    const bool ok = ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &key) == SSH_OK &&
                    ssh_pki_export_privkey_base64(key, nullptr, nullptr, nullptr, &a) == SSH_OK &&
                    ssh_pki_export_pubkey_base64(key, &b) == SSH_OK && strlen(a) < privLen && strlen(b) + 32 < pubLen;
    if (ok) {
        snprintf(priv, privLen, "%s", a);
        snprintf(pub, pubLen, "ssh-ed25519 %s tab5\n", b);
    }
    if (a) explicit_bzero(a, strlen(a));
    ssh_string_free_char(a);
    ssh_string_free_char(b);
    if (key) ssh_key_free(key);
    return ok;
}

}  // namespace hb::ssh
