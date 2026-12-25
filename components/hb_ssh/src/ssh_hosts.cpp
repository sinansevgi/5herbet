// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_ssh_hosts.h"

#include <cstdio>
#include <cstring>

namespace hb::ssh {

static bool plain(const char *s)  // no spaces or control characters
{
    for (; *s; ++s)
        if ((unsigned char)*s <= ' ' || *s == 127) return false;
    return true;
}

const char *problem(const Host &h)
{
    if (h.name[0] == 0) return "Give it a name";
    if (h.address[0] == 0 || !plain(h.address) || strchr(h.address, '@') != nullptr) return "The address is a name or numbers: 192.168.1.5";
    if (h.user[0] == 0 || !plain(h.user)) return "The user is the name you log in with there";
    if (h.port == 0) return "The port is 1 to 65535 (usually 22)";
    return nullptr;
}

bool parseAddress(std::string_view t, Host *h)
{
    const size_t at = t.rfind('@');
    if (at != std::string_view::npos) {
        if (at == 0 || at >= sizeof h->user) return false;
        snprintf(h->user, sizeof h->user, "%.*s", (int)at, t.data());
        t.remove_prefix(at + 1);
    }
    // One ':' is a port; more are an IPv6 address.
    const size_t colon = t.find(':');
    if (colon != std::string_view::npos && t.rfind(':') == colon) {
        unsigned port = 0;
        for (const char c : t.substr(colon + 1)) {
            if (c < '0' || c > '9' || port > 65535) return false;
            port = port * 10 + (unsigned)(c - '0');
        }
        if (port == 0 || port > 65535) return false;
        h->port = (uint16_t)port;
        t = t.substr(0, colon);
    }
    if (t.empty() || t.size() >= sizeof h->address) return false;
    snprintf(h->address, sizeof h->address, "%.*s", (int)t.size(), t.data());
    return true;
}

hb::json::Text encode(const Hosts &hosts)
{
    hb::json::Doc doc(cJSON_CreateObject());
    if (!doc) return nullptr;
    hb::json::setNum(doc.get(), "schema", kHostsSchema);
    cJSON *list = cJSON_AddArrayToObject(doc.get(), "hosts");
    for (const Host &h : hosts) {
        cJSON *o = cJSON_CreateObject();
        hb::json::setStr(o, "name", h.name);
        hb::json::setStr(o, "address", h.address);
        hb::json::setNum(o, "port", h.port);
        hb::json::setStr(o, "user", h.user);
        hb::json::setBool(o, "key", h.useKey);
        if (h.password[0]) hb::json::setStr(o, "password", h.password);
        if (h.known[0]) hb::json::setStr(o, "known", h.known);
        if (h.last) hb::json::setNum(o, "last", (double)h.last);
        cJSON_AddItemToArray(list, o);
    }
    return hb::json::print(doc.get());
}

bool decode(std::string_view json, Hosts *out)
{
    out->clear();
    const hb::json::Doc doc = hb::json::parse(json.data(), json.size());
    if (!doc || hb::json::schema(doc.get()) != kHostsSchema) return false;
    const cJSON *o = nullptr;
    cJSON_ArrayForEach(o, hb::json::array(doc.get(), "hosts"))
    {
        Host h;
        auto text = [&](const char *key, char *to, size_t n) { snprintf(to, n, "%s", hb::json::str(o, key, "")); };
        text("name", h.name, sizeof h.name);
        text("address", h.address, sizeof h.address);
        text("user", h.user, sizeof h.user);
        text("password", h.password, sizeof h.password);
        text("known", h.known, sizeof h.known);
        const int64_t port = hb::json::num(o, "port", 22);
        h.port = port > 0 && port <= 65535 ? (uint16_t)port : 22;
        h.useKey = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "key"));
        h.last = hb::json::num(o, "last", 0);
        if (problem(h) == nullptr && out->size() < (size_t)kMaxHosts) out->push_back(h);
    }
    return true;
}

KeyCheck checkKey(const Host &h, const char *fingerprint)
{
    if (h.known[0] == 0) return KeyCheck::New;
    return strcmp(h.known, fingerprint) == 0 ? KeyCheck::Same : KeyCheck::Changed;
}

}  // namespace hb::ssh
