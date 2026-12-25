#pragma once

// The saved Wi-Fi networks (DECISIONS 2026-10-17): every one in
// /sd/5herbet/net/wifi.json, which people may edit on a PC:
//
//   {
//     "schema": 1,
//     "networks": [ { "ssid": "Home", "password": "..." }, ... ]
//   }
//
// Most recently joined first. Pure: no ESP-IDF beyond cJSON.

#include <cstddef>
#include <cstdint>

#include "hb_json.h"

namespace hb::net {

constexpr int kWifiSchema = 1;
constexpr int kMaxNetworks = 16;

struct Network {
    char ssid[33];      // 802.11: up to 32 bytes
    char password[65];  // WPA2: 8–63 characters, or a 64-hex PSK; "" = open
};

struct WifiList {
    Network nets[kMaxNetworks];
    int count = 0;
};

enum class Load : uint8_t {
    Ok,
    Malformed,    // not JSON, or not the shape above: quarantine, start empty
    NewerSchema,  // written by newer firmware: refuse, leave the file alone
};

// Entries with an empty or over-long SSID or an over-long password are
// skipped (logged by the caller via `skipped`); duplicates keep the first.
Load parseWifiList(const char *text, size_t len, WifiList *out, int *skipped);
hb::json::Text serialiseWifiList(const WifiList &list);

// Join succeeded: insert or update, move to the front. False if it does not
// fit (bad lengths); a full list drops its oldest entry.
bool rememberNetwork(WifiList &list, const char *ssid, const char *password);
bool forgetNetwork(WifiList &list, const char *ssid);
int findNetwork(const WifiList &list, const char *ssid);  // -1 if absent

struct Seen {
    const char *ssid;
    int rssi;  // dBm
};
// The saved network to join from a scan: the strongest one we know; ties go
// to the more recently joined. -1 when none is in range.
int pickNetwork(const WifiList &list, const Seen *seen, int n);

}  // namespace hb::net
