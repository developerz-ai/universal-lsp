#include "engine/core/count.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::core::counted;

TEST(EngineCount, OneIsNotPlural) {
    EXPECT_EQ(counted(0, "file"), "0 files");
    EXPECT_EQ(counted(1, "file"), "1 file");
    EXPECT_EQ(counted(2, "file"), "2 files");
    EXPECT_EQ(counted(1, "match", "matches"), "1 match");
    EXPECT_EQ(counted(12, "match", "matches"), "12 matches");
}

} // namespace
