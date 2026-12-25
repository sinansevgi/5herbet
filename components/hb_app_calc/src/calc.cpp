// Calc: the entry line, the tape and the keypad (docs/apps/calc.md). The sums
// are hb_calc_tape.h's; this file draws them and keeps them on the card.

#include "hb_app_calc.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hb_alerts.h"
#include "hb_calc_tape.h"
#include "hb_clipboard.h"
#include "hb_dialog.h"
#include "hb_focus.h"
#include "hb_icons.h"
#include "hb_keymap.h"
#include "hb_store.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::app::calc {

namespace {

using namespace hb::keymap;
using namespace hb::calc;
using hb::theme::Font;
using hb::widgets::label;
using hb::widgets::plainBox;

const char *TAG = "calc";
constexpr const char *kPath = "/sd/5herbet/calc/tape.json";

// ---- the tape and its file ----------------------------------------------------------------
// Only the LVGL task changes the tape, so it reads it freely; the mutex is
// for its changes against the flush (the hb_alerts task), which reads.

Tape s_tape;
SemaphoreHandle_t s_mutex = nullptr;
bool s_dirty = false;                // under s_mutex
const char *s_notKept = nullptr;     // why the tape is not written; set once at boot
std::atomic<bool> s_writeFailed{false};
bool s_wasDamaged = false;

struct Lock {
    Lock() { if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Lock() { if (s_mutex) xSemaphoreGive(s_mutex); }
};

template <typename F>
void change(F f)
{
    {
        Lock l;
        f(s_tape);
        s_dirty = true;
    }
    hb::alerts::wake();
}

void flush()
{
    if (s_notKept != nullptr) return;
    hb::json::Text text;
    {
        Lock l;
        if (!s_dirty) return;
        text = s_tape.toJson();
        s_dirty = false;
    }
    if (text && hb::store::writeAtomic(kPath, text.get(), strlen(text.get())) == ESP_OK) {
        s_writeFailed = false;
        return;
    }
    if (!s_writeFailed.exchange(true)) ESP_LOGE(TAG, "tape.json not written");
    Lock l;
    s_dirty = true;  // again on the next tick
}

// ---- the view -------------------------------------------------------------------------------

constexpr int kPage = 20;  // rows drawn at a time: ~6 ms each (DECISIONS 2026-12-20 "Feeds: rows")
constexpr int kKeypadW = 456;

lv_obj_t *s_root = nullptr, *s_col = nullptr, *s_rows = nullptr, *s_entry = nullptr, *s_live = nullptr,
         *s_status = nullptr, *s_pad = nullptr;
hb::focus::List *s_focus = nullptr;
bool s_onTape = false;  // the arrows are in the tape, not the entry
int s_first = 0;        // the oldest sum drawn
int s_history = -1;     // Ctrl+Up: the sum shown in the entry; -1 = none
int s_zoom = 0;
int s_slowestMs = 0, s_loggedMs = 0;  // one tape draw, logged when the app is left
const char *s_padMap[43];

const char *entryText() { return lv_textarea_get_text(s_entry); }

// The entry up to the cursor (its text is ASCII: only typed keys, names, digits).
std::string_view head()
{
    const std::string_view t = entryText();
    return t.substr(0, lv_textarea_get_cursor_pos(s_entry));
}

void showLive()
{
    const char *t = entryText();
    char line[96];
    if (t[0] == 0) {
        const Text again = s_tape.repeat();
        if (again.empty() || again.size() > 60) line[0] = 0;
        else snprintf(line, sizeof line, "Enter again: %s", again.c_str());
    } else {
        const hb::expr::Result r = s_tape.evaluate(t);
        if (r.ok) {
            char n[40];
            hb::expr::format(r.value, n, sizeof n);
            snprintf(line, sizeof line, "= %s", n);
            lv_label_set_text(s_live, line);
            lv_obj_remove_style(s_live, hb::theme::muted(), 0);
            lv_obj_set_style_text_font(s_live, hb::theme::font(Font::Title), 0);
            return;
        }
        snprintf(line, sizeof line, "%s", r.error);
    }
    lv_label_set_text(s_live, line);
    lv_obj_remove_style(s_live, hb::theme::muted(), 0);
    lv_obj_add_style(s_live, hb::theme::muted(), 0);
    lv_obj_set_style_text_font(s_live, hb::theme::font(Font::Body), 0);
}

void showStatus()
{
    char mem[56] = "", line[160];
    if (s_tape.haveMemory(kM)) {
        char n[40];
        hb::expr::format(s_tape.memory(kM), n, sizeof n);
        snprintf(mem, sizeof mem, "  -  M = %s", n);
    }
    const char *why = s_notKept ? s_notKept : s_writeFailed ? "Not kept: the card cannot be written" : nullptr;
    snprintf(line, sizeof line, "%s%s  -  %u on the tape%s%s", s_tape.degrees ? "Degrees" : "Radians", mem,
             (unsigned)s_tape.size(), why ? "  -  " : "", why ? why : "");
    lv_label_set_text(s_status, line);
}

void showMode()
{
    hb::shell::setToolFace(app(), 2, LV_SYMBOL_REFRESH, s_tape.degrees ? "Degrees" : "Radians");
    s_padMap[40] = s_tape.degrees ? "Deg" : "Rad";
    if (s_pad) lv_obj_invalidate(s_pad);
}

void toEntry()
{
    s_onTape = false;
    s_focus->blur();
}

void toBottom()
{
    lv_obj_update_layout(s_col);
    lv_obj_scroll_to_y(s_col, lv_obj_get_scroll_y(s_col) + lv_obj_get_scroll_bottom(s_col), LV_ANIM_OFF);
}

void addRow(int i)
{
    const lv_font_t *font = hb::theme::bodyAtZoom(s_zoom);
    const Sum &s = s_tape[(size_t)i];
    char n[40];
    hb::expr::format(s.value, n, sizeof n);
    lv_obj_t *r = plainBox(s_rows);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(r, 8, 0);
    lv_obj_set_style_pad_ver(r, 7, 0);
    lv_obj_set_style_pad_column(r, 10, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_t *e = label(r, s.expr.c_str(), Font::Body);
    lv_obj_set_flex_grow(e, 1);
    lv_label_set_long_mode(e, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(e, font, 0);
    lv_obj_set_style_text_font(label(r, "=", Font::Body, true), font, 0);
    lv_obj_t *v = label(r, n, Font::BodyBold);
    lv_obj_set_style_min_width(v, 60 + 9 * lv_font_get_line_height(font) * 3 / 5, 0);  // so every = is in one column
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(v, font, 0);
    s_focus->add(r, 0, i);
}

void drawTape()
{
    s_focus->clear();
    if (s_rows) lv_obj_delete(s_rows);
    s_rows = plainBox(s_col);
    lv_obj_set_size(s_rows, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_rows, LV_FLEX_FLOW_COLUMN);
    if (s_tape.size() == 0) {
        lv_obj_t *l = label(s_rows, "Type a sum and press Enter - 12.5 * 4, sqrt(2), 15% of 80", Font::Body, true);
        lv_obj_set_width(l, LV_PCT(100));
        lv_obj_set_style_pad_all(l, 8, 0);
        return;
    }
    for (int i = s_first; i < (int)s_tape.size(); ++i) addRow(i);
}

struct Timed {
    int64_t t0 = esp_timer_get_time();
    ~Timed()
    {
        const int ms = (int)((esp_timer_get_time() - t0) / 1000);
        if (ms > s_slowestMs) s_slowestMs = ms;
    }
};

void redraw()
{
    const Timed timed;
    const int n = (int)s_tape.size();
    s_first = n > kPage ? n - kPage : 0;
    s_onTape = false;
    drawTape();
    toBottom();
    showLive();
    showStatus();
}

// The sum just entered: its row alone, unless the tape started, dropped its
// oldest, or has too many rows drawn.
void drawNewest(size_t before)
{
    const int n = (int)s_tape.size();
    if (before == 0 || (int)before == n || n - s_first > 2 * kPage) return redraw();
    const Timed timed;
    toEntry();
    addRow(n - 1);
    toBottom();
    showLive();
    showStatus();
}

// Older sums, above; what is on screen stays where it is.
bool drawOlder()
{
    if (s_first == 0) return false;
    const int focused = s_focus->focused() ? s_focus->focused()->index : -1;
    const int32_t fromBottom = lv_obj_get_scroll_bottom(s_col);
    const int32_t before = s_first;
    s_first = s_first > kPage ? s_first - kPage : 0;
    drawTape();
    lv_obj_update_layout(s_col);
    lv_obj_scroll_to_y(s_col, lv_obj_get_scroll_y(s_col) + lv_obj_get_scroll_bottom(s_col) - fromBottom, LV_ANIM_OFF);
    if (focused >= 0) s_focus->focus(focused - s_first);
    return before != s_first;
}

// ---- typing -----------------------------------------------------------------------------------

void setEntry(const char *t)
{
    lv_textarea_set_text(s_entry, t);
    lv_textarea_set_cursor_pos(s_entry, LV_TEXTAREA_CURSOR_LAST);
    toEntry();
    showLive();
}

void insert(const char *t)
{
    toEntry();
    s_history = -1;
    if (entryText()[0] == 0 && s_tape.haveAns() && startsFromAns(t[0])) lv_textarea_add_text(s_entry, "ans");
    lv_textarea_add_text(s_entry, t);
    showLive();
}

void insertValue(double v)
{
    char n[40], t[48];
    hb::expr::formatFull(v, n, sizeof n);
    // In brackets when negative: -3 put before ^2 must square to 9.
    snprintf(t, sizeof t, v < 0 ? "%s(%s)" : "%s%s", needsTimesBefore(head()) ? "*" : "", n);
    toEntry();
    s_history = -1;
    lv_textarea_add_text(s_entry, t);
    showLive();
}

void evaluate()
{
    std::string text = entryText();  // a copy: the entry is emptied below
    if (text.find_first_not_of(' ') == std::string::npos) {
        const Text again = s_tape.repeat();
        if (again.empty()) return;
        text.assign(again.data(), again.size());
    }
    if (!s_tape.evaluate(text).ok) {  // the sentence is under the entry already
        toEntry();
        return;
    }
    const size_t before = s_tape.size();
    change([&](Tape &t) { t.enter(text, (int64_t)::time(nullptr)); });
    s_history = -1;
    lv_textarea_set_text(s_entry, "");
    drawNewest(before);
}

void clearEntry()
{
    s_history = -1;
    setEntry("");
}

void backspace()
{
    toEntry();
    lv_textarea_delete_char(s_entry);
    showLive();
}

void sign()
{
    const std::string t = entryText();
    const size_t cur = lv_textarea_get_cursor_pos(s_entry);
    const Text h = toggleSign(std::string_view(t).substr(0, cur));
    std::string all(h.data(), h.size());
    all += t.substr(cur < t.size() ? cur : t.size());
    if (all.size() > hb::expr::kMaxLen) return;
    lv_textarea_set_text(s_entry, all.c_str());
    lv_textarea_set_cursor_pos(s_entry, (int32_t)h.size());
    toEntry();
    showLive();
}

// What Copy, M+ and Store take: the focused row, else the sum being typed,
// else the last answer.
bool currentValue(double *v)
{
    if (s_onTape && s_focus->focused()) {
        *v = s_tape[(size_t)s_focus->focused()->index].value;
        return true;
    }
    if (entryText()[0] != 0) {
        const hb::expr::Result r = s_tape.evaluate(entryText());
        *v = r.value;
        if (!r.ok) hb::shell::toast("The sum is not finished");
        return r.ok;
    }
    *v = s_tape.ans();
    if (!s_tape.haveAns()) hb::shell::toast("No answer yet");
    return s_tape.haveAns();
}

// ---- commands -----------------------------------------------------------------------------------

void cmdCopy()
{
    double v;
    if (!currentValue(&v)) return;
    char n[40], msg[64];
    hb::expr::format(v, n, sizeof n);
    hb::clipboard::set(n);
    snprintf(msg, sizeof msg, "Copied %s", n);
    hb::shell::toast(msg);
}

void cmdClearTape()
{
    if (s_tape.size() == 0) {
        hb::shell::toast("The tape is empty");
        return;
    }
    lv_obj_t *body = hb::dialog::open("Clear the tape?", 640);
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "", "Its sums go. The last answer and the memories stay.");
    hb::dialog::addAction(
        body, "", "Clear",
        [](void *) {
            hb::dialog::close(false);
            change([](Tape &t) { t.clear(); });
            redraw();
        },
        nullptr);
}

void cmdMode()
{
    change([](Tape &t) { t.degrees = !t.degrees; });
    showMode();
    showLive();
    showStatus();
}

void cmdKeypad()
{
    change([](Tape &t) { t.keypad = !t.keypad; });
    s_tape.keypad ? lv_obj_remove_flag(s_pad, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(s_pad, LV_OBJ_FLAG_HIDDEN);
    toBottom();
}

void toM(int sgn)
{
    double v;
    if (!currentValue(&v)) return;
    bool ok = false;
    change([&](Tape &t) { ok = t.addToM(sgn * v); });
    if (!ok) hb::shell::toast("Too large for M");
    showStatus();
    showLive();
}
void cmdPlus() { toM(1); }
void cmdMinus() { toM(-1); }
void cmdRecall()
{
    if (s_tape.haveMemory(kM)) insertValue(s_tape.memory(kM));
    else hb::shell::toast("M is empty");
}

void cmdHistory(int dir)
{
    const int n = (int)s_tape.size();
    if (n == 0) return;
    if (dir < 0) s_history = s_history < 0 ? n - 1 : s_history > 0 ? s_history - 1 : 0;
    else if (s_history < 0) return;
    else if (++s_history >= n) return clearEntry();
    setEntry(s_tape[(size_t)s_history].expr.c_str());
}

void cmdEditRow()
{
    if (!s_onTape || !s_focus->focused()) {
        hb::shell::toast("Move up to a sum first");
        return;
    }
    const std::string e = s_tape[(size_t)s_focus->focused()->index].expr.c_str();
    setEntry(e.c_str());
}

// ---- the Memory dialog -----------------------------------------------------------------------

enum class Mem : uint8_t { Recall, Store, Clear };
Mem s_mem = Mem::Recall;
double s_memValue = 0;  // what Store puts away
lv_obj_t *s_memButtons[kStores + 1];

void openMemory(Mem what, int focus = -1);

void memoryPicked(void *p)
{
    const int i = (int)(intptr_t)p;
    if (s_mem == Mem::Recall) {
        if (!s_tape.haveMemory(i)) {
            hb::shell::toast("It is empty");
            return;
        }
        hb::dialog::close(false);
        insertValue(s_tape.memory(i));
        return;
    }
    const bool store = s_mem == Mem::Store;
    change([&](Tape &t) { store ? t.store(i, s_memValue) : t.forget(i); });
    showStatus();
    showLive();
    openMemory(Mem::Recall, i);
}

void openMemory(Mem what, int focus)
{
    s_mem = what;
    char title[64] = "Memory";
    if (what == Mem::Clear) snprintf(title, sizeof title, "Clear which memory?");
    if (what == Mem::Store) {
        char n[40];
        hb::expr::format(s_memValue, n, sizeof n);
        snprintf(title, sizeof title, "Store %s in", n);
    }
    lv_obj_t *body = hb::dialog::open(title, 640);
    hb::dialog::hideButtons();
    if (what == Mem::Recall) {
        hb::dialog::addInfo(body, "", "Enter puts one into the sum, Del clears it.");
        hb::dialog::addAction(
            body, "", "Store the answer in...",
            [](void *) {
                if (currentValue(&s_memValue)) openMemory(Mem::Store);
            },
            nullptr);
        hb::dialog::addAction(body, "", "Clear one...", [](void *) { openMemory(Mem::Clear); }, nullptr);
    }
    for (int k = 0; k <= kStores; ++k) {
        const int i = k == 0 ? kM : k - 1;  // M first
        char name[4] = "M", n[40] = "empty";
        if (i < kM) snprintf(name, sizeof name, "m%d", i);
        if (s_tape.haveMemory(i)) hb::expr::format(s_tape.memory(i), n, sizeof n);
        s_memButtons[i] = hb::dialog::addAction(body, name, n, memoryPicked, (void *)(intptr_t)i);
    }
    hb::dialog::focus(s_memButtons[focus >= 0 ? focus : kM]);
    if (what != Mem::Recall) return;
    hb::dialog::setKeyHandler([](uint32_t c, uint8_t m) {
        if (m != 0 || (c != kKeyDel && c != kKeyBackspace)) return false;
        for (int i = 0; i <= kStores; ++i) {
            if (s_memButtons[i] != lv_group_get_focused(hb::dialog::group())) continue;
            lv_async_call(
                [](void *p) {
                    if (!hb::dialog::isOpen() || s_mem != Mem::Recall) return;
                    s_mem = Mem::Clear;
                    memoryPicked(p);
                },
                (void *)(intptr_t)i);
        }
        return true;
    });
}

void cmdMemory() { openMemory(Mem::Recall); }

// ---- the keypad --------------------------------------------------------------------------------

#define HB_DIVIDE "\xC3\xB7"
#define HB_TIMES "\xC3\x97"
#define HB_MINUS "\xE2\x88\x92"

// Key by key as s_padMap without its line ends; what each one types, or
// nullptr for the ones that act.
struct PadKey {
    const char *face, *types;
    void (*run)();
};
constexpr PadKey kPad[36] = {
    {"7", "7", nullptr}, {"8", "8", nullptr}, {"9", "9", nullptr},
    {HB_DIVIDE, "/", nullptr}, {"(", "(", nullptr}, {")", ")", nullptr},
    {"4", "4", nullptr}, {"5", "5", nullptr}, {"6", "6", nullptr},
    {HB_TIMES, "*", nullptr}, {"^", "^", nullptr}, {"sqrt", "sqrt(", nullptr},
    {"1", "1", nullptr}, {"2", "2", nullptr}, {"3", "3", nullptr},
    {HB_MINUS, "-", nullptr}, {"%", "%", nullptr}, {"pi", "pi", nullptr},
    {"0", "0", nullptr}, {".", ".", nullptr}, {"+/" HB_MINUS, nullptr, sign},
    {"+", "+", nullptr}, {"ans", "ans", nullptr}, {"=", nullptr, evaluate},
    {"sin", "sin(", nullptr}, {"cos", "cos(", nullptr}, {"tan", "tan(", nullptr},
    {"ln", "ln(", nullptr}, {"log", "log(", nullptr}, {"e", "e", nullptr},
    {"M+", nullptr, cmdPlus}, {"M" HB_MINUS, nullptr, cmdMinus}, {"MR", nullptr, cmdRecall},
    {"AC", nullptr, clearEntry}, {LV_SYMBOL_BACKSPACE, nullptr, backspace}, {"Deg", nullptr, cmdMode},
};
constexpr int kEquals = 23, kBack = 34;

void createPad()
{
    int m = 0;
    for (int i = 0; i < 36; ++i) {
        s_padMap[m++] = kPad[i].face;
        if (i % 6 == 5) s_padMap[m++] = i == 35 ? "" : "\n";
    }
    s_pad = lv_buttonmatrix_create(s_root);
    lv_obj_remove_style_all(s_pad);
    lv_obj_set_size(s_pad, kKeypadW, LV_PCT(100));
    lv_obj_set_style_pad_row(s_pad, 6, 0);
    lv_obj_set_style_pad_column(s_pad, 6, 0);
    lv_obj_add_style(s_pad, hb::theme::raised(), LV_PART_ITEMS);
    lv_obj_add_style(s_pad, hb::theme::accent(), (lv_style_selector_t)LV_PART_ITEMS | (lv_style_selector_t)LV_STATE_CHECKED);
    lv_obj_add_style(s_pad, hb::theme::selected(), (lv_style_selector_t)LV_PART_ITEMS | (lv_style_selector_t)LV_STATE_PRESSED);
    lv_obj_set_style_text_font(s_pad, hb::theme::font(Font::Title), LV_PART_ITEMS);
    lv_buttonmatrix_set_map(s_pad, s_padMap);
    for (int i = 0; i < 36; ++i)
        if (i != kBack) lv_buttonmatrix_set_button_ctrl(s_pad, (uint32_t)i, LV_BUTTONMATRIX_CTRL_NO_REPEAT);
    lv_buttonmatrix_set_button_ctrl(s_pad, kEquals, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_remove_flag(s_pad, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_add_event_cb(
        s_pad,
        [](lv_event_t *) {
            const uint32_t i = lv_buttonmatrix_get_selected_button(s_pad);
            if (i >= 36) return;
            kPad[i].types ? insert(kPad[i].types) : kPad[i].run();
        },
        LV_EVENT_VALUE_CHANGED, nullptr);
    if (!s_tape.keypad) lv_obj_add_flag(s_pad, LV_OBJ_FLAG_HIDDEN);
}

// ---- the app -------------------------------------------------------------------------------------

void caretColour()
{
    // The one local colour: re-read when the app is shown, as a theme changes in System.
    lv_obj_set_style_border_color(s_entry, hb::theme::color(hb::theme::Role::Ink), LV_PART_CURSOR);
}

void create(lv_obj_t *content)
{
    void *mem = cJSON_malloc(sizeof(hb::focus::List));
    if (mem == nullptr) return;
    s_focus = new (mem) hb::focus::List([](const hb::focus::Item &it) { insertValue(s_tape[(size_t)it.index].value); },
                                        [](const hb::focus::Item &) { s_onTape = true; });
    s_root = content;
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(content, 12, 0);
    lv_obj_set_style_pad_column(content, 12, 0);

    lv_obj_t *left = plainBox(content);
    lv_obj_set_height(left, LV_PCT(100));
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(left, 6, 0);

    s_col = plainBox(left);
    lv_obj_set_width(s_col, LV_PCT(100));
    lv_obj_set_flex_grow(s_col, 1);
    lv_obj_add_flag(s_col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_col, LV_DIR_VER);
    hb::theme::scrollable(s_col);
    lv_obj_set_style_pad_right(s_col, 10, 0);  // the scrollbar, clear of the answers
    // Few sums sit at the bottom, by the entry: a spacer above them, not
    // LV_FLEX_ALIGN_END, whose overflow goes above the box and cannot be scrolled to.
    lv_obj_set_flex_flow(s_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *spacer = plainBox(s_col);
    lv_obj_set_size(spacer, LV_PCT(100), 0);
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_add_event_cb(
        s_col,
        [](lv_event_t *) {
            if (s_first > 0 && lv_obj_get_scroll_y(s_col) < 40)
                lv_async_call([](void *) { drawOlder(); }, nullptr);  // not inside the rows' own scroll
        },
        LV_EVENT_SCROLL_END, nullptr);

    s_entry = lv_textarea_create(left);
    lv_obj_remove_style_all(s_entry);
    lv_obj_add_style(s_entry, hb::theme::raised(), 0);
    lv_obj_set_width(s_entry, LV_PCT(100));
    lv_obj_set_style_pad_all(s_entry, 10, 0);
    lv_textarea_set_one_line(s_entry, true);
    lv_textarea_set_max_length(s_entry, hb::expr::kMaxLen);
    lv_obj_set_style_text_font(s_entry, hb::theme::font(Font::Title), 0);
    lv_obj_set_style_border_width(s_entry, 2, LV_PART_CURSOR);
    lv_obj_set_style_border_side(s_entry, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
    lv_obj_set_style_border_opa(s_entry, LV_OPA_COVER, LV_PART_CURSOR);
    caretColour();
    lv_obj_add_event_cb(s_entry, [](lv_event_t *) { toEntry(); }, LV_EVENT_CLICKED, nullptr);

    s_live = label(left, "", Font::Body, true);
    lv_obj_set_size(s_live, LV_PCT(100), 40);
    lv_label_set_long_mode(s_live, LV_LABEL_LONG_DOT);
    lv_obj_set_style_pad_left(s_live, 10, 0);
    s_status = label(left, "", Font::Fine, true);
    lv_obj_set_width(s_status, LV_PCT(100));
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_pad_left(s_status, 10, 0);

    createPad();
    redraw();
}

void onShow()
{
    if (s_focus == nullptr) return;
    hb::shell::setViewTitle(nullptr);
    caretColour();
    showMode();
    showStatus();
    if (s_wasDamaged) {
        s_wasDamaged = false;
        hb::shell::toast("The tape file was damaged - kept as .bad, a new one started");
    }
}

void onHide()
{
    if (s_slowestMs <= s_loggedMs) return;
    s_loggedMs = s_slowestMs;
    ESP_LOGI(TAG, "slowest tape draw %d ms (%u sums)", s_slowestMs, (unsigned)s_tape.size());
}

void onZoom(int level)
{
    s_zoom = level;
    if (s_focus) redraw();
}

bool onKey(const hb::input::KeyEvent &ev)
{
    if (s_focus == nullptr || (ev.key.mods & (kCtrl | kAlt)) != 0) return false;
    const uint32_t c = ev.key.code;
    switch (c) {
        case kKeyEsc: s_onTape ? toEntry() : clearEntry(); return true;
        case kKeyEnter:
            if (s_onTape) s_focus->activateCurrent();
            else evaluate();
            return true;
        case '=': evaluate(); return true;
        case kKeyUp:
            if (s_focus->size() == 0) return true;
            if (!s_onTape) s_focus->focus((int)s_focus->size() - 1);
            else if (!s_focus->step(-1) && drawOlder()) s_focus->step(-1);
            return true;
        case kKeyDown:
            if (s_onTape && !s_focus->step(1)) toEntry();
            return true;
        case kKeyLeft:
            toEntry();
            lv_textarea_cursor_left(s_entry);
            return true;
        case kKeyRight:
            toEntry();
            lv_textarea_cursor_right(s_entry);
            return true;
        case kKeyHome:
            toEntry();
            lv_textarea_set_cursor_pos(s_entry, 0);
            return true;
        case kKeyEnd:
            toEntry();
            lv_textarea_set_cursor_pos(s_entry, LV_TEXTAREA_CURSOR_LAST);
            return true;
        case kKeyBackspace: backspace(); return true;
        case kKeyDel:
            toEntry();
            lv_textarea_delete_char_forward(s_entry);
            showLive();
            return true;
        default: break;
    }
    if (c < ' ' || c > '~') return false;
    const char t[2] = {c == '\\' ? '/' : (char)c, 0};
    insert(t);
    return true;
}

const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_COPY, "Copy", cmdCopy, "Ctrl+C"},
    {LV_SYMBOL_TRASH, "Clear tape", cmdClearTape, "Ctrl+Del"},
    {LV_SYMBOL_REFRESH, "Degrees", cmdMode, "Ctrl+D"},
    {LV_SYMBOL_SAVE, "Memory", cmdMemory, "Ctrl+M"},
};
const hb::shell::MenuItem kEditItems[] = {
    {"Work it out", "Enter", 0, 0, evaluate},
    {"Divide", "\\", 0, 0, [] { insert("/"); }},
    {"Change the sign", "Ctrl+S", 's', kCtrl, sign},
    {"Clear the entry", "Esc", 0, 0, clearEntry},
    {"Copy the answer", "Ctrl+C", 'c', kCtrl, cmdCopy},
    {"Earlier sum", "Ctrl+Up", kKeyUp, kCtrl, [] { cmdHistory(-1); }},
    {"Later sum", "Ctrl+Down", kKeyDown, kCtrl, [] { cmdHistory(1); }},
};
const hb::shell::MenuItem kTapeItems[] = {
    {"Edit the selected sum", "Ctrl+E", 'e', kCtrl, cmdEditRow},
    {"Clear the tape...", "Ctrl+Del", kKeyDel, kCtrl, cmdClearTape},
};
const hb::shell::MenuItem kMemoryItems[] = {
    {"Add to M", "Ctrl+P", 'p', kCtrl, cmdPlus},
    {"Take from M", "Ctrl+O", 'o', kCtrl, cmdMinus},
    {"M into the sum", "Ctrl+R", 'r', kCtrl, cmdRecall},
    {"Memories...", "Ctrl+M", 'm', kCtrl, cmdMemory},
};
const hb::shell::MenuItem kViewItems[] = {
    {"Degrees / radians", "Ctrl+D", 'd', kCtrl, cmdMode},
    {"Keypad on / off", "Ctrl+.", '.', kCtrl, cmdKeypad},
};
const hb::shell::Menu kMenus[] = {
    {"Edit", kEditItems, 7}, {"Tape", kTapeItems, 2}, {"Memory", kMemoryItems, 4}, {"View", kViewItems, 2}};

const hb::shell::App kApp = {
    "calc", "Calc", HB_ICON_CALC, kTools, 4, kMenus, 4, create, onShow, onHide, onKey, nullptr, onZoom,
};

}  // namespace

const hb::shell::App *app() { return &kApp; }

void start()
{
    s_mutex = xSemaphoreCreateMutex();
    if (!hb::store::available() || hb::store::prepareDir("calc") != ESP_OK) {
        s_notKept = "Not kept: no card";
        return;
    }
    hb::store::Buffer buf;
    size_t len = 0;
    const esp_err_t err = hb::store::readAll(kPath, &buf, &len, 1024 * 1024);
    if (err == ESP_OK) {
        Lock l;
        switch (s_tape.fromJson(buf.get(), len)) {
            case Tape::Load::Ok: break;
            case Tape::Load::Newer: s_notKept = "Not kept: the file is from newer firmware"; break;
            case Tape::Load::Damaged:
                s_wasDamaged = true;
                if (hb::store::quarantine(kPath, (int64_t)::time(nullptr)) != ESP_OK)
                    s_notKept = "Not kept: the tape file is damaged";
                break;
        }
    } else if (err != ESP_ERR_NOT_FOUND) {
        s_notKept = "Not kept: the tape file cannot be read";  // never write over what is there
    }
    ESP_LOGI(TAG, "%u sums on the tape%s%s", (unsigned)s_tape.size(), s_notKept ? " - " : "", s_notKept ? s_notKept : "");
    if (s_notKept == nullptr) hb::alerts::addFlushHook(flush);
}

}  // namespace hb::app::calc
