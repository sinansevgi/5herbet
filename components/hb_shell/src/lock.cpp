#include "hb_lock.h"

#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "hb_dialog.h"
#include "hb_pin_policy.h"
#include "hb_settings.h"
#include "hb_shell.h"
#include "mbedtls/sha256.h"

namespace hb::lock {

static const char *TAG = "lock";
static bool s_locked = false;
static char s_entry[hb::pin::kMaxDigits + 1];
static char s_first[hb::pin::kMaxDigits + 1];
static hb::pin::Attempts s_attempts;
static void (*s_done)(bool) = nullptr;

constexpr size_t kSaltLen = 16, kHashLen = 32;

static int64_t nowMs() { return esp_timer_get_time() / 1000; }

static void hashPin(const uint8_t *salt, const char *pin, uint8_t out[kHashLen])
{
    uint8_t in[kSaltLen + hb::pin::kMaxDigits];
    const size_t n = strlen(pin);
    memcpy(in, salt, kSaltLen);
    memcpy(in + kSaltLen, pin, n);
    mbedtls_sha256(in, kSaltLen + n, out, 0);
    memset(in, 0, sizeof(in));
}

static bool checkPin(const char *pin)
{
    uint8_t salt[kSaltLen], stored[kHashLen], got[kHashLen];
    size_t sl = sizeof(salt), hl = sizeof(stored);
    if (hb::settings::getBlob("pin_salt", salt, &sl) != ESP_OK || sl != kSaltLen) return false;
    if (hb::settings::getBlob("pin_hash", stored, &hl) != ESP_OK || hl != kHashLen) return false;
    hashPin(salt, pin, got);
    uint8_t diff = 0;  // compare every byte
    for (size_t i = 0; i < kHashLen; ++i) diff |= (uint8_t)(got[i] ^ stored[i]);
    return diff == 0;
}

static bool storePin(const char *pin)
{
    uint8_t salt[kSaltLen], hash[kHashLen];
    esp_fill_random(salt, sizeof(salt));
    hashPin(salt, pin, hash);
    return hb::settings::setBlob("pin_salt", salt, sizeof(salt)) == ESP_OK &&
           hb::settings::setBlob("pin_hash", hash, sizeof(hash)) == ESP_OK;
}

bool enabled() { return hb::settings::get(hb::settings::Key::PinEnabled) != 0; }
bool locked() { return s_locked; }

// ---- The lock itself -----------------------------------------------------------

static void showLock();

static void lockDone(bool ok)
{
    if (!ok) {  // only the number pad's ✓ or Enter get here while locked
        showLock();
        return;
    }
    if (!s_attempts.canTry(nowMs())) {
        showLock();
        return;
    }
    if (checkPin(s_entry)) {
        s_attempts.succeeded();
        s_locked = false;
        ESP_LOGI(TAG, "unlocked");
        return;
    }
    s_attempts.failed(nowMs());
    ESP_LOGW(TAG, "wrong PIN");
    showLock();
    hb::shell::toast(s_attempts.canTry(nowMs()) ? "Wrong PIN" : "Wrong PIN - wait 30 s");
}

static void showLock()
{
    s_locked = true;
    lv_obj_t *body = hb::dialog::open("Locked", 560, lockDone);
    hb::dialog::setEscapable(false);
    hb::dialog::hideButtons();
    hb::dialog::setOpaque();  // the lock must not show the document behind it
    const int64_t wait = s_attempts.waitLeftMs(nowMs());
    char msg[48];
    if (wait > 0) snprintf(msg, sizeof(msg), "Try again in %d s", (int)((wait + 999) / 1000));
    else snprintf(msg, sizeof(msg), "Enter your PIN");
    hb::dialog::addInfo(body, "", msg);
    hb::dialog::addPin(body, s_entry, sizeof(s_entry));
}

void lockNow()
{
    if (!enabled() || s_locked) return;
    hb::shell::closeMenu();
    ESP_LOGI(TAG, "locked");
    showLock();
}

// ---- Choosing and removing the PIN -----------------------------------------------

static void confirmDone(bool ok);

static void chooseDone(bool ok)
{
    if (!ok) {
        if (s_done) s_done(false);
        return;
    }
    if (!hb::pin::valid(s_entry)) {
        hb::shell::toast("A PIN is 4 to 8 digits");
        choosePin(s_done);
        return;
    }
    lv_strlcpy(s_first, s_entry, sizeof(s_first));
    lv_obj_t *body = hb::dialog::open("Repeat the PIN", 560, confirmDone);
    hb::dialog::addPin(body, s_entry, sizeof(s_entry));
}

static void confirmDone(bool ok)
{
    const bool same = ok && strcmp(s_first, s_entry) == 0;
    memset(s_first, 0, sizeof(s_first));
    if (ok && !same) hb::shell::toast("The PINs differ; nothing changed");
    if (same && storePin(s_entry)) {
        hb::settings::set(hb::settings::Key::PinEnabled, 1);
        hb::shell::toast("PIN lock on");
        ESP_LOGI(TAG, "PIN set");
    } else if (same) {
        hb::shell::toast("Could not save the PIN");
    }
    memset(s_entry, 0, sizeof(s_entry));
    if (s_done) s_done(same);
}

void choosePin(void (*done)(bool ok))
{
    s_done = done;
    lv_obj_t *body = hb::dialog::open("Choose a PIN", 560, chooseDone);
    hb::dialog::addInfo(body, "", "4 to 8 digits");
    hb::dialog::addPin(body, s_entry, sizeof(s_entry));
}

void disableWithPin(void (*done)(bool ok))
{
    s_done = done;
    lv_obj_t *body = hb::dialog::open("Current PIN", 560, [](bool ok) {
        bool off = false;
        if (ok && checkPin(s_entry)) {
            hb::settings::set(hb::settings::Key::PinEnabled, 0);
            hb::settings::eraseKey("pin_hash");
            hb::settings::eraseKey("pin_salt");
            hb::shell::toast("PIN lock off");
            off = true;
        } else if (ok) {
            hb::shell::toast("Wrong PIN; the lock stays on");
        }
        memset(s_entry, 0, sizeof(s_entry));
        if (s_done) s_done(off);
    });
    hb::dialog::addPin(body, s_entry, sizeof(s_entry));
}

}  // namespace hb::lock
