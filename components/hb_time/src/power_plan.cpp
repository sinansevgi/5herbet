// Pure: no ESP-IDF (tests/ compiles this file on the host).

#include "hb_power_plan.h"

namespace hb::time {

int64_t rtcWakeFor(int64_t now, int64_t due, bool goingOff)
{
    if (due <= 0 || now <= 0) return 0;
    int64_t target = due - kWakeLeadS;
    // Too far for the alarm to name: a wake at the horizon, on a whole day so
    // the plan does not move with every tick. The device re-plans from there.
    if (target > now + kWakeMaxAheadS) target = (now + kWakeMaxAheadS) / 86400 * 86400;
    const int64_t alarm = target - target % 60;  // the alarm fires as its minute begins
    if (alarm < now + (goingOff ? kWakeMinAheadS : kWakeStandDownS)) return 0;
    return alarm;
}

int32_t lockOffSeconds(int32_t setting)
{
    switch (setting) {
    case 1: return 0;
    case 2: return 5 * 60;
    case 3: return 30 * 60;
    case 4: return 2 * 3600;
    default: return -1;
    }
}

bool shouldPowerOff(const OffInputs &in)
{
    const int32_t after = lockOffSeconds(in.setting);
    if (after < 0 || in.lockedForS < 0 || in.lockedForS < after || in.busy) return false;
    // A reminder about to ring: stay on for it. (On an untrusted clock
    // nothing rings, so nothing is waited for.)
    if (in.clockTrusted && in.nextDue > 0 && in.nextDue - in.now < kStayOnBeforeDueS) return false;
    return true;
}

}  // namespace hb::time
