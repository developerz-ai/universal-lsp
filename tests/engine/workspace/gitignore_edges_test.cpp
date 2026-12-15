// The matcher's corners, asked directly. What git itself answers for them is
// in fixtures/gitignore/{glob,bracket}-edges.case and escapes.case.
#include "engine/workspace/gitignore.hpp"

#include <gtest/gtest.h>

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
