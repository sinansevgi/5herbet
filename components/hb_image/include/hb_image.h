#pragma once

// hb_image — the picture domain (docs/apps/pictures.md). Pure: no ESP-IDF,
// no LVGL, no file I/O; host-tested. The decoders that need hardware or a
// task live in the hb_imaging service; everything that decides lives here.

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace hb::image {

enum class Format : uint8_t { Unknown, Jpeg, Png, Gif, Bmp, Webp };
const char *formatName(Format f);

// By the first bytes (12 are enough), not the name.
Format sniff(const uint8_t *p, size_t n);

struct Header {
    Format format = Format::Unknown;
    uint32_t w = 0, h = 0;
    bool progressive = false;  // JPEG: SOF2 (neither decoder handles it)
    bool unsupported = false;  // JPEG lossless / arithmetic, BMP compressed or odd depth
    bool animated = false;     // GIF: more than one frame
    uint16_t frames = 0;       // GIF
    uint16_t bpp = 0;          // BMP
    bool topDown = false;      // BMP
    uint8_t orientation = 1;   // JPEG: EXIF orientation, 1..8 (1 when absent)
};
// Parses the header (and for GIF walks the blocks to count frames). False
// when the bytes are not a picture of the sniffed format or are cut short.
bool readHeader(const uint8_t *p, size_t n, Header *out);

// The clockwise quarter turns that show an EXIF orientation upright. The
// mirrored ones (2, 4, 5, 7: rare, front cameras) get their rotation only.
uint8_t orientationTurns(uint8_t orientation);

// ---- the decode plan ---------------------------------------------------------------

struct Limits {
    uint64_t maxFileBytes = 32ull * 1024 * 1024;
    uint32_t jpegDirectPixels = 4u * 1000 * 1000;   // decoded at once (hardware)
    uint64_t jpegMaxSourcePixels = 64ull * 1000 * 1000;
    // PNG and a GIF's first frame decode whole, with working buffers several
    // times the picture (lodepng: RGBA + the inflated rows at once ≈ 8 bytes
    // a pixel): 1920×1080 peaks near 21 MB of the ~23 MB free.
    uint32_t pngPixels = 2100u * 1000;
    uint32_t bmpPixels = 8u * 1000 * 1000;          // BMP: the memory check decides first
    uint32_t animatedPixels = 500u * 1000;          // GIF animated, per frame
    uint64_t spareBytes = 2ull * 1024 * 1024;       // PSRAM left free after the decode
};

enum class Decoder : uint8_t { None, HwJpeg, Tjpgd, Png, Bmp, GifAnimated, GifStill };

struct Plan {
    Decoder decoder = Decoder::None;
    uint8_t shift = 0;          // decode at 1 / (1 << shift) (tjpgd: 0..3)
    uint32_t outW = 0, outH = 0;
    uint64_t bytes = 0;         // PSRAM the decode needs (estimate, with working buffers)
    const char *refusal = nullptr;  // set when decoder == None: a sentence for the user
};
// `largestFree`: the largest free PSRAM block now (bytes).
Plan plan(const Header &h, uint64_t fileBytes, uint64_t largestFree, const Limits &lim = Limits{});

// ---- BMP ----------------------------------------------------------------------------

// Decodes a 24/32-bit uncompressed or 8-bit palette BMP into RGB565
// (`out` holds w*h pixels, row after row). False on a malformed file.
bool decodeBmp(const uint8_t *p, size_t n, uint16_t *out);

// ---- the view: fit, zoom, pan, rotate ----------------------------------------------

constexpr float kScaleStep = 1.0f / 16;  // the PPA's scale resolution
constexpr int kZoomSteps = 5;
extern const float kZoomStep[kZoomSteps];  // 0.25 0.5 1 2 4

struct View {
    uint32_t imgW = 0, imgH = 0;    // the decoded picture
    uint32_t viewW = 0, viewH = 0;  // the area it is drawn in
    uint8_t rot = 0;                // clockwise quarter turns, 0..3
    uint8_t levels = 0;             // smaller copies there are: 1 = a half, 2 = a half and a quarter
    bool fit = true;                // scale follows fitScale()
    float scale = 1.0f;             // when !fit
    float cx = 0, cy = 0;           // centre of the view, in rotated picture pixels
};

void viewReset(View &v);           // fit, centred
float viewScale(const View &v);    // the scale in effect
float fitScale(const View &v);     // the whole picture visible, never above 1 (on the PPA's grid)
// The copy a scale reads from: the smallest one still at or above 100 % there.
uint8_t levelFor(const View &v, float scale);
// A scale as the PPA will do it from that copy (1/16 steps of the copy's scale).
float ppaScale(float scale, uint8_t level);
void viewZoom(View &v, int dir);   // +1 / -1 through fit and the steps, keeping the centre
void viewZoomAt(View &v, float scale, float px, float py);  // to `scale` keeping view point (px,py)
void viewPan(View &v, float dx, float dy);  // by view pixels (a drag); clamped
void viewRotate(View &v, int dir);  // +1 right, -1 left; back to fit
bool viewPannable(const View &v);   // the picture is larger than the view

// One PPA job: crop `src` (in the unrotated copy `level`), rotate by `rot`,
// scale by `scale`, place at (dstX, dstY) in the view; outW × outH is what
// lands. Below 50 % the smaller copies are read: fewer bytes for the PPA, and
// its 1/16 scale steps cost less precision (a 23 % fit on the picture is
// 19 %, on its quarter 22 %).
struct Blit {
    uint8_t level = 0;  // which copy to read: 0 the picture, 1 the half, 2 the quarter
    uint32_t srcX = 0, srcY = 0, srcW = 0, srcH = 0;  // in that copy's pixels
    uint8_t rot = 0;  // clockwise quarter turns
    float scale = 1.0f;
    uint32_t dstX = 0, dstY = 0, outW = 0, outH = 0;
};
Blit viewBlit(const View &v);

// ---- the folder ----------------------------------------------------------------------

// A name Pictures shows when stepping through a folder (by extension).
bool pictureName(std::string_view name);

}  // namespace hb::image
