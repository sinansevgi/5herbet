#pragma once

// Routes other components add to hb_web (docs/apps/web-apps.md §2). hb_web has
// checked the sign-in, the mode, the change header and the body's size before
// a handler runs, so no route can skip them. Handlers run on the server task.

#include <cstddef>
#include <cstdint>

struct httpd_req;

namespace hb::web {

class Call {
public:
    // A decoded query value. False when absent, malformed or too long.
    bool arg(const char *key, char *out, size_t outLen);
    // The body, NUL-terminated (empty for a GET; null for a streamed route).
    const char *body = nullptr;
    size_t length = 0;

    void json(const char *text, size_t len);
    void ok() { json("{\"ok\":true}", 11); }
    // A sentence the page shows as it is.
    void error(const char *status, const char *message);

    // An answer in pieces: type first, then pieces, then end().
    void begin(const char *type, const char *fileName = nullptr);
    bool send(const void *data, size_t len);  // false: the browser has gone, or Stop
    void end();

    // A streamed route reads its body itself. The bytes read, 0 at the end,
    // -1 when it broke, or Stop was pressed.
    int receive(void *buf, size_t len);

    // hb_web's own.
    httpd_req *req = nullptr;
    size_t left = 0;
    bool failed = false;
};

enum class Method : uint8_t { Get, Post, Put };
using Handler = void (*)(Call &c);

// Before the server first starts; `uri` stays the caller's. `streamed`: the
// body is not read first. At most kMaxRoutes. Answered in Web desk only.
constexpr int kMaxRoutes = 16;
constexpr size_t kMaxBody = 256 * 1024;
bool addRoute(const char *uri, Method m, Handler fn, bool streamed = false);

// Web desk's page: gzip-compressed HTML, in flash.
void setDeskPage(const uint8_t *gz, size_t len);

}  // namespace hb::web
