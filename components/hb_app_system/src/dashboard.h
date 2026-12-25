#pragma once

// System's root view: the dashboard (docs/apps/dashboard.md).

#include <cstdint>

#include "hb_dialog.h"
#include "lvgl.h"

namespace hb::app::system::dash {

void create(lv_obj_t *parent);  // once
void show();                    // rebuild with fresh copies
void hide();
bool key(uint32_t code);        // arrows, Enter, Space, Del
void newNote();
void deleteFocusedNote();
void askPowerOff();
// Which widgets show, and in what order (Control panel > Dashboard, Ctrl+E).
void customise(hb::dialog::Done back);
// `dash demo`: sample data in RAM, for captures (any task: only sets a flag).
void setDemo(bool on);

}  // namespace hb::app::system::dash
