#include "hb_settings.h"

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "settings_table.h"

namespace hb::settings {

static const char *TAG = "settings";
static nvs_handle_t s_nvs = 0;
static bool s_open = false;
static int32_t s_cache[static_cast<int>(Key::Count)];

esp_err_t init()
{
    for (int i = 0; i < static_cast<int>(Key::Count); ++i) s_cache[i] = spec(static_cast<Key>(i)).def;

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        // Fixing this means erasing NVS, which only the user may decide.
        ESP_LOGE(TAG, "NVS needs erasing (%s); running on defaults, nothing saved", esp_err_to_name(err));
        return err;
    }
    if (err == ESP_OK) err = nvs_open("5herbet", NVS_READWRITE, &s_nvs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS unavailable: %s; running on defaults", esp_err_to_name(err));
        return err;
    }
    s_open = true;
    int found = 0;
    for (int i = 0; i < static_cast<int>(Key::Count); ++i) {
        int32_t v = 0;
        if (nvs_get_i32(s_nvs, spec(static_cast<Key>(i)).nvsKey, &v) == ESP_OK) {
            s_cache[i] = clamp(static_cast<Key>(i), v);
            ++found;
        }
    }
    ESP_LOGI(TAG, "loaded %d of %d settings from NVS (others default)", found, static_cast<int>(Key::Count));
    return ESP_OK;
}

int32_t get(Key k) { return s_cache[static_cast<int>(k)]; }

void set(Key k, int32_t value)
{
    value = clamp(k, value);
    if (s_cache[static_cast<int>(k)] == value) return;
    s_cache[static_cast<int>(k)] = value;
    if (!s_open) return;
    esp_err_t err = nvs_set_i32(s_nvs, spec(k).nvsKey, value);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err != ESP_OK) ESP_LOGE(TAG, "save '%s' failed: %s", spec(k).nvsKey, esp_err_to_name(err));
}

bool persistent() { return s_open; }

esp_err_t getBlob(const char *key, void *buf, size_t *len)
{
    if (!s_open) return ESP_ERR_INVALID_STATE;
    return nvs_get_blob(s_nvs, key, buf, len);
}

esp_err_t setBlob(const char *key, const void *buf, size_t len)
{
    if (!s_open) return ESP_ERR_INVALID_STATE;
    esp_err_t err = nvs_set_blob(s_nvs, key, buf, len);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    return err;
}

esp_err_t eraseKey(const char *key)
{
    if (!s_open) return ESP_ERR_INVALID_STATE;
    esp_err_t err = nvs_erase_key(s_nvs, key);
    if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) err = nvs_commit(s_nvs);
    return err;
}

}  // namespace hb::settings
