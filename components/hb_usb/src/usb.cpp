#include "hb_usb.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>

#include "diskio_impl.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hb_board.h"
#include "usb/msc_host.h"
#include "usb/msc_host_vfs.h"
#include "usb/usb_host.h"

namespace hb::usb {

namespace {

using hb::copyplan::Plan;
using hb::copyplan::Text;

const char *TAG = "usb";
constexpr size_t kBuf = 64 * 1024;
// One USB transfer: its buffer is internal DMA memory, kept while the drive is in.
constexpr size_t kUsbPiece = 16 * 1024;
constexpr size_t kMaxEntries = 1000;

enum class Cmd : uint8_t { PowerOn, Eject, Attach, Detach, List, Copy };
struct Msg {
    Cmd cmd;
    uint8_t address = 0;
    msc_host_device_handle_t handle = nullptr;
};

struct Entry {
    char name[128];
    bool dir;
    uint32_t size;
    int64_t mtime;
};

// What the UI and the worker share, under s_mutex.
struct Shared {
    Status st;
    int64_t copyStart = 0;
    char wantDir[300] = "";   // to be read next
    char haveDir[300] = "";   // whose entries these are
    bool haveFailed = false;
    hb::json::Vec<Entry> entries;
    hb::json::Vec<Text> from;
    char toDir[300] = "";
    Clash answer = Clash::Skip;
    bool forAll = false;
};
Shared *s = nullptr;
SemaphoreHandle_t s_mutex = nullptr, s_answered = nullptr;
QueueHandle_t s_queue = nullptr;
std::atomic<bool> s_gone{true};   // no drive, or pulled out
std::atomic<bool> s_stop{false};
std::atomic<bool> s_listAsked{false};

// The worker's own.
bool s_hostUp = false;
msc_host_device_handle_t s_device = nullptr;
msc_host_vfs_handle_t s_vfs = nullptr;
char s_fatDrive[3] = "";  // FatFs's name of the volume: "2:"

struct Lock {
    Lock() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(s_mutex); }
};

void phase(Phase p)
{
    Lock l;
    s->st.phase = p;
    ++s->st.change;
}

void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char *fmt, ...)
{
    char t[sizeof(Status::said)];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    ESP_LOGI(TAG, "%s", t);
    Lock l;
    snprintf(s->st.said, sizeof s->st.said, "%s", t);
    ++s->st.saidId;
    ++s->st.change;
}

void send(const Msg &m) { xQueueSend(s_queue, &m, 0); }

// ---- the USB host ---------------------------------------------------------------------

void hostTask(void *)
{
    for (;;) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
    }
}

// On the MSC driver's task: only passes it on.
void onDevice(const msc_host_event_t *e, void *)
{
    if (e->event == msc_host_event_t::MSC_DEVICE_CONNECTED) {
        send({Cmd::Attach, e->device.address, nullptr});
    } else {
        s_gone = true;  // a running copy stops at its next piece
        send({Cmd::Detach, 0, e->device.handle});
    }
}

bool startHost()
{
    if (s_hostUp) return true;
    const usb_host_config_t host = {
        .skip_phy_setup = false,
        .root_port_unpowered = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
        .enum_filter_cb = nullptr,
        .fifo_settings_custom = {},
        .peripheral_map = 0,
    };
    esp_err_t err = usb_host_install(&host);
    if (err == ESP_OK && xTaskCreate(hostTask, "usb_host", 3072, nullptr, 5, nullptr) != pdPASS) err = ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
        const msc_host_driver_config_t msc = {
            .create_backround_task = true,
            .task_priority = 5,
            .stack_size = 3072,
            .core_id = tskNO_AFFINITY,
            .callback = onDevice,
            .callback_arg = nullptr,
        };
        err = msc_host_install(&msc);
    }
    if (err != ESP_OK) ESP_LOGE(TAG, "host: %s", esp_err_to_name(err));
    return s_hostUp = err == ESP_OK;
}

void unmount()
{
    s_gone = true;
    if (s_vfs != nullptr) msc_host_vfs_unregister(s_vfs);
    s_vfs = nullptr;
    if (s_device != nullptr) {
        const esp_err_t err = msc_host_uninstall_device(s_device);
        if (err != ESP_OK) ESP_LOGW(TAG, "device: %s", esp_err_to_name(err));
    }
    s_device = nullptr;
    Lock l;
    s->haveDir[0] = 0;
    s->entries.clear();
    s->st.name[0] = 0;
    s->st.total = s->st.free = 0;
}

// The drive's own strings are UTF-16 and padded; plain letters are enough.
void nameDrive()
{
    msc_host_device_info_t info = {};
    char n[sizeof(Status::name)] = "";
    if (msc_host_get_device_info(s_device, &info) == ESP_OK) {
        size_t o = 0;
        for (const wchar_t *w : {info.iManufacturer, info.iProduct}) {
            if (o > 0 && n[o - 1] != ' ') n[o++] = ' ';
            for (int i = 0; i < MSC_STR_DESC_SIZE && w[i] != 0 && o + 2 < sizeof n; ++i) {
                const char c = w[i] >= ' ' && w[i] < 127 ? (char)w[i] : ' ';
                if (c == ' ' && (o == 0 || n[o - 1] == ' ')) continue;
                n[o++] = c;
            }
        }
        while (o > 0 && n[o - 1] == ' ') --o;
        n[o] = 0;
    }
    Lock l;
    snprintf(s->st.name, sizeof s->st.name, "%s", n[0] ? n : "USB drive");
}

void readSpace()
{
    uint64_t total = 0, free = 0;
    if (esp_vfs_fat_info(hb::copyplan::kDrive, &total, &free) != ESP_OK) return;
    Lock l;
    s->st.total = total;
    s->st.free = free;
}

void attach(uint8_t address)
{
    if (s_device != nullptr) return;  // the first drive only (D5)
    phase(Phase::Reading);
    const int64_t t0 = esp_timer_get_time();
    esp_err_t err = msc_host_install_device(address, &s_device);
    if (err != ESP_OK) {
        s_device = nullptr;
        ESP_LOGW(TAG, "device: %s", esp_err_to_name(err));
        phase(Phase::NotDrive);
        say("What is plugged in did not answer as a drive");
        return;
    }
    s_gone = false;
    nameDrive();
    BYTE number = 0xFF;  // the volume the mount below takes
    if (ff_diskio_get_drive(&number) == ESP_OK) snprintf(s_fatDrive, sizeof s_fatDrive, "%c:", '0' + number % 10);
    esp_vfs_fat_mount_config_t mount = {};
    mount.format_if_mount_failed = false;  // never: it is the user's drive
    mount.max_files = 3;
    err = number == 0xFF ? ESP_ERR_NO_MEM : msc_host_vfs_register(s_device, hb::copyplan::kDrive, &mount, &s_vfs);
    if (err != ESP_OK) {
        s_vfs = nullptr;
        ESP_LOGW(TAG, "mount: %s", esp_err_to_name(err));
        if (s_gone) return;  // the Detach message follows
        phase(Phase::Unreadable);
        say("This drive has no FAT32 file system the Tab5 can read");
        return;
    }
    readSpace();
    phase(Phase::Ready);
    const Status st = status();
    char a[16], b[16];
    hb::copyplan::sizeText(st.free, a, sizeof a);
    hb::copyplan::sizeText(st.total, b, sizeof b);
    ESP_LOGI(TAG, "%s: %s free of %s, mounted in %d ms", st.name, a, b, (int)((esp_timer_get_time() - t0) / 1000));
    say("%s is in Files, under USB drive", st.name);
}

// ---- folders ------------------------------------------------------------------------------

int64_t fatTime(WORD date, WORD time)
{
    if (date == 0) return 0;
    struct tm t = {};
    t.tm_year = (date >> 9) + 80;
    t.tm_mon = ((date >> 5) & 15) - 1;
    t.tm_mday = date & 31;
    t.tm_hour = time >> 11;
    t.tm_min = (time >> 5) & 63;
    t.tm_sec = (time & 31) * 2;
    t.tm_isdst = -1;
    return mktime(&t);
}

// Entries of a folder on the drive, by FatFs itself: one pass, where the VFS
// needs a search of the whole folder for each file's size.
template <typename F>
bool eachOnDrive(const char *dir, F fn)
{
    char path[310];
    snprintf(path, sizeof path, "%s%s", s_fatDrive, dir + strlen(hb::copyplan::kDrive));
    auto *d = static_cast<FF_DIR *>(heap_caps_malloc(sizeof(FF_DIR), MALLOC_CAP_SPIRAM));
    auto *f = static_cast<FILINFO *>(heap_caps_malloc(sizeof(FILINFO), MALLOC_CAP_SPIRAM));
    bool ok = d != nullptr && f != nullptr && f_opendir(d, path[2] ? path : s_fatDrive) == FR_OK;
    if (ok) {
        for (;;) {
            if (s_gone || f_readdir(d, f) != FR_OK) {
                ok = false;
                break;
            }
            if (f->fname[0] == 0 || !fn(*f)) break;
        }
        f_closedir(d);
    }
    heap_caps_free(d);
    heap_caps_free(f);
    return ok;
}

void readFolder()
{
    s_listAsked = false;
    char dir[300];
    {
        Lock l;
        snprintf(dir, sizeof dir, "%s", s->wantDir);
    }
    if (dir[0] == 0 || s_vfs == nullptr) return;
    hb::json::Vec<Entry> found;
    const bool ok = eachOnDrive(dir, [&](const FILINFO &f) {
        if (f.fattrib & (AM_SYS | AM_HID)) return true;  // System Volume Information
        Entry e{};
        if (strlcpy(e.name, f.fname, sizeof e.name) >= sizeof e.name) return true;  // as Files does on the card
        e.dir = (f.fattrib & AM_DIR) != 0;
        e.size = (uint32_t)f.fsize;
        e.mtime = fatTime(f.fdate, f.ftime);
        found.push_back(e);
        return found.size() < kMaxEntries + 1;
    });
    Lock l;
    snprintf(s->haveDir, sizeof s->haveDir, "%s", dir);
    s->haveFailed = !ok;
    s->entries = std::move(found);
    ++s->st.change;
}

// ---- copying --------------------------------------------------------------------------------

enum class End : uint8_t { Ok, Stopped, Gone, ReadError, WriteError };

bool there(const char *path, bool *dir)
{
    struct stat st;
    if (stat(path, &st) != 0) return false;
    *dir = S_ISDIR(st.st_mode);
    return true;
}

// Adds `from` and all below it to the plan.
bool gather(Plan *p, const char *from, const char *toDir)
{
    struct stat st;
    if (stat(from, &st) != 0) return false;
    if (!hb::copyplan::add(p, from, toDir, S_ISDIR(st.st_mode), (uint32_t)st.st_size)) return false;
    // The plan is its own queue: a folder's entries go behind it.
    for (size_t i = p->items.size() - 1; i < p->items.size(); ++i) {
        if (!p->items[i].dir) continue;
        const Text src = p->items[i].from, dst = p->items[i].to;  // add() moves the vector
        bool ok = true;
        auto one = [&](const char *name, bool dir, uint32_t size) {
            Text path = src;
            path += '/';
            path += name;
            ok = hb::copyplan::add(p, path, dst, dir, size);
            return ok;
        };
        if (hb::copyplan::onDrive(src)) {
            const bool read = eachOnDrive(src.c_str(), [&](const FILINFO &f) {
                if (f.fattrib & (AM_SYS | AM_HID)) return true;
                return one(f.fname, (f.fattrib & AM_DIR) != 0, (uint32_t)f.fsize);
            });
            if (!read) return false;
        } else {
            struct Ctx {
                decltype(one) &fn;
                bool &ok;
            } ctx{one, ok};
            const esp_err_t err = hb::store::listDir(src.c_str(), [](const hb::store::DirEntry &e, void *c) {
                auto *x = static_cast<Ctx *>(c);
                if (x->ok) x->fn(e.name, e.dir, e.size);
            }, &ctx);
            if (err != ESP_OK) return false;
        }
        if (!ok || s_stop) return false;
    }
    return true;
}

End copyFile(const char *from, const char *to, bool replace, char *buf)
{
    const bool toCard = !hb::copyplan::onDrive(to);
    const int in = open(from, O_RDONLY);
    if (in < 0) return s_gone ? End::Gone : End::ReadError;
    hb::store::WriteFile *card = nullptr;
    int out = -1;
    char tmp[310];
    snprintf(tmp, sizeof tmp, "%s.tmp", to);
    if (toCard) card = hb::store::openWrite(to);
    else out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    End end = toCard ? (card ? End::Ok : End::WriteError) : (out >= 0 ? End::Ok : End::WriteError);

    while (end == End::Ok) {
        size_t n = 0;
        ssize_t r = 1;
        while (n < kBuf && r > 0) {
            r = read(in, buf + n, kUsbPiece);
            if (r > 0) n += (size_t)r;
        }
        if (r < 0) end = End::ReadError;
        if (n == 0 || end != End::Ok) break;
        if (toCard) {
            if (hb::store::writeChunk(card, buf, n) != ESP_OK) end = End::WriteError;
        } else {
            for (size_t o = 0; o < n && end == End::Ok; o += kUsbPiece) {
                const size_t piece = n - o < kUsbPiece ? n - o : kUsbPiece;
                if (write(out, buf + o, piece) != (ssize_t)piece) end = End::WriteError;
            }
        }
        {
            Lock l;
            s->st.done += n;
        }
        if (s_stop) end = End::Stopped;
        if (s_gone) end = End::Gone;
        if (s_listAsked) readFolder();  // the UI may look around meanwhile
    }
    close(in);
    if (s_gone) end = End::Gone;
    if (toCard) {
        if (card != nullptr && end != End::Ok) hb::store::abortWrite(card);
        else if (card != nullptr && hb::store::commitWrite(card, replace) != ESP_OK) end = End::WriteError;
    } else if (out >= 0) {
        if (end == End::Ok && fsync(out) != 0) end = End::WriteError;
        close(out);
        if (end == End::Ok) {
            if (replace) unlink(to);
            if (rename(tmp, to) != 0) end = End::WriteError;
        }
        if (end != End::Ok && !s_gone) unlink(tmp);
    }
    if (s_gone && end != End::Ok) end = End::Gone;
    return end;
}

// The user's answer for `name`; false when there will be none.
bool ask(const char *name, Clash *what, bool *forAll)
{
    xSemaphoreTake(s_answered, 0);
    {
        Lock l;
        s->st.asking = true;
        snprintf(s->st.item, sizeof s->st.item, "%s", name);
        ++s->st.change;
    }
    bool got = false;
    while (!got && !s_stop && !s_gone) {
        got = xSemaphoreTake(s_answered, pdMS_TO_TICKS(200)) == pdTRUE;
        if (s_listAsked) readFolder();
    }
    Lock l;
    s->st.asking = false;
    ++s->st.change;
    *what = s->answer;
    *forAll = s->forAll;
    return got;
}

void runCopy()
{
    hb::json::Vec<Text> from;
    char toDir[300];
    {
        Lock l;
        from.swap(s->from);
        snprintf(toDir, sizeof toDir, "%s", s->toDir);
    }
    const bool toCard = !hb::copyplan::onDrive(toDir);
    const char *where = toCard ? "card" : "USB drive";
    Plan plan;
    int copied = 0, skipped = 0;
    const auto run = [&]() -> void {
        if (!hb::copyplan::allowedTarget(toDir)) return say("Nothing is copied there: it is app data");
        if (s_vfs == nullptr) return say("No USB drive");
        if (!hb::store::available()) return say("No card");
        for (const Text &f : from) {
            if (gather(&plan, f.c_str(), toDir)) continue;
            if (plan.tooMany) return say("Too many files for one copy (over %u): copy its folders one by one", (unsigned)hb::copyplan::kMaxItems);
            if (plan.tooLong) return say("Not copied: a name or folder path in it is too long");
            return say(s_gone ? "USB drive removed - nothing was copied" : s_stop ? "Copy stopped" : "Not copied: it could not be read");
        }
        uint64_t free = 0, total = 0;
        if (toCard) hb::store::freeBytes(&free);
        else esp_vfs_fat_info(hb::copyplan::kDrive, &total, &free);
        if (hb::copyplan::needs(plan) > free) {
            char a[16], b[16];
            hb::copyplan::sizeText(hb::copyplan::needs(plan), a, sizeof a);
            hb::copyplan::sizeText(free, b, sizeof b);
            return say("Not enough room on the %s: %s needed, %s free", where, a, b);
        }
        {
            Lock l;
            s->st.bytes = plan.bytes;
            s->copyStart = esp_timer_get_time();
            ++s->st.change;
        }
        auto *buf = static_cast<char *>(heap_caps_aligned_alloc(64, kBuf, MALLOC_CAP_SPIRAM));
        if (buf == nullptr) return say("Not copied: out of memory");
        Clash rule = Clash::Skip;
        bool ruled = false;
        End end = End::Ok;
        const char *failed = "";
        for (const hb::copyplan::Item &it : plan.items) {
            Text to = it.to;
            const Text name(hb::copyplan::nameOf(it.from));
            bool isDir = false;
            const bool taken = there(to.c_str(), &isDir);
            if (it.dir) {
                // A folder that is there already takes the files in.
                if (taken && isDir) continue;
                if (taken || mkdir(to.c_str(), 0775) != 0) {
                    end = s_gone ? End::Gone : End::WriteError;
                    failed = it.from.c_str();
                    break;
                }
                continue;
            }
            bool replace = false;
            if (taken) {
                Clash what = rule;
                bool all = false;
                if (!ruled && !ask(name.c_str(), &what, &all)) {
                    end = s_gone ? End::Gone : End::Stopped;
                    break;
                }
                if (all) rule = what, ruled = true;
                if (what == Clash::Replace && isDir) what = Clash::KeepBoth;  // a file never replaces a folder
                if (what == Clash::Skip) {
                    ++skipped;
                    Lock l;
                    s->st.bytes -= it.size;
                    continue;
                }
                replace = what == Clash::Replace;
                if (!replace) {
                    const Text base = to.substr(0, to.size() - hb::copyplan::nameOf(to).size());
                    bool d;
                    int n = 2;
                    do to = base + hb::copyplan::otherName(name, n++);
                    while (there(to.c_str(), &d) && n < 1000);
                }
            }
            {
                Lock l;
                snprintf(s->st.item, sizeof s->st.item, "%s", name.c_str());
            }
            end = copyFile(it.from.c_str(), to.c_str(), replace, buf);
            if (end != End::Ok) {
                failed = it.from.c_str();
                break;
            }
            ++copied;
        }
        heap_caps_free(buf);
        const int ms = (int)((esp_timer_get_time() - s->copyStart) / 1000);
        const uint64_t done = status().done;
        ESP_LOGI(TAG, "copy: %d files, %u KB in %d ms, %u KB/s, stack free %u B", copied, (unsigned)(done / 1024), ms,
                 (unsigned)(ms > 0 ? done * 1000 / 1024 / (unsigned)ms : 0), (unsigned)uxTaskGetStackHighWaterMark(nullptr));
        const std::string_view f = hb::copyplan::nameOf(failed);
        const int fn = (int)(f.size() > 60 ? 60 : f.size());
        char size[16];
        hb::copyplan::sizeText(done, size, sizeof size);
        switch (end) {
            case End::Ok:
                if (skipped) say("Copied %d file%s to the %s, %d left as they were", copied, copied == 1 ? "" : "s", where, skipped);
                else say("Copied %d file%s (%s) to the %s", copied, copied == 1 ? "" : "s", size, where);
                break;
            case End::Stopped: say("Copy stopped - %d file%s copied", copied, copied == 1 ? "" : "s"); break;
            case End::Gone:
                if (f.empty()) say("USB drive removed - the copy stopped");
                else say("USB drive removed - the copy stopped; %.*s not copied", fn, f.data());
                break;
            case End::ReadError: say("%.*s could not be read - the copy stopped", fn, f.data()); break;
            case End::WriteError: say("The %s refused %.*s - the copy stopped", where, fn, f.data()); break;
        }
    };
    run();
    if (!toCard && s_vfs != nullptr && !s_gone) readSpace();
    {
        Lock l;
        s->st.copying = false;
        s->haveDir[0] = 0;  // read the folder again
        ++s->st.change;
    }
}

void worker(void *)
{
    for (;;) {
        Msg m;
        if (xQueueReceive(s_queue, &m, portMAX_DELAY) != pdTRUE) continue;
        switch (m.cmd) {
            case Cmd::PowerOn:
                if (!startHost()) {
                    phase(Phase::Failed);
                    break;
                }
                if (status().phase == Phase::Off || status().phase == Phase::Ejected) phase(Phase::Waiting);
                hb::board::setUsb5V(true);
                break;
            case Cmd::Eject: {
                const bool had = s_vfs != nullptr;
                unmount();
                hb::board::setUsb5V(false);
                phase(had ? Phase::Ejected : Phase::Off);
                if (had) say("The USB drive is safe to remove");
                break;
            }
            case Cmd::Attach: attach(m.address); break;
            case Cmd::Detach: {
                // The handle is ours unless attach() never got one.
                if (s_device == nullptr) {
                    if (status().phase != Phase::Ejected && status().phase != Phase::Off) phase(Phase::Waiting);
                    break;
                }
                unmount();
                phase(Phase::Waiting);
                break;
            }
            case Cmd::List: readFolder(); break;
            case Cmd::Copy: runCopy(); break;
        }
    }
}

bool begin()
{
    if (s != nullptr) return true;
    s_mutex = xSemaphoreCreateMutex();
    s_answered = xSemaphoreCreateBinary();
    s_queue = xQueueCreate(8, sizeof(Msg));
    void *m = heap_caps_malloc(sizeof(Shared), MALLOC_CAP_SPIRAM);
    if (s_mutex == nullptr || s_answered == nullptr || s_queue == nullptr || m == nullptr) return false;
    auto *sh = new (m) Shared();
    s = sh;
    // Idle priority (AGENTS §5), its stack in PSRAM: it never writes flash.
    if (xTaskCreatePinnedToCoreWithCaps(worker, "usb", 8192, nullptr, tskIDLE_PRIORITY, nullptr, tskNO_AFFINITY,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "no memory for the worker");
        s->st.phase = Phase::Failed;
    }
    return true;
}

}  // namespace

Status status()
{
    if (s == nullptr) return Status();
    Lock l;
    Status st = s->st;
    if (st.copying && s->copyStart != 0) st.elapsedMs = (uint32_t)((esp_timer_get_time() - s->copyStart) / 1000);
    return st;
}

void powerOn()
{
    if (begin()) send({Cmd::PowerOn});
}

void eject()
{
    if (s == nullptr) return;
    s_stop = true;
    send({Cmd::Eject});
}

bool listing(const char *dir, hb::store::DirFn fn, void *ctx, bool *failed)
{
    if (s == nullptr) return false;
    Lock l;
    *failed = false;
    if (strcmp(s->haveDir, dir) == 0) {
        *failed = s->haveFailed;
        for (const Entry &e : s->entries) fn(hb::store::DirEntry{e.name, e.dir, e.size, e.mtime}, ctx);
        return true;
    }
    if (s->st.phase != Phase::Ready) return false;
    snprintf(s->wantDir, sizeof s->wantDir, "%s", dir);
    if (!s_listAsked.exchange(true)) send({Cmd::List});
    return false;
}

bool copy(const hb::json::Vec<Text> &from, const char *toDir)
{
    if (s == nullptr) return false;
    {
        Lock l;
        if (s->st.copying) return false;
        s->from = from;
        snprintf(s->toDir, sizeof s->toDir, "%s", toDir);
        s->st.copying = true;
        s->st.asking = false;
        s->st.toCard = !hb::copyplan::onDrive(toDir);
        s->st.item[0] = 0;
        s->st.done = s->st.bytes = 0;
        s->copyStart = 0;
        ++s->st.change;
    }
    s_stop = false;
    send({Cmd::Copy});
    return true;
}

void stopCopy() { s_stop = true; }

void answer(Clash what, bool forAll)
{
    if (s == nullptr) return;
    {
        Lock l;
        s->answer = what;
        s->forAll = forAll;
    }
    xSemaphoreGive(s_answered);
}

bool busy() { return s != nullptr && status().copying; }

void logPort()
{
    usb_host_lib_info_t info = {};
    const esp_err_t err = s_hostUp ? usb_host_lib_info(&info) : ESP_ERR_INVALID_STATE;
    ESP_LOGI(TAG, "host: %s, %d devices, %d clients", esp_err_to_name(err), info.num_devices, info.num_clients);
    hb::board::logExpanders();
}

}  // namespace hb::usb
