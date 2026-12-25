#pragma once

// The screen-lock PIN rules (DECISIONS 2026-10-16: optional, off by default,
// no encryption — it deters casual use only). Pure: tests/ runs it on the host.

#include <cstdint>

namespace hb::pin {

constexpr int kMinDigits = 4;
constexpr int kMaxDigits = 8;
constexpr int kFailuresBeforeWait = 3;
constexpr int64_t kWaitMs = 30000;

// 4–8 ASCII digits, nothing else.
bool valid(const char *pin);

// Wrong-PIN pacing: after three failures, nothing may be tried for 30 s; then
// the count starts again. No wipe and no permanent lock-out (system.md).
class Attempts {
public:
    bool canTry(int64_t nowMs) const { return nowMs >= lockedUntilMs_; }
    int64_t waitLeftMs(int64_t nowMs) const { return canTry(nowMs) ? 0 : lockedUntilMs_ - nowMs; }
    void failed(int64_t nowMs);
    void succeeded() { failures_ = 0; lockedUntilMs_ = 0; }
    int failures() const { return failures_; }

private:
    int failures_ = 0;
    int64_t lockedUntilMs_ = 0;
};

}  // namespace hb::pin
