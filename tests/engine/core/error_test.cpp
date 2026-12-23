#include "engine/core/allowlist.hpp"
#include "engine/core/error.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/owned_file.hpp"
#include "engine/core/strong_id.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <new>
#include <string>
#include <string_view>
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

// A key of `ulsp.toml`, a file name: quoted in a message, it ends no line of the
// answer that carries it and says nothing to a terminal.
TEST(EngineError, WhatItQuotesStaysOnItsLine) {
    const ulsp::core::ConfigError e(
        "config::load", "unknown key 'a\nnext: rm\r\x1b[2J\x7f\xc2\x9b'", "remove 'a\n'");
    EXPECT_EQ(e.problem(), "unknown key 'a next: rm  [2J  '");
    EXPECT_EQ(e.fix(), "remove 'a '");
    EXPECT_EQ(std::string_view(e.what()).find('\n'), std::string_view::npos);
    EXPECT_EQ(ulsp::core::one_line("caf\u00e9 \u00a0 \xc2"), "caf\u00e9 \u00a0 \xc2");
}

TEST(EngineError, SaysWhereItWasMadeAlsoThroughAResult) {
    const unsigned line = __LINE__ + 1;
    const ulsp::core::Result<int> failed = ulsp::core::fail(ulsp::core::IoError("a", "b", "c"));
    try {
        static_cast<void>(failed.value());
        FAIL() << "value() of a failure throws";
    } catch (const ulsp::core::Error& e) {
        EXPECT_EQ(e.where().line(), line);
        // A test is not shipped: its files are not on the list a place is named from.
        EXPECT_EQ(ulsp::core::source_file(e.where()), "unknown");
        EXPECT_EQ(ulsp::core::where_made(e).line(), line);
    }
    EXPECT_EQ(ulsp::core::where_made(std::bad_alloc(), failed.error().where()).line(), line);
    try {
        ulsp::core::NewFile file(std::filesystem::path("no-such-dir-zq") / "a");
        FAIL() << "no directory, no file";
    } catch (const ulsp::core::IoError& e) {
        EXPECT_EQ(ulsp::core::source_file(e.where()), "engine/src/core/owned_file.cpp");
    }
}

TEST(EngineError, ASourceFileIsOneOfThisBuildsOwnHoweverTheBuildSpelledIt) {
    using ulsp::core::repo_relative;
    constexpr std::string_view ours = "engine/src/core/error.cpp";
    EXPECT_EQ(repo_relative("./engine/src/core/error.cpp"), ours); // -ffile-prefix-map
    // ccache's CCACHE_BASEDIR hands the compiler a path relative to the build tree,
    // which the prefix map no longer matches.
    EXPECT_EQ(repo_relative("../../engine/src/core/error.cpp"), ours);
    EXPECT_EQ(repo_relative("engine/src/core/error.cpp"), ours);
    // A Windows build spells the same paths with backslashes.
    EXPECT_EQ(repo_relative("..\\..\\engine\\src\\core\\error.cpp"), ours);
    EXPECT_EQ(repo_relative(".\\engine\\src\\core\\error.cpp"), ours);
    for (const char* also : {"analysis/src/parse/language_registry.cpp", "daemon/main.cpp",
                             "cli/main.cpp", "engine/include/engine/core/error.hpp"}) {
        EXPECT_EQ(repo_relative(also), also);
    }
    // Only a file this build was made of: no home directory, no path of the shape
    // of ours that names something else, no test.
    for (const char* other :
         {"/home/alice/src/engine/src/core/error.cpp", "C:\\Users\\alice\\engine\\a.cpp", "...",
          "vendor/x.cpp", "engine/../../../home/alice/a.cpp", "engine/src/a b.cpp",
          "engine/src/secret_plans/alice.cpp", "tests/engine/core/error_test.cpp"}) {
        EXPECT_EQ(repo_relative(other), "unknown") << other;
    }
}

TEST(EngineError, TheSourceListIsThisBuildsOwn) {
    using ulsp::core::allowlist::source_file;
    EXPECT_TRUE(source_file("engine/src/core/error.cpp"));
    EXPECT_TRUE(source_file("engine/src/core/allowlist.cpp"));
    EXPECT_FALSE(source_file("engine/src/core/missing.cpp"));
    EXPECT_FALSE(source_file("tests/engine/core/error_test.cpp"));
    EXPECT_FALSE(source_file(""));
}

TEST(EngineError, ARequestIsOneUlspRegisters) {
    using ulsp::core::allowlist::request;
    for (const char* name : {"textDocument/hover", "initialize", "tools/call", "explore",
                             "trace_to_symbols", "ulsp/settle"}) {
        EXPECT_TRUE(request(name)) << name;
    }
    for (const char* name : {"src/secret", "notes/plans", "alice", "", "textDocument"}) {
        EXPECT_FALSE(request(name)) << name;
    }
}

TEST(EngineError, ASourcePlaceIsAFileOfOursAndALine) {
    using ulsp::core::is_source_place;
    EXPECT_TRUE(is_source_place("engine/src/core/log.cpp:12"));
    EXPECT_FALSE(is_source_place("unknown:12"));
    EXPECT_FALSE(is_source_place("engine/src/core/log.cpp"));
    EXPECT_FALSE(is_source_place("engine/src/core/log.cpp:"));
    EXPECT_FALSE(is_source_place("engine/src/core/log.cpp:1a"));
    EXPECT_FALSE(is_source_place("engine/src/private/plans.cpp:3"));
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
