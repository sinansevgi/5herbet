#pragma once

// hb_web — the web server, for one of two things at a time, started and stopped
// by the user: Web access (docs/apps/web.md), files in /sd/Home with the Tab5
// usable meanwhile; or Web desk (docs/apps/web-apps.md), whose page and
// requests hb_web_apps adds (hb_web_call.h). It writes
// files only through hb_store, keeps its code in NVS through hb_settings, and
// reads the address from hb_net.
//
// The server task exists only while it runs (an internal-SRAM purchase,
// PROJECT.md §4.3). Start and stop happen on the hb_alerts tick, so these
// functions only copy state or set a request: safe on the UI task.

#include <cstdint>

#include "hb_web_rules.h"

namespace hb::web {

enum class State : uint8_t {
    Stopped,
    Running,
    Failed,  // could not start: see lastError
};

enum class Mode : uint8_t { Files, Desk };

struct Status {
    Mode mode = Mode::Files;
    bool signedIn = false;      // a browser has entered the code since the start
    State state = State::Stopped;
    bool wanted = false;        // the user asked for it to run (start/stop pending until the tick)
    bool connected = false;     // Wi-Fi has an address
    char ip[16] = {};
    char code[kCodeLen + 1] = {};
    bool uploading = false;
    char file[64] = {};         // the upload's name (or the last one)
    uint64_t done = 0, total = 0;
    uint32_t kbps = 0;          // KB/s of the running or last upload
    char lastError[64] = {};
    char lastResult[96] = {};   // "gmapsupp.img: 496 MB in 412 s" ...
    uint32_t stackFree = 0;     // least headroom of the server task seen, bytes (0 = not measured)
};

// Registers the tick hook and loads (or makes) the code. After hb_settings,
// before the shell is used. Call once.
void init();

// Running in the other mode: it stops and starts again in this one.
void requestStart(Mode m = Mode::Files);
void requestStop();
Status status();
// A new code, saved in NVS; browsers signed in must enter it (their token is
// renewed too).
void newCode();

// Web desk was asked for and not stopped (starting counts).
bool deskWanted();

// "WEB" while the server runs, else nullptr (the status line).
const char *statusMark();

}  // namespace hb::web
