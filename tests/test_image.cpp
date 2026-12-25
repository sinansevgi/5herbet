// hb_image: sniffing, headers, the decode plan, BMP, the view math.

#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "harness.h"
#include "hb_image.h"

using namespace hb::image;

namespace {

using Bytes = std::vector<uint8_t>;

// A JPEG with an APP0 segment and a frame header of `sof` (0xC0 baseline, 0xC2 progressive).
Bytes jpeg(uint8_t sof, uint16_t w, uint16_t h)
{
    Bytes b = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x06, 'J', 'F', 'I', 'F', 0xFF, sof, 0x00, 0x11, 0x08,
               (uint8_t)(h >> 8), (uint8_t)h, (uint8_t)(w >> 8), (uint8_t)w, 0x03};
    b.resize(b.size() + 9, 0x11);  // three components
    b.push_back(0xFF);
    b.push_back(0xD9);
    return b;
}

// The same, with an APP1 Exif segment carrying `orientation` (0: an IFD0
// without the tag), in Intel or Motorola byte order.
Bytes jpegExif(uint16_t orientation, bool intel)
{
    Bytes tiff = intel ? Bytes{'I', 'I', 42, 0, 8, 0, 0, 0} : Bytes{'M', 'M', 0, 42, 0, 0, 0, 8};
    auto put16 = [&](uint16_t v) {
        if (intel) { tiff.push_back((uint8_t)v); tiff.push_back((uint8_t)(v >> 8)); }
        else { tiff.push_back((uint8_t)(v >> 8)); tiff.push_back((uint8_t)v); }
    };
    put16(2);                                       // two entries
    put16(0x010F); put16(2); put16(0); put16(4); put16(0); put16(0);  // Make (ASCII, ignored)
    put16(orientation ? 0x0112 : 0x0110); put16(3); put16(1); put16(0); put16(orientation); put16(0);
    tiff.resize(tiff.size() + 4, 0);                // no next IFD
    Bytes app1 = {0xFF, 0xE1, 0, 0, 'E', 'x', 'i', 'f', 0, 0};
    app1.insert(app1.end(), tiff.begin(), tiff.end());
    const size_t len = app1.size() - 2;
    app1[2] = (uint8_t)(len >> 8);
    app1[3] = (uint8_t)len;
    Bytes j = jpeg(0xC0, 4032, 3024);
    j.insert(j.begin() + 2, app1.begin(), app1.end());
    return j;
}

Bytes png(uint32_t w, uint32_t h)
{
    Bytes b = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    for (uint32_t v : {w, h})
        for (int s = 24; s >= 0; s -= 8) b.push_back((uint8_t)(v >> s));
    b.resize(b.size() + 5, 0);
    return b;
}

// A GIF with `frames` 1x1 images and no colour tables.
Bytes gif(uint16_t w, uint16_t h, int frames)
{
    Bytes b = {'G', 'I', 'F', '8', '9', 'a', (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8), 0, 0, 0};
    for (int i = 0; i < frames; ++i) {
        const uint8_t gce[] = {0x21, 0xF9, 4, 0, 10, 0, 0, 0};
        b.insert(b.end(), gce, gce + sizeof gce);
        const uint8_t desc[] = {0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 2, 0x4C, 0x01, 0};
        b.insert(b.end(), desc, desc + sizeof desc);
    }
    b.push_back(0x3B);
    return b;
}

void put32(Bytes &b, size_t at, uint32_t v)
{
    for (int i = 0; i < 4; ++i) b[at + i] = (uint8_t)(v >> (8 * i));
}

// A 2x2 24-bit BMP, bottom-up: red green / blue white (top row first in the picture).
Bytes bmp2x2(bool topDown)
{
    Bytes b(54 + 16, 0);
    b[0] = 'B', b[1] = 'M';
    put32(b, 2, (uint32_t)b.size());
    put32(b, 10, 54);
    put32(b, 14, 40);
    put32(b, 18, 2);
    put32(b, 22, topDown ? (uint32_t)-2 : 2u);
    b[26] = 1, b[28] = 24;
    // Rows are 8 bytes (6 + 2 padding), BGR.
    const uint8_t top[8] = {0, 0, 255, 0, 255, 0, 0, 0};       // red, green
    const uint8_t bottom[8] = {255, 0, 0, 255, 255, 255, 0, 0}; // blue, white
    memcpy(&b[54], topDown ? top : bottom, 8);
    memcpy(&b[62], topDown ? bottom : top, 8);
    return b;
}

constexpr uint64_t kPlenty = 23ull * 1024 * 1024;  // about what is free on the device

}  // namespace

TEST(image_sniff)
{
    Bytes j = jpeg(0xC0, 10, 10), p = png(1, 1), g = gif(1, 1, 1), m = bmp2x2(false);
    CHECK(sniff(j.data(), j.size()) == Format::Jpeg);
    CHECK(sniff(p.data(), p.size()) == Format::Png);
    CHECK(sniff(g.data(), g.size()) == Format::Gif);
    CHECK(sniff(m.data(), m.size()) == Format::Bmp);
    const uint8_t webp[12] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'E', 'B', 'P'};
    CHECK(sniff(webp, 12) == Format::Webp);
    const uint8_t text[4] = {'#', ' ', 'h', 'i'};
    CHECK(sniff(text, 4) == Format::Unknown);
    CHECK(sniff(j.data(), 2) == Format::Unknown);  // too short to tell
}

TEST(image_exif_orientation)
{
    Header h;
    for (bool intel : {true, false}) {
        Bytes j = jpegExif(6, intel);
        CHECK(readHeader(j.data(), j.size(), &h));
        CHECK_EQ(h.w, 4032u);
        CHECK_EQ((int)h.orientation, 6);
        CHECK_EQ((int)orientationTurns(h.orientation), 1);
        j = jpegExif(8, intel);
        CHECK(readHeader(j.data(), j.size(), &h));
        CHECK_EQ((int)orientationTurns(h.orientation), 3);
    }
    Bytes j = jpegExif(0, true);  // no orientation tag
    CHECK(readHeader(j.data(), j.size(), &h));
    CHECK_EQ((int)h.orientation, 1);
    j = jpegExif(9, true);  // out of range
    CHECK(readHeader(j.data(), j.size(), &h));
    CHECK_EQ((int)h.orientation, 1);
    j = jpegExif(6, true);
    j[2 + 4 + 6 + 4] = 200;  // IFD0 offset past the segment
    CHECK(readHeader(j.data(), j.size(), &h));
    CHECK_EQ((int)h.orientation, 1);
    j = jpeg(0xC0, 10, 10);  // no Exif at all
    CHECK(readHeader(j.data(), j.size(), &h));
    CHECK_EQ((int)h.orientation, 1);
    CHECK_EQ((int)orientationTurns(3), 2);
    CHECK_EQ((int)orientationTurns(1), 0);
    CHECK_EQ((int)orientationTurns(2), 0);  // mirrored: rotation only
}

TEST(image_headers)
{
    Header h;
    Bytes j = jpeg(0xC0, 4000, 3000);
    CHECK(readHeader(j.data(), j.size(), &h));
    CHECK_EQ(h.w, 4000u);
    CHECK_EQ(h.h, 3000u);
    CHECK(!h.progressive && !h.unsupported);
    j = jpeg(0xC2, 800, 600);
    CHECK(readHeader(j.data(), j.size(), &h));
    CHECK(h.progressive);
    j = jpeg(0xC3, 8, 8);  // lossless
    CHECK(readHeader(j.data(), j.size(), &h));
    CHECK(h.unsupported);
    j = jpeg(0xC0, 100, 100);
    CHECK(!readHeader(j.data(), 12, &h));  // cut before the frame header

    Bytes p = png(1920, 1080);
    CHECK(readHeader(p.data(), p.size(), &h));
    CHECK_EQ(h.w, 1920u);
    CHECK_EQ(h.h, 1080u);

    Bytes g = gif(320, 240, 3);
    CHECK(readHeader(g.data(), g.size(), &h));
    CHECK_EQ((int)h.frames, 3);
    CHECK(h.animated);
    g = gif(320, 240, 1);
    CHECK(readHeader(g.data(), g.size(), &h));
    CHECK(!h.animated);

    Bytes m = bmp2x2(true);
    CHECK(readHeader(m.data(), m.size(), &h));
    CHECK(h.topDown);
    CHECK_EQ((int)h.bpp, 24);
    m[30] = 1;  // RLE8
    CHECK(readHeader(m.data(), m.size(), &h));
    CHECK(h.unsupported);
}

TEST(image_plan)
{
    Header h;
    Bytes j = jpeg(0xC0, 2560, 1440);  // 3.7 MP: hardware
    readHeader(j.data(), j.size(), &h);
    Plan p = plan(h, 900 * 1024, kPlenty);
    CHECK(p.decoder == Decoder::HwJpeg);
    CHECK_EQ(p.outW, 2560u);

    j = jpeg(0xC0, 4000, 3000);  // 12 MP: tjpgd at 1/2
    readHeader(j.data(), j.size(), &h);
    p = plan(h, 3 * 1024 * 1024, kPlenty);
    CHECK(p.decoder == Decoder::Tjpgd);
    CHECK_EQ((int)p.shift, 1);
    CHECK_EQ(p.outW, 2000u);
    CHECK_EQ(p.outH, 1500u);

    j = jpeg(0xC0, 9000, 6000);  // 54 MP: 1/4
    readHeader(j.data(), j.size(), &h);
    p = plan(h, 9 * 1024 * 1024, kPlenty);
    CHECK_EQ((int)p.shift, 2);

    j = jpeg(0xC0, 12000, 9000);  // 108 MP: refused
    readHeader(j.data(), j.size(), &h);
    CHECK(plan(h, 20 * 1024 * 1024, kPlenty).decoder == Decoder::None);

    j = jpeg(0xC2, 800, 600);
    readHeader(j.data(), j.size(), &h);
    p = plan(h, 100 * 1024, kPlenty);
    CHECK(p.decoder == Decoder::None);
    CHECK(std::string(p.refusal).find("baseline") != std::string::npos);

    Bytes png9 = png(2000, 1500);  // 3 MP PNG: refused
    readHeader(png9.data(), png9.size(), &h);
    CHECK(plan(h, 5 * 1024 * 1024, kPlenty).decoder == Decoder::None);
    Bytes png2 = png(1920, 1080);
    readHeader(png2.data(), png2.size(), &h);
    CHECK(plan(h, 2 * 1024 * 1024, kPlenty).decoder == Decoder::Png);
    CHECK(plan(h, 2 * 1024 * 1024, 12 * 1024 * 1024).decoder == Decoder::None);  // memory

    Bytes g = gif(640, 480, 5);  // 0.3 MP animated
    readHeader(g.data(), g.size(), &h);
    CHECK(plan(h, 500 * 1024, kPlenty).decoder == Decoder::GifAnimated);
    g = gif(1280, 720, 5);  // 0.9 MP: first frame only
    readHeader(g.data(), g.size(), &h);
    CHECK(plan(h, 500 * 1024, kPlenty).decoder == Decoder::GifStill);

    CHECK(plan(h, 40ull * 1024 * 1024, kPlenty).decoder == Decoder::None);  // file size
}

TEST(image_bmp_decode)
{
    for (bool topDown : {false, true}) {
        Bytes m = bmp2x2(topDown);
        uint16_t px[4] = {};
        CHECK(decodeBmp(m.data(), m.size(), px));
        CHECK_EQ(px[0], (uint16_t)0xF800);  // red, top left
        CHECK_EQ(px[1], (uint16_t)0x07E0);  // green
        CHECK_EQ(px[2], (uint16_t)0x001F);  // blue
        CHECK_EQ(px[3], (uint16_t)0xFFFF);  // white
    }
    Bytes m = bmp2x2(false);
    uint16_t px[4];
    CHECK(!decodeBmp(m.data(), 60, px));  // cut short
}

TEST(image_view_fit_zoom_pan)
{
    View v;
    v.imgW = 2000, v.imgH = 1500, v.viewW = 1000, v.viewH = 500;
    viewReset(v);
    CHECK(std::fabs(viewScale(v) - 5.0f / 16) < 1e-4f);  // height decides (1/3), on the PPA's 1/16 grid
    CHECK(!viewPannable(v));
    Blit b = viewBlit(v);
    CHECK_EQ(b.srcW, 2000u);
    CHECK_EQ(b.srcH, 1500u);
    CHECK_EQ(b.outW, 625u);
    CHECK_EQ(b.outH, 468u);
    CHECK_EQ(b.dstX, 187u);  // centred: (1000 - 625) / 2
    CHECK_EQ(b.dstY, 15u);   // (500 - 468.75) / 2

    viewZoom(v, +1);  // fit (0.31) -> 0.5
    CHECK(std::fabs(viewScale(v) - 0.5f) < 1e-4f);
    CHECK(viewPannable(v));
    viewZoom(v, +1);  // 1
    b = viewBlit(v);
    CHECK_EQ(b.srcW, 1000u);  // the middle 1000 x 500 of the picture
    CHECK_EQ(b.srcX, 500u);
    CHECK_EQ(b.srcY, 500u);
    viewPan(v, 10000, 0);  // drag far right: clamped at the left edge
    b = viewBlit(v);
    CHECK_EQ(b.srcX, 0u);
    viewZoom(v, -1);
    viewZoom(v, -1);
    CHECK(v.fit);
    viewZoom(v, -1);  // fit is the floor
    CHECK(v.fit);

    View small;
    small.imgW = 300, small.imgH = 200, small.viewW = 1000, small.viewH = 500;
    viewReset(small);
    CHECK(std::fabs(viewScale(small) - 1.0f) < 1e-4f);  // never enlarged to fit
    viewZoom(small, +1);
    CHECK(std::fabs(viewScale(small) - 2.0f) < 1e-4f);
}

TEST(image_view_rotate)
{
    View v;
    v.imgW = 400, v.imgH = 200, v.viewW = 1000, v.viewH = 1000;
    viewReset(v);
    viewRotate(v, +1);  // now 200 wide, 400 tall
    Blit b = viewBlit(v);
    CHECK_EQ((int)b.rot, 1);
    CHECK_EQ(b.srcW, 400u);  // the whole picture, unrotated
    CHECK_EQ(b.srcH, 200u);
    CHECK_EQ(b.outW, 200u);
    CHECK_EQ(b.outH, 400u);
    viewRotate(v, -1);
    viewRotate(v, -1);
    CHECK_EQ((int)v.rot, 3);
    // Zoomed in a corner, rotated: the source rectangle maps back inside the picture.
    viewZoomAt(v, 4.0f, 0, 0);
    b = viewBlit(v);
    CHECK(b.srcX + b.srcW <= v.imgW);
    CHECK(b.srcY + b.srcH <= v.imgH);
}

TEST(image_view_levels)
{
    View v;
    v.imgW = 2560, v.imgH = 1440, v.viewW = 1088, v.viewH = 592, v.levels = 2;
    viewReset(v);
    viewRotate(v, +1);  // 1440 wide, 2560 tall: fit 592/2560 = 0.231
    Blit b = viewBlit(v);
    CHECK_EQ((int)b.level, 2);                       // read the quarter (640x360)
    CHECK(std::fabs(viewScale(v) - 0.21875f) < 1e-4f);  // 14/16 on the quarter, not 3/16 on the picture
    CHECK_EQ(b.srcW, 640u);
    CHECK_EQ(b.srcH, 360u);
    CHECK(std::fabs(b.scale - 0.875f) < 1e-4f);
    viewRotate(v, -1);  // 0.425 fit: the half
    b = viewBlit(v);
    CHECK_EQ((int)b.level, 1);
    viewZoom(v, +1);  // 0.5: still the half, at 1.0 there
    b = viewBlit(v);
    CHECK_EQ((int)b.level, 1);
    CHECK(std::fabs(b.scale - 1.0f) < 1e-4f);
    viewZoom(v, +1);  // 1.0: the picture itself
    CHECK_EQ((int)viewBlit(v).level, 0);
    v.levels = 0;     // no copies made (not enough memory): the picture, 1/16 grid
    viewReset(v);
    CHECK_EQ((int)viewBlit(v).level, 0);
    CHECK(std::fabs(viewScale(v) - 0.375f) < 1e-4f);
}

TEST(image_picture_names)
{
    CHECK(pictureName("a.JPG"));
    CHECK(pictureName("cat.gif"));
    CHECK(!pictureName("notes.md"));
    CHECK(!pictureName(".jpg"));
    CHECK(!pictureName("x.webp"));
}
