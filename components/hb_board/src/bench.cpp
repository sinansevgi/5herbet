#include "hb_board.h"

#include "esp_log.h"
#include "esp_timer.h"

namespace hb::board {

static const char *TAG = "bench";

// Forced-refresh timing: invalidate an area, render it now, repeat. Each
// lv_refr_now() waits for the previous flush (PPA rotate + copy) before it
// reuses a buffer, so the mean over many rounds is the steady-state cost of
// that redraw. The first round is a warm-up.
static int64_t meanRefreshUs(lv_display_t *disp, const lv_area_t &area, int rounds)
{
    lv_obj_t *scr = lv_display_get_screen_active(disp);
    lv_obj_invalidate_area(scr, &area);
    lv_refr_now(disp);
    int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < rounds; ++i) {
        lv_obj_invalidate_area(scr, &area);
        lv_refr_now(disp);
    }
    return (esp_timer_get_time() - t0) / rounds;
}

void logRefreshBenchmark()
{
    lv_display_t *disp = display();
    if (disp == nullptr) return;

    LvglLock guard;
    const int32_t w = lv_display_get_horizontal_resolution(disp);
    const int32_t h = lv_display_get_vertical_resolution(disp);
    const lv_area_t full = {0, 0, w - 1, h - 1};
    const lv_area_t half = {0, 0, w - 1, h / 2 - 1};
    const lv_area_t row = {20, 200, 20 + 1240 - 1, 200 + 64 - 1};  // a list row (LESSONS D22)

    const int64_t fullUs = meanRefreshUs(disp, full, 10);
    const int64_t halfUs = meanRefreshUs(disp, half, 10);
    const int64_t rowUs = meanRefreshUs(disp, row, 20);
    ESP_LOGI(TAG, "refresh %dx%d: full %.1f ms, half %.1f ms, 1240x64 row %.1f ms", (int)w, (int)h,
             fullUs / 1000.0, halfUs / 1000.0, rowUs / 1000.0);
}

}  // namespace hb::board
