#include "hb_alert.h"

#include <cstdio>
#include <cstring>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "hb_keymap.h"
#include "hb_shell.h"
#include "hb_theme.h"

namespace hb::alert {

static const char *TAG = "alert";
using theme::Font;
using theme::Role;

constexpr int kQueue = 8;
constexpr int kShadow = 6;  // as hb::dialog
static Alert *s_queue = nullptr;  // PSRAM, kQueue slots; [0] is on screen
static int s_count = 0;
static Answer s_answer = nullptr;
static lv_obj_t *s_scrim = nullptr;

void setAnswer(Answer fn) { s_answer = fn; }
bool isOpen() { return s_scrim != nullptr; }

static void show();

static void answer(bool snooze)
{
    if (s_count == 0) return;
    const Alert a = s_queue[0];
    memmove(&s_queue[0], &s_queue[1], sizeof(Alert) * (size_t)(s_count - 1));
    --s_count;
    ESP_LOGI(TAG, "%s: %s", snooze ? "snoozed" : "dismissed", a.heading);
    if (s_answer != nullptr) s_answer(a.token, snooze && a.canSnooze);
    show();
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, bool snooze)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, theme::raised(), 0);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(b, 18, 0);
    lv_obj_set_style_pad_ver(b, 10, 0);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, theme::font(Font::BodyBold), 0);
    lv_obj_add_event_cb(
        b, [](lv_event_t *e) { answer(lv_event_get_user_data(e) != nullptr); }, LV_EVENT_CLICKED,
        snooze ? (void *)1 : nullptr);
    return b;
}

// Draws s_queue[0], or removes the panel when the queue is empty.
static void show()
{
    if (s_scrim != nullptr) {
        lv_obj_delete(s_scrim);
        s_scrim = nullptr;
    }
    if (s_count == 0) return;
    const Alert &a = s_queue[0];

    // Covers everything, so a tap cannot reach what is behind; it does not
    // dismiss (an alarm is never answered by accident).
    s_scrim = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_scrim);
    lv_obj_set_size(s_scrim, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(s_scrim, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *box = lv_obj_create(s_scrim);
    lv_obj_remove_style_all(box);
    lv_obj_add_style(box, theme::raised(), 0);
    lv_obj_set_style_border_width(box, 3, 0);
    lv_obj_set_style_border_color(box, theme::color(Role::Danger), 0);  // alarms (PROJECT.md §5.2)
    lv_obj_set_width(box, 720);
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(box, hb::shell::kContentH - 40, 0);
    lv_obj_set_style_pad_all(box, 24, 0);
    lv_obj_set_style_pad_row(box, 16, 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_align(box, LV_ALIGN_CENTER, -hb::shell::kToolbarW / 2, -hb::shell::kAppBarH / 2);
    // The dialog's solid offset shadow (PROJECT.md §5.3), drawn in a theme
    // role like hb::dialog's — no blurred shadow, no raw colour.
    lv_obj_add_event_cb(box, [](lv_event_t *e) { lv_event_set_ext_draw_size(e, kShadow); },
                        LV_EVENT_REFR_EXT_DRAW_SIZE, nullptr);
    lv_obj_add_event_cb(
        box,
        [](lv_event_t *e) {
            lv_area_t area;
            lv_obj_get_coords(lv_event_get_target_obj(e), &area);
            lv_area_move(&area, kShadow, kShadow);
            lv_draw_rect_dsc_t d;
            lv_draw_rect_dsc_init(&d);
            d.bg_color = theme::color(Role::Rule);
            d.bg_opa = LV_OPA_COVER;
            lv_draw_rect(lv_event_get_layer(e), &d, &area);
        },
        LV_EVENT_DRAW_MAIN_BEGIN, nullptr);

    char head[64];
    if (s_count > 1) snprintf(head, sizeof head, "%s  (1 of %d)", a.heading, s_count);
    else snprintf(head, sizeof head, "%s", a.heading);
    lv_obj_t *h = lv_label_create(box);
    lv_label_set_text(h, head);
    lv_obj_set_style_text_font(h, theme::font(Font::Heading), 0);
    lv_obj_set_style_text_color(h, theme::color(Role::Danger), 0);

    lv_obj_t *t = lv_label_create(box);
    lv_label_set_text(t, a.text);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(t, LV_PCT(100));
    lv_obj_set_style_text_font(t, theme::font(Font::Large), 0);

    lv_obj_t *row = lv_obj_create(box);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 16, 0);
    if (a.canSnooze) {
        char s[40];
        snprintf(s, sizeof s, "[Ctrl+S] Snooze %d min", (int)a.snoozeMinutes);
        button(row, s, true);
    }
    button(row, "[Enter] Dismiss", false);
    lv_obj_move_foreground(s_scrim);
}

void post(const Alert &a)
{
    if (!lvgl_port_lock(0)) return;
    if (s_queue == nullptr) {
        s_queue = static_cast<Alert *>(heap_caps_calloc(kQueue, sizeof(Alert), MALLOC_CAP_SPIRAM));
        if (s_queue == nullptr) {
            lvgl_port_unlock();
            ESP_LOGE(TAG, "out of memory: \"%s\" not shown", a.heading);
            return;
        }
    }
    if (s_count == kQueue) {
        // Drop the oldest waiting one (not the one on screen).
        ESP_LOGW(TAG, "queue full: dropped \"%s\"", s_queue[1].heading);
        memmove(&s_queue[1], &s_queue[2], sizeof(Alert) * (kQueue - 2));
        --s_count;
    }
    s_queue[s_count++] = a;
    hb::shell::wakeScreen();  // may open the PIN lock; the alert goes above it
    show();
    lvgl_port_unlock();
}

bool handleKey(uint32_t code, uint8_t mods)
{
    if (!isOpen()) return false;
    if (mods == 0 && (code == hb::keymap::kKeyEnter || code == hb::keymap::kKeyEsc)) {
        answer(false);
        return true;
    }
    if (mods == hb::keymap::kCtrl && code == 's') {
        if (s_count > 0 && s_queue[0].canSnooze) answer(true);
        return true;
    }
    return true;  // nothing else reaches what is behind an alert
}

}  // namespace hb::alert
