#include "engine/core/stdio.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::core::read_file;

TEST(CoreReadFile, ReturnsEveryByte) {
    const ulsp::test::TempDir dir;
    EXPECT_EQ(read_file(dir.write("empty", "")), "");
    const std::string bytes = std::string(20000, 'x') + std::string("\0\r\n\x1a", 4) + "end";
    EXPECT_EQ(read_file(dir.write("bytes", bytes)), bytes);
}

// A directory opens on POSIX and then fails its first read: the case an
// ifstream reports on one standard library and calls an empty file on another.
TEST(CoreReadFile, AFailedOpenOrReadIsNotAnEmptyFile) {
    const ulsp::test::TempDir dir;
    EXPECT_FALSE(read_file(dir.path() / "missing"));
    EXPECT_FALSE(read_file(dir.path()));
}

} // namespace
