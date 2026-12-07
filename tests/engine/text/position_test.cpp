// The table docs/engine/position-encoding.md requires from the first commit:
// ASCII, 2/3-byte, astral plane, ZWJ, combining marks, mid-surrogate rejection,
// invalid UTF-8, negotiation. Round-trip properties live in round_trip_test.cpp.
#include "engine/text/position.hpp"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>

namespace {

using ulsp::core::ErrorCode;
using ulsp::core::InvariantError;
using ulsp::text::byte_to_column;
using ulsp::text::column_to_byte;
using ulsp::text::PositionEncoding;
using ulsp::text::unit_count;

struct Sample {
    const char* name;
    std::string_view utf8;
    std::uint32_t utf8_units;
    std::uint32_t utf16_units;
    std::uint32_t utf32_units;
};

// Each byte sequence is spelled out so the table cannot drift with a source
// file's encoding.
constexpr std::array samples{
    Sample{"empty", "", 0, 0, 0},
    Sample{"ascii", "hello", 5, 5, 5},
    Sample{"two_byte_accent", "\xC3\xA9", 2, 1, 1},      // é
    Sample{"three_byte_cjk", "\xE4\xB8\xAD", 3, 1, 1},   // 中
    Sample{"astral_emoji", "\xF0\x9F\x98\x80", 4, 2, 1}, // U+1F600
    Sample{"combining_mark", "e\xCC\x81", 3, 2, 2},      // e + U+0301
    Sample{"zwj_family",                                 // 👨‍👩‍👧
           "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7", 18, 8, 5},
    Sample{"mixed", "a\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80z", 11, 6, 5},
    Sample{"max_codepoint", "\xF4\x8F\xBF\xBF", 4, 2, 1}, // U+10FFFF
    // Invalid UTF-8: each maximal subpart is one U+FFFD (3 / 1 / 1 units).
    Sample{"lone_continuation", "\x80", 3, 1, 1},
    Sample{"invalid_lead", "\xFF", 3, 1, 1},
    Sample{"truncated_three_byte", "\xE2\x82", 3, 1, 1},
    Sample{"truncated_then_ascii", "\xE2\x82X", 4, 2, 2},
    Sample{"encoded_surrogate", "\xED\xA0\x80", 9, 3, 3},
    Sample{"overlong", "\xC0\xAF", 6, 2, 2},
    Sample{"past_max", "\xF4\x90\x80\x80", 12, 4, 4},
};

class UnitCount : public testing::TestWithParam<Sample> {};

TEST_P(UnitCount, CountsEveryEncoding) {
    const Sample& s = GetParam();
    EXPECT_EQ(unit_count(s.utf8, PositionEncoding::utf8), s.utf8_units);
    EXPECT_EQ(unit_count(s.utf8, PositionEncoding::utf16), s.utf16_units);
    EXPECT_EQ(unit_count(s.utf8, PositionEncoding::utf32), s.utf32_units);
}

TEST_P(UnitCount, EndOfLineConvertsBothWays) {
    const Sample& s = GetParam();
    const auto end = static_cast<std::uint32_t>(s.utf8.size());
    EXPECT_EQ(byte_to_column(s.utf8, end, PositionEncoding::utf16), s.utf16_units);
    EXPECT_EQ(column_to_byte(s.utf8, s.utf16_units, PositionEncoding::utf16).value(), end);
    EXPECT_EQ(column_to_byte(s.utf8, s.utf32_units, PositionEncoding::utf32).value(), end);
    EXPECT_EQ(column_to_byte(s.utf8, s.utf8_units, PositionEncoding::utf8).value(), end);
}

INSTANTIATE_TEST_SUITE_P(EnginePosition, UnitCount, testing::ValuesIn(samples),
                         [](const auto& param_info) { return std::string(param_info.param.name); });

TEST(EnginePosition, AsciiPrefixStopsAtFirstHighByteAtEveryAlignment) {
    for (std::size_t length = 0; length <= 20; ++length) {
        const std::string ascii(length, 'x');
        EXPECT_EQ(ulsp::text::ascii_prefix_length(ascii), length);
        for (std::size_t at = 0; at < length; ++at) {
            std::string text = ascii;
            text[at] = '\xC3';
            EXPECT_EQ(ulsp::text::ascii_prefix_length(text), at) << "length " << length;
        }
    }
}

TEST(EnginePosition, AstralColumnsAroundTheSurrogatePair) {
    const std::string_view line = "a\xF0\x9F\x98\x80"
                                  "b"; // a😀b
    EXPECT_EQ(byte_to_column(line, 1, PositionEncoding::utf16), 1U);
    EXPECT_EQ(byte_to_column(line, 5, PositionEncoding::utf16), 3U);
    EXPECT_EQ(byte_to_column(line, 5, PositionEncoding::utf32), 2U);
    EXPECT_EQ(byte_to_column(line, 5, PositionEncoding::utf8), 5U);
    EXPECT_EQ(column_to_byte(line, 1, PositionEncoding::utf16).value(), 1U);
    EXPECT_EQ(column_to_byte(line, 3, PositionEncoding::utf16).value(), 5U);
    EXPECT_EQ(column_to_byte(line, 2, PositionEncoding::utf32).value(), 5U);
}

TEST(EnginePosition, MidSurrogateColumnIsAProtocolError) {
    const std::string_view line = "a\xF0\x9F\x98\x80"
                                  "b";
    const auto result = column_to_byte(line, 2, PositionEncoding::utf16);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code(), ErrorCode::protocol);
    EXPECT_NE(std::string(result.error().what()).find("column 2"), std::string::npos);
}

TEST(EnginePosition, MidSequenceUtf8ColumnIsAProtocolError) {
    for (std::uint32_t column = 1; column < 4; ++column) {
        EXPECT_FALSE(column_to_byte("\xF0\x9F\x98\x80", column, PositionEncoding::utf8)) << column;
    }
    EXPECT_FALSE(column_to_byte("\xFF", 1, PositionEncoding::utf8)); // inside a U+FFFD
}

TEST(EnginePosition, ColumnPastEndClampsToLineLength) {
    EXPECT_EQ(column_to_byte("abc", 99, PositionEncoding::utf16).value(), 3U);
    EXPECT_EQ(column_to_byte("\xE4\xB8\xAD", 7, PositionEncoding::utf32).value(), 3U);
    EXPECT_EQ(column_to_byte("", 1, PositionEncoding::utf8).value(), 0U);
}

TEST(EnginePosition, ByteInsideACharacterIsAnInvariantError) {
    EXPECT_THROW((void)byte_to_column("\xF0\x9F\x98\x80", 2, PositionEncoding::utf16),
                 InvariantError);
    EXPECT_THROW((void)byte_to_column("\xE2\x82", 1, PositionEncoding::utf16), InvariantError);
}

TEST(EnginePosition, BytePastEndIsAnInvariantError) {
    EXPECT_THROW((void)byte_to_column("ab", 3, PositionEncoding::utf16), InvariantError);
}

TEST(EnginePosition, InvalidBytesAreTheirOwnBoundaries) {
    const std::string_view line = "\x80\xFF"
                                  "a";
    EXPECT_EQ(byte_to_column(line, 1, PositionEncoding::utf16), 1U);
    EXPECT_EQ(byte_to_column(line, 2, PositionEncoding::utf16), 2U);
    EXPECT_EQ(byte_to_column(line, 2, PositionEncoding::utf8), 6U);
    EXPECT_EQ(column_to_byte(line, 6, PositionEncoding::utf8).value(), 2U);
}

// A line of ~716M invalid bytes is 2^31 UTF-8 units: past what `Position`
// can carry. Too big to allocate in a unit test, so the narrowing seam every
// outbound conversion goes through is tested at its boundary directly.
TEST(EnginePosition, WireColumnPastUintegerIsAProtocolErrorNotAWrap) {
    using ulsp::text::checked_wire_column;
    using ulsp::text::max_wire_column;
    EXPECT_EQ(checked_wire_column(0), 0U);
    EXPECT_EQ(checked_wire_column(max_wire_column), 0x7FFF'FFFFU);
    EXPECT_THROW((void)checked_wire_column(max_wire_column + 1), ulsp::core::ProtocolError);
    EXPECT_THROW((void)checked_wire_column(std::uint64_t{0xFFFF'FFFF} + 3),
                 ulsp::core::ProtocolError);
}

TEST(EnginePosition, WireNamesRoundTrip) {
    for (const auto encoding :
         {PositionEncoding::utf8, PositionEncoding::utf16, PositionEncoding::utf32}) {
        EXPECT_EQ(ulsp::text::parse_position_encoding(ulsp::text::wire_name(encoding)), encoding);
    }
    EXPECT_EQ(ulsp::text::parse_position_encoding("utf-7"), std::nullopt);
    EXPECT_EQ(ulsp::text::parse_position_encoding("UTF-8"), std::nullopt);
}

PositionEncoding negotiate(std::initializer_list<std::string_view> offered) {
    return ulsp::text::negotiate_position_encoding({offered.begin(), offered.size()});
}

TEST(EnginePosition, NegotiationPrefersUtf8ThenUtf32ThenFallsBackToUtf16) {
    EXPECT_EQ(negotiate({}), PositionEncoding::utf16);
    EXPECT_EQ(negotiate({"utf-16"}), PositionEncoding::utf16);
    EXPECT_EQ(negotiate({"utf-16", "utf-32"}), PositionEncoding::utf32);
    EXPECT_EQ(negotiate({"utf-32", "utf-16", "utf-8"}), PositionEncoding::utf8);
    EXPECT_EQ(negotiate({"utf-7", "latin1"}), PositionEncoding::utf16);
}

} // namespace
