// Where text may be cut: between characters, never inside one.
#include "engine/core/utf8.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

namespace utf8 = ulsp::core::utf8;

TEST(EngineUtf8, AHeadIsTheLongestThatCutsNoCharacter) {
    const std::string text = "aé日😀"; // 1, 2, 3 and 4 bytes
    const std::string wholes[] = {"", "a", "a", "aé", "aé", "aé", "aé日", "aé日", "aé日", "aé日"};
    for (std::size_t max = 0; max < std::size(wholes); ++max) {
        EXPECT_EQ(utf8::head(text, max), wholes[max]) << max;
    }
    EXPECT_EQ(utf8::head(text, text.size()), text);
    EXPECT_EQ(utf8::head(text, 1000), text);
    EXPECT_EQ(utf8::head("", 0), "");
}

TEST(EngineUtf8, AHeadOfBytesThatAreNoTextIsStillThatLong) {
    const std::string bytes(20, '\x80');
    EXPECT_EQ(utf8::head(bytes, 10).size(), 10U);
}

} // namespace
