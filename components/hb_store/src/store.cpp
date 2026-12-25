// Platform: file I/O only. The recovery decision is recovery.cpp's.

#include "hb_store.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hb_board.h"
#include "hb_store_recovery.h"
#include "esp_timer.h"
#include "ff.h"

namespace hb::store {

static const char *TAG = "store";
static SemaphoreHandle_t s_mutex = xSemaphoreCreateMutex();

void FreeDeleter::operator()(char *p) const { heap_caps_free(p); }

bool available() { return hb::board::sdMounted(); }

static bool makeDir(const char *path)
{
    if (mkdir(path, 0775) == 0 || errno == EEXIST) return true;
    ESP_LOGE(TAG, "mkdir %s: %s", path, strerror(errno));
    return false;
}

esp_err_t prepareDir(const char *dir)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    const std::string path = std::string(kRoot) + "/" + dir;
    if (!makeDir(kRoot) || !makeDir(path.c_str())) return ESP_FAIL;

    std::vector<std::string> names;
    DIR *d = opendir(path.c_str());
    if (d == nullptr) return ESP_FAIL;
    while (struct dirent *e = readdir(d)) names.emplace_back(e->d_name);
    closedir(d);

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    for (const RecoveryAction &a : recoveryActions(names)) {
        const std::string tmp = path + "/" + a.tmp, target = path + "/" + a.target;
        if (a.kind == RecoveryAction::PromoteTmp) {
            const int r = rename(tmp.c_str(), target.c_str());
            ESP_LOGW(TAG, "recovery: promoted %s%s", tmp.c_str(), r == 0 ? "" : " — FAILED");
        } else {
            const int r = unlink(tmp.c_str());
            ESP_LOGW(TAG, "recovery: dropped stale %s%s", tmp.c_str(), r == 0 ? "" : " — FAILED");
        }
    }
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

struct ReadFile {
    int fd;
};

ReadFile *openRead(const char *path, uint64_t *size)
{
    if (!available()) return nullptr;
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return nullptr;
    struct stat st;
    if (fstat(fd, &st) != 0) {
        close(fd);
        return nullptr;
    }
    if (size) *size = (uint64_t)st.st_size;
    ReadFile *f = (ReadFile *)heap_caps_malloc(sizeof(ReadFile), MALLOC_CAP_SPIRAM);
    if (f == nullptr) {
        close(fd);
        return nullptr;
    }
    f->fd = fd;
    return f;
}

esp_err_t readAt(ReadFile *f, uint64_t offset, void *buf, size_t len)
{
    if (f == nullptr) return ESP_ERR_INVALID_ARG;
    if (lseek(f->fd, (off_t)offset, SEEK_SET) != (off_t)offset) return ESP_FAIL;
    size_t got = 0;
    while (got < len) {
        const ssize_t r = read(f->fd, (char *)buf + got, len - got);
        if (r <= 0) return ESP_FAIL;
        got += (size_t)r;
    }
    return ESP_OK;
}

void closeRead(ReadFile *f)
{
    if (f == nullptr) return;
    close(f->fd);
    heap_caps_free(f);
}

esp_err_t readAll(const char *path, Buffer *out, size_t *len, size_t maxLen)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    struct stat st;
    if (stat(path, &st) != 0) {
        if (errno == ENOENT) return ESP_ERR_NOT_FOUND;
        ESP_LOGE(TAG, "%s: stat: %s", path, strerror(errno));
        return ESP_FAIL;
    }
    FILE *f = fopen(path, "rb");
    if (f == nullptr) {
        ESP_LOGE(TAG, "%s: open: %s", path, strerror(errno));
        return ESP_FAIL;
    }
    if ((size_t)st.st_size > maxLen) {
        fclose(f);
        ESP_LOGE(TAG, "%s: unreadable or larger than %u bytes", path, (unsigned)maxLen);
        return ESP_ERR_INVALID_SIZE;
    }
    const size_t n = (size_t)st.st_size;
    char *buf = (char *)heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM);
    if (buf == nullptr) {
        fclose(f);
        return ESP_ERR_NO_MEM;
    }
    const size_t got = fread(buf, 1, n, f);
    fclose(f);
    if (got != n) {
        heap_caps_free(buf);
        ESP_LOGE(TAG, "%s: short read %u/%u", path, (unsigned)got, (unsigned)n);
        return ESP_FAIL;
    }
    buf[n] = '\0';
    out->reset(buf);
    *len = n;
    return ESP_OK;
}

esp_err_t writeAtomic(const char *path, const void *data, size_t len)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    const std::string tmp = std::string(path) + ".tmp";
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    esp_err_t err = ESP_FAIL;
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (fd < 0) {
        ESP_LOGE(TAG, "%s: open: %s", tmp.c_str(), strerror(errno));
    } else {
        const ssize_t w = write(fd, data, len);
        const bool ok = w == (ssize_t)len && fsync(fd) == 0;
        close(fd);
        if (!ok) {
            ESP_LOGE(TAG, "%s: write/fsync failed (%d of %u): %s", tmp.c_str(), (int)w, (unsigned)len,
                     strerror(errno));
            unlink(tmp.c_str());  // the target is untouched
        } else if (unlink(path) != 0 && errno != ENOENT) {
            ESP_LOGE(TAG, "%s: remove: %s", path, strerror(errno));
        } else if (rename(tmp.c_str(), path) != 0) {
            // The target is gone and the .tmp is whole: boot recovery promotes it.
            ESP_LOGE(TAG, "%s: rename: %s", path, strerror(errno));
        } else {
            err = ESP_OK;
        }
    }
    xSemaphoreGive(s_mutex);
    return err;
}

esp_err_t append(const char *path, const void *data, size_t len)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0664);
    bool ok = fd >= 0 && write(fd, data, len) == (ssize_t)len && fsync(fd) == 0;
    if (!ok) ESP_LOGE(TAG, "%s: append: %s", path, strerror(errno));
    if (fd >= 0) close(fd);
    xSemaphoreGive(s_mutex);
    return ok ? ESP_OK : ESP_FAIL;
}

struct WriteFile {
    int fd;
    char path[256];
    char tmp[260];
};

WriteFile *openWrite(const char *path)
{
    if (!available()) return nullptr;
    auto *f = static_cast<WriteFile *>(heap_caps_malloc(sizeof(WriteFile), MALLOC_CAP_SPIRAM));
    if (f == nullptr) return nullptr;
    if (snprintf(f->path, sizeof f->path, "%s", path) >= (int)sizeof f->path) {
        heap_caps_free(f);
        return nullptr;
    }
    snprintf(f->tmp, sizeof f->tmp, "%s.tmp", path);
    f->fd = open(f->tmp, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (f->fd < 0) {
        ESP_LOGE(TAG, "%s: open: %s", f->tmp, strerror(errno));
        heap_caps_free(f);
        return nullptr;
    }
    return f;
}

esp_err_t writeChunk(WriteFile *f, const void *data, size_t len)
{
    if (f == nullptr) return ESP_ERR_INVALID_ARG;
    size_t done = 0;
    while (done < len) {
        const ssize_t w = write(f->fd, static_cast<const char *>(data) + done, len - done);
        if (w <= 0) {
            ESP_LOGE(TAG, "%s: write: %s", f->tmp, strerror(errno));
            return ESP_FAIL;
        }
        done += (size_t)w;
    }
    return ESP_OK;
}

void abortWrite(WriteFile *f)
{
    if (f == nullptr) return;
    close(f->fd);
    unlink(f->tmp);
    heap_caps_free(f);
}

esp_err_t commitWrite(WriteFile *f, bool replace)
{
    if (f == nullptr) return ESP_ERR_INVALID_ARG;
    const bool synced = fsync(f->fd) == 0;
    const bool closed = close(f->fd) == 0;
    esp_err_t err = ESP_FAIL;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    struct stat st;
    const bool there = stat(f->path, &st) == 0;
    if (!synced || !closed) {
        ESP_LOGE(TAG, "%s: fsync/close: %s", f->tmp, strerror(errno));
    } else if (there && (!replace || S_ISDIR(st.st_mode))) {
        err = ESP_ERR_INVALID_STATE;
    } else if (there && unlink(f->path) != 0) {
        ESP_LOGE(TAG, "%s: remove: %s", f->path, strerror(errno));
    } else if (rename(f->tmp, f->path) != 0) {
        ESP_LOGE(TAG, "%s: rename: %s", f->tmp, strerror(errno));
    } else {
        err = ESP_OK;
    }
    if (err != ESP_OK) unlink(f->tmp);
    xSemaphoreGive(s_mutex);
    heap_caps_free(f);
    return err;
}

esp_err_t quarantine(const char *path, int64_t utc)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    char bad[160];
    snprintf(bad, sizeof(bad), "%s.bad-%lld", path, (long long)utc);
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const int r = rename(path, bad);
    xSemaphoreGive(s_mutex);
    if (r != 0) {
        ESP_LOGE(TAG, "quarantine %s: %s", path, strerror(errno));
        return ESP_FAIL;
    }
    ESP_LOGW(TAG, "malformed file kept as %s", bad);
    return ESP_OK;
}

esp_err_t removeFile(const char *path)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const int r = unlink(path);
    const int e = errno;
    xSemaphoreGive(s_mutex);
    if (r == 0) return ESP_OK;
    if (e == ENOENT) return ESP_ERR_NOT_FOUND;
    ESP_LOGE(TAG, "remove %s: %s", path, strerror(e));
    return ESP_FAIL;
}

bool exists(const char *path)
{
    struct stat st;
    return available() && stat(path, &st) == 0;
}

esp_err_t listDir(const char *path, DirFn fn, void *ctx)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    DIR *d = opendir(path);
    if (d == nullptr) return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    std::string full;
    while (struct dirent *e = readdir(d)) {
        const char *n = e->d_name;
        if (strcmp(n, ".") == 0 || strcmp(n, "..") == 0) continue;
        const size_t len = strlen(n);
        if (len > 4 && strcmp(n + len - 4, ".tmp") == 0) continue;
        full.assign(path).append("/").append(n);
        struct stat st;
        DirEntry de{n, e->d_type == DT_DIR, 0, 0};
        if (stat(full.c_str(), &st) == 0) {
            de.dir = S_ISDIR(st.st_mode);
            de.size = de.dir ? 0 : (uint32_t)st.st_size;
            de.mtime = (int64_t)st.st_mtime;
        }
        fn(de, ctx);
    }
    closedir(d);
    return ESP_OK;
}

esp_err_t statPath(const char *path, DirEntry *out)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    struct stat st;
    if (stat(path, &st) != 0) return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    const char *slash = strrchr(path, '/');
    *out = DirEntry{slash != nullptr ? slash + 1 : path, S_ISDIR(st.st_mode),
                    S_ISDIR(st.st_mode) ? 0u : (uint32_t)st.st_size, (int64_t)st.st_mtime};
    return ESP_OK;
}

esp_err_t makeDirs(const char *path)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    std::string p(path);
    for (size_t i = 1; i <= p.size(); ++i) {
        if (i < p.size() && p[i] != '/') continue;
        const std::string part = p.substr(0, i);
        if (part == "/sd") continue;  // the mount point itself
        if (!makeDir(part.c_str())) return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t freeBytes(uint64_t *out)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    uint64_t total = 0;
    // The user's files decide whether the card is full: Home's volume.
    return esp_vfs_fat_info(hb::board::homeVolume(), &total, out);
}

esp_err_t prepareHome()
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    if (!makeDir(kHome)) return ESP_FAIL;
    for (const char *d : kHomeFolders)
        if (!makeDir(d)) return ESP_FAIL;
    return ESP_OK;
}

// ---- the one-time move of Home to partition 2 ------------------------------------------

namespace {

constexpr const char *kHomeMoved = "/sd/5herbet/home-moved.txt";

struct MoveCount {
    unsigned files = 0, dirs = 0, kept = 0, failed = 0;
    uint64_t bytes = 0;
};

// Copies one file `from` (partition 1, FatFs path) to `to` (partition 2).
bool copyOne(const char *from, const char *to, const FILINFO &src, uint8_t *buf, size_t bufLen)
{
    std::string part = std::string(to) + ".part";
    // A FIL carries a sector buffer (4 KB here): in PSRAM, not on the boot task's stack.
    struct Pair {
        FIL in, out;
    };
    std::unique_ptr<Pair, void (*)(Pair *)> fp(static_cast<Pair *>(heap_caps_malloc(sizeof(Pair), MALLOC_CAP_SPIRAM)),
                                              [](Pair *x) { heap_caps_free(x); });
    if (!fp) return false;
    FIL &in = fp->in, &out = fp->out;
    if (f_open(&in, from, FA_READ) != FR_OK) return false;
    if (f_open(&out, part.c_str(), FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
        f_close(&in);
        return false;
    }
    bool ok = true;
    uint64_t done = 0;
    for (;;) {
        UINT got = 0, put = 0;
        if (f_read(&in, buf, bufLen, &got) != FR_OK) {
            ok = false;
            break;
        }
        if (got == 0) break;
        if (f_write(&out, buf, got, &put) != FR_OK || put != got) {
            ok = false;
            break;
        }
        done += got;
    }
    f_close(&in);
    ok = f_sync(&out) == FR_OK && ok;
    f_close(&out);
    FILINFO fi;
    const uint32_t size = (uint32_t)src.fsize;
    ok = ok && done == size && f_stat(part.c_str(), &fi) == FR_OK && fi.fsize == size;
    if (ok) ok = f_rename(part.c_str(), to) == FR_OK;
    if (ok) {  // the user's dates travel with their files
        FILINFO t{};
        t.fdate = src.fdate;
        t.ftime = src.ftime;
        f_utime(to, &t);
    }
    if (!ok) f_unlink(part.c_str());
    return ok;
}

}  // namespace

// The first move (2026-12-19) copied without dates: give each copy its old
// copy's date where the name and size match. Timestamps only; once (marker).
void restoreDates()
{
    constexpr const char *kDated = "/sd/5herbet/home-dates.txt";
    struct stat st;
    if (stat(kDated, &st) == 0) return;
    const std::string src0 = std::string(hb::board::sdDrive()) + "/Home";
    const std::string dst0 = hb::board::homeDrive();
    unsigned fixed = 0;
    std::vector<std::string> todo{""};
    FILINFO fi;
    while (!todo.empty()) {
        const std::string rel = todo.back();
        todo.pop_back();
        FF_DIR d;
        if (f_opendir(&d, (src0 + rel).c_str()) != FR_OK) continue;
        while (f_readdir(&d, &fi) == FR_OK && fi.fname[0] != 0) {
            const std::string r = rel + "/" + fi.fname;
            if (fi.fattrib & AM_DIR) {
                todo.push_back(r);
                continue;
            }
            FILINFO there;
            if (f_stat((dst0 + r).c_str(), &there) != FR_OK || there.fsize != fi.fsize) continue;
            if (there.fdate == fi.fdate && there.ftime == fi.ftime) continue;
            FILINFO t{};
            t.fdate = fi.fdate;
            t.ftime = fi.ftime;
            if (f_utime((dst0 + r).c_str(), &t) == FR_OK) ++fixed;
        }
        f_closedir(&d);
    }
    ESP_LOGI(TAG, "Home move: dates restored on %u copies", fixed);
    char note[] = "Dates of the moved Home files restored from partition 1.\n";
    writeAtomic(kDated, note, sizeof note - 1);
}

esp_err_t moveHomeOnce()
{
    if (!available() || !hb::board::homeOnOwnPartition()) return ESP_OK;
    struct stat st;
    if (stat(kHomeMoved, &st) == 0) {  // done before
        restoreDates();
        return ESP_OK;
    }
    const std::string src0 = std::string(hb::board::sdDrive()) + "/Home";
    const std::string dst0 = hb::board::homeDrive();
    FILINFO fi;
    if (f_stat(src0.c_str(), &fi) != FR_OK || !(fi.fattrib & AM_DIR)) {
        ESP_LOGI(TAG, "Home: nothing to move from partition 1");
        char note[] = "No old Home on partition 1 to move.\n";
        writeAtomic(kHomeMoved, note, sizeof note - 1);
        return ESP_OK;
    }
    constexpr size_t kBuf = 32 * 1024;
    uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(kBuf, MALLOC_CAP_SPIRAM));
    if (buf == nullptr) return ESP_ERR_NO_MEM;
    const int64_t t0 = esp_timer_get_time();
    MoveCount n;
    // Folders to walk, relative to Home ("" is Home itself); iterative, so the
    // boot task's stack does not grow with the depth.
    std::vector<std::string> todo{""};
    while (!todo.empty()) {
        const std::string rel = todo.back();
        todo.pop_back();
        const std::string from = src0 + rel, to = dst0 + rel;
        if (!rel.empty()) {
            const FRESULT r = f_mkdir(to.c_str());
            if (r != FR_OK && r != FR_EXIST) {
                ESP_LOGE(TAG, "Home move: cannot make %s (%d)", to.c_str(), (int)r);
                ++n.failed;
                continue;
            }
            ++n.dirs;
        }
        FF_DIR d;
        if (f_opendir(&d, from.c_str()) != FR_OK) {
            ++n.failed;
            continue;
        }
        while (f_readdir(&d, &fi) == FR_OK && fi.fname[0] != 0) {
            const std::string r = rel + "/" + fi.fname;
            if (fi.fattrib & AM_DIR) {
                todo.push_back(r);
                continue;
            }
            const std::string target = dst0 + r;
            FILINFO there;
            if (f_stat(target.c_str(), &there) == FR_OK) {  // never overwrite
                ESP_LOGW(TAG, "Home move: kept the new Home's %s", r.c_str());
                ++n.kept;
                continue;
            }
            if (copyOne((src0 + r).c_str(), target.c_str(), fi, buf, kBuf)) {
                ++n.files;
                n.bytes += fi.fsize;
            } else {
                ESP_LOGE(TAG, "Home move: %s did not copy", r.c_str());
                ++n.failed;
            }
        }
        f_closedir(&d);
    }
    heap_caps_free(buf);
    const int ms = (int)((esp_timer_get_time() - t0) / 1000);
    ESP_LOGI(TAG, "Home move: %u files (%u KB) and %u folders copied, %u kept, %u failed, %d ms", n.files,
             (unsigned)(n.bytes / 1024), n.dirs, n.kept, n.failed, ms);
    if (n.failed > 0) return ESP_FAIL;  // tried again at the next boot
    char note[400];
    const int len = snprintf(note, sizeof note,
                             "Home moved to the card's second partition: %u files (%u KB), %u folders copied, "
                             "%u already there and kept.\nThe old copies are still on partition 1 under /Home "
                             "(hidden on the device) until the user asks to remove them.\n",
                             n.files, (unsigned)(n.bytes / 1024), n.dirs, n.kept);
    writeAtomic(kHomeMoved, note, (size_t)len);
    return ESP_OK;
}

esp_err_t renamePath(const char *from, const char *to)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    struct stat st;
    if (stat(from, &st) != 0) return ESP_ERR_NOT_FOUND;
    if (stat(to, &st) == 0) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const int r = rename(from, to);
    const int e = errno;
    xSemaphoreGive(s_mutex);
    if (r == 0) return ESP_OK;
    ESP_LOGE(TAG, "rename %s -> %s: %s", from, to, strerror(e));
    return ESP_FAIL;
}

esp_err_t removeDir(const char *path)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    const int r = rmdir(path);
    const int e = errno;
    xSemaphoreGive(s_mutex);
    if (r == 0) return ESP_OK;
    if (e == ENOENT) return ESP_ERR_NOT_FOUND;
    if (e == ENOTEMPTY || e == EEXIST || e == EACCES) return ESP_ERR_INVALID_STATE;
    ESP_LOGE(TAG, "rmdir %s: %s", path, strerror(e));
    return ESP_FAIL;
}

esp_err_t writeUnsafeForTest(const char *path, const void *data, size_t len)
{
    if (!available()) return ESP_ERR_INVALID_STATE;
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    FILE *f = fopen(path, "wb");
    const bool ok = f != nullptr && fwrite(data, 1, len, f) == len;
    if (f != nullptr) fclose(f);
    xSemaphoreGive(s_mutex);
    return ok ? ESP_OK : ESP_FAIL;
}

}  // namespace hb::store
