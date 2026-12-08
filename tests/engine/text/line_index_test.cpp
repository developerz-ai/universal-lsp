#include "engine/text/line_index.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using ulsp::core::ByteOffset;
using ulsp::core::InvariantError;
using ulsp::core::LineNo;
using ulsp::text::LineIndex;
using ulsp::text::PositionEncoding;
using ulsp::text::WirePosition;

std::vector<std::string> lines_of(const LineIndex& index) {
    std::vector<std::string> out;
    for (std::uint32_t i = 0; i < index.line_count(); ++i) {
        out.emplace_back(index.line_text(LineNo{i}));
    }
    return out;
}

using Lines = std::vector<std::string>;

TEST(EngineLineIndex, EmptyTextIsOneEmptyLine) {
    EXPECT_EQ(lines_of(LineIndex("")), Lines{""});
}

TEST(EngineLineIndex, EveryLineEndingSplitsTheSameWay) {
    EXPECT_EQ(lines_of(LineIndex("a\nb\r\nc\rd")), (Lines{"a", "b", "c", "d"}));
    EXPECT_EQ(lines_of(LineIndex("a\n")), (Lines{"a", ""}));
    EXPECT_EQ(lines_of(LineIndex("a\r\n")), (Lines{"a", ""}));
    EXPECT_EQ(lines_of(LineIndex("a\r")), (Lines{"a", ""}));
}

TEST(EngineLineIndex, AdjacentLineEndingsAreNotMergedWrongly) {
    EXPECT_EQ(lines_of(LineIndex("\r\n\r\n")), (Lines{"", "", ""}));
    EXPECT_EQ(lines_of(LineIndex("\n\r")), (Lines{"", "", ""}));   // LF then lone CR
    EXPECT_EQ(lines_of(LineIndex("\r\r\n")), (Lines{"", "", ""})); // lone CR then CRLF
    EXPECT_EQ(lines_of(LineIndex("\n\n\n")), (Lines{"", "", "", ""}));
}

TEST(EngineLineIndex, LineStartsAndLineOf) {
    const LineIndex index("ab\r\ncd\ne");
    EXPECT_EQ(index.line_start(LineNo{1}), ByteOffset{4});
    EXPECT_EQ(index.line_start(LineNo{2}), ByteOffset{7});
    EXPECT_EQ(index.line_of(ByteOffset{3}), LineNo{0}); // the '\n' of the CRLF
    EXPECT_EQ(index.line_of(ByteOffset{4}), LineNo{1});
    EXPECT_EQ(index.line_of(ByteOffset{8}), LineNo{2}); // end of file
}

TEST(EngineLineIndex, MissingLineIsAnInvariantError) {
    const LineIndex index("a");
    EXPECT_THROW((void)index.line_start(LineNo{1}), InvariantError);
    EXPECT_THROW((void)index.line_text(LineNo{7}), InvariantError);
}

TEST(EngineLineIndex, OffsetInsideCrlfClampsToEndOfContent) {
    const LineIndex index("ab\r\ncd");
    EXPECT_EQ(index.to_wire(ByteOffset{2}, PositionEncoding::utf16), (WirePosition{0, 2}));
    EXPECT_EQ(index.to_wire(ByteOffset{3}, PositionEncoding::utf16), (WirePosition{0, 2}));
    EXPECT_EQ(index.to_wire(ByteOffset{4}, PositionEncoding::utf16), (WirePosition{1, 0}));
}

TEST(EngineLineIndex, WireColumnPastEndNeverLandsInTheLineEnding) {
    const LineIndex index("ab\r\ncd");
    EXPECT_EQ(index.from_wire({0, 3}, PositionEncoding::utf16).value(), ByteOffset{2});
    EXPECT_EQ(index.from_wire({0, 99}, PositionEncoding::utf8).value(), ByteOffset{2});
}

TEST(EngineLineIndex, WireLinePastEndClampsToEndOfText) {
    const LineIndex index("ab\ncd");
    EXPECT_EQ(index.from_wire({9, 0}, PositionEncoding::utf16).value(), ByteOffset{5});
}

TEST(EngineLineIndex, EndOfLineAndEndOfFile) {
    const LineIndex index("x\xF0\x9F\x98\x80\ny");
    EXPECT_EQ(index.to_wire(ByteOffset{5}, PositionEncoding::utf16), (WirePosition{0, 3}));
    EXPECT_EQ(index.to_wire(ByteOffset{7}, PositionEncoding::utf16), (WirePosition{1, 1}));
    EXPECT_EQ(index.from_wire({0, 3}, PositionEncoding::utf16).value(), ByteOffset{5});
    EXPECT_EQ(index.from_wire({1, 1}, PositionEncoding::utf16).value(), ByteOffset{7});
}

TEST(EngineLineIndex, EndOfFileAfterTrailingNewlineIsTheEmptyLastLine) {
    const LineIndex index("a\n");
    EXPECT_EQ(index.to_wire(ByteOffset{2}, PositionEncoding::utf16), (WirePosition{1, 0}));
}

TEST(EngineLineIndex, OffsetPastEndIsAnInvariantError) {
    const LineIndex index("abc");
    EXPECT_THROW((void)index.to_wire(ByteOffset{4}, PositionEncoding::utf16), InvariantError);
}

TEST(EngineLineIndex, MidSurrogateWirePositionIsRejected) {
    const LineIndex index("\n\xF0\x9F\x98\x80");
    const auto result = index.from_wire({1, 1}, PositionEncoding::utf16);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code(), ulsp::core::ErrorCode::protocol);
}

} // namespace
