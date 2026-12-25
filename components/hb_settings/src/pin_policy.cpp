// Pure: no ESP-IDF, no LVGL (tests/ compiles this file on the host).

#include "hb_pin_policy.h"

namespace hb::pin {

bool valid(const char *pin)
{
    if (pin == nullptr) return false;
    int n = 0;
    for (const char *p = pin; *p != '\0'; ++p, ++n) {
        if (*p < '0' || *p > '9' || n >= kMaxDigits) return false;
    }
    return n >= kMinDigits;
}

void Attempts::failed(int64_t nowMs)
{
    if (++failures_ >= kFailuresBeforeWait) {
        lockedUntilMs_ = nowMs + kWaitMs;
        failures_ = 0;
    }
}

}  // namespace hb::pin
