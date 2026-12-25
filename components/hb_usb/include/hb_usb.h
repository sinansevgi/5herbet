#pragma once

// hb_usb — a USB flash drive in the USB-A port (docs/apps/usb-drives.md). The
// port's only owner. One worker task mounts the drive, reads its folders and
// copies; every call here is a request or a copy of what it last found, so the
// UI never waits for a drive.

#include <cstddef>
#include <cstdint>

#include "hb_copy_plan.h"
#include "hb_store.h"

namespace hb::usb {

enum class Phase : uint8_t {
    Off,         // the port has no power
    Waiting,     // powered, nothing usable plugged in
    Reading,     // plugged in, being mounted
    Ready,
    Unreadable,  // no FAT file system on it
    NotDrive,    // it did not answer as a storage device
    Ejected,     // safe to remove; the port is off
    Failed,      // the USB host did not start
};

struct Status {
    Phase phase = Phase::Off;
    char name[48] = "";       // "SanDisk Ultra"
    uint64_t total = 0, free = 0;
    uint32_t change = 0;      // goes up whenever something here or in a folder changed

    bool copying = false;
    bool toCard = false;
    bool asking = false;      // a name is taken: answer()
    char item[128] = "";      // the file being copied, or asked about
    uint64_t done = 0, bytes = 0;
    uint32_t elapsedMs = 0;

    char said[160] = "";      // the last result, as a sentence
    uint32_t saidId = 0;      // goes up with each new one
};
Status status();

// Turns the port on (and starts the USB host the first time).
void powerOn();
// After a running copy: unmounts, then switches the port off.
void eject();

// The entries of a folder on the drive, if they have been read; otherwise
// false, and they are being read (status().change goes up when they are there).
// `failed`: the folder could not be read.
bool listing(const char *dir, hb::store::DirFn fn, void *ctx, bool *failed);

// Copies files and folders (absolute paths, all on one side) into `toDir` on
// the other side. False when a copy runs already.
bool copy(const hb::json::Vec<hb::copyplan::Text> &from, const char *toDir);
void stopCopy();
enum class Clash : uint8_t { Replace, KeepBoth, Skip };
void answer(Clash what, bool forAll);

// The device must not switch itself off now.
bool busy();

// Developer console: devices seen by the host, the power rails.
void logPort();

}  // namespace hb::usb
