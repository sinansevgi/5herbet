// The home folder at boot (DECISIONS 2026-10-18 "Home folder"): create the
// missing folders, then move M7's first documents out of app data once —
// /sd/5herbet/word/* to /sd/Home/Documents, word/journal/* to /sd/Home/Journal.
// Nothing is overwritten: an entry whose name already exists in the home is
// left where it is (and logged). word/ goes only when it is empty.

#include "home_wiring.h"

#include <cstdio>
#include <string>
#include <vector>

#include "esp_log.h"
#include "hb_store.h"

namespace wiring {

static const char *TAG = "home";
static constexpr const char *kOldWord = "/sd/5herbet/word";

struct Names {
    std::vector<std::string> names;
};

static void collect(const hb::store::DirEntry &e, void *ctx)
{
    static_cast<Names *>(ctx)->names.emplace_back(e.name);
}

// Moves every entry of `from` into `to` (skipping `skip`); true when `from`
// is empty afterwards.
static void moveAll(const char *from, const char *to, const char *skip)
{
    Names n;
    if (hb::store::listDir(from, collect, &n) != ESP_OK) return;
    for (const std::string &name : n.names) {
        if (skip != nullptr && name == skip) continue;
        const std::string src = std::string(from) + "/" + name, dst = std::string(to) + "/" + name;
        const esp_err_t err = hb::store::renamePath(src.c_str(), dst.c_str());
        if (err == ESP_OK) ESP_LOGI(TAG, "moved %s -> %s", src.c_str(), dst.c_str());
        else if (err == ESP_ERR_INVALID_STATE) ESP_LOGW(TAG, "kept %s: %s exists", src.c_str(), dst.c_str());
        else ESP_LOGE(TAG, "could not move %s", src.c_str());
    }
}

void prepareHome()
{
    if (!hb::store::available()) return;
    // Home on the card's second partition: bring the old Home across once.
    if (hb::store::moveHomeOnce() != ESP_OK) ESP_LOGE(TAG, "Home move incomplete - tried again at the next boot");
    if (hb::store::prepareHome() != ESP_OK) {
        ESP_LOGE(TAG, "could not create %s", hb::store::kHome);
        return;
    }
    hb::store::DirEntry st{};
    if (hb::store::statPath(kOldWord, &st) != ESP_OK || !st.dir) return;
    const std::string oldJournal = std::string(kOldWord) + "/journal";
    if (hb::store::statPath(oldJournal.c_str(), &st) == ESP_OK && st.dir) {
        moveAll(oldJournal.c_str(), hb::store::kJournal, nullptr);
        if (hb::store::removeDir(oldJournal.c_str()) == ESP_OK) ESP_LOGI(TAG, "removed empty %s", oldJournal.c_str());
    }
    moveAll(kOldWord, hb::store::kDocuments, "journal");
    if (hb::store::removeDir(kOldWord) == ESP_OK) ESP_LOGI(TAG, "removed empty %s", kOldWord);
    else ESP_LOGW(TAG, "%s kept: not empty", kOldWord);
}

}  // namespace wiring
