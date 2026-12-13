#include "TestHarness.h"

TEST(sanity_harness_works) {
    CHECK(1 + 1 == 2);
    CHECK_EQ(std::string("jsc"), std::string("jsc"));
}
