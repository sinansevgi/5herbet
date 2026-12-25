#include "hb_input.h"

#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "hb_unlock.h"

namespace hb::input {

static const char *TAG = "input";

// The keymap's special codes are LVGL's, so they pass straight through.
constexpr bool sameKey(uint32_t a, uint32_t b) { return a == b; }
static_assert(sameKey(hb::keymap::kKeyUp, LV_KEY_UP) &&
                  sameKey(hb::keymap::kKeyDown, LV_KEY_DOWN) &&
                  sameKey(hb::keymap::kKeyRight, LV_KEY_RIGHT) &&
                  sameKey(hb::keymap::kKeyLeft, LV_KEY_LEFT) &&
                  sameKey(hb::keymap::kKeyEsc, LV_KEY_ESC) &&
                  sameKey(hb::keymap::kKeyDel, LV_KEY_DEL) &&
                  sameKey(hb::keymap::kKeyBackspace, LV_KEY_BACKSPACE) &&
                  sameKey(hb::keymap::kKeyEnter, LV_KEY_ENTER) &&
                  sameKey(hb::keymap::kKeyNext, LV_KEY_NEXT) &&
                  sameKey(hb::keymap::kKeyPrev, LV_KEY_PREV) &&
                  sameKey(hb::keymap::kKeyHome, LV_KEY_HOME) &&
                  sameKey(hb::keymap::kKeyEnd, LV_KEY_END),
              "hb_keymap special codes must equal LV_KEY_*");

static QueueHandle_t s_queue = nullptr;
static lv_indev_t *s_keypad = nullptr;
static GlobalHandler s_global = nullptr;
static WakeHandler s_wake = nullptr;
static volatile bool s_asleep = false;
static volatile bool s_locked = false;
static LockedHandler s_lockedCb = nullptr;
static UnlockSeq s_unlock;  // LVGL task only
static volatile int64_t s_lastEventUs = 0;

// State the read callback reports while nothing new arrives: LVGL repeats a
// key held in PRESSED, so a held key keeps reporting PRESSED until released.
static uint32_t s_lvKey = 0;
static lv_indev_state_t s_lvState = LV_INDEV_STATE_RELEASED;
// A press that was consumed (by the global handler, wake, or a dropped chord):
// its release is consumed too, so LVGL never sees half a key.
static uint32_t s_consumedCode = 0;
static bool s_consumedHeld = false;

void post(const KeyEvent &ev)
{
    s_lastEventUs = esp_timer_get_time();
    if (s_queue == nullptr || xQueueSend(s_queue, &ev, 0) != pdTRUE) {
        ESP_LOGW(TAG, "key queue full; event dropped");
        return;
    }
    if (s_keypad != nullptr) {
        lvgl_port_task_wake(LVGL_PORT_EVENT_USER, nullptr);
    }
}

// Returns true when the event is consumed before LVGL.
static bool filter(const KeyEvent &ev)
{
    if (s_locked) {  // the bag lock: nothing gets through
        if (!ev.pressed) {
            s_unlock.release();
            return true;
        }
        const UnlockSeq::Step step = s_unlock.press(ev.key.code, ev.key.mods, (uint32_t)(esp_timer_get_time() / 1000));
        if (step == UnlockSeq::Step::Unlock) {
            s_locked = false;
            s_asleep = false;
            s_consumedCode = ev.key.code;  // its release is swallowed too
            s_consumedHeld = true;
        }
        if (step != UnlockSeq::Step::Ignored && s_lockedCb != nullptr) s_lockedCb(step == UnlockSeq::Step::Unlock);
        return true;
    }
    if (!ev.pressed && s_consumedHeld && ev.key.code == s_consumedCode) {
        s_consumedHeld = false;
        return true;
    }
    if (ev.pressed) {
        bool consumed = false;
        if (s_asleep) {
            s_asleep = false;
            if (s_wake != nullptr) s_wake();
            consumed = true;  // wakes, and must not also act
        } else if (s_global != nullptr && s_global(ev)) {
            consumed = true;
        } else if (hb::keymap::isCommand(ev.key)) {
            ESP_LOGI(TAG, "unbound chord %s%s+0x%lX", (ev.key.mods & hb::keymap::kCtrl) ? "Ctrl" : "",
                     (ev.key.mods & hb::keymap::kAlt) ? "Alt" : "", (unsigned long)ev.key.code);
            consumed = true;  // a chord is never text
        }
        if (consumed) {
            s_consumedCode = ev.key.code;
            s_consumedHeld = true;
        }
        return consumed;
    }
    // A release with no consumed press: give the global handler a look too.
    return s_global != nullptr && s_global(ev);
}

static void readCb(lv_indev_t *, lv_indev_data_t *data)
{
    KeyEvent ev;
    while (xQueueReceive(s_queue, &ev, 0) == pdTRUE) {
        if (filter(ev)) continue;
        s_lvKey = ev.key.code;
        s_lvState = ev.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
        data->continue_reading = uxQueueMessagesWaiting(s_queue) > 0;
        break;
    }
    data->key = s_lvKey;
    data->state = s_lvState;
}

esp_err_t start(lv_display_t *disp)
{
    if (s_queue == nullptr) {
        s_queue = xQueueCreate(32, sizeof(KeyEvent));
        if (s_queue == nullptr) return ESP_ERR_NO_MEM;
    }
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    s_keypad = lv_indev_create();
    lv_indev_set_type(s_keypad, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(s_keypad, readCb);
    lv_indev_set_display(s_keypad, disp);
    lvgl_port_unlock();
    s_lastEventUs = esp_timer_get_time();
    ESP_LOGI(TAG, "keypad device ready");
    return ESP_OK;
}

lv_indev_t *keypad() { return s_keypad; }

void setRepeat(uint32_t delayMs, uint32_t rateMs)
{
    if (s_keypad == nullptr) return;
    lv_indev_set_long_press_time(s_keypad, (uint16_t)delayMs);
    lv_indev_set_long_press_repeat_time(s_keypad, (uint16_t)rateMs);
}
void setGlobalHandler(GlobalHandler handler) { s_global = handler; }
void setWakeHandler(WakeHandler handler) { s_wake = handler; }
void setAsleep(bool asleep) { s_asleep = asleep; }
void setLockedHandler(LockedHandler handler) { s_lockedCb = handler; }
void setLocked(bool locked)
{
    if (locked) s_unlock.reset();
    s_locked = locked;
}
bool locked() { return s_locked; }
bool asleep() { return s_asleep; }
uint32_t idleMs() { return (uint32_t)((esp_timer_get_time() - s_lastEventUs) / 1000); }

}  // namespace hb::input
