#include "storage_wiring.h"

#include <cstring>
#include <memory>
#include <string>

#include <dirent.h>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "hb_board.h"
#include "hb_settings.h"
#include "hb_store.h"

namespace wiring {

static const char *TAG = "storage";
static constexpr size_t kChunk = 32 * 1024;

struct Copy {
    char *buf;
    unsigned copied = 0, kept = 0, failed = 0;
};

static bool copyFile(const std::string &from, const std::string &to, char *buf)
{
    FILE *in = fopen(from.c_str(), "rb");
    if (in == nullptr) return false;
    hb::store::WriteFile *out = hb::store::openWrite(to.c_str());
    bool ok = out != nullptr;
    size_t n = 0;
    while (ok && (n = fread(buf, 1, kChunk, in)) > 0) ok = hb::store::writeChunk(out, buf, n) == ESP_OK;
    ok = ok && ferror(in) == 0;
    fclose(in);
    if (out == nullptr) return false;
    if (!ok) {
        hb::store::abortWrite(out);
        return false;
    }
    return hb::store::commitWrite(out, false) == ESP_OK;
}

// A file the card already has stays as it is.
static void copyTree(const std::string &from, const std::string &to, Copy *c, int depth)
{
    DIR *d = depth < 8 ? opendir(from.c_str()) : nullptr;
    if (d == nullptr) {
        ++c->failed;
        return;
    }
    if (hb::store::makeDirs(to.c_str()) != ESP_OK) ++c->failed;
    while (const dirent *e = readdir(d)) {
        const std::string src = from + "/" + e->d_name, dst = to + "/" + e->d_name;
        struct stat st = {};
        if (e->d_type == DT_DIR) copyTree(src, dst, c, depth + 1);
        else if (stat(dst.c_str(), &st) == 0) ++c->kept;
        else if (copyFile(src, dst, c->buf)) ++c->copied;
        else ++c->failed;
    }
    closedir(d);
}

static void copyToCard()
{
    if (hb::board::mountInternalAside() != ESP_OK) {
        ESP_LOGE(TAG, "the Tab5's memory did not open: nothing copied");
        return;
    }
    Copy c{static_cast<char *>(heap_caps_malloc(kChunk, MALLOC_CAP_SPIRAM))};
    if (c.buf != nullptr) {
        for (const char *top : {"/5herbet", "/Home"}) {
            struct stat st = {};
            const std::string from = std::string(hb::board::kInternalMountPoint) + top;
            if (stat(from.c_str(), &st) == 0) copyTree(from, std::string(hb::board::kSdMountPoint) + top, &c, 0);
        }
        heap_caps_free(c.buf);
    } else {
        ++c.failed;
    }
    hb::board::unmountInternalAside();
    ESP_LOGI(TAG, "copied to the card: %u files, %u already there, %u failed", c.copied, c.kept, c.failed);
    // On a failure the question comes again at the next start; nothing was removed.
    if (c.failed == 0) hb::settings::set(hb::settings::Key::StoreUsed, 0);
}

void startStorage()
{
    using hb::board::CardJob;
    using hb::settings::Key;
    const CardJob job = (CardJob)hb::settings::get(Key::CardJob);
    // Forgotten before it runs: a start that goes wrong does not repeat it.
    if (job != CardJob::None) {
        hb::settings::set(Key::CardJob, (int32_t)CardJob::None);
    }
    if (hb::board::mountStorage(job == CardJob::Prepare) != ESP_OK) return;
    if (hb::board::onInternal()) hb::settings::set(Key::StoreUsed, 1);
    else if (job == CardJob::Copy) copyToCard();
}

}  // namespace wiring
