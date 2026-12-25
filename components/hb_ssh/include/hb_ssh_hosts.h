#pragma once

// The saved SSH hosts and the host-key rule (docs/apps/ssh.md §6, R5). Pure.

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "hb_json.h"

namespace hb::ssh {

constexpr int kMaxHosts = 16;
constexpr int kHostsSchema = 1;

struct Host {
    char name[32] = "";
    char address[64] = "";
    uint16_t port = 22;
    char user[32] = "";
    bool useKey = true;       // the Tab5's key; else a password
    char password[64] = "";   // only when the user chose to keep it
    char known[64] = "";      // the host key trusted: "SHA256:..."; empty: not seen yet
    int64_t last = 0;         // last login, UTC
};
using Hosts = hb::json::Vec<Host>;

// What is wrong with it, as a sentence; null when it can be saved.
const char *problem(const Host &h);
// "admin@192.168.1.5:2222" (user and port optional) into the fields.
bool parseAddress(std::string_view text, Host *h);

hb::json::Text encode(const Hosts &hosts);
bool decode(std::string_view json, Hosts *out);  // false: damaged, `out` empty

enum class KeyCheck : uint8_t { New, Same, Changed };
KeyCheck checkKey(const Host &h, const char *fingerprint);

}  // namespace hb::ssh
