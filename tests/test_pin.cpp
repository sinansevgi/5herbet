#include "harness.h"
#include "hb_pin_policy.h"

using namespace hb::pin;

TEST(pin_valid)
{
    CHECK(valid("1234"));
    CHECK(valid("12345678"));
    CHECK(!valid("123"));        // too short
    CHECK(!valid("123456789"));  // too long
    CHECK(!valid("12a4"));
    CHECK(!valid(" 1234"));
    CHECK(!valid(""));
    CHECK(!valid(nullptr));
}

TEST(pin_three_failures_wait_30s_then_reset)
{
    Attempts a;
    CHECK(a.canTry(0));
    a.failed(1000);
    a.failed(2000);
    CHECK(a.canTry(2000));  // two wrong: still free to try
    a.failed(3000);         // third: 30 s wait
    CHECK(!a.canTry(3000));
    CHECK_EQ(a.waitLeftMs(13000), (int64_t)20000);
    CHECK(!a.canTry(32999));
    CHECK(a.canTry(33000));
    CHECK_EQ(a.failures(), 0);  // the count starts again
    a.failed(34000);
    CHECK(a.canTry(34000));
}

TEST(pin_success_clears)
{
    Attempts a;
    a.failed(0);
    a.failed(0);
    a.succeeded();
    a.failed(1);
    a.failed(2);
    CHECK(a.canTry(2));  // only two since the success
}
