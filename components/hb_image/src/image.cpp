// The picture domain (hb_image.h). Pure.

#include "hb_image.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace hb::image {

const char *formatName(Format f)
{
    switch (f) {
        case Format::Jpeg: return "JPEG";
        case Format::Png: return "PNG";
        case Format::Gif: return "GIF";
        case Format::Bmp: return "BMP";
        case Format::Webp: return "WebP";
        case Format::Unknown: break;
    }
    return "unknown";
}

Format sniff(const uint8_t *p, size_t n)
{
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF) return Format::Jpeg;
    if (n >= 8 && memcmp(p, "\x89PNG\r\n\x1a\n", 8) == 0) return Format::Png;
    if (n >= 6 && (memcmp(p, "GIF87a", 6) == 0 || memcmp(p, "GIF89a", 6) == 0)) return Format::Gif;
    if (n >= 2 && p[0] == 'B' && p[1] == 'M') return Format::Bmp;
    if (n >= 12 && memcmp(p, "RIFF", 4) == 0 && memcmp(p + 8, "WEBP", 4) == 0) return Format::Webp;
    return Format::Unknown;
}

// ---- headers --------------------------------------------------------------------------

namespace {

uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// APP1 "Exif\0\0": a TIFF header, then IFD0, whose tag 0x0112 is the
// orientation. 1 when anything is missing or out of range.
uint8_t exifOrientation(const uint8_t *p, size_t len)
{
    if (len < 6 + 8 || memcmp(p, "Exif\0\0", 6) != 0) return 1;
    const uint8_t *t = p + 6;
    const size_t n = len - 6;
    const bool le = t[0] == 'I' && t[1] == 'I';
    if (!le && !(t[0] == 'M' && t[1] == 'M')) return 1;
    auto u16 = [&](size_t o) { return le ? le16(t + o) : be16(t + o); };
    auto u32 = [&](size_t o) { return le ? le32(t + o) : be32(t + o); };
    const uint32_t ifd = u32(4);
    if (ifd > n - 2) return 1;
    const uint16_t count = u16(ifd);
    for (uint32_t k = 0; k < count; ++k) {
        const size_t e = ifd + 2 + 12 * (size_t)k;
        if (e + 12 > n) return 1;
        if (u16(e) == 0x0112) {
            const uint16_t v = u16(e + 8);  // a SHORT, left-justified in the value field
            return v >= 1 && v <= 8 ? (uint8_t)v : 1;
        }
    }
    return 1;
}

bool jpegHeader(const uint8_t *p, size_t n, Header *h)
{
    h->orientation = 1;
    size_t i = 2;
    while (i + 4 <= n) {
        if (p[i] != 0xFF) return false;
        uint8_t m = p[i + 1];
        if (m == 0xFF) {  // fill byte
            ++i;
            continue;
        }
        i += 2;
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) continue;  // no length
        if (m == 0xD9 || m == 0xDA) return false;  // end / scan before any frame header
        if (i + 2 > n) return false;
        const uint16_t len = be16(p + i);
        if (len < 2 || i + len > n) return false;
        if (m == 0xE1 && h->orientation == 1) h->orientation = exifOrientation(p + i + 2, len - 2);
        const bool sof = m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC;
        if (sof) {
            if (len < 8) return false;
            h->h = be16(p + i + 3);
            h->w = be16(p + i + 5);
            h->progressive = m == 0xC2 || m == 0xC6 || m == 0xCA || m == 0xCE;
            // Baseline (C0) and extended sequential Huffman (C1) only.
            h->unsupported = !(m == 0xC0 || m == 0xC1) && !h->progressive;
            return h->w > 0 && h->h > 0;
        }
        i += len;
    }
    return false;
}

bool pngHeader(const uint8_t *p, size_t n, Header *h)
{
    if (n < 24 || memcmp(p + 12, "IHDR", 4) != 0) return false;
    h->w = be32(p + 16);
    h->h = be32(p + 20);
    return h->w > 0 && h->h > 0;
}

// Skips GIF data sub-blocks from p[i]; returns the index after the terminator.
size_t skipBlocks(const uint8_t *p, size_t n, size_t i)
{
    while (i < n) {
        const uint8_t len = p[i++];
        if (len == 0) return i;
        i += len;
    }
    return n + 1;
}

bool gifHeader(const uint8_t *p, size_t n, Header *h)
{
    if (n < 13) return false;
    h->w = le16(p + 6);
    h->h = le16(p + 8);
    size_t i = 13;
    if (p[10] & 0x80) i += 3u * (1u << ((p[10] & 7) + 1));  // global colour table
    while (i < n) {
        const uint8_t b = p[i];
        if (b == 0x3B) break;  // trailer
        if (b == 0x21) {       // extension
            if (i + 2 > n) break;
            i = skipBlocks(p, n, i + 2);
        } else if (b == 0x2C) {  // image descriptor
            if (i + 10 > n) break;
            ++h->frames;
            const uint8_t flags = p[i + 9];
            i += 10;
            if (flags & 0x80) i += 3u * (1u << ((flags & 7) + 1));
            if (i >= n) break;
            i = skipBlocks(p, n, i + 1);  // LZW minimum code size, then data
        } else {
            break;  // garbage: keep what was counted
        }
    }
    h->animated = h->frames > 1;
    return h->w > 0 && h->h > 0 && h->frames > 0;
}

bool bmpHeader(const uint8_t *p, size_t n, Header *h)
{
    if (n < 30) return false;
    const uint32_t dib = le32(p + 14);
    if (dib < 40 || 14 + dib > n) return false;
    const int32_t w = (int32_t)le32(p + 18), hh = (int32_t)le32(p + 22);
    h->bpp = le16(p + 28);
    const uint32_t compression = le32(p + 30);
    if (w <= 0 || hh == 0) return false;
    h->w = (uint32_t)w;
    h->topDown = hh < 0;
    h->h = (uint32_t)(hh < 0 ? -hh : hh);
    // 24 / 32-bit uncompressed (32-bit BITFIELDS in the usual order too), 8-bit palette.
    const bool ok = (compression == 0 && (h->bpp == 24 || h->bpp == 32 || h->bpp == 8)) ||
                    (compression == 3 && h->bpp == 32);
    h->unsupported = !ok;
    return true;
}

}  // namespace

bool readHeader(const uint8_t *p, size_t n, Header *out)
{
    *out = Header{};
    out->format = sniff(p, n);
    switch (out->format) {
        case Format::Jpeg: return jpegHeader(p, n, out);
        case Format::Png: return pngHeader(p, n, out);
        case Format::Gif: return gifHeader(p, n, out);
        case Format::Bmp: return bmpHeader(p, n, out);
        case Format::Webp: return true;  // known, not decodable
        case Format::Unknown: break;
    }
    return false;
}

// ---- the plan -------------------------------------------------------------------------

Plan plan(const Header &h, uint64_t fileBytes, uint64_t largestFree, const Limits &lim)
{
    Plan p;
    const uint64_t px = (uint64_t)h.w * h.h;
    auto refuse = [&](const char *why) {
        p.decoder = Decoder::None;
        p.refusal = why;
        return p;
    };
    if (fileBytes > lim.maxFileBytes) return refuse("Too large to open: pictures up to 32 MB");
    switch (h.format) {
        case Format::Webp: return refuse("WebP pictures cannot be shown yet");
        case Format::Unknown: return refuse("Not a picture this viewer knows");
        default: break;
    }
    if (h.w == 0 || h.h == 0) return refuse("The picture's header is damaged");

    switch (h.format) {
        case Format::Jpeg:
            if (h.progressive) return refuse("Progressive JPEG - save it as baseline JPEG to view it here");
            if (h.unsupported) return refuse("This kind of JPEG cannot be shown (lossless or arithmetic)");
            if (px > lim.jpegMaxSourcePixels) return refuse("Too many pixels - pictures up to 64 megapixels");
            if (px <= lim.jpegDirectPixels) {
                p.decoder = Decoder::HwJpeg;
                p.outW = h.w;
                p.outH = h.h;
                // The hardware writes whole 16-pixel blocks: allow for the padding.
                p.bytes = (uint64_t)((h.w + 15) & ~15u) * ((h.h + 15) & ~15u) * 2 + fileBytes;
            } else {
                p.decoder = Decoder::Tjpgd;
                uint8_t s = 1;
                while (s < 3 && (px >> (2 * s)) > lim.jpegDirectPixels) ++s;
                if ((px >> (2 * s)) > lim.jpegDirectPixels) return refuse("Too many pixels to shrink to the screen");
                p.shift = s;
                p.outW = (h.w + (1u << s) - 1) >> s;
                p.outH = (h.h + (1u << s) - 1) >> s;
                p.bytes = (uint64_t)p.outW * p.outH * 2 + fileBytes + 8 * 1024;
            }
            break;
        case Format::Png:
            if (px > lim.pngPixels) return refuse("PNG too large - up to 2 megapixels (save it as JPEG)");
            p.decoder = Decoder::Png;
            p.outW = h.w;
            p.outH = h.h;
            // lodepng: RGBA out + the inflated rows (+1 byte a row) at once, the
            // file and lodepng's copy of its data; then RGBA + our RGB565.
            p.bytes = px * 4 + (px * 4 + h.h) + 2 * fileBytes;
            break;
        case Format::Bmp:
            if (h.unsupported) return refuse("This kind of BMP cannot be shown (compressed or unusual depth)");
            if (px > lim.bmpPixels) return refuse("BMP too large - up to 8 megapixels");
            p.decoder = Decoder::Bmp;
            p.outW = h.w;
            p.outH = h.h;
            p.bytes = px * 2 + fileBytes;
            break;
        case Format::Gif:
            if (h.animated && px <= lim.animatedPixels) {
                p.decoder = Decoder::GifAnimated;
                p.bytes = px * 4 + px + fileBytes;  // LVGL's canvas (ARGB8888) + gifdec's frame
            } else {
                if (px > lim.pngPixels) return refuse("GIF too large - up to 2 megapixels");
                p.decoder = Decoder::GifStill;
                p.bytes = px * 3 + px + px * 2 + fileBytes;  // gifdec's canvas and frame, our RGB565
            }
            p.outW = h.w;
            p.outH = h.h;
            break;
        default: return refuse("Not a picture this viewer knows");
    }
    if (p.bytes + lim.spareBytes > largestFree) return refuse("Not enough memory to open this picture");
    return p;
}

// ---- BMP ------------------------------------------------------------------------------

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
}

bool decodeBmp(const uint8_t *p, size_t n, uint16_t *out)
{
    Header h;
    if (!readHeader(p, n, &h) || h.format != Format::Bmp || h.unsupported) return false;
    const uint32_t offset = le32(p + 10);
    const uint32_t dib = le32(p + 14);
    const size_t stride = (((size_t)h.w * h.bpp + 31) / 32) * 4;
    if (offset > n || stride * h.h > n - offset) return false;
    const uint8_t *palette = p + 14 + dib;
    uint32_t colours = h.bpp == 8 ? le32(p + 46) : 0;
    if (h.bpp == 8) {
        if (colours == 0 || colours > 256) colours = 256;
        if (palette + colours * 4 > p + offset) return false;
    }
    for (uint32_t y = 0; y < h.h; ++y) {
        const uint8_t *row = p + offset + stride * (h.topDown ? y : h.h - 1 - y);
        uint16_t *dst = out + (size_t)y * h.w;
        for (uint32_t x = 0; x < h.w; ++x) {
            switch (h.bpp) {
                case 24: dst[x] = rgb565(row[x * 3 + 2], row[x * 3 + 1], row[x * 3]); break;
                case 32: dst[x] = rgb565(row[x * 4 + 2], row[x * 4 + 1], row[x * 4]); break;
                default: {
                    const uint8_t i = row[x] < colours ? row[x] : 0;
                    dst[x] = rgb565(palette[i * 4 + 2], palette[i * 4 + 1], palette[i * 4]);
                }
            }
        }
    }
    return true;
}

// ---- the view -------------------------------------------------------------------------

const float kZoomStep[kZoomSteps] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f};

static void rotatedSize(const View &v, float *w, float *h)
{
    const bool odd = v.rot & 1;
    *w = (float)(odd ? v.imgH : v.imgW);
    *h = (float)(odd ? v.imgW : v.imgH);
}

uint8_t levelFor(const View &v, float scale)
{
    uint8_t k = 0;
    while (k < v.levels && scale * (float)(2u << k) <= 1.0f + 1e-4f) ++k;
    return k;
}

float ppaScale(float scale, uint8_t level)
{
    const float onCopy = scale * (float)(1u << level);
    const float q = std::max(kScaleStep, std::floor(onCopy / kScaleStep + 1e-4f) * kScaleStep);
    return q / (float)(1u << level);
}

float fitScale(const View &v)
{
    float w, h;
    rotatedSize(v, &w, &h);
    if (w <= 0 || h <= 0 || v.viewW == 0 || v.viewH == 0) return 1.0f;
    // On the grid the PPA will draw it at, so centring and the % shown are true.
    const float s = std::min(1.0f, std::min((float)v.viewW / w, (float)v.viewH / h));
    return ppaScale(s, levelFor(v, s));
}

float viewScale(const View &v) { return v.fit ? fitScale(v) : v.scale; }

static void clampCentre(View &v)
{
    float w, h;
    rotatedSize(v, &w, &h);
    const float s = viewScale(v);
    const float halfW = (float)v.viewW / (2 * s), halfH = (float)v.viewH / (2 * s);
    v.cx = w <= 2 * halfW ? w / 2 : std::clamp(v.cx, halfW, w - halfW);
    v.cy = h <= 2 * halfH ? h / 2 : std::clamp(v.cy, halfH, h - halfH);
}

uint8_t orientationTurns(uint8_t o)
{
    switch (o) {
        case 3: case 4: return 2;
        case 5: case 6: return 1;
        case 7: case 8: return 3;
        default: return 0;
    }
}

void viewReset(View &v)
{
    v.fit = true;
    v.scale = 1.0f;
    float w, h;
    rotatedSize(v, &w, &h);
    v.cx = w / 2;
    v.cy = h / 2;
}

void viewZoomAt(View &v, float scale, float px, float py)
{
    const float old = viewScale(v);
    // The picture point under (px, py) stays there.
    const float ix = v.cx + (px - (float)v.viewW / 2) / old;
    const float iy = v.cy + (py - (float)v.viewH / 2) / old;
    v.fit = false;
    v.scale = scale;
    v.cx = ix - (px - (float)v.viewW / 2) / scale;
    v.cy = iy - (py - (float)v.viewH / 2) / scale;
    if (std::fabs(scale - fitScale(v)) < 1e-4f) v.fit = true;
    clampCentre(v);
}

void viewZoom(View &v, int dir)
{
    const float now = viewScale(v), fit = fitScale(v);
    float to = now;
    if (dir > 0) {
        for (float s : kZoomStep)
            if (s > now + 1e-4f) {
                to = s;
                break;
            }
    } else {
        to = fit;  // below every step: fit
        for (int i = kZoomSteps - 1; i >= 0; --i)
            if (kZoomStep[i] < now - 1e-4f && kZoomStep[i] > fit + 1e-4f) {
                to = kZoomStep[i];
                break;
            }
        if (now <= fit + 1e-4f) to = now;  // fit is the floor
    }
    if (std::fabs(to - now) < 1e-4f) return;
    viewZoomAt(v, to, (float)v.viewW / 2, (float)v.viewH / 2);
    if (std::fabs(to - fit) < 1e-4f) v.fit = true;
}

void viewPan(View &v, float dx, float dy)
{
    const float s = viewScale(v);
    v.cx -= dx / s;
    v.cy -= dy / s;
    clampCentre(v);
}

void viewRotate(View &v, int dir)
{
    v.rot = (uint8_t)((v.rot + (dir > 0 ? 1 : 3)) & 3);
    viewReset(v);
}

bool viewPannable(const View &v)
{
    float w, h;
    rotatedSize(v, &w, &h);
    const float s = viewScale(v);
    return w * s > (float)v.viewW + 0.5f || h * s > (float)v.viewH + 0.5f;
}

Blit viewBlit(const View &v)
{
    Blit b;
    float w, h;
    rotatedSize(v, &w, &h);
    const float s = viewScale(v);
    // The visible window in rotated picture coordinates.
    float x0 = v.cx - (float)v.viewW / (2 * s), y0 = v.cy - (float)v.viewH / (2 * s);
    float x1 = v.cx + (float)v.viewW / (2 * s), y1 = v.cy + (float)v.viewH / (2 * s);
    x0 = std::max(0.0f, x0);
    y0 = std::max(0.0f, y0);
    x1 = std::min(w, x1);
    y1 = std::min(h, y1);
    const uint32_t rx = (uint32_t)std::floor(x0), ry = (uint32_t)std::floor(y0);
    const uint32_t rw = std::max<uint32_t>(1, (uint32_t)std::ceil(x1) - rx);
    const uint32_t rh = std::max<uint32_t>(1, (uint32_t)std::ceil(y1) - ry);
    // Back to the unrotated picture (rot = clockwise quarter turns).
    switch (v.rot & 3) {
        case 0: b.srcX = rx, b.srcY = ry, b.srcW = rw, b.srcH = rh; break;
        case 1: b.srcX = ry, b.srcY = v.imgH - rx - rw, b.srcW = rh, b.srcH = rw; break;
        case 2: b.srcX = v.imgW - rx - rw, b.srcY = v.imgH - ry - rh, b.srcW = rw, b.srcH = rh; break;
        default: b.srcX = v.imgW - ry - rh, b.srcY = rx, b.srcW = rh, b.srcH = rw; break;
    }
    b.rot = v.rot & 3;
    b.scale = s;
    // Into the smaller copy's pixels (the copies round up: (w + 1) / 2).
    b.level = levelFor(v, s);
    if (b.level > 0) {
        const uint32_t k = b.level;
        const uint32_t x1 = b.srcX + b.srcW, y1 = b.srcY + b.srcH;
        b.srcX >>= k;
        b.srcY >>= k;
        b.srcW = std::max<uint32_t>(1, ((x1 + (1u << k) - 1) >> k) - b.srcX);
        b.srcH = std::max<uint32_t>(1, ((y1 + (1u << k) - 1) >> k) - b.srcY);
        b.scale = s * (float)(1u << k);
    }
    b.outW = std::min<uint32_t>(v.viewW, (uint32_t)((float)rw * s));
    b.outH = std::min<uint32_t>(v.viewH, (uint32_t)((float)rh * s));
    // Where it lands: the window's left edge relative to the view's.
    const float leftEdge = v.cx - (float)v.viewW / (2 * s), topEdge = v.cy - (float)v.viewH / (2 * s);
    const float dx = ((float)rx - leftEdge) * s, dy = ((float)ry - topEdge) * s;
    b.dstX = (uint32_t)std::clamp(dx, 0.0f, (float)(v.viewW - b.outW));
    b.dstY = (uint32_t)std::clamp(dy, 0.0f, (float)(v.viewH - b.outH));
    return b;
}

// ---- the folder -----------------------------------------------------------------------

bool pictureName(std::string_view name)
{
    const size_t dot = name.find_last_of('.');
    if (dot == std::string_view::npos || dot == 0 || name[0] == '.') return false;
    const std::string_view e = name.substr(dot + 1);
    static const char *const kExts[] = {"jpg", "jpeg", "png", "gif", "bmp"};
    for (const char *k : kExts) {
        if (e.size() != strlen(k)) continue;
        size_t i = 0;
        while (i < e.size() && (char)(e[i] | 0x20) == k[i]) ++i;
        if (i == e.size()) return true;
    }
    return false;
}

}  // namespace hb::image
