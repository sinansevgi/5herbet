#include "hb_chat_log.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hb_alerts.h"
#include "hb_clock.h"
#include "hb_store.h"
#include "hb_tz.h"
#include "hb_zone_convert.h"

namespace hb::chat::log {

namespace {

const char *TAG = "chatlog";
constexpr const char *kDir = "/sd/Home/Messages";
constexpr size_t kTail = 16 * 1024;
constexpr int kReadBack = 100, kMaxLogs = 40;

struct Pending {
    char path[200];
    hb::json::Vec<char> text;
};
SemaphoreHandle_t s_mutex = nullptr;
hb::json::Vec<Pending> s_pending;
std::atomic<bool> s_failed{false};

void flush()
{
    hb::json::Vec<Pending> take;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    take.swap(s_pending);
    xSemaphoreGive(s_mutex);
    if (take.empty()) return;
    bool ok = true;
    for (const Pending &p : take) {
        char dir[200];
        snprintf(dir, sizeof dir, "%.*s", (int)(strrchr(p.path, '/') - p.path), p.path);
        ok = hb::store::makeDirs(dir) == ESP_OK && hb::store::append(p.path, p.text.data(), p.text.size()) == ESP_OK && ok;
    }
    if (!ok && !s_failed.exchange(true)) ESP_LOGE(TAG, "messages are not being kept");
    if (ok) s_failed = false;
}

void readOne(const char *dir, const char *file, const hb::time::Tz &tz, void (*line)(const char *, Message))
{
    char name[80], path[200];
    const char *dot = strrchr(file, '.');
    if (dot == nullptr || strcmp(dot, ".log") != 0 || (size_t)(dot - file) >= sizeof name) return;
    snprintf(name, sizeof name, "%.*s", (int)(dot - file), file);
    snprintf(path, sizeof path, "%s/%s", dir, file);
    uint64_t size = 0;
    hb::store::ReadFile *f = hb::store::openRead(path, &size);
    if (f == nullptr) return;
    const size_t n = (size_t)std::min<uint64_t>(size, kTail);
    hb::json::Vec<char> buf(n);
    const bool ok = n > 0 && hb::store::readAt(f, size - n, buf.data(), n) == ESP_OK;
    hb::store::closeRead(f);
    if (!ok) return;
    std::string_view all(buf.data(), n);
    if (size > n) all.remove_prefix(std::min(all.find('\n') + 1, all.size()));
    size_t from = all.size();
    for (int lines = 0; from > 0 && lines <= kReadBack; --from)
        if (all[from - 1] == '\n' && ++lines > kReadBack) break;
    all.remove_prefix(from);
    while (!all.empty()) {
        const size_t nl = std::min(all.find('\n'), all.size());
        char stamp[17];
        Message m;
        int y, mo, d, h, mi;
        if (parseLog(all.substr(0, nl), stamp, &m) && sscanf(stamp, "%d-%d-%d %d:%d", &y, &mo, &d, &h, &mi) == 5 && mo >= 1 && mo <= 12 &&
            d >= 1 && d <= 31 && h < 24 && mi < 60) {
            m.utc = hb::time::localToUtc(y, mo, d, h, mi, 0, tz);
            m.mine = strcmp(m.from, "me") == 0;
            if (m.mine) m.state = State::Sent;
            line(name, std::move(m));
        }
        all.remove_prefix(std::min(nl + 1, all.size()));
    }
}

}  // namespace

void start()
{
    if (s_mutex != nullptr) return;
    s_mutex = xSemaphoreCreateMutex();
    if (s_mutex == nullptr || !hb::alerts::addFlushHook(flush)) ESP_LOGE(TAG, "no room for the flush hook");
}

void write(const char *network, const char *name, const Message &m)
{
    if (s_mutex == nullptr || !hb::store::available()) return;
    const time_t t = (time_t)m.utc;
    struct tm l = {};
    localtime_r(&t, &l);
    char stamp[48], path[200], file[80], net[40];
    snprintf(stamp, sizeof stamp, "%04d-%02d-%02d %02d:%02d", l.tm_year + 1900, l.tm_mon + 1, l.tm_mday, l.tm_hour, l.tm_min);
    hb::json::Vec<char> line(m.text.size() + 80);
    const size_t n = logLine(m, stamp, line.data(), line.size());
    fileName(name, file, sizeof file);
    fileName(network, net, sizeof net);
    snprintf(path, sizeof path, "%s/%s/%s.log", kDir, net, file);
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    Pending *p = nullptr;
    for (Pending &q : s_pending)
        if (strcmp(q.path, path) == 0) p = &q;
    if (p == nullptr) {
        s_pending.push_back(Pending());
        p = &s_pending.back();
        snprintf(p->path, sizeof p->path, "%s", path);
    }
    p->text.insert(p->text.end(), line.data(), line.data() + n);
    xSemaphoreGive(s_mutex);
    hb::alerts::wake();
}

bool failed() { return s_failed; }

void readBack(const char *network, void (*line)(const char *name, Message m))
{
    hb::time::Tz tz;
    if (!hb::store::available() || !hb::time::parseTz(hb::time::homeZone().posix, &tz)) return;
    char net[40], dir[80];
    fileName(network, net, sizeof net);
    snprintf(dir, sizeof dir, "%s/%s", kDir, net);
    hb::json::Vec<std::string> files;
    hb::store::listDir(dir, [](const hb::store::DirEntry &e, void *ctx) {
        auto *f = static_cast<hb::json::Vec<std::string> *>(ctx);
        if (!e.dir && f->size() < (size_t)kMaxLogs) f->push_back(e.name);
    }, &files);
    for (const std::string &f : files) readOne(dir, f.c_str(), tz, line);
}

}  // namespace hb::chat::log
