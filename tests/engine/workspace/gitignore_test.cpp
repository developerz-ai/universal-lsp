#include "engine/workspace/gitignore.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::workspace::git_config_value;
using ulsp::workspace::IgnoreLayer;
using ulsp::workspace::IgnoreRules;
using ulsp::workspace::PathPattern;
using ulsp::workspace::wildmatch;

TEST(EngineGitignore, WildmatchStarsNeverCrossSlashes) {
    EXPECT_TRUE(wildmatch("*.c", "a.c"));
    EXPECT_FALSE(wildmatch("*.c", "d/a.c"));
    EXPECT_TRUE(wildmatch("a*", "a"));
    EXPECT_TRUE(wildmatch("a?c", "abc"));
    EXPECT_FALSE(wildmatch("a?c", "a/c"));
    EXPECT_TRUE(wildmatch("a**b", "axyb")) << "** not between slashes is a plain *";
    EXPECT_FALSE(wildmatch("a**b", "a/b"));
    EXPECT_FALSE(wildmatch("abc", "abcd"));
    EXPECT_TRUE(wildmatch("", ""));
}

TEST(EngineGitignore, WildmatchGlobstar) {
    EXPECT_TRUE(wildmatch("**/foo", "foo"));
    EXPECT_TRUE(wildmatch("**/foo", "a/b/foo"));
    EXPECT_TRUE(wildmatch("abc/**", "abc/x/y"));
    EXPECT_FALSE(wildmatch("abc/**", "abc"));
    EXPECT_TRUE(wildmatch("a/**/b", "a/b"));
    EXPECT_TRUE(wildmatch("a/**/b", "a/x/y/b"));
    EXPECT_FALSE(wildmatch("a/**/b", "a/xb"));
    EXPECT_TRUE(wildmatch("**", "any/thing"));
}

TEST(EngineGitignore, WildmatchBrackets) {
    EXPECT_TRUE(wildmatch("[abc]", "b"));
    EXPECT_FALSE(wildmatch("[abc]", "d"));
    EXPECT_TRUE(wildmatch("[!abc]", "d"));
    EXPECT_TRUE(wildmatch("[^abc]", "d"));
    EXPECT_TRUE(wildmatch("[a-c]", "b"));
    EXPECT_TRUE(wildmatch("[]]", "]")) << "a leading ] is literal";
    EXPECT_TRUE(wildmatch("[a-]", "-"));
    EXPECT_TRUE(wildmatch("[[:digit:]x]", "7"));
    EXPECT_TRUE(wildmatch("[[:upper:]]", "Q"));
    EXPECT_FALSE(wildmatch("[[:upper:]]", "q"));
    EXPECT_FALSE(wildmatch("[/]", "/")) << "a bracket never matches '/'";
    EXPECT_FALSE(wildmatch("[abc", "a")) << "unterminated: matches nothing, as git";
    EXPECT_TRUE(wildmatch("\\*", "*"));
    EXPECT_FALSE(wildmatch("\\*", "x"));
}

TEST(EngineGitignore, PatternParsing) {
    EXPECT_FALSE(PathPattern::parse("", ""));
    EXPECT_FALSE(PathPattern::parse("# comment", ""));
    EXPECT_FALSE(PathPattern::parse("   ", ""));
    EXPECT_FALSE(PathPattern::parse("/", ""));
    EXPECT_TRUE(PathPattern::parse("\\#lit", "")->matches("#lit", false));
    const auto neg = PathPattern::parse("!keep", "");
    ASSERT_TRUE(neg);
    EXPECT_TRUE(neg->negated());
    EXPECT_TRUE(neg->matches("x/keep", false));
    const auto dir = PathPattern::parse("out/", "");
    EXPECT_TRUE(dir->matches("out", true));
    EXPECT_FALSE(dir->matches("out", false));
    const auto anchored = PathPattern::parse("/top", "sub/");
    EXPECT_TRUE(anchored->matches("sub/top", false));
    EXPECT_FALSE(anchored->matches("sub/x/top", false));
    EXPECT_FALSE(anchored->matches("top", false)) << "outside the pattern's base";
    EXPECT_TRUE(PathPattern::parse("src/", "")->covers("src/a/b.c"));
    EXPECT_FALSE(PathPattern::parse("src/", "")->covers("lib/src.c"));
}

TEST(EngineGitignore, LastMatchWinsAndLayersStackDeepestFirst) {
    const IgnoreRules root = IgnoreRules::parse("*.log\n!keep.log\n", "");
    EXPECT_EQ(root.match("a.log", false), true);
    EXPECT_EQ(root.match("keep.log", false), false);
    EXPECT_EQ(root.match("a.c", false), std::nullopt);

    const IgnoreLayer base{nullptr, IgnoreRules::parse("*.tmp\nbuild/\n", "")};
    const IgnoreLayer sub{&base, IgnoreRules::parse("!*.tmp\n", "sub/")};
    EXPECT_EQ(sub.verdict("sub/a.tmp", false), false);
    EXPECT_EQ(sub.verdict("a.tmp", false), true) << "sub/'s rules do not reach outside sub/";
    EXPECT_TRUE(sub.ignored_path("sub/build/x.c", false)) << "an ignored ancestor ignores it";
    EXPECT_FALSE(sub.ignored_path("sub/src/x.c", false));
}

TEST(EngineGitignore, GitConfigValues) {
    const std::string config = R"([core]
	repositoryformatversion = 0
	excludesFile = first
[Core]
	EXCLUDESFILE = "quoted path" ; a comment
[core "sub"]
	excludesfile = wrong-section
[remote "origin"]
	excludesfile = wrong-too
)";
    EXPECT_EQ(git_config_value(config, "core", "excludesfile"), "quoted path")
        << "case-insensitive names, last value wins, quotes and comments stripped";
    EXPECT_EQ(git_config_value("[core]\n\tbare\n", "core", "bare"), "true");
    EXPECT_EQ(git_config_value("[core] excludesfile = inline\n", "core", "excludesfile"), "inline");
    EXPECT_EQ(git_config_value("[core]\n\tx = a\\\"b # c\n", "core", "x"), "a\"b");
    EXPECT_EQ(git_config_value("[user]\n\tname = x\n", "core", "excludesfile"), std::nullopt);
}

} // namespace
