#pragma once

// The bag lock's unlock sequence (docs/apps/system.md "Bag lock"): Ctrl+U
// pressed twice within a second, with a release between and no other key.
// Pure and header-only (host-tested): time comes in as an argument.

#include <cstdint>

#include "hb_keymap.h"

namespace hb::input {

class UnlockSeq {
public:
    static constexpr uint32_t kWindowMs = 1000;
    enum class Step : uint8_t {
        Ignored,  // any other key: nothing happens, the sequence starts over
        First,    // the first Ctrl+U: show the hint
        Unlock,   // the second, in time
    };

    Step press(uint32_t code, uint8_t mods, uint32_t nowMs)
    {
        const bool isU = (code == 'u' || code == 'U') && (mods & hb::keymap::kCtrl) != 0 &&
                         (mods & hb::keymap::kAlt) == 0;
        if (!isU) {
            armed_ = false;
            return Step::Ignored;
        }
        if (armed_ && released_ && nowMs - at_ <= kWindowMs) {
            armed_ = false;
            return Step::Unlock;
        }
        if (armed_ && !released_) return Step::Ignored;  // still held: a repeat, not a second press
        armed_ = true;
        released_ = false;
        at_ = nowMs;
        return Step::First;
    }
    // Any key release (the keyboard reports releases without saying which key).
    void release() { released_ = true; }
    void reset() { armed_ = false; }

private:
    bool armed_ = false, released_ = false;
    uint32_t at_ = 0;
};

}  // namespace hb::input
