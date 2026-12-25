// `testimg` (console, checks only): writes a test set for Pictures to
// /sd/Home/Pictures/Test — new files, never over the user's (a name that
// exists is skipped). The dev machine cannot reach the Tab5 over the network
// (the VM is behind NAT), so the pictures are made here:
//   gradient.bmp  800×600 24-bit            (BMP)
//   stored.png    640×480 RGB, stored deflate (PNG)
//   hw.jpg        2560×1440 baseline        (the hardware JPEG path)
//   big.jpg       2600×1800 baseline        (the scaled tjpgd path, 1/2)
//   loop.gif      160×120, 4 frames, looping (animated GIF)
// JPEGs come from the P4's own JPEG encoder.

#include "dev_testimg.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "driver/jpeg_encode.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "hb_store.h"

namespace wiring {

static const char *TAG = "testimg";
static const char *kDir = "/sd/Home/Pictures/Test";

static bool save(const char *name, const void *data, size_t len)
{
    const std::string path = std::string(kDir) + "/" + name;
    if (hb::store::exists(path.c_str())) {
        ESP_LOGI(TAG, "%s exists: kept", path.c_str());
        return true;
    }
    const esp_err_t err = hb::store::writeAtomic(path.c_str(), data, len);
    ESP_LOGI(TAG, "%s: %u bytes %s", path.c_str(), (unsigned)len, err == ESP_OK ? "written" : "FAILED");
    return err == ESP_OK;
}

// A pattern that shows scaling and rotation: a diagonal gradient, 100 px
// squares, an arrow-ish marker in the top-left corner.
static void pattern(uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint8_t *r, uint8_t *g, uint8_t *b)
{
    const bool square = ((x / 100) + (y / 100)) & 1;
    *r = (uint8_t)(x * 255 / w);
    *g = (uint8_t)(y * 255 / h);
    *b = square ? 200 : 40;
    if (x < w / 8 && y < h / 8 && x < y * 2) *r = *g = *b = 255;  // the top-left marker
    if (x % 100 == 0 || y % 100 == 0) *r = *g = *b = 0;          // grid lines
}

// ---- BMP ------------------------------------------------------------------------------

static void put32(std::vector<uint8_t> &v, size_t at, uint32_t x)
{
    for (int i = 0; i < 4; ++i) v[at + i] = (uint8_t)(x >> (8 * i));
}

static void makeBmp()
{
    const uint32_t w = 800, h = 600, stride = w * 3;
    std::vector<uint8_t> f(54 + stride * h);
    f[0] = 'B', f[1] = 'M';
    put32(f, 2, (uint32_t)f.size());
    put32(f, 10, 54);
    put32(f, 14, 40);
    put32(f, 18, w);
    put32(f, 22, h);
    f[26] = 1, f[28] = 24;
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t r, g, b;
            pattern(w, h, x, y, &r, &g, &b);
            uint8_t *p = &f[54 + (h - 1 - y) * stride + x * 3];  // bottom-up
            p[0] = b, p[1] = g, p[2] = r;
        }
    save("gradient.bmp", f.data(), f.size());
}

// ---- PNG (stored deflate blocks) ------------------------------------------------------

static uint32_t crc32(const uint8_t *p, size_t n, uint32_t c = 0)
{
    c = ~c;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

static void be32(std::vector<uint8_t> &v, uint32_t x)
{
    for (int s = 24; s >= 0; s -= 8) v.push_back((uint8_t)(x >> s));
}

static void chunk(std::vector<uint8_t> &png, const char *type, const std::vector<uint8_t> &data)
{
    be32(png, (uint32_t)data.size());
    const size_t start = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), data.begin(), data.end());
    be32(png, crc32(&png[start], png.size() - start));
}

static void makePng()
{
    const uint32_t w = 640, h = 480;
    std::vector<uint8_t> raw;
    raw.reserve((size_t)(1 + w * 3) * h);
    for (uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);  // filter: none
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t r, g, b;
            pattern(w, h, x, y, &r, &g, &b);
            raw.push_back(g), raw.push_back(b), raw.push_back(r);  // other colours than the BMP
        }
    }
    std::vector<uint8_t> z = {0x78, 0x01};  // zlib: deflate, no compression level hint
    for (size_t off = 0; off < raw.size(); off += 65535) {
        const size_t n = std::min<size_t>(65535, raw.size() - off);
        z.push_back(off + n == raw.size() ? 1 : 0);  // BFINAL, stored
        z.push_back((uint8_t)n), z.push_back((uint8_t)(n >> 8));
        z.push_back((uint8_t)~n), z.push_back((uint8_t)(~n >> 8));
        z.insert(z.end(), raw.begin() + (long)off, raw.begin() + (long)(off + n));
    }
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw) a = (a + c) % 65521, b = (b + a) % 65521;
    be32(z, b << 16 | a);
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    std::vector<uint8_t> ihdr;
    be32(ihdr, w);
    be32(ihdr, h);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});  // 8-bit RGB
    chunk(png, "IHDR", ihdr);
    chunk(png, "IDAT", z);
    chunk(png, "IEND", {});
    save("stored.png", png.data(), png.size());
}

// ---- JPEG (the hardware encoder) ------------------------------------------------------

static void makeJpeg(const char *name, uint32_t w, uint32_t h)
{
    jpeg_encoder_handle_t enc = nullptr;
    jpeg_encode_engine_cfg_t ecfg = {};
    ecfg.timeout_ms = 5000;
    if (jpeg_new_encoder_engine(&ecfg, &enc) != ESP_OK) {
        ESP_LOGE(TAG, "encoder did not start");
        return;
    }
    jpeg_encode_memory_alloc_cfg_t inCfg = {JPEG_ENC_ALLOC_INPUT_BUFFER}, outCfg = {JPEG_ENC_ALLOC_OUTPUT_BUFFER};
    size_t inSize = 0, outSize = 0;
    uint16_t *in = (uint16_t *)jpeg_alloc_encoder_mem((size_t)w * h * 2, &inCfg, &inSize);
    uint8_t *out = (uint8_t *)jpeg_alloc_encoder_mem((size_t)w * h / 2, &outCfg, &outSize);
    if (in != nullptr && out != nullptr) {
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t r, g, b;
                pattern(w, h, x, y, &r, &g, &b);
                in[(size_t)y * w + x] = (uint16_t)((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
            }
        jpeg_encode_cfg_t cfg = {};
        cfg.width = w;
        cfg.height = h;
        cfg.src_type = JPEG_ENCODE_IN_FORMAT_RGB565;
        cfg.sub_sample = JPEG_DOWN_SAMPLING_YUV420;
        cfg.image_quality = 85;
        uint32_t len = 0;
        const esp_err_t err = jpeg_encoder_process(enc, &cfg, (const uint8_t *)in, (uint32_t)inSize, out,
                                                   (uint32_t)outSize, &len);
        if (err == ESP_OK) save(name, out, len);
        else ESP_LOGE(TAG, "%s: encode %s", name, esp_err_to_name(err));
    } else {
        ESP_LOGE(TAG, "%s: no memory", name);
    }
    heap_caps_free(in);
    heap_caps_free(out);
    jpeg_del_encoder_engine(enc);
}

// ---- GIF (codes kept 3 bits wide by a clear before every pixel) -----------------------
//
// LVGL's gifdec carries a pending code-width increase across a clear code, so
// a clear sent while the table just reached a power of two (here: every second
// pixel) misreads the rest. Encoders clear when the table is full (4096),
// where gifdec is right; this file clears before every pixel, which it reads.

static void makeGif()
{
    const uint16_t w = 160, h = 120;
    std::vector<uint8_t> g = {'G', 'I', 'F', '8', '9', 'a', (uint8_t)w, 0, (uint8_t)h, 0, 0x81, 0, 0};
    // Global palette, 4 colours: dark, white, orange, teal.
    const uint8_t pal[12] = {20, 30, 30, 250, 250, 250, 240, 120, 40, 40, 190, 160};
    g.insert(g.end(), pal, pal + 12);
    const uint8_t loop[] = {0x21, 0xFF, 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 3, 1, 0, 0, 0};
    g.insert(g.end(), loop, loop + sizeof loop);
    for (int f = 0; f < 4; ++f) {
        const uint8_t gce[] = {0x21, 0xF9, 4, 0x04, 25, 0, 0, 0};  // 0.25 s, keep
        g.insert(g.end(), gce, gce + sizeof gce);
        const uint8_t desc[] = {0x2C, 0, 0, 0, 0, (uint8_t)w, 0, (uint8_t)h, 0, 0};
        g.insert(g.end(), desc, desc + sizeof desc);
        g.push_back(2);  // LZW minimum code size
        std::vector<uint8_t> data;
        uint32_t acc = 0;
        int bits = 0;
        auto emit = [&](uint32_t code) {
            acc |= code << bits;
            bits += 3;
            while (bits >= 8) {
                data.push_back((uint8_t)acc);
                acc >>= 8;
                bits -= 8;
            }
        };
        for (uint16_t y = 0; y < h; ++y)
            for (uint16_t x = 0; x < w; ++x) {
                emit(4);  // clear: the table never grows past 3-bit codes
                const int sx = 20 + f * 30;
                uint8_t c = 0;
                if (x >= sx && x < sx + 40 && y >= 40 && y < 80) c = 2;  // the moving square
                else if (y < 10) c = 3;
                else if ((x / 20 + y / 20) % 2) c = 1;
                emit(c);
            }
        emit(5);  // end of information
        if (bits > 0) data.push_back((uint8_t)acc);
        for (size_t off = 0; off < data.size(); off += 255) {
            const size_t len = std::min<size_t>(255, data.size() - off);
            g.push_back((uint8_t)len);
            g.insert(g.end(), data.begin() + (long)off, data.begin() + (long)(off + len));
        }
        g.push_back(0);
    }
    g.push_back(0x3B);
    save("loop.gif", g.data(), g.size());
}

void cmdTestImages(const char *)
{
    if (hb::store::makeDirs(kDir) != ESP_OK) {
        ESP_LOGE(TAG, "no %s", kDir);
        return;
    }
    makeBmp();
    makePng();
    makeJpeg("hw.jpg", 2560, 1440);
    makeJpeg("big.jpg", 2600, 1800);
    makeGif();
    ESP_LOGI(TAG, "done");
}

}  // namespace wiring
