#pragma once

// hb_web_apps — Web desk (docs/apps/web-apps.md): the page and its requests,
// answered from the stores. hb_web serves them, only in that mode.

namespace hb::webapps {

// Adds the page and its routes to hb_web. Once, at boot.
void init();

// Puts a restored backup in place (R8). At boot, after the card is mounted and
// before anything reads it.
void finishRestore();

}  // namespace hb::webapps
