// Pure: no ESP-IDF beyond cJSON (tests/ compiles this file on the host).

#include "hb_json.h"

namespace hb::json {

Doc parse(const char *text, size_t len)
{
    if (text == nullptr) return Doc();
    return Doc(cJSON_ParseWithLength(text, len));
}

Text print(const cJSON *node) { return Text(cJSON_Print(node)); }

const char *str(const cJSON *obj, const char *key, const char *def)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : def;
}

int64_t num(const cJSON *obj, const char *key, int64_t def)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(v) ? static_cast<int64_t>(v->valuedouble) : def;
}

const cJSON *array(const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsArray(v) ? v : nullptr;
}

void remove(cJSON *obj, const char *key) { cJSON_DeleteItemFromObjectCaseSensitive(obj, key); }

static void put(cJSON *obj, const char *key, cJSON *item)
{
    if (item == nullptr) return;
    if (cJSON_GetObjectItemCaseSensitive(obj, key) != nullptr)
        cJSON_ReplaceItemInObjectCaseSensitive(obj, key, item);
    else
        cJSON_AddItemToObject(obj, key, item);
}

void setStr(cJSON *obj, const char *key, const char *value)
{
    if (value == nullptr) {
        remove(obj, key);
        return;
    }
    put(obj, key, cJSON_CreateString(value));
}

void setNum(cJSON *obj, const char *key, double value) { put(obj, key, cJSON_CreateNumber(value)); }
void setBool(cJSON *obj, const char *key, bool value) { put(obj, key, cJSON_CreateBool(value)); }

}  // namespace hb::json
