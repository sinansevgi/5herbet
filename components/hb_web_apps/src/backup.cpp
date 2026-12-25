// Platform: Web desk's backup and restore (docs/apps/web-apps.md §6, R8). The
// archive's form and which names it may hold are tar.cpp's (pure, host-tested).
//
// A restore unpacks into folders beside the live ones; only when the whole
// archive is there is kReady written, and the next start, before any store
// opens, puts them in place. Each step of that can be cut off and done again.

#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hb_alerts.h"
#include "hb_clock.h"
#include "hb_schedule_store.h"
#include "hb_store.h"
#include "hb_tar.h"
#include "hb_web_apps.h"
#include "hb_web_call.h"
#include "routes.h"

namespace hb::webapps {

using hb::web::Call;

static const char *TAG = "backup";
static const char *kReady = "/sd/5herbet.new.ready";
static const char *kStagedApp = "/sd/5herbet.new", *kStagedHome = "/sd/Home/.new";
constexpr size_t kPiece = 32 * 1024;
constexpr size_t kWhole = 1024 * 1024;  // up to here a file is read whole before any of it is sent

struct Found {
    std::string name;
    bool dir;
    uint32_t size;
    int64_t mtime;
};

static std::vector<Found> list(const std::string &dir)
{
    std::vector<Found> v;
    hb::store::listDir(dir.c_str(), [](const hb::store::DirEntry &e, void *p) {
        static_cast<std::vector<Found> *>(p)->push_back({e.name, e.dir, e.size, e.mtime});
    }, &v);
    return v;
}

// ---- backup ---------------------------------------------------------------------------

// A store replaces a file by removing it and renaming the new one: for a moment
// it is not there. False: it stayed away, so it was deleted.
static bool waitFor(const char *path)
{
    for (int i = 0; i < 10; ++i) {
        if (hb::store::exists(path)) return true;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return false;
}

static bool sendFile(Call &c, const std::string &path, const std::string &name, const Found &f, uint8_t *buf)
{
    static const uint8_t kZeros[hb::tar::kBlock] = {};
    // Read before its size is written: a store may save it meanwhile.
    hb::store::Buffer whole;
    size_t size = f.size;
    hb::store::ReadFile *open = nullptr;
    if (f.size <= kWhole) {
        esp_err_t e = hb::store::readAll(path.c_str(), &whole, &size, kWhole);
        if (e == ESP_ERR_NOT_FOUND) {
            if (!waitFor(path.c_str())) return true;
            e = hb::store::readAll(path.c_str(), &whole, &size, kWhole);
        }
        if (e != ESP_OK) return false;
    } else {
        uint64_t now = 0;
        if ((open = hb::store::openRead(path.c_str(), &now)) == nullptr) return false;
        size = (size_t)now;
    }
    const size_t h = hb::tar::header(buf, name.c_str(), (uint32_t)size, f.mtime);
    bool ok = h > 0 && c.send(buf, h);
    if (open == nullptr) ok = ok && c.send(whole.get(), size);
    for (size_t at = 0; ok && open != nullptr && at < size; at += kPiece) {
        const size_t n = size - at < kPiece ? size - at : kPiece;
        ok = hb::store::readAt(open, at, buf, n) == ESP_OK && c.send(buf, n);
    }
    hb::store::closeRead(open);
    return ok && c.send(kZeros, hb::tar::padding(size));
}

void backupGet(Call &c)
{
    if (!hb::store::available()) return c.error("503 Service Unavailable", "No card in the Tab5");
    uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(kPiece, MALLOC_CAP_SPIRAM));
    if (buf == nullptr) return c.error("500 Internal Server Error", "Out of memory");
    hb::alerts::flushNow();
    char name[48] = "5herbet backup.tar";
    hb::time::scheduleRead([](const hb::time::Books &b, void *p) {
        if (b.trusted) snprintf(static_cast<char *>(p), 48, "5herbet %04d-%02d-%02d.tar", b.today.year, b.today.month, b.today.day);
    }, name);
    c.begin("application/x-tar", name);
    unsigned files = 0;
    bool ok = true;
    for (const hb::tar::Folder &f : hb::tar::kFolders) {
        std::vector<std::string> todo{""};
        while (ok && !todo.empty()) {
            const std::string rel = todo.back();
            todo.pop_back();
            for (const Found &e : list(f.live + rel)) {
                const std::string r = rel + "/" + e.name;
                // Wi-Fi names and passwords stay on the card.
                if (e.dir && strcmp(f.name, "5herbet") == 0 && r == "/net") continue;
                if (e.dir) {
                    todo.push_back(r);
                    continue;
                }
                // A save on its way, not a file.
                if (r.size() > 4 && r.compare(r.size() - 4, 4, ".tmp") == 0) continue;
                if (!(ok = sendFile(c, f.live + r, f.name + r, e, buf))) {
                    ESP_LOGE(TAG, "backup stopped at %s%s", f.live, r.c_str());
                    break;
                }
                ++files;
            }
        }
        if (!ok) break;
    }
    if (ok) {
        memset(buf, 0, hb::tar::kEnd);
        c.send(buf, hb::tar::kEnd);
        c.end();
        ESP_LOGI(TAG, "backup sent: %u files", files);
    } else {
        c.failed = true;  // the browser sees a download that broke, not a short one
    }
    heap_caps_free(buf);
}

// ---- restore ----------------------------------------------------------------------------

// Only ever the two folders this file unpacks into.
static bool clearStaged()
{
    bool ok = true;
    for (const char *root : {kStagedApp, kStagedHome}) {
        std::vector<std::string> todo{root}, dirs;
        while (!todo.empty()) {
            const std::string d = todo.back();
            todo.pop_back();
            hb::store::DirEntry st{};
            if (hb::store::statPath(d.c_str(), &st) != ESP_OK) continue;
            dirs.push_back(d);
            for (const Found &e : list(d)) {
                const std::string p = d + "/" + e.name;
                if (e.dir) todo.push_back(p);
                else ok = hb::store::removeFile(p.c_str()) == ESP_OK && ok;
            }
        }
        for (size_t i = dirs.size(); i-- > 0;) ok = hb::store::removeDir(dirs[i].c_str()) == ESP_OK && ok;
    }
    return ok;
}

struct Unpack : hb::tar::Reader::Sink {
    hb::store::WriteFile *w = nullptr;
    std::string dir;  // the last one made
    unsigned files = 0;
    const char *why = nullptr;

    bool stop(const char *t)
    {
        why = t;
        return false;
    }
    bool file(const char *path, uint64_t size) override
    {
        char to[hb::tar::kMaxPath + 32];
        if (!hb::tar::stagePath(path, to, sizeof to)) return stop("This is not a backup of a Tab5");
        if (size > UINT32_MAX) return stop("A file in it is too large for the card");
        const std::string d(to, (size_t)(strrchr(to, '/') - to));
        if (d != dir && hb::store::makeDirs(d.c_str()) != ESP_OK) return stop("The card could not be written");
        dir = d;
        w = hb::store::openWrite(to);
        return w != nullptr || stop("The card could not be written");
    }
    bool data(const uint8_t *p, size_t n) override
    {
        return hb::store::writeChunk(w, p, n) == ESP_OK || stop("The card could not be written - is it full?");
    }
    bool fileEnd() override
    {
        hb::store::WriteFile *f = w;
        w = nullptr;
        ++files;
        return hb::store::commitWrite(f, true) == ESP_OK || stop("The card could not be written");
    }
};

// Takes in what is still being sent (to a limit) before answering: a browser
// cut off while it sends shows a broken connection, not the reason.
static void refuse(Call &c, const char *status, const char *why)
{
    static uint8_t sink[1024];  // one request at a time
    for (size_t got = 0; got < 16 * 1024 * 1024;) {
        const int n = c.receive(sink, sizeof sink);
        if (n <= 0) break;
        got += (size_t)n;
    }
    c.error(status, why);
}

// What unpacks an archive: 1.7 KB, too much for the server task's stack.
struct Job {
    Unpack u;
    hb::tar::Reader r{u};
};
struct FreeJob {
    void operator()(Job *j) const
    {
        j->~Job();
        heap_caps_free(j);
    }
};

void restorePut(Call &c)
{
    if (!hb::store::available()) return refuse(c, "503 Service Unavailable", "No card in the Tab5");
    uint64_t room = 0;
    if (hb::store::freeBytes(&room) != ESP_OK || c.left + kWhole > room)
        return refuse(c, "507 Insufficient Storage", "Not enough space on the card");
    uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(kPiece, MALLOC_CAP_SPIRAM));
    void *jobMem = heap_caps_malloc(sizeof(Job), MALLOC_CAP_SPIRAM);
    if (buf == nullptr || jobMem == nullptr) {
        heap_caps_free(buf);
        heap_caps_free(jobMem);
        return refuse(c, "500 Internal Server Error", "Out of memory");
    }
    const std::unique_ptr<Job, FreeJob> job(new (jobMem) Job);
    Unpack &u = job->u;
    hb::tar::Reader &r = job->r;
    bool ok = clearStaged() || u.stop("The card could not be written");
    int n = 0;
    while (ok && (n = c.receive(buf, kPiece)) > 0) ok = r.feed(buf, (size_t)n);
    heap_caps_free(buf);
    hb::store::abortWrite(u.w);
    if (ok && (n < 0 || !r.complete())) ok = u.stop("The backup is not complete");
    if (ok && u.files == 0) ok = u.stop("The backup is empty");
    char note[64];
    snprintf(note, sizeof note, "%u files\n", u.files);
    if (ok && hb::store::writeAtomic(kReady, note, strlen(note)) != ESP_OK) ok = u.stop("The card could not be written");
    if (!ok) {
        ESP_LOGE(TAG, "restore refused: %s", u.why != nullptr ? u.why : "damaged archive");
        clearStaged();
        return refuse(c, "400 Bad Request", u.why != nullptr ? u.why : "This file is damaged, or not a backup");
    }
    ESP_LOGI(TAG, "restore: %u files unpacked, restarting to put them in place", u.files);
    c.ok();
    hb::alerts::flushNow();
    vTaskDelay(pdMS_TO_TICKS(1000));  // the answer leaves first
    esp_restart();
}

void finishRestore()
{
    if (!hb::store::available() || !hb::store::exists(kReady)) return;
    bool ok = true;
    for (const hb::tar::Folder &f : hb::tar::kFolders) {
        hb::store::DirEntry st{};
        if (hb::store::statPath(f.staged, &st) != ESP_OK) continue;  // not in the backup, or in place already
        if (hb::store::statPath(f.live, &st) == ESP_OK) {
            std::string aside = f.aside;
            for (int i = 2; hb::store::statPath(aside.c_str(), &st) == ESP_OK; ++i) aside = std::string(f.aside) + " " + std::to_string(i);
            if (hb::store::renamePath(f.live, aside.c_str()) != ESP_OK) {
                ok = false;
                continue;
            }
            ESP_LOGW(TAG, "restore: %s kept as %s", f.live, aside.c_str());
        }
        ok = hb::store::renamePath(f.staged, f.live) == ESP_OK && ok;
    }
    if (!ok) {
        ESP_LOGE(TAG, "restore not finished: tried again at the next start");
        return;
    }
    // The saved Wi-Fi networks are not in a backup: they come along.
    for (int i = 1; i < 100; ++i) {
        std::string from = hb::tar::kFolders[0].aside;
        std::string next = from + " " + std::to_string(i + 1);
        if (i > 1) from += " " + std::to_string(i);
        hb::store::DirEntry st{};
        if (hb::store::statPath(next.c_str(), &st) == ESP_OK) continue;  // a later one is there
        hb::store::Buffer b;
        size_t len = 0;
        if (hb::store::readAll((from + "/net/wifi.json").c_str(), &b, &len) == ESP_OK && !hb::store::exists("/sd/5herbet/net/wifi.json") &&
            hb::store::makeDirs("/sd/5herbet/net") == ESP_OK)
            hb::store::writeAtomic("/sd/5herbet/net/wifi.json", b.get(), len);
        break;
    }
    hb::store::DirEntry st{};
    if (hb::store::statPath(kStagedHome, &st) == ESP_OK) hb::store::removeDir(kStagedHome);
    hb::store::removeFile(kReady);
    ESP_LOGI(TAG, "restore finished");
}

}  // namespace hb::webapps
