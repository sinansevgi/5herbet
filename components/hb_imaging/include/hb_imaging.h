#pragma once

// hb_imaging — the picture service (docs/apps/pictures.md "Where things
// run"). It owns the hardware: the P4's JPEG decoder and the PPA. Decisions
// (format, limits, scale, the view) are hb_image's; this file only does them.
//
// A decode runs on a task created for it and deleted after (LESSONS E29: an
// internal-SRAM purchase only while decoding). The caller polls for the
// result from its own task (an LVGL timer): no callback crosses tasks.

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "hb_image.h"

namespace hb::imaging {

struct Picture {
    uint16_t *px = nullptr;  // RGB565 (LVGL's byte order), PSRAM; null for an animated GIF
    uint32_t w = 0, h = 0;   // the decoded size
    uint32_t stride = 0;     // pixels per row in `px` (the hardware pads JPEG rows)
    hb::image::Header header;
    hb::image::Plan plan;
    uint64_t fileBytes = 0;
    // Smaller copies for views below 50 % (hb_image's Blit::level): [0] the
    // half, [1] the quarter, made by the PPA after the decode when the
    // picture is bigger than the screen and memory allows.
    uint8_t levels = 0;
    uint16_t *copy[2] = {nullptr, nullptr};
    uint32_t copyW[2] = {0, 0}, copyH[2] = {0, 0};
    uint8_t *gif = nullptr;  // an animated GIF's file, kept for LVGL's lv_gif
    size_t gifLen = 0;
    uint32_t decodeMs = 0;
};

// Starts decoding `path`. ESP_ERR_INVALID_STATE while another decode runs.
esp_err_t startDecode(const char *path);

enum class State : uint8_t { Idle, Busy, Done };
// Done: *out receives the picture (free it with freePicture) or nullptr with
// *error set to a sentence for the user. Then the service is Idle again.
State poll(Picture **out, const char **error);
void freePicture(Picture *p);

// The same from memory, blocking, on the caller's task (a worker at idle
// priority with 6 KB of stack: Books). Transparent parts over the grey
// `matte`; an animated GIF gives its first frame. Null: *error says why.
Picture *decode(const uint8_t *file, size_t len, uint8_t matte, const char **error);

// A buffer the PPA may write: PSRAM, cache-aligned address and size.
void *allocView(size_t bytes, size_t *allocated);
void freeView(void *p);

// Draws one view with the PPA: fills the view with `bg` (RGB565), then the
// crop of `pic` scaled and rotated as `b` says. Blocking; a few ms.
esp_err_t blit(const Picture &pic, const hb::image::Blit &b, void *view, uint32_t viewW, uint32_t viewH,
               size_t viewBytes, uint16_t bg);

// Map tiles (docs/apps/map.md R2): a 256 × 256 RGB565 buffer the JPEG
// hardware may write, and a blocking decode of one tile into it — on the
// caller's task (the map's tile worker), a few ms. The tile must be 256 × 256.
uint16_t *allocTile();
void freeTile(uint16_t *px);
esp_err_t decodeTile(const uint8_t *jpeg, size_t len, uint16_t *px);

// The largest free PSRAM block (bytes), for the decode plan.
uint64_t largestFree();

}  // namespace hb::imaging
