// Sheet: the grid, the formula bar and the files (docs/apps/sheet.md). The
// cells and their rules are hb_sheet's; this file draws them and saves them.

#include "hb_app_sheet.h"

#include <algorithm>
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
#include "hb_clipboard.h"
#include "hb_clock.h"
#include "hb_dialog.h"
#include "hb_expr.h"
#include "hb_format.h"
#include "hb_icons.h"
#include "hb_input.h"
#include "hb_keymap.h"
#include "hb_settings.h"
#include "hb_sheet.h"
#include "hb_store.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::app::sheet {

namespace {

using namespace hb::keymap;
using namespace hb::sheet;
using hb::theme::Font;
using hb::theme::Role;
using hb::widgets::label;
using hb::widgets::plainBox;

const char *TAG = "sheet";
constexpr const char *kDraft = "/sd/5herbet/sheet/draft.json";
constexpr size_t kMaxFile = 2 * 1024 * 1024;

// ---- the open sheet (LVGL task only) --------------------------------------------------------

Sheet *s_sheet = nullptr;
char s_path[320] = "";  // empty: never saved
bool s_readOnly = false;
int64_t s_mtime = 0;    // of the file as it was read or written here
uint32_t s_size = 0;
Pos s_cur, s_anchor;    // the current cell; the other corner of the selection
int s_top = 0, s_left = 0;  // the first row / column shown after the frozen ones
int s_zoom = 0;

bool comma() { return hb::settings::get(hb::settings::Key::DecimalComma) != 0; }
Range selection() { return between(s_cur, s_anchor); }
const char *baseName(const char *path)
{
    const char *s = strrchr(path, '/');
    return s != nullptr ? s + 1 : path;
}
std::string sidePath(const char *path) { return std::string(path) + ".sheet"; }

// ---- files: the UI hands over text, the hb_alerts task writes it -------------------------------

struct Job {
    bool save = false, force = false, draft = false;
    char path[320] = "";
    Text csv, draftText;  // an empty draftText removes the draft
    hb::json::Text side;  // null: no side file
    uint32_t state = 0;
    int64_t mtime = 0;
    uint32_t size = 0;
};
Job *s_job = nullptr;      // what the UI asks for next; under s_mutex
Job *s_writing = nullptr;  // the hook's own (PSRAM: its stack is small)
SemaphoreHandle_t s_mutex = nullptr;
Text *s_boot = nullptr;  // the draft read at boot, until the view takes it

enum class Saved : uint8_t { None, Ok, Failed, Changed };
struct Result {
    std::atomic<Saved> what{Saved::None};
    uint32_t state = 0, size = 0;
    int64_t mtime = 0;
} s_result;

struct Lock {
    Lock() { xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(s_mutex); }
};

Saved writeSheet(const Job &j)
{
    hb::store::DirEntry e{};
    const esp_err_t there = hb::store::statPath(j.path, &e);
    if (!j.force && there == ESP_OK && (e.mtime != j.mtime || e.size != j.size)) return Saved::Changed;
    if (hb::store::makeDirs(hb::store::kSheets) != ESP_OK) return Saved::Failed;
    if (hb::store::writeAtomic(j.path, j.csv.data(), j.csv.size()) != ESP_OK) return Saved::Failed;
    const std::string side = sidePath(j.path);
    if (j.side) {
        if (hb::store::writeAtomic(side.c_str(), j.side.get(), strlen(j.side.get())) != ESP_OK) return Saved::Failed;
    } else if (hb::store::exists(side.c_str())) {
        hb::store::removeFile(side.c_str());
    }
    if (hb::store::statPath(j.path, &e) == ESP_OK) {
        s_result.mtime = e.mtime;
        s_result.size = e.size;
    }
    s_result.state = j.state;
    return Saved::Ok;
}

void flush()
{
    {
        Lock l;
        if (!s_job->save && !s_job->draft) return;
        std::swap(s_job, s_writing);
    }
    Job &j = *s_writing;
    if (j.save) s_result.what = writeSheet(j);
    if (j.draft) {
        esp_err_t err = ESP_OK;
        if (!j.draftText.empty()) err = hb::store::writeAtomic(kDraft, j.draftText.data(), j.draftText.size());
        else if (hb::store::exists(kDraft)) err = hb::store::removeFile(kDraft);
        if (err != ESP_OK) ESP_LOGE(TAG, "draft: %s", esp_err_to_name(err));
    }
    j.save = j.draft = false;
    j.csv = Text();
    j.draftText = Text();
    j.side = nullptr;
}

// What is not saved yet is also kept aside a few seconds after each change: the
// device may be switched off, or switch itself off, with a sheet open.
void keepDraft()
{
    if (!hb::store::available()) return;
    Text text;
    if (s_sheet->modified()) {
        hb::json::Doc d(cJSON_CreateObject());
        const Text csv = s_sheet->toCsv();
        hb::json::setNum(d.get(), "schema", kSchema);
        hb::json::setStr(d.get(), "path", s_path);
        hb::json::setNum(d.get(), "mtime", (double)s_mtime);
        hb::json::setNum(d.get(), "size", s_size);
        hb::json::setStr(d.get(), "csv", csv.c_str());
        if (s_sheet->sideNeeded()) hb::json::setStr(d.get(), "side", s_sheet->toSide().get());
        const hb::json::Text t = hb::json::print(d.get());
        if (!t) return;
        text = t.get();
    }
    {
        Lock l;
        s_job->draft = true;
        s_job->draftText = std::move(text);
    }
    hb::alerts::wake();
}

// ---- the view ------------------------------------------------------------------------------------

constexpr int kHeadW = 56, kPad = 8;
lv_obj_t *s_root = nullptr, *s_name = nullptr, *s_entry = nullptr, *s_grid = nullptr, *s_status = nullptr,
         *s_osk = nullptr;
lv_timer_t *s_draftTimer = nullptr;
bool s_editing = false;
bool s_quick = false;  // typing over a cell: Left / Right go on, as Enter does
int s_slowestMs = 0, s_loggedMs = 0;
int64_t s_drawUs = 0;

const lv_font_t *face() { return hb::theme::bodyAtZoom(s_zoom); }
int rowH() { return lv_font_get_line_height(face()) + 12; }
int colW(int c) { return s_sheet->width(c) * lv_font_get_line_height(face()) / lv_font_get_line_height(hb::theme::bodyAtZoom(0)); }
int fixedRows() { return s_sheet->frozenRow ? 1 : 0; }
int fixedCols() { return s_sheet->frozenCol ? 1 : 0; }

struct Slot {
    int index, at;  // which row / column, and where it starts in the grid
};
// The rows (columns) on screen, the frozen one first.
int slots(bool rows, Slot *out, int max)
{
    const int room = rows ? lv_obj_get_height(s_grid) : lv_obj_get_width(s_grid);
    const int count = rows ? kRows : kCols, fixed = rows ? fixedRows() : fixedCols();
    int at = rows ? rowH() : kHeadW, n = 0;
    for (int i = 0; i < fixed; ++i) out[n++] = {i, at}, at += rows ? rowH() : colW(i);
    for (int i = std::max(rows ? s_top : s_left, fixed); i < count && at < room && n < max; ++i)
        out[n++] = {i, at}, at += rows ? rowH() : colW(i);
    return n;
}
constexpr int kMaxSlots = 40;

void reveal()
{
    s_top = std::max(s_top, fixedRows());
    s_left = std::max(s_left, fixedCols());
    if (s_cur.row >= fixedRows()) {
        const int fit = std::max(1, (int)lv_obj_get_height(s_grid) / rowH() - 1 - fixedRows());
        if (s_cur.row < s_top) s_top = s_cur.row;
        if (s_cur.row >= s_top + fit) s_top = s_cur.row - fit + 1;
    }
    if (s_cur.col >= fixedCols()) {
        if (s_cur.col < s_left) s_left = s_cur.col;
        const int room = lv_obj_get_width(s_grid) - kHeadW - (fixedCols() ? colW(0) : 0);
        int w = 0;
        for (int c = s_left; c <= s_cur.col; ++c) w += colW(c);
        while (w > room && s_left < s_cur.col) w -= colW(s_left++);
    }
}

void fill(lv_layer_t *layer, int x1, int y1, int x2, int y2, Role role)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = hb::theme::color(role);
    d.bg_opa = LV_OPA_COVER;
    const lv_area_t a = {x1, y1, x2, y2};
    lv_draw_rect(layer, &d, &a);
}

void write(lv_layer_t *layer, const char *s, const lv_font_t *f, Role role, lv_text_align_t align, const lv_area_t &a)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = s;
    d.text_local = 1;
    d.font = f;
    d.color = hb::theme::color(role);
    d.align = align;
    lv_draw_label(layer, &d, &a);
}

// "2026-12-24" in a cell of the Date format, in International's order.
void showDate(Text *t)
{
    int y, m, d;
    char rest;
    if (sscanf(t->c_str(), "%4d-%2d-%2d%c", &y, &m, &d, &rest) != 3 || m < 1 || m > 12 || d < 1 || d > 31) return;
    char s[24];
    hb::time::formatDate(s, sizeof s, y, m, d, hb::time::dateOrder());
    *t = s;
}

// The text of a cell as it fits: a number too wide is ###, never cut short.
void drawCell(lv_layer_t *layer, int row, int col, lv_area_t a, Role ink)
{
    const Cell *c = s_sheet->at(row, col);
    if (c == nullptr || c->value.kind == Kind::Empty) return;
    Text t = s_sheet->display(row, col, comma());
    if (c->format == Format::Date) showDate(&t);
    if (const size_t nl = t.find('\n'); nl != Text::npos) t.resize(nl);
    const bool text = c->value.kind == Kind::Text;
    const lv_font_t *f = face();
    a.x1 += kPad;
    a.x2 -= kPad;
    const int room = lv_area_get_width(&a);
    if (t.size() > 4) {
        const auto width = [&] { return lv_text_get_width(t.c_str(), t.size(), f, 0); };
        if (!text && width() > room) {
            t = "###";
        } else if (text && t.size() > 200) {
            size_t n = 200;
            while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) --n;
            t.resize(n);
        }
    }
    a.y1 += 6;
    a.y2 = a.y1 + lv_font_get_line_height(f) - 1;
    lv_area_t clip;
    const lv_area_t old = layer->_clip_area;
    clip = {std::max(old.x1, a.x1), std::max(old.y1, a.y1), std::min(old.x2, a.x2), std::min(old.y2, a.y2)};
    if (clip.x1 > clip.x2 || clip.y1 > clip.y2) return;
    layer->_clip_area = clip;
    if (text) a.x2 = a.x1 + 4000;  // one line, cut at the cell's edge
    write(layer, t.c_str(), f, ink, text ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, a);
    layer->_clip_area = old;
}

void drawGrid(lv_event_t *e)
{
    const int64_t t0 = esp_timer_get_time();
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t box;
    lv_obj_get_coords(s_grid, &box);
    const lv_area_t clip = layer->_clip_area;
    Slot rows[kMaxSlots], cols[kMaxSlots];
    const int nr = slots(true, rows, kMaxSlots), nc = slots(false, cols, kMaxSlots);
    const int h = rowH();
    const Range sel = selection();
    const lv_font_t *fine = hb::theme::font(Font::Fine);

    fill(layer, box.x1, box.y1, box.x2, box.y1 + h - 1, Role::BgRaised);
    fill(layer, box.x1, box.y1, box.x1 + kHeadW - 1, box.y2, Role::BgRaised);
    for (int i = 0; i < nc; ++i) {
        const int c = cols[i].index, x = box.x1 + cols[i].at, x2 = x + colW(c) - 1;
        const char name[2] = {(char)('A' + c), 0};
        const bool on = c >= sel.a.col && c <= sel.b.col;
        write(layer, name, fine, on ? Role::Ink : Role::InkMuted, LV_TEXT_ALIGN_CENTER,
              {x, box.y1 + (h - lv_font_get_line_height(fine)) / 2, x2, box.y1 + h - 1});
    }
    for (int j = 0; j < nr; ++j) {
        const int r = rows[j].index, y = box.y1 + rows[j].at;
        if (y > clip.y2 || y + h < clip.y1) continue;
        char num[8];
        snprintf(num, sizeof num, "%d", (r + 1) % 10000);
        const bool on = r >= sel.a.row && r <= sel.b.row;
        write(layer, num, fine, on ? Role::Ink : Role::InkMuted, LV_TEXT_ALIGN_CENTER,
              {box.x1, y + (h - lv_font_get_line_height(fine)) / 2, box.x1 + kHeadW - 1, y + h - 1});
        for (int i = 0; i < nc; ++i) {
            const int c = cols[i].index;
            const lv_area_t a = {box.x1 + cols[i].at, y, box.x1 + cols[i].at + colW(c) - 1, y + h - 1};
            const bool cur = r == s_cur.row && c == s_cur.col;
            if (inside(sel, r, c) && !cur) fill(layer, a.x1, a.y1, a.x2, a.y2, Role::BgRaised);
            if (cur) fill(layer, a.x1, a.y1, a.x2, a.y2, Role::SelectionBg);
            drawCell(layer, r, c, a, cur ? Role::SelectionInk : Role::Ink);
        }
    }
    // The lines last, over the fills; a double line after what is frozen.
    for (int i = 0; i < nc; ++i) {
        const int x = box.x1 + cols[i].at;
        fill(layer, x - (i == fixedCols() && i > 0 ? 3 : 1), box.y1, x - 1, box.y2, Role::Rule);
    }
    for (int j = 0; j < nr; ++j) {
        const int y = box.y1 + rows[j].at;
        fill(layer, box.x1, y - (j == fixedRows() && j > 0 ? 3 : 1), box.x2, y - 1, Role::Rule);
    }
    s_drawUs += esp_timer_get_time() - t0;
}

void showStatus()
{
    char line[256], stats[96] = "";
    const Range r = selection();
    Pos cyc;
    const Cell *c = s_sheet->at(s_cur.row, s_cur.col);
    if (!(r.a == r.b)) {
        const Sheet::Stats st = s_sheet->stats(r);
        char n[40];
        hb::expr::format(st.sum, n, sizeof n);
        if (comma())
            for (char &ch : n)
                if (ch == '.') ch = ',';
        snprintf(stats, sizeof stats, "  -  Sum %s, %d numbers, %d cells", n, st.numbers, st.filled);
    } else if (s_sheet->tooHeavy()) {
        snprintf(stats, sizeof stats, "  -  Too many sums over too many cells: undo, or use shorter ranges");
    } else if (c != nullptr && c->value.kind == Kind::Error) {
        snprintf(stats, sizeof stats, "  -  %s", errSentence(c->value.err));
    } else if (s_sheet->cycle(&cyc)) {
        char n[12];
        posName(cyc, n, sizeof n);
        snprintf(stats, sizeof stats, "  -  %s depends on itself", n);
    }
    const char *kept = s_readOnly                ? "read-only"
                       : !hb::store::available() ? "No card - the sheet cannot be saved"
                       : s_sheet->modified()     ? "not saved"
                       : s_path[0] == 0          ? "new"
                                                 : "saved";
    snprintf(line, sizeof line, "%.80s  -  %d rows  -  %s%s", s_path[0] ? baseName(s_path) : "New sheet", s_sheet->usedRows(),
             kept, stats);
    lv_label_set_text(s_status, line);
}

// The formula bar follows the cell, unless it is being typed in.
void showCell()
{
    char n[12];
    posName(s_cur, n, sizeof n);
    lv_label_set_text(s_name, n);
    if (s_editing) return;
    const Text t = shown(s_sheet->input(s_cur.row, s_cur.col), comma());
    lv_textarea_set_text(s_entry, t.c_str());
    lv_textarea_set_cursor_pos(s_entry, 0);
}

void show()
{
    reveal();
    showCell();
    showStatus();
    lv_obj_invalidate(s_grid);
}

void moveTo(int row, int col, bool extend = false)
{
    s_cur = {std::clamp(row, 0, kRows - 1), std::clamp(col, 0, kCols - 1)};
    if (!extend) s_anchor = s_cur;
    show();
}

// After any change of the sheet.
void changed()
{
    lv_timer_reset(s_draftTimer);
    lv_timer_resume(s_draftTimer);
    show();
}

template <typename F>
void timed(F f)
{
    const int64_t t0 = esp_timer_get_time();
    f();
    const int ms = (int)((esp_timer_get_time() - t0) / 1000);
    if (ms > s_slowestMs) s_slowestMs = ms;
}

bool writable()
{
    if (s_readOnly) hb::shell::toast("Read-only - Save as makes a copy you can change");
    return !s_readOnly;
}

// ---- typing ----------------------------------------------------------------------------------------

void oskShow(bool on)
{
    if (on == !lv_obj_has_flag(s_osk, LV_OBJ_FLAG_HIDDEN)) return;
    on ? lv_obj_remove_flag(s_osk, LV_OBJ_FLAG_HIDDEN) : lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(s_root);
    show();
}

void caret(bool on)
{
    lv_obj_set_style_border_color(s_entry, hb::theme::color(Role::Ink), LV_PART_CURSOR);
    lv_obj_set_style_border_opa(s_entry, on ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_CURSOR);
}

void beginEdit(bool over)
{
    if (s_editing || !writable()) return;
    s_editing = true;
    s_quick = over;
    s_anchor = s_cur;
    if (over) lv_textarea_set_text(s_entry, "");
    lv_textarea_set_cursor_pos(s_entry, LV_TEXTAREA_CURSOR_LAST);
    caret(true);
    if (!hb::input::tab5KeyboardConnected()) oskShow(true);
    lv_obj_invalidate(s_grid);
}

void endEdit()
{
    s_editing = false;
    caret(false);
    oskShow(false);
}

void cancelEdit()
{
    if (!s_editing) return;
    endEdit();
    show();
}

void commit()
{
    if (!s_editing) return;
    const Text in = canonical(lv_textarea_get_text(s_entry), comma());
    endEdit();
    timed([&] { s_sheet->set(s_cur.row, s_cur.col, in); });
    changed();
}

// What the entry would work out to, while a formula is typed.
void showLive()
{
    const Text in = canonical(lv_textarea_get_text(s_entry), comma());
    if (in.size() < 2 || in[0] != '=') return showStatus();
    const Value v = evaluateFormula(in, *s_sheet);
    char n[48], line[96];
    if (v.kind == Kind::Number) hb::expr::format(v.num, n, sizeof n);
    else snprintf(n, sizeof n, "%.40s", v.kind == Kind::Error ? "..." : v.kind == Kind::Bool ? (v.num != 0 ? "TRUE" : "FALSE") : v.text.c_str());
    if (comma() && v.kind == Kind::Number)
        for (char &ch : n)
            if (ch == '.') ch = ',';
    snprintf(line, sizeof line, "= %s", n);
    lv_label_set_text(s_status, line);
}

void typeText(const char *t)
{
    beginEdit(true);
    if (!s_editing) return;
    lv_textarea_add_text(s_entry, t);
    showLive();
}

// While a formula waits for a value, a tap on a cell types its name.
bool wantsCell()
{
    if (!s_editing) return false;
    const std::string_view t = lv_textarea_get_text(s_entry);
    return t.size() > 0 && (t[0] == '=' || t[0] == '+') && strchr("=+-*/\\^(,;:.<>&", t.back()) != nullptr;
}

// ---- open, save, new ----------------------------------------------------------------------------------

using Next = void (*)();
Next s_next = nullptr;  // what waits for the save
char s_want[320] = "";  // the file to open next
bool s_wantRo = false;

void blank()
{
    s_sheet->clear();
    s_path[0] = 0;
    s_readOnly = false;
    s_mtime = 0;
    s_size = 0;
    s_top = s_left = 0;
    if (s_editing) endEdit();
    moveTo(0, 0);
}

void title() { hb::shell::setViewTitle(s_path[0] ? baseName(s_path) : "New sheet"); }

void load()
{
    hb::store::Buffer buf;
    size_t len = 0;
    hb::store::DirEntry e{};
    const int64_t t0 = esp_timer_get_time();
    if (hb::store::statPath(s_want, &e) != ESP_OK || hb::store::readAll(s_want, &buf, &len, kMaxFile) != ESP_OK) {
        hb::shell::toast(e.size > kMaxFile ? "Too large to open (over 2 MB)" : "Could not read the file");
        return;
    }
    blank();
    const LoadInfo info = s_sheet->loadCsv({buf.get(), len});
    snprintf(s_path, sizeof s_path, "%s", s_want);
    s_mtime = e.mtime;
    s_size = e.size;
    s_readOnly = s_wantRo || info.cut || info.badUtf8;
    if (hb::store::exists(sidePath(s_want).c_str()) &&
        hb::store::readAll(sidePath(s_want).c_str(), &buf, &len, 256 * 1024) == ESP_OK && !s_sheet->loadSide({buf.get(), len}))
        ESP_LOGW(TAG, "the side file of %s is damaged: ignored", baseName(s_want));
    ESP_LOGI(TAG, "opened: %u bytes, %d rows, %d columns, %d ms", (unsigned)s_size, s_sheet->usedRows(), s_sheet->usedCols(),
             (int)((esp_timer_get_time() - t0) / 1000));
    if (info.cut) hb::shell::toast("Larger than a sheet holds (26 columns, 999 rows): the start is shown, read-only");
    else if (info.badUtf8) hb::shell::toast("Not UTF-8 text: opened read-only");
    title();
    show();
}

void saveTo(const char *path, bool force)
{
    if (!hb::store::available()) {
        hb::shell::toast("No card - the sheet cannot be saved");
        s_next = nullptr;
        return;
    }
    {
        Lock l;
        s_job->save = true;
        s_job->force = force;
        snprintf(s_job->path, sizeof s_job->path, "%s", path);
        s_job->csv = s_sheet->toCsv();
        s_job->side = s_sheet->sideNeeded() ? s_sheet->toSide() : nullptr;
        s_job->state = s_sheet->state();
        s_job->mtime = s_mtime;
        s_job->size = s_size;
    }
    hb::alerts::wake();
}

char s_nameBuf[80];

void saveAs()
{
    commit();
    if (s_path[0]) {
        snprintf(s_nameBuf, sizeof s_nameBuf, "%.70s", baseName(s_path));
        if (char *dot = strrchr(s_nameBuf, '.')) *dot = 0;
    } else {
        for (int i = 1; i < 100; ++i) {
            snprintf(s_nameBuf, sizeof s_nameBuf, "Sheet %d", i);
            const std::string p = std::string(hb::store::kSheets) + "/" + s_nameBuf + ".csv";
            if (!hb::store::exists(p.c_str())) break;
        }
    }
    lv_obj_t *body = hb::dialog::open("Save as", 720, [](bool ok) {
        if (!ok) {
            s_next = nullptr;
            return;
        }
        if (!hb::store::validName(s_nameBuf)) {
            hb::shell::toast("That name cannot be used: no / \\ : * ? \" < > |");
            s_next = nullptr;
            return;
        }
        const std::string p = std::string(hb::store::kSheets) + "/" + s_nameBuf + ".csv";
        if (strcmp(p.c_str(), s_path) != 0 && hb::store::exists(p.c_str())) {
            hb::shell::toast("There is a sheet of that name already");
            s_next = nullptr;
            return;
        }
        snprintf(s_path, sizeof s_path, "%s", p.c_str());
        s_readOnly = false;
        title();
        saveTo(s_path, true);
    });
    hb::dialog::addText(body, "Name", s_nameBuf, sizeof s_nameBuf - 5, false);
    hb::dialog::addInfo(body, "In", "Home/Sheets");
}

void save()
{
    commit();
    if (s_path[0] == 0 || s_readOnly) return saveAs();
    saveTo(s_path, false);
}

// Runs `next` at once, or after asking about what is not saved.
void leaving(Next next)
{
    commit();
    if (!s_sheet->modified()) return next();
    s_next = next;
    lv_obj_t *body = hb::dialog::open("Not saved - save first?", 720, [](bool) { s_next = nullptr; });
    hb::dialog::hideButtons();
    hb::dialog::addInfo(body, "Sheet", s_path[0] ? baseName(s_path) : "New sheet");
    hb::dialog::addAction(body, "", "Save", [](void *) {
        const Next n = s_next;
        hb::dialog::close(false);
        s_next = n;
        save();
    }, nullptr);
    hb::dialog::addAction(body, "", "Do not save", [](void *) {
        const Next n = s_next;
        hb::dialog::close(false);
        s_sheet->markSaved(s_sheet->state());
        keepDraft();  // removes it
        if (n) n();
    }, nullptr);
}

void pollSaved(lv_timer_t *)
{
    const Saved what = s_result.what.exchange(Saved::None);
    if (what == Saved::None) return;
    const Next next = s_next;
    s_next = nullptr;
    if (what == Saved::Failed) hb::shell::toast("Not saved - the card refused the write");
    if (what == Saved::Ok) {
        s_mtime = s_result.mtime;
        s_size = s_result.size;
        s_sheet->markSaved(s_result.state);
        keepDraft();
        hb::shell::toast("Saved to Home/Sheets");
        if (next && !s_sheet->modified()) next();
    }
    if (what == Saved::Changed) {
        lv_obj_t *body = hb::dialog::open("The file changed elsewhere", 760);
        hb::dialog::hideButtons();
        hb::dialog::addInfo(body, "", "It is not what was opened here (Web access, or a PC).");
        hb::dialog::addAction(body, "", "Keep mine, write over it", [](void *) {
            hb::dialog::close(false);
            saveTo(s_path, true);
        }, nullptr);
        hb::dialog::addAction(body, "", "Open the changed file, losing mine", [](void *) {
            hb::dialog::close(false);
            snprintf(s_want, sizeof s_want, "%s", s_path);
            s_wantRo = false;
            load();
            keepDraft();
        }, nullptr);
    }
    showStatus();
}

void cmdNew()
{
    leaving([] {
        blank();
        title();
    });
}

struct Found {
    char name[128];
    int64_t mtime;
};
hb::json::Vec<Found> *s_found = nullptr;

void cmdOpen()
{
    leaving([] {
        s_found->clear();
        hb::store::listDir(hb::store::kSheets, [](const hb::store::DirEntry &e, void *) {
            const size_t n = strlen(e.name);
            if (e.dir || n < 5 || n >= sizeof(Found::name) || strcasecmp(e.name + n - 4, ".csv") != 0) return;
            Found f;
            snprintf(f.name, sizeof f.name, "%s", e.name);
            f.mtime = e.mtime;
            s_found->push_back(f);
        }, nullptr);
        std::sort(s_found->begin(), s_found->end(), [](const Found &a, const Found &b) { return a.mtime > b.mtime; });
        lv_obj_t *body = hb::dialog::open("Open a sheet", 760);
        hb::dialog::hideButtons();
        if (s_found->empty()) hb::dialog::addInfo(body, "", "No sheets in Home/Sheets yet. Files opens a .csv from anywhere.");
        for (size_t i = 0; i < s_found->size() && i < 40; ++i) {
            hb::dialog::addAction(body, "", (*s_found)[i].name, [](void *p) {
                hb::dialog::close(false);
                snprintf(s_want, sizeof s_want, "%s/%s", hb::store::kSheets, (*s_found)[(size_t)(intptr_t)p].name);
                s_wantRo = false;
                load();
            }, (void *)(intptr_t)i);
        }
    });
}

// ---- commands on cells ----------------------------------------------------------------------------------

Sheet::Block *s_copied = nullptr;
Text *s_ourClip = nullptr;  // the clipboard as those cells put it there
bool s_cut = false;

template <typename F>
void edit(F f)
{
    commit();
    if (!writable()) return;
    timed(f);
    changed();
}

void copyCells(bool cut)
{
    commit();
    if (cut && !writable()) return;
    *s_copied = s_sheet->copy(selection());
    s_cut = cut;
    const Text t = s_sheet->asText(selection(), comma());
    hb::clipboard::set(t);
    *s_ourClip = t;
    if (cut) edit([] { s_sheet->clearCells(selection()); });
    else hb::shell::toast("Copied");
}

void cmdPaste()
{
    const std::string_view clip = hb::clipboard::get();
    if (s_editing) {
        const std::string line(clip.substr(0, clip.find('\n')));
        lv_textarea_add_text(s_entry, line.c_str());
        return showLive();
    }
    if (clip.empty()) return hb::shell::toast("Nothing copied yet");
    edit([&] {
        // Our own cells go in as cells (formulas move along); text from another
        // app as if typed.
        const bool ours = s_copied->rows > 0 && std::string_view(*s_ourClip) == clip;
        const bool ok = ours ? s_sheet->paste(*s_copied, selection(), s_cut) : s_sheet->pasteText(clip, selection().a, comma());
        if (!ok) hb::shell::toast("It does not fit there");
    });
}

void cmdCopy() { copyCells(false); }
void cmdCut() { copyCells(true); }
void cmdClear() { edit([] { s_sheet->clearCells(selection()); }); }
void cmdFill()
{
    if (selection().a.row == 0 && selection().b.row == 0) return hb::shell::toast("Nothing above to fill from");
    edit([] { s_sheet->fillDown(selection()); });
}
void cmdUndo()
{
    commit();
    Pos p = s_cur;
    bool ok = false;
    if (!s_readOnly) timed([&] { ok = s_sheet->undo(&p); });
    if (!ok) return hb::shell::toast("Nothing to undo");
    s_cur = s_anchor = p;
    changed();
}
void cmdRedo()
{
    commit();
    Pos p = s_cur;
    bool ok = false;
    timed([&] { ok = s_sheet->redo(&p); });
    if (!ok) return hb::shell::toast("Nothing to redo");
    s_cur = s_anchor = p;
    changed();
}
void cmdSum()
{
    commit();
    const Text t = s_sheet->sumAbove(s_cur.row, s_cur.col);
    if (t.empty()) return hb::shell::toast("No numbers right above this cell");
    edit([&] { s_sheet->set(s_cur.row, s_cur.col, t); });
}
void cmdAll()
{
    commit();
    s_anchor = {0, 0};
    s_cur = {std::max(0, s_sheet->usedRows() - 1), std::max(0, s_sheet->usedCols() - 1)};
    show();
}

void insertCells(bool rows)
{
    edit([&] {
        const Range r = selection();
        const bool ok = rows ? s_sheet->insertRows(r.a.row, r.b.row - r.a.row + 1) : s_sheet->insertCols(r.a.col, r.b.col - r.a.col + 1);
        if (!ok) hb::shell::toast(rows ? "The last row is in use: no room for more" : "The last column is in use: no room for more");
    });
}
void deleteCells(bool rows)
{
    edit([&] {
        const Range r = selection();
        rows ? s_sheet->deleteRows(r.a.row, r.b.row - r.a.row + 1) : s_sheet->deleteCols(r.a.col, r.b.col - r.a.col + 1);
        s_cur = s_anchor = r.a;
    });
}
void cmdRowIn() { insertCells(true); }
void cmdRowOut() { deleteCells(true); }
void cmdColIn() { insertCells(false); }
void cmdColOut() { deleteCells(false); }

// The selected rows, or with none selected all below the frozen one.
void sortBy(bool down)
{
    edit([&] {
        const Range r = selection();
        const bool some = r.a.row != r.b.row;
        s_sheet->sortRows(some ? r.a.row : fixedRows(), some ? r.b.row : s_sheet->usedRows() - 1, s_cur.col, down);
    });
}
void cmdSort() { sortBy(false); }
void cmdSortDown() { sortBy(true); }

void widen(int d)
{
    s_sheet->setWidth(s_cur.col, s_sheet->width(s_cur.col) + d);
    changed();
}
void cmdWider() { widen(20); }
void cmdNarrower() { widen(-20); }
void cmdFreezeRow()
{
    s_sheet->setFrozen(!s_sheet->frozenRow, s_sheet->frozenCol);
    changed();
}
void cmdFreezeCol()
{
    s_sheet->setFrozen(s_sheet->frozenRow, !s_sheet->frozenCol);
    changed();
}

char s_goto[12];
void cmdGoto()
{
    commit();
    s_goto[0] = 0;
    lv_obj_t *body = hb::dialog::open("Go to", 520, [](bool ok) {
        Pos p;
        if (!ok) return;
        if (parsePos(s_goto, &p)) moveTo(p.row, p.col);
        else hb::shell::toast("A cell is a letter and a number: B12");
    });
    hb::dialog::addText(body, "Cell", s_goto, sizeof s_goto, false);
}

void cmdFormat()
{
    commit();
    if (!writable()) return;
    lv_obj_t *body = hb::dialog::open("Number format", 640);
    hb::dialog::hideButtons();
    static const char *const kNames[] = {"General", "2 decimals", "Thousands apart", "Percent", "Date"};
    static const char *const kLike[] = {"1234.5", "1234.50", "1 234.5", "12.5%", "a cell with 2026-12-24"};
    const Cell *c = s_sheet->at(s_cur.row, s_cur.col);
    const int now = c ? (int)c->format : 0;
    for (int i = 0; i < (int)Format::Count; ++i) {
        lv_obj_t *b = hb::dialog::addAction(body, kLike[i], kNames[i], [](void *p) {
            hb::dialog::close(false);
            edit([&] { s_sheet->setFormat(selection(), (Format)(intptr_t)p); });
        }, (void *)(intptr_t)i);
        if (i == now) hb::dialog::focus(b);
    }
}

void openCellMenu()
{
    commit();
    lv_obj_t *body = hb::dialog::open("Cell", 520);
    hb::dialog::hideButtons();
    static constexpr struct {
        const char *name;
        void (*run)();
    } kItems[] = {{"Copy", cmdCopy}, {"Cut", cmdCut}, {"Paste", cmdPaste}, {"Clear", cmdClear},
                  {"Insert a row", cmdRowIn}, {"Delete the row", cmdRowOut}, {"Insert a column", cmdColIn},
                  {"Delete the column", cmdColOut}};
    for (const auto &it : kItems)
        hb::dialog::addAction(body, "", it.name, [](void *p) {
            hb::dialog::close(false);
            reinterpret_cast<void (*)()>(p)();
        }, reinterpret_cast<void *>(it.run));
}

// ---- touch ------------------------------------------------------------------------------------------------

lv_point_t s_down;
int s_dragTop = 0, s_dragLeft = 0;
bool s_dragged = false, s_held = false;

bool cellAt(lv_point_t p, Pos *out)
{
    lv_area_t box;
    lv_obj_get_coords(s_grid, &box);
    const int x = p.x - box.x1, y = p.y - box.y1;
    if (x < kHeadW || y < rowH()) return false;
    Slot v[kMaxSlots];
    int n = slots(true, v, kMaxSlots);
    while (n > 0 && v[n - 1].at > y) --n;
    if (n == 0) return false;
    out->row = v[n - 1].index;
    n = slots(false, v, kMaxSlots);
    while (n > 0 && v[n - 1].at > x) --n;
    if (n == 0) return false;
    out->col = v[n - 1].index;
    return true;
}

void touch(lv_event_t *e)
{
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    Pos at;
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED:
            s_down = p;
            s_dragTop = s_top;
            s_dragLeft = s_left;
            s_dragged = s_held = false;
            break;
        case LV_EVENT_PRESSING: {
            if (s_held) break;
            const int dx = p.x - s_down.x, dy = p.y - s_down.y;
            if (!s_dragged && abs(dx) < 14 && abs(dy) < 14) break;
            s_dragged = true;
            int left = s_dragLeft, x = dx;
            while (x < -colW(left) / 2 && left < kCols - 1) x += colW(left++);
            while (left > fixedCols() && x > colW(left - 1) / 2) x -= colW(--left);
            const int top = std::clamp(s_dragTop - dy / rowH(), fixedRows(), kRows - 1);
            if (top == s_top && left == s_left) break;
            s_top = top;
            s_left = left;
            lv_obj_invalidate(s_grid);
            break;
        }
        case LV_EVENT_LONG_PRESSED:
            if (s_dragged || !cellAt(p, &at)) break;
            s_held = true;
            commit();
            if (!inside(selection(), at.row, at.col)) moveTo(at.row, at.col);
            lv_async_call([](void *) { openCellMenu(); }, nullptr);
            break;
        case LV_EVENT_SHORT_CLICKED:
            if (s_dragged || s_held || !cellAt(p, &at)) break;
            if (wantsCell()) {
                char n[12];
                posName(at, n, sizeof n);
                lv_textarea_add_text(s_entry, n);
                showLive();
                break;
            }
            commit();
            if (at == s_cur) beginEdit(false);
            else moveTo(at.row, at.col);
            break;
        default: break;
    }
}

// ---- the app ------------------------------------------------------------------------------------------------

// The draft of a sheet that was not saved when the device went off.
bool takeDraft()
{
    if (s_boot == nullptr) return false;
    const hb::json::Doc d = hb::json::parse(s_boot->data(), s_boot->size());
    s_boot->~Text();
    cJSON_free(s_boot);
    s_boot = nullptr;
    if (!d || hb::json::schema(d.get()) != kSchema) return false;
    const char *csv = hb::json::str(d.get(), "csv", nullptr);
    if (csv == nullptr) return false;
    s_sheet->loadCsv(csv);
    s_sheet->loadSide(hb::json::str(d.get(), "side", ""));
    s_sheet->markSaved(0);  // no state is 0: it is not saved
    snprintf(s_path, sizeof s_path, "%s", hb::json::str(d.get(), "path", ""));
    s_mtime = hb::json::num(d.get(), "mtime", 0);
    s_size = (uint32_t)hb::json::num(d.get(), "size", 0);
    return true;
}

template <typename T>
T *psNew()
{
    void *m = cJSON_malloc(sizeof(T));
    if (m == nullptr) abort();
    return new (m) T();
}

void create(lv_obj_t *content)
{
    s_sheet = psNew<Sheet>();
    s_copied = psNew<Sheet::Block>();
    s_ourClip = psNew<Text>();
    s_found = psNew<hb::json::Vec<Found>>();
    s_root = content;
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *bar = plainBox(content);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(bar, 6, 0);
    s_name = label(bar, "A1", Font::BodyBold);
    lv_obj_set_width(s_name, 72);
    lv_obj_set_style_text_align(s_name, LV_TEXT_ALIGN_CENTER, 0);
    s_entry = lv_textarea_create(bar);
    lv_obj_remove_style_all(s_entry);
    lv_obj_add_style(s_entry, hb::theme::raised(), 0);
    lv_obj_set_flex_grow(s_entry, 1);
    lv_obj_set_style_pad_all(s_entry, 8, 0);
    lv_textarea_set_one_line(s_entry, true);
    lv_textarea_set_max_length(s_entry, kMaxInput);
    lv_textarea_set_placeholder_text(s_entry, "A number, text, or =SUM(B1:B3) - + starts a formula too");
    lv_obj_add_style(s_entry, hb::theme::muted(), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_text_font(s_entry, hb::theme::font(Font::Body), 0);
    lv_obj_set_style_border_width(s_entry, 2, LV_PART_CURSOR);
    lv_obj_set_style_border_side(s_entry, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
    lv_obj_add_event_cb(s_entry, [](lv_event_t *) { beginEdit(false); }, LV_EVENT_CLICKED, nullptr);

    s_grid = plainBox(content);
    lv_obj_set_width(s_grid, LV_PCT(100));
    lv_obj_set_flex_grow(s_grid, 1);
    lv_obj_add_flag(s_grid, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_grid, drawGrid, LV_EVENT_DRAW_MAIN, nullptr);
    for (const lv_event_code_t c : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_LONG_PRESSED, LV_EVENT_SHORT_CLICKED})
        lv_obj_add_event_cb(s_grid, touch, c, nullptr);

    s_status = label(content, "", Font::Fine, true);
    lv_obj_set_width(s_status, LV_PCT(100));
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);
    lv_obj_set_height(s_status, lv_font_get_line_height(hb::theme::font(Font::Fine)) + 8);
    lv_obj_set_style_pad_hor(s_status, 12, 0);
    lv_obj_set_style_pad_ver(s_status, 4, 0);

    s_osk = lv_keyboard_create(content);
    lv_group_remove_obj(s_osk);
    lv_obj_remove_flag(s_osk, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_set_size(s_osk, LV_PCT(100), 290);
    lv_obj_add_style(s_osk, hb::theme::recessed(), 0);
    lv_obj_add_style(s_osk, hb::theme::raised(), LV_PART_ITEMS);
    lv_obj_set_style_text_font(s_osk, hb::theme::font(Font::BodyBold), LV_PART_ITEMS);
    lv_keyboard_set_textarea(s_osk, s_entry);
    lv_obj_add_event_cb(s_osk, [](lv_event_t *) { showLive(); }, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(s_osk, [](lv_event_t *) { commit(); moveTo(s_cur.row + 1, s_cur.col); }, LV_EVENT_READY, nullptr);
    lv_obj_add_event_cb(s_osk, [](lv_event_t *) { cancelEdit(); }, LV_EVENT_CANCEL, nullptr);
    lv_obj_add_flag(s_osk, LV_OBJ_FLAG_HIDDEN);

    s_draftTimer = lv_timer_create([](lv_timer_t *t) {
        lv_timer_pause(t);
        keepDraft();
    }, 3000, nullptr);
    lv_timer_pause(s_draftTimer);
    lv_timer_create(pollSaved, 200, nullptr);
    caret(false);
    lv_obj_update_layout(content);
    if (takeDraft()) hb::shell::toast("As you left it - not saved yet");
    show();
}

void onShow()
{
    if (s_sheet == nullptr) return;
    caret(s_editing);
    title();
    show();
}

void onHide()
{
    if (s_sheet == nullptr) return;
    commit();
    if (s_sheet->modified()) keepDraft();
    if (s_slowestMs <= s_loggedMs) return;
    s_loggedMs = s_slowestMs;
    ESP_LOGI(TAG, "slowest change %d ms (%d rows)", s_slowestMs, s_sheet->usedRows());
}

void onZoom(int level)
{
    s_zoom = level;
    if (s_sheet) show();
}

bool onKey(const hb::input::KeyEvent &ev)
{
    if (s_sheet == nullptr) return false;
    const uint32_t c = ev.key.code;
    const uint8_t m = ev.key.mods & (kCtrl | kAlt);
    const int dr = c == kKeyDown ? 1 : c == kKeyUp ? -1 : 0, dc = c == kKeyRight ? 1 : c == kKeyLeft ? -1 : 0;
    if (m == kCtrl && (dr != 0 || dc != 0)) {
        commit();
        moveTo(s_cur.row + dr, s_cur.col + dc, true);
        return true;
    }
    if (m != 0) return false;
    if (s_editing) {
        switch (c) {
            case kKeyEsc: cancelEdit(); return true;
            case kKeyEnter: commit(); moveTo(s_cur.row + 1, s_cur.col); return true;
            case kKeyNext: commit(); moveTo(s_cur.row, s_cur.col + 1); return true;
            case kKeyBackspace: lv_textarea_delete_char(s_entry); showLive(); return true;
            case kKeyDel: lv_textarea_delete_char_forward(s_entry); showLive(); return true;
            case kKeyHome: lv_textarea_set_cursor_pos(s_entry, 0); return true;
            case kKeyEnd: lv_textarea_set_cursor_pos(s_entry, LV_TEXTAREA_CURSOR_LAST); return true;
            default: break;
        }
        if (dc != 0 && !s_quick) {
            dc < 0 ? lv_textarea_cursor_left(s_entry) : lv_textarea_cursor_right(s_entry);
            return true;
        }
    }
    if (dr != 0 || dc != 0) {
        commit();
        moveTo(s_cur.row + dr, s_cur.col + dc);
        return true;
    }
    const int page = std::max(1, (int)lv_obj_get_height(s_grid) / rowH() - 2);
    switch (c) {
        case kKeyEnter: beginEdit(false); return true;
        case kKeyNext: moveTo(s_cur.row, s_cur.col + 1); return true;
        case kKeyEsc: s_anchor = s_cur; show(); return true;
        case kKeyDel:
        case kKeyBackspace: cmdClear(); return true;
        case kKeyHome: moveTo(s_cur.row, 0); return true;
        case kKeyPageUp: moveTo(s_cur.row - page, s_cur.col); return true;
        case kKeyPageDown: moveTo(s_cur.row + page, s_cur.col); return true;
        default: break;
    }
    if (c < ' ' || c > '~') return false;
    const char t[2] = {(char)c, 0};
    typeText(t);
    return true;
}

const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_PLUS, "New", cmdNew, "Ctrl+N"},
    {LV_SYMBOL_DIRECTORY, "Open", cmdOpen, "Ctrl+O"},
    {LV_SYMBOL_SAVE, "Save", save, "Ctrl+S"},
    {LV_SYMBOL_DOWN, "Fill down", cmdFill, "Ctrl+D"},
};
constexpr uint8_t kBoth = kCtrl | kAlt;
const hb::shell::MenuItem kFileItems[] = {
    {"New", "Ctrl+N", 'n', kCtrl, cmdNew},
    {"Open...", "Ctrl+O", 'o', kCtrl, cmdOpen},
    {"Save", "Ctrl+S", 's', kCtrl, save},
    {"Save as...", "Ctrl+Alt+S", 's', kBoth, saveAs},
};
const hb::shell::MenuItem kEditItems[] = {
    {"Edit the cell", "Enter", 0, 0, [] { beginEdit(false); }},
    {"Clear the cells", "Del", 0, 0, cmdClear},
    {"Cut", "Ctrl+X", 'x', kCtrl, cmdCut},
    {"Copy", "Ctrl+C", 'c', kCtrl, cmdCopy},
    {"Paste", "Ctrl+V", 'v', kCtrl, cmdPaste},
    {"Undo", "Ctrl+Z", 'z', kCtrl, cmdUndo},
    {"Redo", "Ctrl+Y", 'y', kCtrl, cmdRedo},
    {"Select all", "Ctrl+A", 'a', kCtrl, cmdAll},
    {"Extend the selection", "Ctrl+arrows", 0, 0, [] { hb::shell::toast("Hold Ctrl and press the arrows"); }},
};
const hb::shell::MenuItem kCellItems[] = {
    {"Fill down", "Ctrl+D", 'd', kCtrl, cmdFill},
    {"Sum of the numbers above", "Alt+S", 's', kAlt, cmdSum},
    {"Insert rows", "Ctrl+I", 'i', kCtrl, cmdRowIn},
    {"Delete rows", "Ctrl+Alt+I", 'i', kBoth, cmdRowOut},
    {"Insert columns", "Ctrl+J", 'j', kCtrl, cmdColIn},
    {"Delete columns", "Ctrl+Alt+J", 'j', kBoth, cmdColOut},
    {"Sort by this column", "Ctrl+R", 'r', kCtrl, cmdSort},
    {"Sort, last first", "Ctrl+Alt+R", 'r', kBoth, cmdSortDown},
    {"Number format...", "Ctrl+.", '.', kCtrl, cmdFormat},
};
const hb::shell::MenuItem kViewItems[] = {
    {"Go to a cell...", "Ctrl+G", 'g', kCtrl, cmdGoto},
    {"Column wider", "Alt+Right", kKeyRight, kAlt, cmdWider},
    {"Column narrower", "Alt+Left", kKeyLeft, kAlt, cmdNarrower},
    {"Freeze the first row", "Ctrl+F", 'f', kCtrl, cmdFreezeRow},
    {"Freeze the first column", "Ctrl+Alt+F", 'f', kBoth, cmdFreezeCol},
};
const hb::shell::Menu kMenus[] = {
    {"File", kFileItems, 4}, {"Edit", kEditItems, 9}, {"Cells", kCellItems, 9}, {"View", kViewItems, 5}};

const hb::shell::App kApp = {
    "sheet", "Sheet", HB_ICON_SHEET, kTools, 4, kMenus, 4, create, onShow, onHide, onKey, nullptr, onZoom,
};

}  // namespace

const hb::shell::App *app() { return &kApp; }

void openPath(const char *path, bool readOnly)
{
    char want[320];
    snprintf(want, sizeof want, "%s", path);
    hb::shell::switchToApp("sheet");
    if (s_sheet == nullptr) return;
    snprintf(s_want, sizeof s_want, "%s", want);
    s_wantRo = readOnly;
    leaving(load);
}

void releasePath(const char *path)
{
    const size_t n = strlen(path);
    if (s_sheet == nullptr || s_path[0] == 0 || strncmp(s_path, path, n) != 0 || (s_path[n] != 0 && s_path[n] != '/')) return;
    // The cells stay on screen as a sheet that has no file yet.
    s_path[0] = 0;
    s_mtime = 0;
    s_size = 0;
    s_sheet->markSaved(0);
    keepDraft();
}

void reloadIfChanged()
{
    hb::store::DirEntry e{};
    if (s_sheet == nullptr || s_path[0] == 0 || s_sheet->modified() || s_editing ||
        hb::store::statPath(s_path, &e) != ESP_OK || (e.mtime == s_mtime && e.size == s_size)) return;
    snprintf(s_want, sizeof s_want, "%s", s_path);
    s_wantRo = s_readOnly;
    load();
}

void start()
{
    s_mutex = xSemaphoreCreateMutex();
    s_job = psNew<Job>();
    s_writing = psNew<Job>();
    if (!hb::store::available() || hb::store::prepareDir("sheet") != ESP_OK) return;
    hb::store::Buffer buf;
    size_t len = 0;
    if (hb::store::exists(kDraft) && hb::store::readAll(kDraft, &buf, &len, 2 * kMaxFile) == ESP_OK) {
        s_boot = psNew<Text>();
        s_boot->assign(buf.get(), len);
    }
    ESP_LOGI(TAG, "%s", s_boot ? "a draft waits to be opened" : "ready");
    hb::alerts::addFlushHook(flush);
}

}  // namespace hb::app::sheet
