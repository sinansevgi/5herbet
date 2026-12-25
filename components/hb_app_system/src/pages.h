#pragma once

// Control-panel pages, shared between system.cpp and pages_m4.cpp.

#include <cstdint>

#include "lvgl.h"

namespace hb::app::system {

void openControlPanel();
void backToPanel(bool);

// M4 (docs/apps/system.md "Control panel (M4 additions)")
void wifiPage(void *);
void storagePage(void *);  // pages_storage.cpp
void internationalPage(void *);
void timePage(void *);

// Web access (docs/apps/web.md), pages_web.cpp.
void webPage(void *);
void deskPage(void *);  // Web desk (docs/apps/web-apps.md)

// A timer that calls `cb` while `body` (a dialog) is open, deleted with it.
lv_timer_t *refreshWhileOpen(lv_obj_t *body, lv_timer_cb_t cb, uint32_t periodMs = 1000);

}  // namespace hb::app::system
