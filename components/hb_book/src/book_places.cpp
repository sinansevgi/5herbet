#include "hb_book_places.h"

#include <cstdio>
#include <cstring>

namespace hb::book::places {

using namespace hb::json;

static cJSON *books(cJSON *root) { return cJSON_GetObjectItemCaseSensitive(root, "books"); }
static cJSON *marks(const cJSON *book)
{
    cJSON *m = cJSON_GetObjectItemCaseSensitive(book, "marks");
    return cJSON_IsArray(m) ? m : nullptr;
}

Doc adopt(Doc doc)
{
    if (doc && cJSON_IsObject(doc.get())) {
        if (schema(doc.get()) > kSchema) return nullptr;
    } else {
        doc.reset(cJSON_CreateObject());
        if (!doc) return nullptr;
    }
    setNum(doc.get(), "schema", kSchema);
    if (!cJSON_IsArray(books(doc.get()))) {
        remove(doc.get(), "books");
        cJSON_AddItemToObject(doc.get(), "books", cJSON_CreateArray());
    }
    return doc;
}

void keyOf(std::string_view id, std::string_view title, std::string_view file, char out[17])
{
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](std::string_view s) {
        for (const char c : s) h = (h ^ (unsigned char)c) * 1099511628211ull;
        h = (h ^ 0xFF) * 1099511628211ull;
    };
    if (id.empty() && title.empty()) {
        mix(file);
    } else {
        mix(id);
        mix(title);
    }
    snprintf(out, 17, "%08lx%08lx", (unsigned long)(h >> 32), (unsigned long)(h & 0xFFFFFFFFu));
}

cJSON *byKey(cJSON *root, const char *key)
{
    cJSON *b = nullptr;
    cJSON_ArrayForEach(b, books(root)) if (strcmp(str(b, "key", ""), key) == 0) return b;
    return nullptr;
}

cJSON *byFile(cJSON *root, const char *path, int64_t size)
{
    cJSON *b = nullptr;
    cJSON_ArrayForEach(b, books(root)) if (num(b, "size", -1) == size && strcmp(str(b, "file", ""), path) == 0) return b;
    return nullptr;
}

cJSON *put(cJSON *root, const char *key, const char *path, int64_t size, const char *title, const char *author)
{
    cJSON *b = byKey(root, key);
    if (!b) {
        cJSON *list = books(root);
        while (cJSON_GetArraySize(list) >= kMaxBooks) {
            int worst = -1, i = 0;
            bool worstMarked = false;
            int64_t worstRead = 0;
            const cJSON *x = nullptr;
            cJSON_ArrayForEach(x, list)
            {
                const bool marked = markCount(x) > 0;
                const int64_t r = readUtc(x);
                if (worst < 0 || (marked != worstMarked ? !marked : r < worstRead)) {
                    worst = i;
                    worstMarked = marked;
                    worstRead = r;
                }
                ++i;
            }
            cJSON_DeleteItemFromArray(list, worst);
        }
        b = cJSON_CreateObject();
        if (!b) return nullptr;
        setStr(b, "key", key);
        cJSON_AddItemToArray(list, b);
    }
    setStr(b, "file", path);
    setNum(b, "size", (double)size);
    setStr(b, "title", title);
    setStr(b, "author", author);
    return b;
}

static Place read(const cJSON *o)
{
    Place p;
    const int64_t c = num(o, "chapter", 0), off = num(o, "offset", 0), pm = num(o, "permille", 0);
    p.chapter = c < 0 || c > 100000 ? 0 : (int)c;
    p.offset = off < 0 || off > INT32_MAX ? 0 : (uint32_t)off;
    p.permille = pm < 0 ? 0 : pm > 1000 ? 1000 : (int)pm;
    return p;
}

static void write(cJSON *o, const Place &p)
{
    setNum(o, "chapter", p.chapter);
    setNum(o, "offset", p.offset);
    setNum(o, "permille", p.permille);
}

Place place(const cJSON *book) { return read(book); }
int64_t readUtc(const cJSON *book) { return num(book, "readUtc", 0); }

void setPlace(cJSON *book, const Place &p, int64_t nowUtc)
{
    write(book, p);
    if (nowUtc > 0) setNum(book, "readUtc", (double)nowUtc);
}

int markCount(const cJSON *book)
{
    const cJSON *m = marks(book);
    return m ? cJSON_GetArraySize(m) : 0;
}

bool markAt(const cJSON *book, int i, Place *p, const char **text)
{
    const cJSON *m = marks(book) ? cJSON_GetArrayItem(marks(book), i) : nullptr;
    if (!m) return false;
    *p = read(m);
    *text = str(m, "text", "");
    return true;
}

int markOn(const cJSON *book, int chapter, uint32_t from, uint32_t to)
{
    int i = 0;
    const cJSON *m = nullptr;
    cJSON_ArrayForEach(m, marks(book))
    {
        const Place p = read(m);
        if (p.chapter == chapter && p.offset >= from && p.offset < to) return i;
        ++i;
    }
    return -1;
}

bool addMark(cJSON *book, const Place &p, const char *text)
{
    cJSON *list = marks(book);
    if (!list) {
        remove(book, "marks");
        list = cJSON_AddArrayToObject(book, "marks");
    }
    if (!list || cJSON_GetArraySize(list) >= kMaxMarks) return false;
    cJSON *m = cJSON_CreateObject();
    if (!m) return false;
    write(m, p);
    setStr(m, "text", text);
    int at = 0;
    const cJSON *x = nullptr;
    cJSON_ArrayForEach(x, list)
    {
        const Place q = read(x);
        if (q.chapter > p.chapter || (q.chapter == p.chapter && q.offset > p.offset)) break;
        ++at;
    }
    cJSON_InsertItemInArray(list, at, m);
    return true;
}

void removeMark(cJSON *book, int i)
{
    if (marks(book)) cJSON_DeleteItemFromArray(marks(book), i);
}

}  // namespace hb::book::places
