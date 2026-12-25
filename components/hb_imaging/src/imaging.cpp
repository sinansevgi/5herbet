// The picture service (hb_imaging.h): file → RGB565 with the decoder the
// plan names, and the PPA view. Platform: no decisions here beyond what each
// decoder's API needs.

#include "hb_imaging.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

#include "driver/jpeg_decode.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hb_store.h"
#include "lvgl.h"
#include "src/libs/gif/gifdec.h"
#define LODEPNG_NO_COMPILE_CPP  // its C++ wrapper pulls <vector> into extern "C"
#include "src/libs/lodepng/lodepng.h"
#include "src/libs/tjpgd/tjpgd.h"

namespace hb::imaging {

static const char *TAG = "imaging";

using hb::image::Decoder;

namespace {

// The worker's stack: tjpgd's work area is in PSRAM, lodepng and gifdec keep
// their data on the heap. Measured high-water mark logged after each decode.
constexpr uint32_t kStack = 6144;

std::atomic<State> s_state{State::Idle};
Picture *s_result = nullptr;
const char *s_error = nullptr;
char s_path[320];
jpeg_decoder_handle_t s_jpeg = nullptr;
ppa_client_handle_t s_ppa = nullptr;
ppa_client_handle_t s_ppaFill = nullptr;  // the view's margins

inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
}

uint16_t *allocPixels(size_t count)
{
    return (uint16_t *)heap_caps_malloc(count * 2, MALLOC_CAP_SPIRAM);
}

// The decoder and the PPA are started once, by whichever task needs them first
// (Pictures' worker, the map's, Books').
struct StartLock {
    StartLock() { xSemaphoreTake(mutex(), portMAX_DELAY); }
    ~StartLock() { xSemaphoreGive(mutex()); }
    static SemaphoreHandle_t mutex()
    {
        static StaticSemaphore_t mem;
        static SemaphoreHandle_t m = xSemaphoreCreateMutexStatic(&mem);
        return m;
    }
};

bool ensureJpeg()
{
    StartLock l;
    if (s_jpeg != nullptr) return true;
    jpeg_decode_engine_cfg_t cfg = {};
    cfg.intr_priority = 0;
    cfg.timeout_ms = 2000;
    return jpeg_new_decoder_engine(&cfg, &s_jpeg) == ESP_OK;
}

// ---- hardware JPEG ----------------------------------------------------------------------

const char *decodeHwJpeg(const uint8_t *file, size_t len, Picture *pic)
{
    if (!ensureJpeg()) return "The JPEG decoder did not start";
    jpeg_decode_picture_info_t info = {};
    if (jpeg_decoder_get_info(file, len, &info) != ESP_OK) return "The JPEG's header could not be read";
    // The hardware writes whole blocks: rows padded to the block width.
    uint32_t bw = 8, bh = 8;
    if (info.sample_method == JPEG_DOWN_SAMPLING_YUV422) bw = 16;
    if (info.sample_method == JPEG_DOWN_SAMPLING_YUV420) bw = bh = 16;
    const uint32_t pw = (info.width + bw - 1) / bw * bw, ph = (info.height + bh - 1) / bh * bh;
    jpeg_decode_memory_alloc_cfg_t inCfg = {JPEG_DEC_ALLOC_INPUT_BUFFER}, outCfg = {JPEG_DEC_ALLOC_OUTPUT_BUFFER};
    size_t inSize = 0, outSize = 0;
    uint8_t *in = (uint8_t *)jpeg_alloc_decoder_mem(len, &inCfg, &inSize);
    uint8_t *out = (uint8_t *)jpeg_alloc_decoder_mem((size_t)pw * ph * 2, &outCfg, &outSize);
    if (in == nullptr || out == nullptr) {
        heap_caps_free(in);
        heap_caps_free(out);
        return "Not enough memory to open this picture";
    }
    memcpy(in, file, len);
    jpeg_decode_cfg_t dec = {};
    dec.output_format = JPEG_DECODE_OUT_FORMAT_RGB565;
    dec.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR;
    dec.conv_std = JPEG_YUV_RGB_CONV_STD_BT601;
    uint32_t written = 0;
    const esp_err_t err = jpeg_decoder_process(s_jpeg, &dec, in, (uint32_t)len, out, (uint32_t)outSize, &written);
    heap_caps_free(in);
    if (err != ESP_OK) {
        heap_caps_free(out);
        ESP_LOGW(TAG, "hardware JPEG: %s", esp_err_to_name(err));
        return "This JPEG could not be decoded";
    }
    pic->px = (uint16_t *)out;
    pic->w = info.width;
    pic->h = info.height;
    pic->stride = pw;
    return nullptr;
}

// ---- tjpgd, shrinking as it goes ---------------------------------------------------------
//
// LVGL's tjpgd is built without its own scaling and outputs RGB888. Its
// blocks are 8 or 16 pixels and start on block boundaries, so every n×n cell
// of the shrunk picture (n = 2, 4, 8) lies inside one block: each is averaged
// as its block arrives and the full-size picture never exists.

struct Tj {
    const uint8_t *file;
    size_t len, pos;
    uint16_t *out;
    uint32_t outW, outH;
    uint8_t shift;
};

size_t tjIn(JDEC *jd, uint8_t *buf, size_t n)
{
    Tj &t = *(Tj *)jd->device;
    n = std::min(n, t.len - t.pos);
    if (buf != nullptr) memcpy(buf, t.file + t.pos, n);
    t.pos += n;
    return n;
}

int tjOut(JDEC *jd, void *bitmap, JRECT *r)
{
    Tj &t = *(Tj *)jd->device;
    const uint8_t *rgb = (const uint8_t *)bitmap;
    const uint32_t bw = r->right - r->left + 1, bh = r->bottom - r->top + 1;
    const uint32_t n = 1u << t.shift;
    for (uint32_t cy = 0; cy < bh; cy += n) {
        const uint32_t oy = (r->top + cy) >> t.shift;
        if (oy >= t.outH) break;
        for (uint32_t cx = 0; cx < bw; cx += n) {
            const uint32_t ox = (r->left + cx) >> t.shift;
            if (ox >= t.outW) break;
            uint32_t sr = 0, sg = 0, sb = 0, cnt = 0;
            for (uint32_t y = cy; y < cy + n && y < bh; ++y)
                for (uint32_t x = cx; x < cx + n && x < bw; ++x) {
                    const uint8_t *p = rgb + (y * bw + x) * 3;
                    sr += p[2], sg += p[1], sb += p[0], ++cnt;  // LVGL's tjpgd writes B, G, R
                }
            t.out[(size_t)oy * t.outW + ox] = rgb565((uint8_t)(sr / cnt), (uint8_t)(sg / cnt), (uint8_t)(sb / cnt));
        }
    }
    return 1;
}

const char *decodeTjpgd(const uint8_t *file, size_t len, uint8_t shift, Picture *pic)
{
    constexpr size_t kPool = 3500;  // tjpgd's work area (3100 + the input buffer)
    void *pool = heap_caps_malloc(kPool, MALLOC_CAP_SPIRAM);
    JDEC *jd = (JDEC *)heap_caps_malloc(sizeof(JDEC), MALLOC_CAP_SPIRAM);
    if (pool == nullptr || jd == nullptr) {
        heap_caps_free(pool);
        heap_caps_free(jd);
        return "Not enough memory to open this picture";
    }
    Tj t{file, len, 0, nullptr, 0, 0, shift};
    const char *err = nullptr;
    if (jd_prepare(jd, tjIn, pool, kPool, &t) != JDR_OK) {
        err = "This JPEG could not be decoded";
    } else {
        t.outW = (jd->width + (1u << shift) - 1) >> shift;
        t.outH = (jd->height + (1u << shift) - 1) >> shift;
        t.out = allocPixels((size_t)t.outW * t.outH);
        if (t.out == nullptr) {
            err = "Not enough memory to open this picture";
        } else if (jd_decomp(jd, tjOut, 0) != JDR_OK) {
            heap_caps_free(t.out);
            err = "This JPEG could not be decoded";
        } else {
            pic->px = t.out;
            pic->w = pic->stride = t.outW;
            pic->h = t.outH;
        }
    }
    heap_caps_free(pool);
    heap_caps_free(jd);
    return err;
}

// ---- PNG, BMP, GIF -----------------------------------------------------------------------

const char *decodePng(const uint8_t *file, size_t len, Picture *pic, uint8_t matte)
{
    // LVGL's lodepng hands back an lv_draw_buf_t* (not raw pixels): RGBA in ->data.
    unsigned char *out = nullptr;
    unsigned w = 0, h = 0;
    const unsigned e = lodepng_decode32(&out, &w, &h, file, len);
    lv_draw_buf_t *db = (lv_draw_buf_t *)out;
    if (e != 0 || db == nullptr) {
        ESP_LOGW(TAG, "PNG: lodepng error %u", e);
        if (db != nullptr) lv_draw_buf_destroy(db);
        return e == 83 ? "Not enough memory to open this picture" : "This PNG could not be decoded";
    }
    uint16_t *px = allocPixels((size_t)w * h);
    if (px == nullptr) {
        lv_draw_buf_destroy(db);
        return "Not enough memory to open this picture";
    }
    // Transparent parts over the matte (a grey: 0 black, 255 white).
    for (unsigned y = 0; y < h; ++y) {
        const uint8_t *row = db->data + (size_t)y * db->header.stride;
        for (unsigned x = 0; x < w; ++x) {
            const uint8_t *p = row + x * 4;
            const unsigned a = p[3];
            const unsigned m = matte * (255 - a);
            px[(size_t)y * w + x] = rgb565((uint8_t)((p[0] * a + m) / 255), (uint8_t)((p[1] * a + m) / 255),
                                           (uint8_t)((p[2] * a + m) / 255));
        }
    }
    lv_draw_buf_destroy(db);
    pic->px = px;
    pic->w = pic->stride = w;
    pic->h = h;
    return nullptr;
}

const char *decodeBmp(const uint8_t *file, size_t len, Picture *pic)
{
    uint16_t *px = allocPixels((size_t)pic->header.w * pic->header.h);
    if (px == nullptr) return "Not enough memory to open this picture";
    if (!hb::image::decodeBmp(file, len, px)) {
        heap_caps_free(px);
        return "This BMP could not be decoded";
    }
    pic->px = px;
    pic->w = pic->stride = pic->header.w;
    pic->h = pic->header.h;
    return nullptr;
}

const char *decodeGifStill(const uint8_t *file, Picture *pic)
{
    gd_GIF *gif = gd_open_gif_data(file);
    if (gif == nullptr) return "This GIF could not be decoded";
    if (gd_get_frame(gif) != 1) {
        gd_close_gif(gif);
        return "This GIF could not be decoded";
    }
    const size_t n = (size_t)gif->width * gif->height;
    uint16_t *px = allocPixels(n);
    if (px == nullptr) {
        gd_close_gif(gif);
        return "Not enough memory to open this picture";
    }
    gd_render_frame(gif, gif->canvas);
    for (size_t i = 0; i < n; ++i) {  // canvas: B G R A
        const uint8_t *p = gif->canvas + i * 4;
        px[i] = rgb565(p[2], p[1], p[0]);
    }
    pic->px = px;
    pic->w = pic->stride = gif->width;
    pic->h = gif->height;
    gd_close_gif(gif);
    return nullptr;
}

// ---- smaller copies -----------------------------------------------------------------------

bool ensurePpa()
{
    StartLock l;
    if (s_ppa != nullptr) return true;
    ppa_client_config_t cfg = {};
    cfg.oper_type = PPA_OPERATION_SRM;
    if (ppa_register_client(&cfg, &s_ppa) != ESP_OK) return false;
    cfg.oper_type = PPA_OPERATION_FILL;
    if (ppa_register_client(&cfg, &s_ppaFill) != ESP_OK) s_ppaFill = nullptr;  // the CPU fills then
    return true;
}

// Fills a w×h block of the view at (x, y) with `bg` (RGB565): the PPA, or the
// CPU if it has no fill client.
void fillBlock(void *view, size_t viewBytes, uint32_t viewW, uint32_t viewH, uint32_t x, uint32_t y, uint32_t w,
               uint32_t h, uint16_t bg)
{
    if (w == 0 || h == 0) return;
    if (s_ppaFill != nullptr) {
        ppa_fill_oper_config_t op = {};
        op.out.buffer = view;
        op.out.buffer_size = (uint32_t)viewBytes;
        op.out.pic_w = viewW;
        op.out.pic_h = viewH;
        op.out.block_offset_x = x;
        op.out.block_offset_y = y;
        op.out.fill_cm = PPA_FILL_COLOR_MODE_RGB565;
        op.fill_block_w = w;
        op.fill_block_h = h;
        // RGB565 widened so the PPA's truncation gives back exactly `bg`.
        const uint32_t r = (bg >> 11) & 0x1F, g = (bg >> 5) & 0x3F, b = bg & 0x1F;
        op.fill_argb_color.a = 0xFF;
        op.fill_argb_color.r = (uint8_t)(r << 3 | r >> 2);
        op.fill_argb_color.g = (uint8_t)(g << 2 | g >> 4);
        op.fill_argb_color.b = (uint8_t)(b << 3 | b >> 2);
        op.mode = PPA_TRANS_MODE_BLOCKING;
        if (ppa_do_fill(s_ppaFill, &op) == ESP_OK) return;
    }
    uint16_t *v = (uint16_t *)view;
    for (uint32_t row = y; row < y + h; ++row)
        for (uint32_t col = x; col < x + w; ++col) v[(size_t)row * viewW + col] = bg;
    esp_cache_msync(v + (size_t)y * viewW, (size_t)h * viewW * 2,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

// Halves `src` (w×h, `stride` pixels a row) into a new buffer: one PPA job.
uint16_t *halve(const uint16_t *src, uint32_t w, uint32_t h, uint32_t stride, uint32_t *ow, uint32_t *oh)
{
    *ow = w / 2;
    *oh = h / 2;
    size_t bytes = 0;
    void *out = allocView((size_t)*ow * *oh * 2, &bytes);
    if (out == nullptr) return nullptr;
    ppa_srm_oper_config_t op = {};
    op.in.buffer = src;
    op.in.pic_w = stride;
    op.in.pic_h = h;
    op.in.block_w = *ow * 2;
    op.in.block_h = *oh * 2;
    op.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    op.out.buffer = out;
    op.out.buffer_size = (uint32_t)bytes;
    op.out.pic_w = *ow;
    op.out.pic_h = *oh;
    op.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    op.rotation_angle = PPA_SRM_ROTATION_ANGLE_0;
    op.scale_x = op.scale_y = 0.5f;
    op.mode = PPA_TRANS_MODE_BLOCKING;
    if (ppa_do_scale_rotate_mirror(s_ppa, &op) != ESP_OK) {
        heap_caps_free(out);
        return nullptr;
    }
    return (uint16_t *)out;
}

// A half (and a quarter) while the copy above is still bigger than the screen
// and 2 MB of PSRAM stays free. Optional: without them views are slower and
// small fits a little smaller.
void makeCopies(Picture *pic)
{
    if (!ensurePpa()) return;
    const uint16_t *src = pic->px;
    uint32_t w = pic->w, h = pic->h, stride = pic->stride;
    for (int k = 0; k < 2; ++k) {
        if (w <= 1280 && h <= 720) break;
        if ((uint64_t)(w / 2) * (h / 2) * 2 + 2ull * 1024 * 1024 > largestFree()) break;
        uint32_t ow, oh;
        uint16_t *c = halve(src, w, h, stride, &ow, &oh);
        if (c == nullptr) break;
        pic->copy[k] = c;
        pic->copyW[k] = ow;
        pic->copyH[k] = oh;
        pic->levels = (uint8_t)(k + 1);
        src = c;
        w = stride = ow;
        h = oh;
    }
}

// ---- the worker ----------------------------------------------------------------------------

void finish(Picture *pic, const char *error)
{
    s_result = pic;
    s_error = error;
    s_state = State::Done;
}

// Decodes by the plan; null, or a sentence for the user. `gif`: an animated
// GIF stays a file for lv_gif (the caller hands it over), else its first frame.
const char *decodeBytes(const uint8_t *file, size_t len, Picture *pic, uint8_t matte, bool *gif)
{
    if (!hb::image::readHeader(file, len, &pic->header))
        return hb::image::sniff(file, len) == hb::image::Format::Unknown ? "Not a picture this viewer knows"
                                                                         : "The picture's header is damaged";
    pic->fileBytes = len;
    pic->plan = hb::image::plan(pic->header, len, largestFree());
    switch (pic->plan.decoder) {
        case Decoder::None: return pic->plan.refusal;
        case Decoder::HwJpeg: return decodeHwJpeg(file, len, pic);
        case Decoder::Tjpgd: return decodeTjpgd(file, len, pic->plan.shift, pic);
        case Decoder::Png: return decodePng(file, len, pic, matte);
        case Decoder::Bmp: return decodeBmp(file, len, pic);
        case Decoder::GifStill: return decodeGifStill(file, pic);
        case Decoder::GifAnimated:
            if (gif == nullptr) return decodeGifStill(file, pic);
            *gif = true;
            return nullptr;
    }
    return "Not a picture this viewer knows";
}

void worker(void *)
{
    const int64_t t0 = esp_timer_get_time();
    Picture *pic = new (heap_caps_malloc(sizeof(Picture), MALLOC_CAP_SPIRAM)) Picture();
    hb::store::Buffer buf;
    size_t len = 0;
    const esp_err_t rerr = hb::store::readAll(s_path, &buf, &len, 32 * 1024 * 1024);
    const char *error = nullptr;
    bool gif = false;
    if (rerr != ESP_OK)
        error = rerr == ESP_ERR_INVALID_SIZE ? "Too large to open: pictures up to 32 MB" : "The file could not be read";
    else
        error = decodeBytes((const uint8_t *)buf.get(), len, pic, 0, &gif);
    if (gif) {
        pic->gif = (uint8_t *)buf.release();  // lv_gif plays it from memory
        pic->gifLen = len;
        pic->w = pic->header.w;
        pic->h = pic->header.h;
    }
    buf.reset();  // the file (up to 32 MB) goes before the copies are allocated
    if (error == nullptr && pic->px != nullptr) makeCopies(pic);
    pic->decodeMs = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    ESP_LOGI(TAG, "%s: %s %ux%u -> %ux%u (%s, 1/%u, %u copies) in %u ms; stack left %u B", s_path,
             hb::image::formatName(pic->header.format), (unsigned)pic->header.w, (unsigned)pic->header.h,
             (unsigned)pic->w, (unsigned)pic->h, error ? error : "ok", 1u << pic->plan.shift, (unsigned)pic->levels,
             (unsigned)pic->decodeMs, (unsigned)uxTaskGetStackHighWaterMark(nullptr));
    if (error != nullptr) {
        freePicture(pic);
        pic = nullptr;
    }
    finish(pic, error);
    vTaskDelete(nullptr);
}

}  // namespace

esp_err_t startDecode(const char *path)
{
    State idle = State::Idle;
    if (!s_state.compare_exchange_strong(idle, State::Busy)) return ESP_ERR_INVALID_STATE;
    snprintf(s_path, sizeof s_path, "%s", path);
    // Idle priority: a software decode runs for seconds without blocking. At
    // any higher priority it starves the idle task of its core and the task
    // watchdog fires (seen on hardware: "task_wdt: IDLE1 ... CPU 1: imgdec").
    // At idle priority it time-slices with the idle task and yields to all else.
    if (xTaskCreatePinnedToCore(worker, "imgdec", kStack, nullptr, tskIDLE_PRIORITY, nullptr, tskNO_AFFINITY) !=
        pdPASS) {
        s_state = State::Idle;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

State poll(Picture **out, const char **error)
{
    const State st = s_state.load();
    if (st != State::Done) return st;
    *out = s_result;
    *error = s_error;
    s_result = nullptr;
    s_error = nullptr;
    s_state = State::Idle;
    return State::Done;
}

Picture *decode(const uint8_t *file, size_t len, uint8_t matte, const char **error)
{
    void *mem = heap_caps_malloc(sizeof(Picture), MALLOC_CAP_SPIRAM);
    if (mem == nullptr) {
        *error = "Not enough memory to open this picture";
        return nullptr;
    }
    Picture *pic = new (mem) Picture();
    *error = decodeBytes(file, len, pic, matte, nullptr);
    if (*error != nullptr) {
        freePicture(pic);
        return nullptr;
    }
    makeCopies(pic);
    return pic;
}

void freePicture(Picture *p)
{
    if (p == nullptr) return;
    heap_caps_free(p->px);
    heap_caps_free(p->copy[0]);
    heap_caps_free(p->copy[1]);
    heap_caps_free(p->gif);
    p->~Picture();
    heap_caps_free(p);
}

uint16_t *allocTile()
{
    jpeg_decode_memory_alloc_cfg_t cfg = {JPEG_DEC_ALLOC_OUTPUT_BUFFER};
    size_t got = 0;
    return (uint16_t *)jpeg_alloc_decoder_mem(256 * 256 * 2, &cfg, &got);
}

void freeTile(uint16_t *px) { heap_caps_free(px); }

esp_err_t decodeTile(const uint8_t *jpeg, size_t len, uint16_t *px)
{
    static uint8_t *s_in = nullptr;  // the tile worker's input buffer, grown as needed
    static size_t s_inSize = 0;
    if (!ensureJpeg()) return ESP_FAIL;
    jpeg_decode_picture_info_t info = {};
    if (jpeg_decoder_get_info(jpeg, len, &info) != ESP_OK || info.width != 256 || info.height != 256)
        return ESP_ERR_INVALID_SIZE;
    if (s_inSize < len) {
        heap_caps_free(s_in);
        s_in = nullptr;
        s_inSize = 0;
        jpeg_decode_memory_alloc_cfg_t inCfg = {JPEG_DEC_ALLOC_INPUT_BUFFER};
        size_t want = len < 65536 ? 65536 : len, got = 0;
        s_in = (uint8_t *)jpeg_alloc_decoder_mem(want, &inCfg, &got);
        if (s_in == nullptr) return ESP_ERR_NO_MEM;
        s_inSize = got;
    }
    memcpy(s_in, jpeg, len);
    jpeg_decode_cfg_t dec = {};
    dec.output_format = JPEG_DECODE_OUT_FORMAT_RGB565;
    dec.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR;
    dec.conv_std = JPEG_YUV_RGB_CONV_STD_BT601;
    uint32_t written = 0;
    return jpeg_decoder_process(s_jpeg, &dec, s_in, (uint32_t)len, (uint8_t *)px, 256 * 256 * 2, &written);
}

void *allocView(size_t bytes, size_t *allocated)
{
    // The PPA writes it: address and size on the L1 (64 B) and L2 (128 B) cache lines.
    const size_t align = 128;
    bytes = (bytes + align - 1) / align * align;
    *allocated = bytes;
    return heap_caps_aligned_calloc(align, 1, bytes, MALLOC_CAP_SPIRAM);
}

void freeView(void *p) { heap_caps_free(p); }

esp_err_t blit(const Picture &pic, const hb::image::Blit &b, void *view, uint32_t viewW, uint32_t viewH,
               size_t viewBytes, uint16_t bg)
{
    if (pic.px == nullptr) return ESP_ERR_INVALID_ARG;
    if (!ensurePpa()) return ESP_FAIL;
    // The copy the view reads.
    const uint8_t level = std::min<uint8_t>(b.level, pic.levels);
    const uint16_t *src = level == 0 ? pic.px : pic.copy[level - 1];
    const uint32_t srcPicW = level == 0 ? pic.w : pic.copyW[level - 1];
    const uint32_t srcPicH = level == 0 ? pic.h : pic.copyH[level - 1];
    const uint32_t srcStride = level == 0 ? pic.stride : srcPicW;
    // The PPA scales in 1/16 steps (truncating): fit the crop to what it will output.
    float scale = std::floor(b.scale * 16.0f) / 16.0f;
    if (scale < 1.0f / 16) scale = 1.0f / 16;
    uint32_t srcW = b.srcW, srcH = b.srcH;
    const bool odd = b.rot & 1;
    auto outW = [&] { return (uint32_t)((odd ? srcH : srcW) * scale); };
    auto outH = [&] { return (uint32_t)((odd ? srcW : srcH) * scale); };
    while (b.dstX + outW() > viewW && (odd ? srcH : srcW) > 1) (odd ? srcH : srcW)--;
    while (b.dstY + outH() > viewH && (odd ? srcW : srcH) > 1) (odd ? srcW : srcH)--;
    srcW = std::min(srcW, srcPicW - std::min(srcPicW, b.srcX));
    srcH = std::min(srcH, srcPicH - std::min(srcPicH, b.srcY));
    if (srcW == 0 || srcH == 0 || outW() == 0 || outH() == 0) {
        fillBlock(view, viewBytes, viewW, viewH, 0, 0, viewW, viewH, bg);
        return ESP_OK;
    }
    // The background: only the margins around where the picture lands.
    const uint32_t x0 = b.dstX, y0 = b.dstY, x1 = std::min(viewW, x0 + outW()), y1 = std::min(viewH, y0 + outH());
    fillBlock(view, viewBytes, viewW, viewH, 0, 0, viewW, y0, bg);                  // above
    fillBlock(view, viewBytes, viewW, viewH, 0, y1, viewW, viewH - y1, bg);         // below
    fillBlock(view, viewBytes, viewW, viewH, 0, y0, x0, y1 - y0, bg);               // left
    fillBlock(view, viewBytes, viewW, viewH, x1, y0, viewW - x1, y1 - y0, bg);      // right

    ppa_srm_oper_config_t op = {};
    op.in.buffer = src;
    op.in.pic_w = srcStride;
    op.in.pic_h = srcPicH;
    op.in.block_w = srcW;
    op.in.block_h = srcH;
    op.in.block_offset_x = b.srcX;
    op.in.block_offset_y = b.srcY;
    op.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    op.out.buffer = view;
    op.out.buffer_size = (uint32_t)viewBytes;
    op.out.pic_w = viewW;
    op.out.pic_h = viewH;
    op.out.block_offset_x = b.dstX;
    op.out.block_offset_y = b.dstY;
    op.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    // Clockwise quarter turns → the PPA's counter-clockwise angles.
    static const ppa_srm_rotation_angle_t kAngle[4] = {PPA_SRM_ROTATION_ANGLE_0, PPA_SRM_ROTATION_ANGLE_270,
                                                       PPA_SRM_ROTATION_ANGLE_180, PPA_SRM_ROTATION_ANGLE_90};
    op.rotation_angle = kAngle[b.rot & 3];
    op.scale_x = op.scale_y = scale;
    op.mode = PPA_TRANS_MODE_BLOCKING;
    const esp_err_t err = ppa_do_scale_rotate_mirror(s_ppa, &op);
    if (err != ESP_OK) ESP_LOGW(TAG, "PPA: %s", esp_err_to_name(err));
    return err;
}

uint64_t largestFree() { return heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM); }

}  // namespace hb::imaging
