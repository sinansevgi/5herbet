// Pure: no ESP-IDF beyond cJSON (tests/ compiles this file on the host).

#include <cstring>

#include "hb_wifi_list.h"

namespace hb::net {

static bool fits(const char *ssid, const char *password)
{
    const size_t s = ssid ? strlen(ssid) : 0, p = password ? strlen(password) : 0;
    return s >= 1 && s <= 32 && p <= 64;
}

int findNetwork(const WifiList &list, const char *ssid)
{
    for (int i = 0; i < list.count; ++i)
        if (strcmp(list.nets[i].ssid, ssid) == 0) return i;
    return -1;
}

static void put(Network &n, const char *ssid, const char *password)
{
    strncpy(n.ssid, ssid, sizeof(n.ssid) - 1);
    n.ssid[sizeof(n.ssid) - 1] = '\0';
    strncpy(n.password, password, sizeof(n.password) - 1);
    n.password[sizeof(n.password) - 1] = '\0';
}

Load parseWifiList(const char *text, size_t len, WifiList *out, int *skipped)
{
    out->count = 0;
    *skipped = 0;
    hb::json::Doc doc = hb::json::parse(text, len);
    if (!doc || !cJSON_IsObject(doc.get())) return Load::Malformed;
    const int64_t schema = hb::json::schema(doc.get());
    if (schema > kWifiSchema) return Load::NewerSchema;
    if (schema < 1) return Load::Malformed;
    const cJSON *nets = hb::json::array(doc.get(), "networks");
    if (nets == nullptr) return Load::Malformed;
    const cJSON *e = nullptr;
    cJSON_ArrayForEach(e, nets)
    {
        const char *ssid = hb::json::str(e, "ssid", nullptr);
        const char *pass = hb::json::str(e, "password", "");
        if (!fits(ssid, pass) || findNetwork(*out, ssid) >= 0 || out->count == kMaxNetworks) {
            ++*skipped;
            continue;
        }
        put(out->nets[out->count++], ssid, pass);
    }
    return Load::Ok;
}

hb::json::Text serialiseWifiList(const WifiList &list)
{
    hb::json::Doc doc(cJSON_CreateObject());
    if (!doc) return hb::json::Text();
    cJSON_AddNumberToObject(doc.get(), "schema", kWifiSchema);
    cJSON *nets = cJSON_AddArrayToObject(doc.get(), "networks");
    if (nets == nullptr) return hb::json::Text();
    for (int i = 0; i < list.count; ++i) {
        cJSON *n = cJSON_CreateObject();
        if (n == nullptr) return hb::json::Text();
        cJSON_AddItemToArray(nets, n);
        if (!cJSON_AddStringToObject(n, "ssid", list.nets[i].ssid) ||
            !cJSON_AddStringToObject(n, "password", list.nets[i].password))
            return hb::json::Text();
    }
    return hb::json::print(doc.get());
}

bool rememberNetwork(WifiList &list, const char *ssid, const char *password)
{
    if (!fits(ssid, password)) return false;
    int i = findNetwork(list, ssid);
    if (i < 0) i = list.count < kMaxNetworks ? list.count++ : kMaxNetworks - 1;  // full: drop the oldest
    for (; i > 0; --i) list.nets[i] = list.nets[i - 1];
    put(list.nets[0], ssid, password);
    return true;
}

bool forgetNetwork(WifiList &list, const char *ssid)
{
    const int i = findNetwork(list, ssid);
    if (i < 0) return false;
    for (int j = i; j + 1 < list.count; ++j) list.nets[j] = list.nets[j + 1];
    --list.count;
    return true;
}

int pickNetwork(const WifiList &list, const Seen *seen, int n)
{
    int best = -1, bestRssi = -1000;
    for (int k = 0; k < n; ++k) {
        const int i = findNetwork(list, seen[k].ssid);
        if (i < 0) continue;
        if (seen[k].rssi > bestRssi || (seen[k].rssi == bestRssi && i < best)) {
            best = i;
            bestRssi = seen[k].rssi;
        }
    }
    return best;
}

}  // namespace hb::net
