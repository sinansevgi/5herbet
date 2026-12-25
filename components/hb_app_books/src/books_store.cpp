#include "books_store.h"

#include <cstring>
#include <ctime>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hb_alerts.h"
#include "hb_clock.h"
#include "hb_clock_trust.h"
#include "hb_store.h"

namespace hb::app::books::store {

namespace pl = hb::book::places;

namespace {

const char *TAG = "books";
constexpr const char *kDir = "books";
constexpr const char *kFile = "/sd/5herbet/books/books.json";

SemaphoreHandle_t s_mutex = nullptr;
hb::json::Doc s_doc;
bool s_available = false, s_readOnly = false, s_dirty = false;

struct Lock {
    Lock() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(s_mutex); }
};

void flush()
{
    hb::json::Text text;
    {
        Lock l;
        if (!s_dirty || !s_available || s_readOnly) return;
        text = hb::json::print(s_doc.get());
        s_dirty = false;
    }
    if (text && hb::store::writeAtomic(kFile, text.get(), strlen(text.get())) == ESP_OK) return;
    ESP_LOGE(TAG, "books.json not written");
    Lock l;
    s_dirty = true;
}

Str own(const char *s) { return Str(s ? s : ""); }

void fill(const cJSON *b, Known *out)
{
    snprintf(out->key, sizeof out->key, "%s", hb::json::str(b, "key", ""));
    out->file = own(hb::json::str(b, "file", ""));
    out->title = own(hb::json::str(b, "title", ""));
    out->author = own(hb::json::str(b, "author", ""));
    out->size = hb::json::num(b, "size", 0);
    out->place = pl::place(b);
    out->readUtc = pl::readUtc(b);
    out->marks = pl::markCount(b);
}

}  // namespace

void start()
{
    s_mutex = xSemaphoreCreateMutex();
    s_available = hb::store::available();
    hb::json::Doc doc;
    if (s_available) {
        hb::store::prepareDir(kDir);
        hb::store::Buffer buf;
        size_t len = 0;
        const esp_err_t err = hb::store::readAll(kFile, &buf, &len, 4 * 1024 * 1024);
        if (err == ESP_OK) {
            doc = hb::json::parse(buf.get(), len);
            if (!doc || !cJSON_IsObject(doc.get())) {
                ESP_LOGE(TAG, "books.json damaged: kept aside, starting a new one");
                buf.reset();
                hb::store::quarantine(kFile, (int64_t)::time(nullptr));
                doc.reset();
            }
        } else if (err != ESP_ERR_NOT_FOUND) {
            ESP_LOGE(TAG, "books.json not read: places are not saved");
            s_readOnly = true;
        }
    }
    s_doc = pl::adopt(std::move(doc));
    if (!s_doc) {
        ESP_LOGW(TAG, "books.json is from newer firmware: left alone, places are not saved");
        s_readOnly = true;
        s_doc = pl::adopt(nullptr);
    }
    if (!hb::alerts::addFlushHook(flush)) ESP_LOGE(TAG, "no room for the flush hook");
}

bool available() { return s_available; }

bool byFile(const char *path, int64_t size, Known *out)
{
    Lock l;
    const cJSON *b = pl::byFile(s_doc.get(), path, size);
    if (b) fill(b, out);
    return b != nullptr;
}

bool byKey(const char *key, Known *out)
{
    Lock l;
    const cJSON *b = pl::byKey(s_doc.get(), key);
    if (b) fill(b, out);
    return b != nullptr;
}

void remember(const char *key, const char *path, int64_t size, const char *title, const char *author)
{
    Lock l;
    if (pl::put(s_doc.get(), key, path, size, title, author)) s_dirty = true;
}

void elsewhere(const char *folder, hb::json::Vec<Known> *out)
{
    const size_t n = strlen(folder);
    Lock l;
    const cJSON *b = nullptr;
    cJSON_ArrayForEach(b, hb::json::array(s_doc.get(), "books"))
    {
        const char *f = hb::json::str(b, "file", "");
        if (pl::readUtc(b) <= 0 || (strncmp(f, folder, n) == 0 && f[n] == '/')) continue;
        Known k;
        fill(b, &k);
        out->push_back(std::move(k));
    }
}

void setPlace(const char *key, const Place &p)
{
    const int64_t now = hb::time::trusted(hb::time::clockSource()) ? (int64_t)::time(nullptr) : 0;
    Lock l;
    cJSON *b = pl::byKey(s_doc.get(), key);
    if (!b) return;
    pl::setPlace(b, p, now);
    s_dirty = true;
}

void marks(const char *key, hb::json::Vec<Mark> *out)
{
    Lock l;
    const cJSON *b = pl::byKey(s_doc.get(), key);
    for (int i = 0; b && i < pl::markCount(b); ++i) {
        Mark m;
        const char *t = "";
        if (!pl::markAt(b, i, &m.place, &t)) break;
        m.text = own(t);
        out->push_back(std::move(m));
    }
}

int markOn(const char *key, int chapter, uint32_t from, uint32_t to)
{
    Lock l;
    const cJSON *b = pl::byKey(s_doc.get(), key);
    return b ? pl::markOn(b, chapter, from, to) : -1;
}

bool addMark(const char *key, const Place &p, const char *text)
{
    Lock l;
    cJSON *b = pl::byKey(s_doc.get(), key);
    if (!b || !pl::addMark(b, p, text)) return false;
    s_dirty = true;
    return true;
}

void removeMark(const char *key, int i)
{
    Lock l;
    cJSON *b = pl::byKey(s_doc.get(), key);
    if (!b) return;
    pl::removeMark(b, i);
    s_dirty = true;
}

bool dirty()
{
    Lock l;
    return s_dirty;
}

}  // namespace hb::app::books::store
