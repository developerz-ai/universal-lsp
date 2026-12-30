// The matcher's corners, asked directly. What git itself answers for them is
// in fixtures/gitignore/{glob,bracket}-edges.case and escapes.case.
#include "engine/workspace/gitignore.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::workspace::wildmatch;

TEST(EngineGitignoreEdges, AStarRunThatIsAWholeSegmentCrossesDirectories) {
    EXPECT_TRUE(wildmatch("f/***/g", "f/g"));
    EXPECT_TRUE(wildmatch("f/***/g", "f/x/y/g"));
    EXPECT_TRUE(wildmatch("p/***", "p/a/b"));
    EXPECT_FALSE(wildmatch("p/***", "p"));
    EXPECT_FALSE(wildmatch("a***b", "a/b")) << "not a whole segment: a plain *";
    EXPECT_TRUE(wildmatch("a***b", "axb"));
}

// A pattern is as long as its author likes, and the matcher calls itself for a `**/`.
TEST(EngineGitignoreEdges, ARunOfWholeSegmentsIsOne) {
    EXPECT_TRUE(wildmatch("**/**/x", "x"));
    EXPECT_TRUE(wildmatch("a/**/***/x", "a/b/c/x"));
    EXPECT_FALSE(wildmatch("a/**/**", "a")) << "the last of them asks for a file";
    EXPECT_TRUE(wildmatch("a/**/**", "a/b"));
    EXPECT_TRUE(wildmatch("**/**b/x", "ab/x")) << "the second is no whole segment";
    std::string run;
    for (int i = 0; i < 200'000; ++i) {
        run += i % 2 == 0 ? "**/" : "***/";
    }
    EXPECT_TRUE(wildmatch(run + "x", "a/b/x"));
    EXPECT_FALSE(wildmatch(run + "x", "a/b/y"));
}

TEST(EngineGitignoreEdges, BracketQuirksFollowGit) {
    EXPECT_TRUE(wildmatch("[z-a]", "z")) << "the range's first character is a literal first";
    EXPECT_FALSE(wildmatch("[z-a]", "a"));
    EXPECT_FALSE(wildmatch("[z-a]", "m"));
    EXPECT_FALSE(wildmatch("[[:bogus:]]", "a"));
    EXPECT_FALSE(wildmatch("[![:bogus:]]", "a")) << "an unknown class matches nothing, negated too";
    EXPECT_TRUE(wildmatch("[a-c-e]", "-")) << "after a range, '-' is a literal";
    EXPECT_FALSE(wildmatch("[a-c-e]", "d"));
}

} // namespace
