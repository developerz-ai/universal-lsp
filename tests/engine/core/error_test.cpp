#include "engine/core/error.hpp"
#include "engine/core/strong_id.hpp"

#include <gtest/gtest.h>

#include <string>
#include <type_traits>
#include <unordered_set>

namespace {

using ulsp::core::ErrorCode;
using ulsp::core::Result;

TEST(EngineError, MessageNamesSeamProblemAndFix) {
    const ulsp::core::ConfigError e("config::load", "threads = -1", "use a positive count");
    EXPECT_EQ(e.code(), ErrorCode::config);
    EXPECT_STREQ(e.what(),
                 "config error at config::load: threads = -1 (fix: use a positive count)");
}

TEST(EngineError, EachCodeIsADistinctCatchableType) {
    static_assert(!std::is_same_v<ulsp::core::IoError, ulsp::core::ProtocolError>);
    try {
        throw ulsp::core::Cancelled("s", "p", "f");
    } catch (const ulsp::core::IoError&) {
        FAIL() << "caught as the wrong type";
    } catch (const ulsp::core::Error& e) {
        EXPECT_EQ(e.code(), ErrorCode::cancelled);
    }
}

Result<int> parse_positive(int v) {
    if (v <= 0) {
        return ulsp::core::fail(ulsp::core::ProtocolError("test", "not positive", "send > 0"));
    }
    return v;
}

TEST(EngineResult, HoldsAValue) {
    const auto r = parse_positive(3);
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r.value(), 3);
    EXPECT_THROW((void)r.error(), ulsp::core::InvariantError);
}

TEST(EngineResult, HoldsAnErrorAndValueThrowsIt) {
    const auto r = parse_positive(0);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), ErrorCode::protocol);
    EXPECT_THROW((void)r.value(), ulsp::core::Error);
}

TEST(EngineStrongId, ComparesAndHashesByValue) {
    using ulsp::core::FileId;
    EXPECT_EQ(FileId{3}, FileId{3});
    EXPECT_LT(FileId{2}, FileId{3});
    const std::unordered_set<FileId> ids{FileId{1}, FileId{1}, FileId{2}};
    EXPECT_EQ(ids.size(), 2U);
    // Mixing kinds is a compile error; the type system is the test.
    static_assert(!std::is_convertible_v<ulsp::core::ByteOffset, ulsp::core::Utf16Offset>);
    static_assert(!std::is_convertible_v<std::uint32_t, ulsp::core::ByteOffset>);
}

} // namespace
