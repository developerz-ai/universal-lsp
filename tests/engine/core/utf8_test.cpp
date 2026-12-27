// Where text may be cut: between characters, never inside one.
#include "engine/core/utf8.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>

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

TEST(EngineUtf8, WhatIsNoCharacterIsAppendedAsTheReplacementCharacter) {
    const auto appended = [](std::uint32_t cp) {
        std::string out = "a";
        utf8::append(out, cp);
        return out.substr(1);
    };
    EXPECT_EQ(appended(0), std::string(1, '\0'));
    EXPECT_EQ(appended(0xD7FF), "\ud7ff");
    EXPECT_EQ(appended(0xE000), "\ue000");
    EXPECT_EQ(appended(0xFFFF), "\uffff");
    EXPECT_EQ(appended(0x10000), "\U00010000");
    EXPECT_EQ(appended(0x10FFFF), "\U0010ffff");
    for (const std::uint32_t none : {0xD800U, 0xDBFFU, 0xDC00U, 0xDFFFU, 0x110000U, 0xFFFFFFFFU}) {
        EXPECT_EQ(appended(none), "\ufffd") << none;
    }
}

TEST(EngineUtf8, Utf16IsReadWhateverItHolds) {
    const auto read = [](std::u16string_view text) { return utf8::from_utf16(text); };
    EXPECT_EQ(read(u""), "");
    EXPECT_EQ(read(u"a\u007f\u0080é\u07ff\u0800日\uffff.ts"),
              "a\x7f\u0080é\u07ff\u0800日\uffff.ts");
    EXPECT_EQ(read(u"\U00010000😀\U0010ffff"), "\U00010000😀\U0010ffff");
    // What a file on Windows can be called, and `path::u8string` throws for.
    const std::u16string high(1, char16_t{0xD83D});
    const std::u16string low(1, char16_t{0xDE00});
    EXPECT_EQ(read(high), "\ufffd");
    EXPECT_EQ(read(low + u".c"), "\ufffd.c");
    EXPECT_EQ(read(u"a" + high + u"b"), "a\ufffdb");
    EXPECT_EQ(read(low + high), "\ufffd\ufffd");
    EXPECT_EQ(read(high + high + low), "\ufffd😀");
    EXPECT_TRUE(utf8::valid(read(high + u"é" + low + high)));

    // So this is the only way to tell such a name from the one it reads as.
    EXPECT_TRUE(utf8::valid_utf16(std::u16string_view(u"")));
    EXPECT_TRUE(utf8::valid_utf16(std::u16string_view(u"a\ufffd😀\U0010ffff.ts")));
    for (const auto& half : {high, low, u"a" + high + u"b", low + high, high + high + low}) {
        EXPECT_FALSE(utf8::valid_utf16(std::u16string_view(half)));
    }
}

} // namespace
