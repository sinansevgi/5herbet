// The harness itself: the one trivial test M0 needs, and a canary that the
// build really runs under the sanitizers it claims.

#include "harness.h"

TEST(harness_checks_pass)
{
    CHECK(1 + 1 == 2);
    CHECK_EQ(std::string("hb") + "_", std::string("hb_"));
}

TEST(harness_sanitizers_enabled)
{
#if defined(__SANITIZE_ADDRESS__)
    CHECK(true);
#else
    CHECK(!"built without AddressSanitizer");
#endif
}
