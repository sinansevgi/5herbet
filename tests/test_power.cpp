#include "harness.h"
#include "hb_power_plan.h"
#include "hb_unlock.h"

using namespace hb::time;
using hb::input::UnlockSeq;
using Step = hb::input::UnlockSeq::Step;
using hb::keymap::kAlt;
using hb::keymap::kCtrl;

static constexpr int64_t kNow = 1794300000;  // 2026-11-10 ..., on a minute boundary + 0
static_assert(kNow % 60 == 0);

TEST(wake_is_the_minute_that_starts_45s_before_due)
{
    // Due on the hour, two hours ahead: the minute before.
    const int64_t due = kNow + 7200;
    CHECK_EQ(rtcWakeFor(kNow, due), due - 60);
    // Due at :30 past a minute: 45 s earlier is still in the previous minute.
    CHECK_EQ(rtcWakeFor(kNow, due + 30), due - 60);
    // Due at :50: 45 s earlier is :05 of the same minute.
    CHECK_EQ(rtcWakeFor(kNow, due + 50), due);
    CHECK_EQ(rtcWakeFor(kNow, due) % 60, (int64_t)0);
}

TEST(wake_none_without_a_reminder_or_when_too_close)
{
    CHECK_EQ(rtcWakeFor(kNow, 0), (int64_t)0);
    CHECK_EQ(rtcWakeFor(kNow, kNow - 10), (int64_t)0);   // already past
    CHECK_EQ(rtcWakeFor(kNow, kNow + 60, true), (int64_t)0);  // alarm minute would be now
    CHECK_EQ(rtcWakeFor(kNow + 40, kNow + 120, true), (int64_t)0);  // alarm 20 s away: too close
    CHECK_EQ(rtcWakeFor(kNow, kNow + 120, true), kNow + 60);  // a full minute away: armed for a power-off
    CHECK_EQ(rtcWakeFor(kNow, kNow + 120), (int64_t)0);  // but not while the device is on
}

// The alarm restarts a Tab5 that is on: it never fires while ticks come.
TEST(wake_stands_down_before_it_fires_on_a_running_device)
{
    const int64_t due = kNow + 600, alarm = due - 60;
    CHECK_EQ(rtcWakeFor(kNow, due), alarm);
    CHECK_EQ(rtcWakeFor(alarm - kWakeStandDownS, due), alarm);
    CHECK_EQ(rtcWakeFor(alarm - kWakeStandDownS + 1, due), (int64_t)0);
    CHECK_EQ(rtcWakeFor(alarm, due), (int64_t)0);
    CHECK_EQ(rtcWakeFor(due, due), (int64_t)0);
    // Ticks 30 s apart, one of them missed, wherever they fall: taken back in time.
    for (int64_t off = 0; off < 30; ++off) {
        bool back = false;
        for (int64_t t = alarm - 300 + off; t < alarm; t += 60) back = rtcWakeFor(t, due) == 0;
        CHECK(back);
    }
    // Powered off that late, it is armed after all.
    CHECK_EQ(rtcWakeFor(alarm - kWakeStandDownS + 1, due, true), alarm);
    CHECK_EQ(rtcWakeFor(alarm - kWakeMinAheadS, due, true), alarm);
    CHECK_EQ(rtcWakeFor(alarm - kWakeMinAheadS + 1, due, true), (int64_t)0);
}

TEST(wake_far_reminder_gets_a_rearm_wake_inside_the_month)
{
    const int64_t due = kNow + 60LL * 86400;
    const int64_t a = rtcWakeFor(kNow, due);
    CHECK(a > kNow);
    CHECK(a <= kNow + kWakeMaxAheadS);
    CHECK(a > kNow + kWakeMaxAheadS - 86400);
    CHECK_EQ(a, rtcWakeFor(kNow + 3600, due));  // steady from one tick to the next
    CHECK_EQ(a % 60, (int64_t)0);
    // From that wake the same reminder is planned again, later.
    CHECK(rtcWakeFor(a, due) > a);
}

TEST(lock_off_setting_to_seconds)
{
    CHECK_EQ(lockOffSeconds(0), -1);
    CHECK_EQ(lockOffSeconds(1), 0);
    CHECK_EQ(lockOffSeconds(2), 300);
    CHECK_EQ(lockOffSeconds(3), 1800);
    CHECK_EQ(lockOffSeconds(4), 7200);
    CHECK_EQ(lockOffSeconds(99), -1);
}

TEST(power_off_only_when_locked_long_enough)
{
    OffInputs in;
    in.now = kNow;
    in.setting = 2;
    in.clockTrusted = true;
    in.lockedForS = -1;
    CHECK(!shouldPowerOff(in));  // not locked
    in.lockedForS = 299;
    CHECK(!shouldPowerOff(in));
    in.lockedForS = 300;
    CHECK(shouldPowerOff(in));
    in.setting = 0;
    CHECK(!shouldPowerOff(in));  // never
    in.setting = 1;
    in.lockedForS = 0;
    CHECK(shouldPowerOff(in));  // at once
}

TEST(power_off_waits_for_work_and_for_a_near_reminder)
{
    OffInputs in;
    in.now = kNow;
    in.setting = 1;
    in.lockedForS = 10;
    in.clockTrusted = true;
    in.busy = true;
    CHECK(!shouldPowerOff(in));  // ringing or recording
    in.busy = false;
    in.nextDue = kNow + 45;  // the RTC just switched the device on for this
    CHECK(!shouldPowerOff(in));
    in.nextDue = kNow + kStayOnBeforeDueS;
    CHECK(shouldPowerOff(in));
    // What keeps the device on can always be armed once it may go off.
    CHECK(rtcWakeFor(in.now, in.nextDue, true) != 0);
    // Untrusted clock: nothing will ring, nothing is waited for.
    in.nextDue = kNow + 45;
    in.clockTrusted = false;
    CHECK(shouldPowerOff(in));
}

TEST(unlock_ctrl_u_twice_within_a_second)
{
    UnlockSeq s;
    CHECK(s.press('u', kCtrl, 1000) == Step::First);
    s.release();
    CHECK(s.press('u', kCtrl, 1900) == Step::Unlock);
    // Used up: the next one starts over.
    s.release();
    CHECK(s.press('u', kCtrl, 2000) == Step::First);
}

TEST(unlock_too_slow_starts_over)
{
    UnlockSeq s;
    CHECK(s.press('u', kCtrl, 1000) == Step::First);
    s.release();
    CHECK(s.press('u', kCtrl, 2001) == Step::First);
    s.release();
    CHECK(s.press('U', kCtrl, 2500) == Step::Unlock);  // Caps Lock on
}

TEST(unlock_ignores_everything_else)
{
    UnlockSeq s;
    CHECK(s.press('u', 0, 0) == Step::Ignored);              // a plain u
    CHECK(s.press('u', kCtrl | kAlt, 0) == Step::Ignored);
    CHECK(s.press('l', kCtrl, 0) == Step::Ignored);
    // Another key between the two presses breaks the sequence.
    CHECK(s.press('u', kCtrl, 100) == Step::First);
    s.release();
    CHECK(s.press('x', 0, 200) == Step::Ignored);
    s.release();
    CHECK(s.press('u', kCtrl, 300) == Step::First);
}

TEST(unlock_a_held_key_is_one_press)
{
    UnlockSeq s;
    CHECK(s.press('u', kCtrl, 100) == Step::First);
    CHECK(s.press('u', kCtrl, 200) == Step::Ignored);  // repeat, no release between
    CHECK(s.press('u', kCtrl, 300) == Step::Ignored);
    s.release();
    CHECK(s.press('u', kCtrl, 400) == Step::Unlock);
}

TEST(unlock_tick_wraparound)
{
    UnlockSeq s;
    CHECK(s.press('u', kCtrl, 0xFFFFFF00u) == Step::First);
    s.release();
    CHECK(s.press('u', kCtrl, 0x00000100u) == Step::Unlock);  // 512 ms later, across the wrap
}
