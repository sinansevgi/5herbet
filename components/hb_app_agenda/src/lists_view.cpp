// Agenda: the Lists view — to-dos, shopping lists, any checklist, each item
// with an optional time (by / at) (docs/apps/agenda.md "Lists"; DECISIONS
// 2026-10-18: lists are a view of Agenda again).

#include <cstdio>
#include <cstring>

#include "agenda_ui.h"
#include "hb_clock.h"
#include "hb_dialog.h"
#include "hb_keymap.h"

namespace hb::app::agenda {

using namespace hb::keymap;
using hb::time::TodoTime;

const char *listName(int i) { return i < 0 ? "All" : g.lists[i][0] ? g.lists[i] : "Inbox"; }

// "today 17:00", "tomorrow", "Fri", "3 days late", or the date; a time
// follows ("by 17:00", "at 09:30").
static void dueText(const AgendaRow &r, char *buf, size_t len)
{
    buf[0] = '\0';
    if (!r.day.valid()) return;
    char d[24];
    const int64_t n = r.day.days() - g.today.days();
    if (n == 0) snprintf(d, sizeof d, "today");
    else if (n == 1) snprintf(d, sizeof d, "tomorrow");
    else if (n < 0) snprintf(d, sizeof d, "%lld day%s late", (long long)-n, n == -1 ? "" : "s");
    else if (n < 7) snprintf(d, sizeof d, "%s", dayName(hb::time::weekday(r.day)));
    else fmtDate(d, sizeof d, r.day);
    if (r.todoTime == TodoTime::None) {
        snprintf(buf, len, "%s", d);
        return;
    }
    char t[16];
    fmtTime(t, sizeof t, r.startLocal);
    snprintf(buf, len, "%s %s %s", d, r.todoTime == TodoTime::By ? "by" : "at", t);
}

void readLists(const hb::time::Books &b)
{
    hb::json::Vec<const char *> lists;
    hb::time::todoLists(b.todos, &lists);
    g.listCount = 0;
    for (const char *l : lists) {
        if (g.listCount == kMaxLists) break;
        hb::time::copyUtf8(g.lists[g.listCount++], sizeof g.lists[0], l);
    }
    if (g.list >= g.listCount) g.list = -1;
    hb::time::todoRows(b.todos, g.list < 0 ? nullptr : g.lists[g.list], b.today, g.nowWall, g.showDone, g_rows);
}

void buildLists(lv_obj_t *parent)
{
    constexpr int kListW = 230;
    const int w = lv_obj_get_content_width(g.root), h = lv_obj_get_content_height(g.root);

    lv_obj_t *lists = plainBox(parent);
    lv_obj_set_pos(lists, 8, 8);
    lv_obj_set_size(lists, kListW, h - 16);
    lv_obj_add_style(lists, hb::theme::recessed(), 0);
    lv_obj_set_style_pad_all(lists, 8, 0);
    lv_obj_set_flex_flow(lists, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(lists, LV_OBJ_FLAG_SCROLLABLE);
    hb::theme::scrollable(lists);
    label(lists, "Lists", Font::BodyBold, true);
    for (int i = -1; i < g.listCount; ++i) {
        lv_obj_t *o = plainBox(lists);
        lv_obj_set_size(o, kListW - 16, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(o, 6, 0);
        if (i == g.list) lv_obj_add_style(o, hb::theme::raised(), 0);
        label(o, listName(i), Font::Body);
        g_focus->add(o, kList, i, 0);
    }

    lv_obj_t *col = plainBox(parent);
    const int cw = w - kListW - 32;
    lv_obj_set_pos(col, kListW + 20, 8);
    lv_obj_set_size(col, cw, h - 16);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(col, LV_DIR_VER);
    hb::theme::scrollable(col);
    char title[80];
    snprintf(title, sizeof title, "%s%s", listName(g.list), g.showDone ? "  (with done)" : "");
    label(col, title, Font::Heading);
    if (g_rows->empty()) {
        lv_obj_t *o = plainBox(col);
        lv_obj_set_size(o, cw, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(o, 6, 0);
        label(o, "Nothing here. Ctrl+N adds an item.", Font::Body, true);
        g_focus->add(o, kEmpty, 0, 0);
    }
    for (size_t i = 0; i < g_rows->size(); ++i) {
        const AgendaRow &r = (*g_rows)[i];
        lv_obj_t *o = plainBox(col);
        lv_obj_set_size(o, cw, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_all(o, 6, 0);
        lv_obj_set_style_pad_column(o, 12, 0);
        lv_obj_set_flex_flow(o, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        // The box ticks on its own tap; the rest of the row edits.
        lv_obj_t *box = hb::widgets::checkbox(o, r.done, 26);
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(
            box,
            [](lv_event_t *e) {
                const size_t k = (size_t)(intptr_t)lv_event_get_user_data(e);
                if (k < g_rows->size()) hb::time::scheduleTickTodo((*g_rows)[k].id, !(*g_rows)[k].done);
            },
            LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(o);
        lv_label_set_text(l, r.title[0] ? r.title : "(no title)");
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_flex_grow(l, 1);
        lv_obj_set_style_text_font(l, rowFont(), 0);
        if (r.done) {
            lv_obj_set_style_text_decor(l, LV_TEXT_DECOR_STRIKETHROUGH, 0);
            lv_obj_add_style(l, hb::theme::muted(), 0);
            lv_obj_add_style(l, hb::theme::selectedInk(), LV_STATE_USER_2);
        }
        if (r.priority < 2) label(o, "!!", Font::BodyBold);
        if (r.repeating) label(o, LV_SYMBOL_REFRESH, Font::Fine, true);
        if (r.remind) label(o, LV_SYMBOL_BELL, Font::Fine, true);
        char due[64];
        dueText(r, due, sizeof due);
        lv_obj_t *d = label(o, due, r.overdue ? Font::BodyBold : Font::Body, !r.overdue);
        lv_obj_set_width(d, 210);
        lv_obj_set_style_text_align(d, LV_TEXT_ALIGN_RIGHT, 0);
        addStop(o, kRow, (int)i, r.day.valid() ? r.day : g.today);
    }
}

// Up/Down within the column; Left/Right between the list names and the items.
bool listsKey(uint32_t code)
{
    const hb::focus::Item *it = g_focus->focused();
    const bool inLists = it != nullptr && it->kind == kList;
    const uint32_t items = hb::focus::bit(kRow) | hb::focus::bit(kEmpty);
    switch (code) {
        case kKeyDown: g_focus->step(1, inLists ? hb::focus::bit(kList) : items); return true;
        case kKeyUp: g_focus->step(-1, inLists ? hb::focus::bit(kList) : items); return true;
        case kKeyRight:
            if (inLists) {
                const int i = g_focus->find(kRow) >= 0 ? g_focus->find(kRow) : g_focus->find(kEmpty);
                if (i >= 0) g_focus->focus(i);
            }
            return true;
        case kKeyLeft:
            if (!inLists) g_focus->focus(g_focus->find(kList, g.list));
            return true;
        default: return false;
    }
}

// Deletes the ticked one-off items of the list in view, after asking.
void clearDone()
{
    int n = 0;
    for (const AgendaRow &r : *g_rows) n += r.done;
    if (n == 0) {
        hb::shell::toast("Nothing ticked to clear");
        return;
    }
    char msg[64];
    snprintf(msg, sizeof msg, "Delete %d ticked item%s from %s?", n, n == 1 ? "" : "s", listName(g.list));
    lv_obj_t *body = hb::dialog::open("Clear done", 700);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "", msg);
    hb::dialog::addAction(body, "", "Delete them", [](void *) {
        hb::dialog::close(false);
        for (const AgendaRow &r : *g_rows)
            if (r.done) hb::time::scheduleRemove(r.id);
    }, nullptr);
}

}  // namespace hb::app::agenda
