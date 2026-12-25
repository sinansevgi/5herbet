#pragma once

// Agenda's internals, shared by its files (not a public header).
//
// Every view is rebuilt from copies: rebuild() reads the store once under its
// lock (scheduleRead) into g_rows, then draws them with no lock held.

#include <cstddef>
#include <cstdint>

#include "hb_agenda_query.h"
#include "hb_app_agenda.h"
#include "hb_focus.h"
#include "hb_schedule_store.h"
#include "hb_shell.h"
#include "hb_theme.h"
#include "hb_widgets.h"
#include "lvgl.h"

namespace hb::app::agenda {

using hb::theme::Font;
using hb::time::AgendaRow;
using hb::time::LocalDate;
using hb::time::WallMinutes;
using hb::widgets::label;
using hb::widgets::plainBox;

enum class View : uint8_t { Week, Day, Month, Lists };

// Focus stop kinds (hb::focus::Item::kind). `data` is the stop's day
// (LocalDate::days()); `index` a row of g_rows.
enum Kind : uint8_t {
    kDay,   // a day header / month cell / the Day page's title: Enter opens Day (on Day: new entry)
    kRow,   // an AgendaRow: Enter edits, Space ticks a to-do
    kMore,  // "+N more": Enter opens Day
    kList,  // Lists: a list name (index: -1 = all, else into g.lists)
    kEmpty, // Lists: "nothing here" — Enter adds an item
    kJournal, // Day: a journal entry (index >= 0) or "Write in journal" (index -1)
};

constexpr int kMaxLists = 16;

struct State {
    View view = View::Week;
    LocalDate focus;  // the focus date, kept across views
    LocalDate today;
    bool trusted = false;
    int zoom = 1;
    lv_obj_t *root = nullptr;  // the app's content
    lv_obj_t *page = nullptr;  // the current view's container (rebuilt)
    WallMinutes nowWall = 0;   // the home zone's wall clock at the last read
    // Lists
    char lists[kMaxLists][48] = {};
    int listCount = 0;
    int list = -1;  // -1 = every list
    bool showDone = false;
    char sun[64] = "";  // Day: "Sunrise 07:58   Sunset 17:05", or empty
};

extern State g;
extern JournalLinks g_journal;  // links to Word; empty until main sets them
extern MemoLinks g_memo;
extern bool (*g_here)(hb::time::SavedGpsFix *out);  // GPS fix; null until main sets it        // links to Record; empty until main sets them
extern hb::time::Rows *g_rows;  // PSRAM
extern hb::focus::List *g_focus;

void rebuild();
void requestRebuild();
void moveFocusDate(int days);
LocalDate dayOf(const hb::focus::Item &it);
int addStop(lv_obj_t *obj, Kind kind, int index, const LocalDate &day);
void fmtTime(char *buf, size_t len, WallMinutes m);
void fmtDate(char *buf, size_t len, const LocalDate &d);
const char *dayName(int wday);
const char *monthName(int month);
const lv_font_t *rowFont();
LocalDate weekStartOf(const LocalDate &d);

// views.cpp
void buildWeek(lv_obj_t *parent);
void buildDay(lv_obj_t *parent);
void buildMonth(lv_obj_t *parent);
void readView(const hb::time::Books &b);
bool viewKey(uint32_t code);
void rowText(const AgendaRow &r, char *buf, size_t len, bool withTime);

// lists_view.cpp
void readLists(const hb::time::Books &b);
void buildLists(lv_obj_t *parent);
bool listsKey(uint32_t code);
void clearDone();
const char *listName(int i);

// dialogs.cpp
void allocDrafts();
void newEntry(const LocalDate &day);
void editRow(const AgendaRow &r);  // entries ask "This one / All" when repeating; to-dos open their dialog
void newTodo();
void editTodo(const char *id);
void deleteRow(const AgendaRow &r);
void goToDate();

}  // namespace hb::app::agenda
