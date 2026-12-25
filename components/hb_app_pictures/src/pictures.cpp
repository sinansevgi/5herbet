// Pictures (docs/apps/pictures.md): one picture at a time. The decode runs in
// hb_imaging; what the screen shows is one view-sized RGB565 buffer the PPA
// draws (scale + rotate + crop of only the visible part) — pan, zoom and
// rotate redo that one operation. Animated GIFs play in LVGL's lv_gif.

#include "hb_app_pictures.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>
#include <strings.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "hb_icons.h"
#include "hb_image.h"
#include "hb_imaging.h"
#include "hb_json.h"
#include "hb_keymap.h"
#include "hb_store.h"
#include "hb_theme.h"
#include "hb_widgets.h"

namespace hb::app::pictures {

using namespace hb::keymap;
using hb::palette::Role;
using hb::theme::Font;
using hb::widgets::label;
using hb::widgets::plainBox;

namespace {

lv_obj_t *s_root = nullptr, *s_img = nullptr, *s_gif = nullptr, *s_status = nullptr, *s_note = nullptr;
lv_image_dsc_t s_dsc = {};
void *s_view = nullptr;
size_t s_viewBytes = 0;
uint32_t s_viewW = 0, s_viewH = 0;
hb::imaging::Picture *s_pic = nullptr;
hb::image::View s_v;
char s_path[320] = {};
char s_pending[320] = {};  // asked for while a decode ran
bool s_paused = false;
uint32_t s_renderMs = 0;

// The pictures of the open folder, by name, for previous / next (PSRAM).
struct Name {
    char s[128];
};
hb::json::Vec<Name> *s_folder = nullptr;
int s_index = -1;

const char *baseName(const char *p)
{
    const char *s = strrchr(p, '/');
    return s != nullptr ? s + 1 : p;
}

void setNote(const char *text)
{
    if (text == nullptr) {
        lv_obj_add_flag(s_note, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_label_set_text(s_note, text);
    lv_obj_remove_flag(s_note, LV_OBJ_FLAG_HIDDEN);
}

void updateStatus()
{
    if (s_status == nullptr) return;
    char buf[512];
    if (s_pic == nullptr) {
        snprintf(buf, sizeof buf, "%s", s_path[0] ? baseName(s_path) : "No picture open - open one from Files");
    } else {
        char size[24], shown[32] = "", pos[40] = "";
        const uint64_t b = s_pic->fileBytes;
        if (b < 1024 * 1024) snprintf(size, sizeof size, "%u KB", (unsigned)((b + 1023) / 1024));
        else snprintf(size, sizeof size, "%u.%u MB", (unsigned)(b >> 20), (unsigned)(((b & 0xFFFFF) * 10) >> 20));
        if (s_pic->plan.shift > 0) snprintf(shown, sizeof shown, " (shown 1/%u)", 1u << s_pic->plan.shift);
        if (s_index >= 0) snprintf(pos, sizeof pos, "   %d of %d", s_index + 1, (int)s_folder->size());
        const int pct = s_pic->gif != nullptr ? 100 : (int)(hb::image::viewScale(s_v) * 100 + 0.5f);
        snprintf(buf, sizeof buf, "%s   %s %ux%u%s   %s%s   %d %%%s", baseName(s_path),
                 hb::image::formatName(s_pic->header.format), (unsigned)s_pic->header.w, (unsigned)s_pic->header.h,
                 shown, size, pos, pct, s_pic->gif != nullptr ? (s_paused ? "   paused (Space)" : "   playing") : "");
    }
    lv_label_set_text(s_status, buf);
}

// ---- drawing ----------------------------------------------------------------------------

void render()
{
    if (s_pic == nullptr || s_pic->px == nullptr) return;
    const int64_t t0 = esp_timer_get_time();
    const hb::image::Blit b = hb::image::viewBlit(s_v);
    const lv_color_t bg = hb::theme::color(Role::BgRecessed);
    const uint16_t bg565 = lv_color_to_u16(bg);
    hb::imaging::blit(*s_pic, b, s_view, s_viewW, s_viewH, s_viewBytes, bg565);
    lv_image_cache_drop(&s_dsc);
    lv_obj_invalidate(s_img);
    s_renderMs = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    ESP_LOGD("pictures", "view: level %u scale %.3f rot %u, %ux%u from %ux%u at %u,%u: %u ms", (unsigned)b.level,
             (double)b.scale, (unsigned)b.rot, (unsigned)b.outW, (unsigned)b.outH, (unsigned)b.srcW, (unsigned)b.srcH,
             (unsigned)b.srcX, (unsigned)b.srcY, (unsigned)s_renderMs);
    updateStatus();
}

void closeGif()
{
    if (s_gif != nullptr) {
        lv_obj_delete(s_gif);
        s_gif = nullptr;
    }
}

void showPicture()
{
    closeGif();
    if (s_pic->gif != nullptr) {  // animated: lv_gif plays it from memory
        static lv_image_dsc_t gifDsc;
        gifDsc = {};
        gifDsc.data = s_pic->gif;
        gifDsc.data_size = (uint32_t)s_pic->gifLen;
        s_gif = lv_gif_create(s_root);
        lv_gif_set_src(s_gif, &gifDsc);
        lv_obj_align(s_gif, LV_ALIGN_CENTER, 0, -16);
        lv_obj_add_flag(s_img, LV_OBJ_FLAG_HIDDEN);
        s_paused = false;
        updateStatus();
        return;
    }
    lv_obj_remove_flag(s_img, LV_OBJ_FLAG_HIDDEN);
    s_v = hb::image::View{};
    s_v.imgW = s_pic->w;
    s_v.imgH = s_pic->h;
    s_v.viewW = s_viewW;
    s_v.viewH = s_viewH;
    s_v.levels = s_pic->levels;
    s_v.rot = hb::image::orientationTurns(s_pic->header.orientation);  // upright, as the camera saw it
    hb::image::viewReset(s_v);
    render();
}

// ---- opening ----------------------------------------------------------------------------

void collectFolder(const hb::store::DirEntry &e, void *)
{
    if (e.dir || !hb::image::pictureName(e.name)) return;
    Name n{};
    snprintf(n.s, sizeof n.s, "%s", e.name);
    s_folder->push_back(n);
}

void readFolder(const char *path)
{
    s_folder->clear();
    s_index = -1;
    char dir[320];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash == nullptr) return;
    *slash = '\0';
    hb::store::listDir(dir, collectFolder, nullptr);
    std::sort(s_folder->begin(), s_folder->end(),
              [](const Name &a, const Name &b) { return strcasecmp(a.s, b.s) < 0; });
    for (size_t i = 0; i < s_folder->size(); ++i)
        if (strcmp((*s_folder)[i].s, baseName(path)) == 0) s_index = (int)i;
}

void freeCurrent()
{
    closeGif();
    hb::imaging::freePicture(s_pic);
    s_pic = nullptr;
}

void start(const char *path)
{
    if (hb::imaging::startDecode(path) != ESP_OK) {  // one at a time: the newest waits
        snprintf(s_pending, sizeof s_pending, "%s", path);
        return;
    }
    freeCurrent();  // its memory is the next picture's
    snprintf(s_path, sizeof s_path, "%s", path);
    lv_obj_add_flag(s_img, LV_OBJ_FLAG_HIDDEN);
    char msg[360];
    snprintf(msg, sizeof msg, "Opening %s ...", baseName(path));
    setNote(msg);
    hb::shell::setViewTitle(baseName(path));
    updateStatus();
}

void poll(lv_timer_t *)
{
    hb::imaging::Picture *pic = nullptr;
    const char *error = nullptr;
    if (hb::imaging::poll(&pic, &error) != hb::imaging::State::Done) return;
    if (s_pending[0] != '\0') {  // a newer request came in meanwhile
        hb::imaging::freePicture(pic);
        char next[320];
        snprintf(next, sizeof next, "%s", s_pending);
        s_pending[0] = '\0';
        start(next);
        return;
    }
    if (s_path[0] == '\0') {  // closed while the worker was still running
        hb::imaging::freePicture(pic);
        return;
    }
    if (pic == nullptr) {
        setNote(error != nullptr ? error : "The picture could not be opened");
        updateStatus();
        return;
    }
    freeCurrent();
    s_pic = pic;
    setNote(nullptr);
    showPicture();
}

void step(int dir)
{
    if (s_folder->empty() || s_index < 0) return;
    const int n = (int)s_folder->size();
    s_index = (s_index + dir + n) % n;
    char path[320], dir2[320];
    snprintf(dir2, sizeof dir2, "%s", s_path);
    *strrchr(dir2, '/') = '\0';
    if (snprintf(path, sizeof path, "%s/%s", dir2, (*s_folder)[(size_t)s_index].s) >= (int)sizeof path) return;
    start(path);
}

// ---- commands ---------------------------------------------------------------------------

bool still() { return s_pic != nullptr && s_pic->px != nullptr; }

void cmdZoomIn()
{
    if (!still()) return;
    hb::image::viewZoom(s_v, +1);
    render();
}

void cmdZoomOut()
{
    if (!still()) return;
    hb::image::viewZoom(s_v, -1);
    render();
}

void cmdFit()
{
    if (!still()) return;
    hb::image::viewReset(s_v);
    render();
}

void cmdRotateRight()
{
    if (!still()) return;
    hb::image::viewRotate(s_v, +1);
    render();
}

void cmdRotateLeft()
{
    if (!still()) return;
    hb::image::viewRotate(s_v, -1);
    render();
}

void cmdPrev() { step(-1); }
void cmdNext() { step(+1); }

void cmdClose()
{
    freeCurrent();
    s_path[0] = '\0';
    s_pending[0] = '\0';
    lv_obj_add_flag(s_img, LV_OBJ_FLAG_HIDDEN);
    setNote("No picture open - open one from Files.");
    updateStatus();
    hb::shell::switchToApp("files");
}

void pan(float dx, float dy)
{
    if (!still() || !hb::image::viewPannable(s_v)) return;
    hb::image::viewPan(s_v, dx, dy);
    render();
}

void togglePause()
{
    if (s_gif == nullptr) return;
    s_paused = !s_paused;
    if (s_paused) lv_gif_pause(s_gif);
    else lv_gif_resume(s_gif);
    updateStatus();
}

// ---- touch ------------------------------------------------------------------------------

lv_point_t s_last{};
uint32_t s_lastTap = 0;
bool s_dragged = false;

void touchCb(lv_event_t *e)
{
    lv_indev_t *in = lv_indev_active();
    if (in == nullptr || lv_indev_get_type(in) != LV_INDEV_TYPE_POINTER) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    switch (lv_event_get_code(e)) {
        case LV_EVENT_PRESSED:
            s_last = p;
            s_dragged = false;
            break;
        case LV_EVENT_PRESSING: {
            const int32_t dx = p.x - s_last.x, dy = p.y - s_last.y;
            if (LV_ABS(dx) + LV_ABS(dy) < 6) break;
            s_dragged = true;
            s_last = p;
            if (still() && hb::image::viewPannable(s_v)) pan((float)dx, (float)dy);
            break;
        }
        case LV_EVENT_SHORT_CLICKED: {
            if (s_dragged) break;
            const uint32_t now = lv_tick_get();
            if (now - s_lastTap < 400 && still()) {  // a double tap: fit <-> 100 % at the tap
                lv_area_t a;
                lv_obj_get_coords(s_img, &a);
                if (s_v.fit) hb::image::viewZoomAt(s_v, 1.0f, (float)(p.x - a.x1), (float)(p.y - a.y1));
                else hb::image::viewReset(s_v);
                render();
                s_lastTap = 0;
                break;
            }
            s_lastTap = now;
            // A single tap near an edge at fit steps through the folder.
            if (still() && !hb::image::viewPannable(s_v)) {
                lv_area_t a;
                lv_obj_get_coords(s_img, &a);
                if (p.x < a.x1 + 120) cmdPrev();
                else if (p.x > a.x2 - 120) cmdNext();
            }
            break;
        }
        default: break;
    }
}

// ---- the app ----------------------------------------------------------------------------

const hb::shell::Tool kTools[] = {
    {LV_SYMBOL_LEFT, "Previous", cmdPrev, "Ctrl+Left"},
    {LV_SYMBOL_RIGHT, "Next", cmdNext, "Ctrl+Right"},
    {LV_SYMBOL_REFRESH, "Rotate", cmdRotateRight, "R"},
    {LV_SYMBOL_PLUS, "Zoom in", cmdZoomIn, "+"},
};
const hb::shell::MenuItem kFile[] = {
    {"Previous picture", "Ctrl+Left", 0, 0, cmdPrev},
    {"Next picture", "Ctrl+Right", 0, 0, cmdNext},
    {"Close", "Esc", 0, 0, cmdClose},
};
const hb::shell::MenuItem kView[] = {
    {"Zoom in", "+", 0, 0, cmdZoomIn},
    {"Zoom out", "-", 0, 0, cmdZoomOut},
    {"Fit to screen", "0", 0, 0, cmdFit},
    {"Rotate right", "R", 0, 0, cmdRotateRight},
    {"Rotate left", "L", 0, 0, cmdRotateLeft},
    {"Pause / play (GIF)", "Space", 0, 0, togglePause},
};
const hb::shell::Menu kMenus[] = {{"File", kFile, 3}, {"View", kView, 6}};

bool onKey(const hb::input::KeyEvent &ev)
{
    if (!ev.pressed || (ev.key.mods & ~kCtrl) != 0) return false;
    const bool ctrl = (ev.key.mods & kCtrl) != 0;
    const float stepX = (float)s_viewW / 10, stepY = (float)s_viewH / 10;
    const bool pannable = still() && hb::image::viewPannable(s_v);
    switch (ev.key.code) {
        case kKeyEsc:
            if (ctrl) return false;
            cmdClose();
            return true;
        case kKeyPageUp:
            if (ctrl) return false;
            cmdPrev();
            return true;
        case kKeyPageDown:
            if (ctrl) return false;
            cmdNext();
            return true;
        case kKeyLeft:
            if (ctrl) {  // previous at any zoom (the Tab5 keyboard has no PgUp)
                cmdPrev();
                return true;
            }
            if (pannable) pan(stepX, 0);
            else cmdPrev();
            return true;
        case kKeyRight:
            if (ctrl) {  // next at any zoom (no PgDn on the Tab5 keyboard)
                cmdNext();
                return true;
            }
            if (pannable) pan(-stepX, 0);
            else cmdNext();
            return true;
        case kKeyUp:
            if (ctrl) return false;
            pan(0, stepY);
            return true;
        case kKeyDown:
            if (ctrl) return false;
            pan(0, -stepY);
            return true;
        case '+':
        case '=': cmdZoomIn(); return true;
        case '-': cmdZoomOut(); return true;
        case '0': cmdFit(); return true;
        case 'r':
        case 'R': cmdRotateRight(); return true;
        case 'l':
        case 'L': cmdRotateLeft(); return true;
        case ' ':
            if (ctrl) return false;
            togglePause();
            return true;
        default: return false;
    }
}

void create(lv_obj_t *content)
{
    s_root = content;
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_style(content, hb::theme::recessed(), 0);
    s_folder = new (lv_malloc(sizeof(hb::json::Vec<Name>))) hb::json::Vec<Name>();
    lv_obj_update_layout(content);
    s_viewW = (uint32_t)lv_obj_get_content_width(content);
    s_viewH = (uint32_t)lv_obj_get_content_height(content) - 32;

    s_view = hb::imaging::allocView((size_t)s_viewW * s_viewH * 2, &s_viewBytes);
    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.w = s_viewW;
    s_dsc.header.h = s_viewH;
    s_dsc.header.stride = s_viewW * 2;
    s_dsc.data = (const uint8_t *)s_view;
    s_dsc.data_size = s_viewW * s_viewH * 2;
    s_img = lv_image_create(content);
    lv_image_set_src(s_img, &s_dsc);
    lv_obj_set_pos(s_img, 0, 0);
    lv_obj_add_flag(s_img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(content, LV_OBJ_FLAG_CLICKABLE);
    for (lv_event_code_t c : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_SHORT_CLICKED})
        lv_obj_add_event_cb(content, touchCb, c, nullptr);

    s_note = label(content, "No picture open - open one from Files.", Font::Title, true);
    lv_obj_align(s_note, LV_ALIGN_CENTER, 0, -16);

    s_status = label(content, "", Font::Fine, true);
    lv_obj_set_size(s_status, LV_PCT(100), 32);
    lv_obj_align(s_status, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_pad_hor(s_status, 16, 0);
    lv_obj_set_style_pad_top(s_status, 6, 0);
    lv_obj_add_style(s_status, hb::theme::field(), 0);
    lv_obj_set_style_text_font(s_status, hb::theme::font(Font::Fine), 0);

    lv_timer_create(poll, 50, nullptr);
    updateStatus();
}

void onShow()
{
    if (s_path[0]) hb::shell::setViewTitle(baseName(s_path));
}

const hb::shell::App kApp = {
    "pictures", "Pictures", LV_SYMBOL_IMAGE, kTools, 4, kMenus, 2, create, onShow, nullptr, onKey, nullptr, nullptr,
};

}  // namespace

const hb::shell::App *app() { return &kApp; }

void openPath(const char *path, bool)
{
    hb::shell::switchToApp("pictures");
    start(path);
    readFolder(path);
    if (s_index < 0) {  // a name the folder list does not hold (odd extension): step from nowhere
        s_folder->clear();
    }
}

void releasePath(const char *path)
{
    const size_t n = strlen(path);
    if (s_path[0] == '\0' || strncmp(s_path, path, n) != 0 || (s_path[n] != '\0' && s_path[n] != '/')) return;
    freeCurrent();
    s_path[0] = '\0';
    s_pending[0] = '\0';
    if (s_img != nullptr) {
        lv_obj_add_flag(s_img, LV_OBJ_FLAG_HIDDEN);
        setNote("No picture open - open one from Files.");
        updateStatus();
    }
}

}  // namespace hb::app::pictures
