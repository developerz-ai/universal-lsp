#include "engine/core/error.hpp"
#include "engine/core/strong_id.hpp"

#include <gtest/gtest.h>

#include <new>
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

TEST(EngineError, SaysWhereItWasMadeAlsoThroughAResult) {
    const unsigned line = __LINE__ + 1;
    const ulsp::core::Result<int> failed = ulsp::core::fail(ulsp::core::IoError("a", "b", "c"));
    try {
        static_cast<void>(failed.value());
        FAIL() << "value() of a failure throws";
    } catch (const ulsp::core::Error& e) {
        EXPECT_EQ(e.where().line(), line);
        EXPECT_TRUE(
            ulsp::core::source_file(e.where()).ends_with("tests/engine/core/error_test.cpp"));
        EXPECT_EQ(ulsp::core::where_made(e).line(), line);
    }
    EXPECT_EQ(ulsp::core::where_made(std::bad_alloc(), failed.error().where()).line(), line);
}

TEST(EngineError, ASourceFileIsRepositoryRelativeHoweverTheBuildSpelledIt) {
    using ulsp::core::repo_relative;
    EXPECT_EQ(repo_relative("./engine/src/a.cpp"), "engine/src/a.cpp"); // -ffile-prefix-map
    // ccache's CCACHE_BASEDIR hands the compiler a path relative to the build tree,
    // which the prefix map no longer matches.
    EXPECT_EQ(repo_relative("../../engine/src/a.cpp"), "engine/src/a.cpp");
    EXPECT_EQ(repo_relative("./../tests/x.cpp"), "tests/x.cpp");
    EXPECT_EQ(repo_relative("engine/src/a.cpp"), "engine/src/a.cpp");
    // A Windows build spells the same paths with backslashes.
    EXPECT_EQ(repo_relative("..\\..\\engine\\src\\a.cpp"), "engine/src/a.cpp");
    EXPECT_EQ(repo_relative(".\\engine\\src\\a.cpp"), "engine/src/a.cpp");
    // Nothing that is not provably a path in this repository: a build without the
    // prefix map would otherwise put its builder's home directory in crash files.
    EXPECT_EQ(repo_relative("/home/alice/src/engine/src/a.cpp"), "unknown");
    EXPECT_EQ(repo_relative("C:\\Users\\alice\\engine\\src\\a.cpp"), "unknown");
    EXPECT_EQ(repo_relative("..."), "unknown");
    EXPECT_EQ(repo_relative("vendor/x.cpp"), "unknown");
    EXPECT_EQ(repo_relative("engine/../../../home/alice/a.cpp"), "unknown");
    EXPECT_EQ(repo_relative("engine/src/a b.cpp"), "unknown");
    EXPECT_EQ(repo_relative("engine/src/a.txt"), "unknown");
    for (const char* ours : {"analysis/src/a.cpp", "daemon/main.cpp", "cli/main.cpp",
                             "tests/engine/x_test.cpp", "engine/include/engine/a.hpp"}) {
        EXPECT_EQ(repo_relative(ours), ours);
    }
}

TEST(EngineError, ASourcePlaceIsAFileOfOursAndALine) {
    using ulsp::core::is_source_place;
    EXPECT_TRUE(is_source_place("engine/src/cache/x.cpp:12"));
    EXPECT_FALSE(is_source_place("unknown:12"));
    EXPECT_FALSE(is_source_place("engine/src/cache/x.cpp"));
    EXPECT_FALSE(is_source_place("engine/src/cache/x.cpp:"));
    EXPECT_FALSE(is_source_place("engine/src/cache/x.cpp:1a"));
    EXPECT_FALSE(is_source_place("/home/alice/engine/x.cpp:3"));
}

TEST(EngineError, OnlyABugOfOursAsksForAReport) {
    using ulsp::core::how_to_report;
    EXPECT_EQ(how_to_report(ulsp::core::IoError("a", "the disk is full", "c")), "");
    EXPECT_NE(how_to_report(ulsp::core::InvariantError("a", "b", "c")).find("ulsp report"),
              std::string_view::npos);
    EXPECT_NE(how_to_report(std::bad_alloc()), "");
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
