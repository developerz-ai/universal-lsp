// What a diff holds, in every shape that git or a hand writes one, and which lines of the text that
// was indexed it is about.
#include "index/diff_lines.hpp"
#include "index/unified_diff.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using indexer::parse_unified_diff;
using Ranges = std::vector<std::pair<std::uint32_t, std::uint32_t>>;

const std::string kHead = "--- a/x\n+++ b/x\n";

/// The lines of `now` that a diff of these hunks changes; `indexed`: those of that text, of which
/// `now` is the file as it is.
std::optional<Ranges> changed(const std::string& hunks, std::string_view now,
                              std::optional<std::string_view> indexed = {}) {
    const auto text = kHead + hunks;
    const auto diff = parse_unified_diff(text);
    EXPECT_EQ(diff.size(), 1U);
    auto lines = indexer::changed_lines(diff.at("x"), now, core::hash128(indexed.value_or(now)));
    return lines ? std::optional(std::move(lines->ranges)) : std::nullopt;
}

TEST(UnifiedDiff, AFileWithNoHunksChangedWhole) {
    const auto diff =
        parse_unified_diff("diff --git a/logo.png b/logo.png\nindex 1..2 100644\n"
                           "Binary files a/logo.png and b/logo.png differ\n"
                           "diff --git a/run.sh b/run.sh\nold mode 100644\nnew mode 100755\n"
                           "diff --git a/old.py b/new.py\nsimilarity index 100%\n"
                           "rename from old.py\nrename to new.py\n"
                           "diff --git a/dead.py b/dead.py\ndeleted file mode 100644\n"
                           "--- a/dead.py\n+++ /dev/null\n@@ -1,1 +0,0 @@\n-x = 1\n");
    std::vector<std::string> whole;
    for (const auto& [path, file] : diff) {
        if (file.whole && !file.torn) {
            whole.push_back(path);
        }
    }
    EXPECT_EQ(whole, (std::vector<std::string>{"dead.py", "logo.png", "new.py", "run.sh"}));
    EXPECT_EQ(diff.size(), whole.size());
    EXPECT_EQ(diff.at("new.py").from, "old.py");
    EXPECT_EQ(diff.at("run.sh").from, "") << "the name is of the file before it";
    ASSERT_EQ(diff.at("dead.py").hunks.size(), 1U) << "all that is left of it";
    EXPECT_EQ(indexer::lines_before(diff.at("dead.py")).text, "x = 1\n");
}

// Its header counts what `| head` took away. A header alone is not one that was cut, unless the
// others have their lines; and a blank line at the end is lost with the space there.
TEST(DiffLines, AHunkThatLacksLinesIsCutShort) {
    const std::string_view now = "a\nc\n\nd\n";
    const auto cut = [&](const std::string& text, const std::string& path = "x") {
        return indexer::cut_short(parse_unified_diff(text).at(path), now);
    };
    const std::string whole = "@@ -1,4 +1,4 @@\n a\n-b\n+c\n \n d\n";
    EXPECT_FALSE(cut(kHead + whole));
    EXPECT_TRUE(cut(kHead + whole.substr(0, whole.size() - 3))) << "` d` is no blank line";
    EXPECT_TRUE(cut(kHead + "@@ -1,4 +1,4 @@\n a\n-b\n")) << "the sides lack one more, one less";
    EXPECT_TRUE(
        cut(kHead + "@@ -1,4 +1,4 @@\n a\n-b\n" + "--- a/y\n+++ b/y\n@@ -1 +1 @@\n-a\n+b\n"))
        << "whatever comes next";
    EXPECT_FALSE(cut(kHead + "@@ -1,3 +1,3 @@\n a\n-b\n+c")) << "but for a blank line";
    EXPECT_FALSE(cut(kHead + "@@ -1,4 +1,4 @@\n")) << "headers alone";
    EXPECT_TRUE(cut(kHead + "@@ -1 +1 @@\n-b\n+c\n@@ -3,2 +3,2 @@\n")) << "one of them alone";
    EXPECT_TRUE(cut(kHead + "@@ -1 +1 @@\n-b\n+c\n@@ -3,2 +3")) << "in the header";
    const std::string next = kHead + whole + "diff --git a/lib/y.py b/lib/";
    EXPECT_TRUE(cut(next, "lib/y.py")) << "in the name of the next file";
    EXPECT_FALSE(cut(next)) << "of which x is none";
}

// The index of the text after a diff has nothing of what it took out: only the diff tells that.
TEST(DiffLines, TheTextBeforeIsPutTogetherWhereTheIndexHasTheOneAfter) {
    const auto before = [](const std::string& hunks, std::string_view now,
                           std::optional<std::string_view> indexed = {}) {
        const auto text = kHead + hunks;
        const auto diff = parse_unified_diff(text);
        const auto lines =
            indexer::changed_lines(diff.at("x"), now, core::hash128(indexed.value_or(now)));
        EXPECT_TRUE(lines.has_value());
        return lines ? lines->before : std::nullopt;
    };
    const std::string hunk = "@@ -2,2 +2,2 @@\n-b\n+c\n d\n";
    const auto applied = before(hunk, "a\r\nc\r\nd\r\n");
    ASSERT_TRUE(applied.has_value());
    EXPECT_EQ(applied->text, "a\r\nb\r\nd\r\n");
    EXPECT_TRUE(applied->whole);
    const auto moved = before(hunk + "@@ -7,2 +7,1 @@\n-e\n f\n", "a\nz\nc\nd\nf\n");
    ASSERT_TRUE(moved.has_value()) << "at other lines than it says";
    EXPECT_EQ(moved->text, "a\nz\nb\nd\ne\nf\n");
    EXPECT_EQ(before(hunk, "a\nb\nd\n"), std::nullopt) << "not applied";
    EXPECT_EQ(before(hunk, "a\nc\nd\n", "a\nb\nd\n"), std::nullopt) << "not indexed yet";
    EXPECT_EQ(before("@@ -2,2 +2,2 @@\n", "a\nc\nd\n"), std::nullopt) << "no line to go by";
}

TEST(UnifiedDiff, ReadsEveryPrefixAndQuotingGitWrites) {
    const auto paths = [](std::string_view diff) {
        std::vector<std::string> out;
        for (const auto& entry : parse_unified_diff(diff)) {
            out.push_back(entry.first);
        }
        return out;
    };
    using Paths = std::vector<std::string>;
    EXPECT_EQ(paths("--- i/src/a.py\n+++ w/src/a.py\n@@ -1 +1 @@\n-a\n+b\n"), Paths{"src/a.py"});
    EXPECT_EQ(paths("--- src/a.py\n+++ src/a.py\n@@ -1 +1 @@\n-a\n+b\n"), Paths{"src/a.py"});
    EXPECT_EQ(paths("--- a/a.py\n+++ a/a.py\n@@ -1 +1 @@\n-a\n+b\n"), Paths{"a/a.py"})
        << "noprefix, in a directory named a";
    EXPECT_EQ(paths("--- /dev/null\n+++ b/new.py\n@@ -0,0 +1 @@\n+b\n"), Paths{"new.py"});
    EXPECT_EQ(paths("--- \"a/na\\303\\257ve \\\"x\\\".py\"\n+++ \"b/na\\303\\257ve \\\"x\\\".py\"\n"
                    "@@ -1 +1 @@\n-a\n+b\n"),
              Paths{"na\303\257ve \"x\".py"});
    EXPECT_EQ(paths("--- a/x y.py\t\n+++ b/x y.py\t\n@@ -1 +1 @@\n-a\n+b\n"), Paths{"x y.py"});
    EXPECT_EQ(paths("--- a/x.py\r\n+++ b/x.py\r\n@@ -1 +1 @@\r\n-a\r\n+b\r\n"), Paths{"x.py"});
}

TEST(UnifiedDiff, WhatIsNoDiffHoldsNoFile) {
    EXPECT_TRUE(parse_unified_diff("").empty());
    EXPECT_TRUE(parse_unified_diff("src/a.py\nsrc/b.py\n").empty());
    EXPECT_TRUE(parse_unified_diff("fatal: bad revision 'main..HEAD'\n").empty());
}

// Counted by hand, and too many: the next file was read as two lines of the hunk before it.
TEST(UnifiedDiff, AFileBeginsWhereItsHeadIsWhateverTheHunkBeforeItCounts) {
    const auto diff = parse_unified_diff("--- a/a.py\n+++ b/a.py\n@@ -1,7 +1,7 @@\n-a\n+b\n"
                                         "--- a/c.py\n+++ b/c.py\n@@ -1 +1 @@\n-c\n+d\n");
    ASSERT_EQ(diff.size(), 2U);
    EXPECT_EQ(diff.at("a.py").hunks.at(0).lines.size(), 2U);
    EXPECT_EQ(diff.at("c.py").hunks.at(0).lines.size(), 2U);
    // As git counts it is the removed line `-- old` and the added `++ new`.
    const auto lines = parse_unified_diff("--- a/q.sql\n+++ b/q.sql\n@@ -1,2 +1,2 @@\n a\n--- old\n"
                                          "+++ new\n@@ -9 +9 @@\n-c\n+d\n");
    ASSERT_EQ(lines.size(), 1U);
    EXPECT_EQ(lines.at("q.sql").hunks.size(), 2U);
}

TEST(DiffLines, AreTheChangedOnesAndNotTheHunk) {
    std::string text;
    for (int i = 1; i <= 40; ++i) {
        text += "line " + std::to_string(i) + "\n";
    }
    EXPECT_EQ(
        changed("@@ -4,7 +4,8 @@ def f():\n line 4\n line 5\n line 6\n-old\n+line 7\n+line 8\n"
                " line 9\n line 10\n line 11\n@@ -30,3 +31,2 @@\n line 31\n-gone\n line 32\n",
                text),
        (Ranges{{7, 8}, {31, 32}}));
    EXPECT_EQ(
        changed("@@ -1,3 +1,3 @@\n a\n--- old note\n+-- new note\n b\n", "a\n-- new note\nb\n"),
        (Ranges{{2, 2}}))
        << "a changed line may read like a header";
}

TEST(DiffLines, OfAHeaderWithoutItsLinesAreAllThatItCovers) {
    EXPECT_EQ(changed("@@ -1,2 +3,4 @@\n", "a\n"), (Ranges{{3, 6}}));
}

// Numbers that no text has: a header with them is as one without.
TEST(DiffLines, OfNumbersThatAreNoneNothingIsKnown) {
    for (const std::string header :
         {"@@ -4294967295 +4294967295 @@", "@@ -1,4294967295 +1,4294967295 @@", "@@ -a +b @@",
          "@@ -99999999999999999999 +1 @@", "@@", "@@ def f @@", "@@@ -1 -1 +1 @@@"}) {
        EXPECT_EQ(changed(header + "\n-a\n+b\n", "a\nc\na\n"), std::nullopt) << header;
    }
}

TEST(DiffLines, AreThoseOfTheSideThatWasIndexed) {
    const std::string before = "a\nb\nold\nc\n";
    const std::string after = "new\na\nb\nis\nc\n";
    const std::string hunks = "@@ -0,0 +1 @@\n+new\n@@ -2,3 +3,3 @@ a\n b\n-old\n+is\n c\n";
    EXPECT_EQ(changed(hunks, after), (Ranges{{1, 1}, {4, 4}}));
    EXPECT_EQ(changed(hunks, before), (Ranges{{1, 1}, {3, 3}})) << "not applied";
    EXPECT_EQ(changed(hunks, after, before), (Ranges{{1, 1}, {3, 3}})) << "applied, not indexed";
    EXPECT_EQ(changed(hunks, after, "another"), std::nullopt);
    EXPECT_EQ(changed(hunks, "", before), std::nullopt) << "gone since";
    const std::string turned = "@@ -2,3 +3,3 @@ a\n b\n-old\n+is\n c\n@@ -0,0 +1 @@\n+new\n";
    EXPECT_EQ(changed(turned, after, before), std::nullopt) << "no order that git writes";
}

// `git diff -U0` of lines that went: the new side has no line to know it by, the old one has.
TEST(DiffLines, ThatWereOnlyTakenOutAreKnownByTheOldSide) {
    const std::string hunk = "@@ -3 +2,0 @@\n-gone\n";
    EXPECT_EQ(changed(hunk, "a\nb\ngone\nc\n"), (Ranges{{3, 3}}));
    EXPECT_EQ(changed(hunk, "a\nb\nc\n"), (Ranges{{2, 3}})) << "the lines around the gap";
}

TEST(DiffLines, ThatStandElsewhereAreFoundInTheirOnlyPlace) {
    const std::string text = "a\nb\na\nb\nold\n";
    EXPECT_EQ(changed("@@ -40,3 +40,3 @@\n a\n b\n-old\n+is\n", text), (Ranges{{5, 5}}));
    EXPECT_EQ(changed("@@ -40,2 +40,2 @@\n-a\n+is\n b\n", text), std::nullopt) << "it has two";
    EXPECT_EQ(changed("@@ -40,2 +40,2 @@\n b\n-a\n+is\n", text), (Ranges{{3, 3}}));
    EXPECT_EQ(changed("@@ -40,2 +40,2 @@\n old\n-a\n+is\n", text), std::nullopt) << "past the end";
    // One hunk is where it says, and that proves nothing for it: the other one is not.
    EXPECT_EQ(changed("@@ -1 +1 @@\n-a\n+is\n@@ -40 +40 @@\n-old\n+is\n", text), std::nullopt);
}

// Above the first line there is no line to name. The first one itself changed where nothing blank
// is between.
TEST(DiffLines, ThatCameOrWentAboveTheFirstOneAreToldApart) {
    const auto of = [](const std::string& hunk, const std::string& text) {
        const auto diff = kHead + hunk;
        return indexer::changed_lines(parse_unified_diff(diff).at("x"), text, core::hash128(text));
    };
    for (const std::string text : {"def\n", "import\n\ndef\n"}) {
        const auto lines = of("@@ -1 +1,3 @@\n+import\n+\n def\n", text);
        ASSERT_TRUE(lines);
        EXPECT_EQ(lines->top, text == "def\n");
        EXPECT_EQ(lines->ranges, (text == "def\n" ? Ranges{} : Ranges{{1, 2}}));
    }
    const auto beside = of("@@ -1 +1,2 @@\n+@cached\n def\n", "def\n");
    ASSERT_TRUE(beside);
    EXPECT_TRUE(beside->top);
    EXPECT_EQ(beside->ranges, (Ranges{{1, 1}}));
    const auto below = of("@@ -1 +1,2 @@\n def\n+more\n", "def\n");
    ASSERT_TRUE(below);
    EXPECT_FALSE(below->top);
}

TEST(DiffLines, WithoutAMarkSayNothing) {
    EXPECT_EQ(changed("@@ -1,2 +1,2 @@\n a\n b\n", "a\nb\n"), std::nullopt);
}

TEST(DiffLines, AreTheSameWithTheSpaceAtTheirEndLost) {
    EXPECT_EQ(changed("@@ -1,3 +1,3 @@\n a\n\n-old\n+is\n", "a  \r\n    \r\nis\r\n"),
              (Ranges{{3, 3}}));
}

} // namespace
} // namespace ulsp::test
