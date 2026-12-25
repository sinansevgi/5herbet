#pragma once

// hb_json — a thin RAII layer over ESP-IDF's cJSON (DECISIONS 2026-10-17).
// Pure: no ESP-IDF beyond cJSON itself (tests/ compiles IDF's cJSON.c).
// Memory comes from cJSON's hooks; on the device initPsram() points them at
// PSRAM once at boot, before any parse.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <vector>

#include "cJSON.h"

namespace hb::json {

struct Deleter {
    void operator()(cJSON *p) const { cJSON_Delete(p); }
};
using Doc = std::unique_ptr<cJSON, Deleter>;

struct TextDeleter {
    void operator()(char *p) const { cJSON_free(p); }
};
using Text = std::unique_ptr<char, TextDeleter>;

// Null on malformed input. `len` need not include a terminator.
Doc parse(const char *text, size_t len);
// Pretty-printed (files are for people too, PROJECT.md §1.5). Null on OOM.
Text print(const cJSON *node);

// Typed getters: the default when the key is missing or the wrong type.
const char *str(const cJSON *obj, const char *key, const char *def);
int64_t num(const cJSON *obj, const char *key, int64_t def);
const cJSON *array(const cJSON *obj, const char *key);  // null if not an array

// Writers: replace the key's value, or add it. A null `value` removes the key.
void setStr(cJSON *obj, const char *key, const char *value);
void setNum(cJSON *obj, const char *key, double value);
void setBool(cJSON *obj, const char *key, bool value);
void remove(cJSON *obj, const char *key);

// Containers whose memory comes from cJSON's hooks — PSRAM on the device
// (LESSONS E27: anything that scales with the user's data). Out of memory
// aborts: there is no recovering from a failed allocation inside a vector.
template <typename T>
struct Allocator {
    using value_type = T;
    Allocator() = default;
    template <typename U>
    Allocator(const Allocator<U> &) {}
    T *allocate(size_t n)
    {
        void *p = cJSON_malloc(n * sizeof(T));
        if (p == nullptr) abort();
        return static_cast<T *>(p);
    }
    void deallocate(T *p, size_t) { cJSON_free(p); }
    template <typename U>
    bool operator==(const Allocator<U> &) const { return true; }
};
template <typename T>
using Vec = std::vector<T, Allocator<T>>;

// Every file's "schema" integer (PROJECT.md §7); -1 if missing.
inline int64_t schema(const cJSON *root) { return num(root, "schema", -1); }

// Device only (src/json_psram.cpp): cJSON allocates from PSRAM.
void initPsram();

}  // namespace hb::json
