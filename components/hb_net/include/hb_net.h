#pragma once

// hb_net — the network machine service (PROJECT.md §4.1, §4.3): Wi-Fi through
// the C6 (esp-hosted), the saved-network list, auto-join and SNTP. Everything
// runs on one worker task; these functions only copy state or queue a
// request, so they are safe on the UI task.
//
// No network is a normal state (PROJECT.md §1.6): a C6 that never answers is
// State::NoChip, not a reboot (DECISIONS 2026-10-17).

#include <cstdint>

namespace hb::net {

enum class State : uint8_t {
    Off,         // Wi-Fi switched off by the user
    NoChip,      // the C6 does not answer; retried every minute
    Starting,    // waiting for the C6, bringing Wi-Fi up
    Idle,        // up, not connected (no saved network in range, or waiting to retry)
    Connecting,  // joining a network
    Connected,   // has an IP address
    Hotspot,     // the Tab5's own network is up instead (setHotspot)
};

const char *stateName(State s);

enum class ListState : uint8_t {
    NoCard,       // no SD card: only the last connected network (NVS) is known
    Ok,           // /sd/5herbet/net/wifi.json loaded (or absent: empty)
    Quarantined,  // it was malformed: kept as .bad-<utc>, started empty
    Refused,      // written by newer firmware: used read-only, never rewritten
};

struct Status {
    State state = State::Starting;
    ListState list = ListState::NoCard;
    char ssid[33] = {};        // connected or connecting network
    char ip[16] = {};          // when connected
    int rssi = 0;              // dBm, when connected
    char chip[24] = {};        // C6 esp-hosted version, e.g. "2.12.6"
    char lastError[48] = {};   // the last failure, for the Wi-Fi page ("" = none)
    char hotspotPassword[16] = {};  // while State::Hotspot; ssid and ip are its own
    int saved = 0;             // networks in the saved list
    bool scanning = false;
    bool ntpSynced = false;    // SNTP has delivered a time this boot
};

struct ScanEntry {
    char ssid[33];
    int8_t rssi;
    bool secured;
    bool saved;
};

// Starts the worker (after the shell is up, PROJECT.md §4.4 step 9). Reads
// the Wi-Fi switch and antenna from settings. Call once.
void start();

Status status();
// The last scan, strongest first. Returns the number copied.
int scanResults(ScanEntry *out, int max);
// SSIDs of the saved networks, most recent first.
int savedSsids(char (*out)[33], int max);

void requestScan();
void requestJoin(const char *ssid, const char *password);  // remembered once it connects
void requestJoinSaved(const char *ssid);  // with the password already saved for it
void requestForget(const char *ssid);
void requestSyncTime();                                     // SNTP now, if connected
void setEnabled(bool on);                                   // saved in settings
// The Tab5's own network (WPA2) instead of joining one, whatever the Wi-Fi
// switch says; off: back to what it says. For Web desk, not saved.
void setHotspot(bool on);
void setExternalAntenna(bool external);                     // saved in settings

// Called on the worker task after every state change. At most four.
using Listener = void (*)();
void onChange(Listener fn);

// Where SNTP times go (LESSONS H45: services reach domains through hooks).
// Called on the worker task. main wires it to hb::time::clockSet(Ntp, …).
using TimeHook = void (*)(int64_t utc);
void setTimeHook(TimeHook fn);

}  // namespace hb::net
