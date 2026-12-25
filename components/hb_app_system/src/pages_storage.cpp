// Control panel > Storage (docs/STORAGE.md): where the files are, Prepare card,
// and copying the Tab5's memory to a card. The work itself is done at the next
// start, before anything has a file open (main/storage_wiring.cpp).

#include <cstdio>

#include "esp_system.h"
#include "hb_alerts.h"
#include "hb_app_system.h"
#include "hb_board.h"
#include "hb_dialog.h"
#include "hb_lock.h"
#include "hb_settings.h"
#include "hb_store.h"
#include "pages.h"

namespace hb::app::system {

using hb::board::CardJob;
using hb::board::CardState;
using hb::settings::Key;

static void restartWith(CardJob job)
{
    hb::settings::set(Key::CardJob, (int32_t)job);
    hb::alerts::flushNow();
    esp_restart();
}

static void preparePage(void *)
{
    lv_obj_t *body = hb::dialog::open("Erase this card?", 860, [](bool) { storagePage(nullptr); });
    hb::dialog::addInfo(body, "", "Everything on the card will be erased, and this cannot be undone. If it came from a "
                                  "camera or a phone, copy its files to a computer first.");
    hb::dialog::addInfo(body, "", "The Tab5 restarts and formats it (FAT32). Leave the card in.");
    lv_obj_t *keep = hb::dialog::addAction(body, "", "Keep the card as it is", [](void *) { storagePage(nullptr); }, nullptr);
    hb::dialog::addAction(body, "", "Erase and prepare it", [](void *) { restartWith(CardJob::Prepare); }, nullptr);
    hb::dialog::focus(keep);  // Enter alone never erases
}

void storagePage(void *)
{
    lv_obj_t *body = hb::dialog::open("Storage", 860, backToPanel);
    const CardState card = hb::board::cardState();
    const bool internal = hb::board::onInternal();
    hb::dialog::addInfo(body, "Files are kept", card == CardState::Ready ? "On the SD card"
                                                : internal               ? "In the Tab5's memory (8 MB)"
                                                                         : "Nowhere: nothing is saved");
    if (card == CardState::Unreadable) {
        hb::dialog::addInfo(body, "SD card", "There is a card, but the Tab5 cannot read it. Cards over 32 GB are sold as "
                                             "exFAT; the Tab5 needs FAT32.");
        hb::dialog::addAction(body, "", "Prepare card...", preparePage, nullptr);
    } else if (card == CardState::None) {
        hb::dialog::addInfo(body, "SD card", "None. The agenda, alarms and notes work without one; music, pictures and "
                                             "books need the room of a card. Put it in with the Tab5 off.");
    } else if (hb::settings::get(Key::StoreUsed) != 0) {
        hb::dialog::addInfo(body, "", "The Tab5's memory holds files from when there was no card. Files the card already "
                                      "has stay as they are; the originals stay in the memory.");
        hb::dialog::addAction(body, "", "Copy them to the card (restarts)", [](void *) { restartWith(CardJob::Copy); }, nullptr);
        hb::dialog::addAction(body, "", "Do not ask again", [](void *) {
            hb::settings::set(Key::StoreUsed, 0);
            storagePage(nullptr);
        }, nullptr);
    }
    hb::dialog::refit();
}

void storageNotice()
{
    const CardState card = hb::board::cardState();
    const bool ask = card == CardState::Unreadable ||
                     (card == CardState::Ready && hb::settings::get(Key::StoreUsed) != 0);
    // Behind the lock nothing opens: Control panel > Storage says the same.
    if (!ask || hb::lock::enabled()) return;
    hb::board::LvglLock l;
    if (!hb::dialog::isOpen()) storagePage(nullptr);
}

}  // namespace hb::app::system
