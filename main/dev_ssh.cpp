#include "dev_ssh.h"

#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "esp_timer.h"
#include "hb_settings.h"
#include "hb_ssh.h"
#include "lvgl.h"

namespace wiring {

static const char *TAG = "ssh";

static void watch(lv_timer_t *t)
{
    static hb::ssh::Phase last = hb::ssh::Phase::Idle;
    char buf[200];
    while (const size_t n = hb::ssh::read(buf, sizeof buf - 1)) {
        buf[n] = 0;
        ESP_LOGI(TAG, "> %s", buf);
    }
    const hb::ssh::Status s = hb::ssh::status();
    if (s.phase == last) return;
    last = s.phase;
    if (s.phase == hb::ssh::Phase::AskHostKey) ESP_LOGI(TAG, "its key is %s: `ssh yes` or `ssh no`", s.fingerprint);
    if (s.phase == hb::ssh::Phase::Closed) {
        last = hb::ssh::Phase::Idle;
        lv_timer_delete(t);
    }
}

void cmdSsh(const char *a)
{
    static char priv[600];
    size_t len = sizeof priv;
    if (strcmp(a, "yes") == 0 || strcmp(a, "no") == 0) return hb::ssh::trust(a[0] == 'y');
    if (strcmp(a, "stop") == 0) return hb::ssh::disconnect();
    if (strcmp(a, "key") == 0) {
        char pub[200];
        size_t pubLen = sizeof pub;
        if (hb::settings::getBlob("ssh_pub", pub, &pubLen) != ESP_OK) {
            const int64_t t0 = esp_timer_get_time();
            if (!hb::ssh::makeKey(priv, sizeof priv, pub, sizeof pub)) {
                ESP_LOGE(TAG, "no key made");
                return;
            }
            ESP_LOGI(TAG, "key made in %d ms", (int)((esp_timer_get_time() - t0) / 1000));
            hb::settings::setBlob("ssh_key", priv, strlen(priv) + 1);
            hb::settings::setBlob("ssh_pub", pub, strlen(pub) + 1);
        }
        ESP_LOGI(TAG, "public key: %s", pub);
        return;
    }
    const char *space = strchr(a, ' ');
    hb::ssh::Host h;
    snprintf(h.name, sizeof h.name, "host");
    if (space == nullptr || !hb::ssh::parseAddress({a, (size_t)(space - a)}, &h)) {
        ESP_LOGI(TAG, "ssh key | USER@HOST[:PORT] COMMAND | yes | no | stop");
        return;
    }
    if (hb::settings::getBlob("ssh_key", priv, &len) != ESP_OK) priv[0] = 0;
    if (hb::ssh::connect(h, priv, 80, 24, space + 1)) lv_timer_create(watch, 100, nullptr);
    else ESP_LOGW(TAG, "a session runs already");
}

}  // namespace wiring
