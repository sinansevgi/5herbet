// Files attached to an Agenda item (hb_attach.h). Pure.

#include "hb_attach.h"

#include <cstring>

namespace hb::time {

namespace {

const cJSON *filesOf(const cJSON *node)
{
    const cJSON *f = node ? cJSON_GetObjectItemCaseSensitive(node, "files") : nullptr;
    return cJSON_IsArray(f) ? f : nullptr;
}

}  // namespace

int fileCount(const cJSON *node)
{
    int n = 0;
    const cJSON *f = filesOf(node);
    for (const cJSON *it = f ? f->child : nullptr; it; it = it->next)
        if (cJSON_IsString(it)) ++n;
    return n;
}

const char *fileAt(const cJSON *node, int i)
{
    const cJSON *f = filesOf(node);
    for (const cJSON *it = f ? f->child : nullptr; it; it = it->next)
        if (cJSON_IsString(it) && i-- == 0) return it->valuestring;
    return nullptr;
}

bool attachFile(cJSON *node, const char *path)
{
    if (!node || !path || path[0] == '\0' || strlen(path) > (size_t)kMaxFilePath) return false;
    cJSON *f = cJSON_GetObjectItemCaseSensitive(node, "files");
    if (f && !cJSON_IsArray(f)) return false;  // someone else's field: left alone
    for (const cJSON *it = f ? f->child : nullptr; it; it = it->next)
        if (cJSON_IsString(it) && strcmp(it->valuestring, path) == 0) return true;
    if (fileCount(node) >= kMaxFiles) return false;
    if (!f) {
        f = cJSON_AddArrayToObject(node, "files");
        if (!f) return false;
    }
    cJSON *s = cJSON_CreateString(path);
    if (!s) return false;
    if (!cJSON_AddItemToArray(f, s)) {
        cJSON_Delete(s);
        return false;
    }
    return true;
}

bool detachFile(cJSON *node, const char *path)
{
    cJSON *f = node ? cJSON_GetObjectItemCaseSensitive(node, "files") : nullptr;
    if (!cJSON_IsArray(f) || !path) return false;
    bool found = false;
    for (cJSON *it = f->child; it;) {
        cJSON *next = it->next;
        if (cJSON_IsString(it) && strcmp(it->valuestring, path) == 0) {
            cJSON_Delete(cJSON_DetachItemViaPointer(f, it));
            found = true;
        }
        it = next;
    }
    if (f->child == nullptr) cJSON_DeleteItemFromObjectCaseSensitive(node, "files");
    return found;
}

}  // namespace hb::time
