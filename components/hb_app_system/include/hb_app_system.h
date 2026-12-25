#pragma once

// hb_app_system — slot 1: the Documents launcher and the Control panel
// (docs/apps/system.md).

#include <cstddef>
#include <cstdint>

#include "hb_calendar.h"
#include "hb_shell.h"

namespace hb::app::system {

const hb::shell::App *app();

// The other apps, so Documents can open them (wired by main).
struct Entry {
    const char *symbol;
    const char *name;
    const char *detail;
    const char *id;  // hb::shell::App::id
};
void setEntries(const Entry *entries, int count);

// Where the dashboard's tiles lead (main wires the apps; no app includes
// another). Any may be null: the tile then does nothing on Enter.
// A Feeds headline as the dashboard shows it (main copies Feeds' own).
struct Headline {
    char title[96];
    char feed[48];
    int64_t dateUtc;
};

struct Links {
    void (*showDay)(const hb::time::LocalDate &day);
    void (*showLists)();
    void (*showHabits)();
    void (*showWorld)();
    void (*showAlarms)();
    void (*showTimers)();
    // Feeds (the Headlines widget): the newest unread, how many are unread in
    // all; open one as Feeds' article; the feeds' change counter.
    int (*headlines)(Headline *out, int max, size_t *unread);
    void (*openHeadline)(int index);
    uint32_t (*feedsRevision)();
};
void setLinks(const Links &links);

// Web desk (docs/apps/web-apps.md): the browser works, the Tab5 shows only the
// mode. `enter` lets go of open documents, `leave` runs after Stop (LVGL task).
void setDeskHooks(void (*enter)(), void (*leave)());
void openDesk();  // LVGL task / lock held

// Once, after the storage is up: opens Storage when there is a question to
// answer (a card the Tab5 cannot read; files in its memory, and now a card).
void storageNotice();

// Console `dash demo|off`: the dashboard draws sample data held in RAM (for
// captures; nothing is written). Safe from any task.
void setDashboardDemo(bool on);

}  // namespace hb::app::system
