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

// Blank lines where the hunk was cut are not those that it lacks: it may have gone on with code
// that they replace, or that replaces them.
TEST(DiffLines, BlankLinesInTheFileDoNotSayThatNothingWasCutOff) {
    const auto cut = [](const std::string& hunks, std::string_view now) {
        const std::string diff = kHead + hunks;
        return indexer::cut_short(parse_unified_diff(diff).at("x"), now);
    };
    const std::string begins = "@@ -1,4 +1,4 @@\n a\n-b\n+c";
    const std::string_view now = "a\nc\n\n\n\n\n\n\n\n\n";
    EXPECT_FALSE(cut(begins, now)) << "the space at the end is gone, its last line end too";
    EXPECT_TRUE(cut(begins + "\n", now)) << "`| head` leaves whole lines";
    const std::string longer = "@@ -1,10 +1,10 @@\n a\n-b\n+c";
    EXPECT_TRUE(cut(longer, now)) << "no hunk has eight lines of context at its end";
    const std::string two = "\n a\n-b\n+c\n \n ";
    EXPECT_FALSE(cut("@@ -1,5 +1,5 @@" + two, now)) << "the third of three";
    EXPECT_TRUE(cut("@@ -1,6 +1,6 @@" + two, now)) << "the fourth";
}

// `| head` after a line of the head: nothing was missed, and what came after was on no list.
TEST(UnifiedDiff, AHeadThatNoHunkFollowsIsCut) {
    const std::string git = "diff --git a/x b/x\n";
    for (const std::string& head : std::vector<std::string>{
             git, git + "index 1a2b3c4..5d6e7f8 100644\n", git + "old mode 100644\n",
             git + "index 1a2b3c4..5d6e7f8 100644\n--- a/x\n", git + "--- a/x\n", git + "--- a/x",
             git + "index 1a2b3c4..5d6e7f8 100644\n--- a/x\n+++ b/x\n", kHead, "--- a/x\n",
             "diff --git a/y b/x\nsimilarity index 90%\nrename from y\nrename to x\n",
             git + "new file mode 100644\nindex 0000000..5d6e7f8\n", git + "new file mode 100644\n",
             git + "deleted file mode 100644\n"}) {
        for (const std::string& before :
             {std::string(), std::string("--- a/w\n+++ b/w\n@@ -1 +1 @@\n-a\n+b\n")}) {
            const std::string text = before + head;
            SCOPED_TRACE(text);
            const auto diff = parse_unified_diff(text);
            ASSERT_TRUE(diff.contains("x"));
            EXPECT_TRUE(diff.at("x").cut);
            EXPECT_TRUE(diff.at("x").whole || diff.at("x").hunks.empty());
            EXPECT_TRUE(before.empty() || !diff.at("w").cut) << "that one is all there";
        }
    }
    for (const std::string& head : std::vector<std::string>{
             git + "old mode 100644\nnew mode 100755\n",
             git + "index 1a2b3c4..5d6e7f8 100644\nBinary files a/x and b/x differ\n",
             "diff --git a/y b/x\nsimilarity index 100%\nrename from y\nrename to x\n",
             git + "new file mode 100644\nindex 0000000..e69de29\n",
             git + "deleted file mode 100644\nindex e69de29bb2d1..000000000000\n"}) {
        SCOPED_TRACE(head);
        const auto diff = parse_unified_diff(head);
        ASSERT_TRUE(diff.contains("x"));
        EXPECT_FALSE(diff.at("x").cut) << "git says no more of it";
    }
    const std::string whole = kHead + "@@ -1 +1 @@\n-a\n+b\n";
    for (const std::string words : {"--- the end of it ---\n", "--- a/y\nSee you\n"}) {
        const std::string text = whole + words;
        EXPECT_EQ(parse_unified_diff(text).size(), 1U) << words;
    }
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
    // Of one that came or went, one side has no name: `diff --git` says whether `b/` is a prefix.
    EXPECT_EQ(paths("diff --git b/new.py b/new.py\nnew file mode 100644\nindex 0000000..6178079\n"
                    "--- /dev/null\n+++ b/new.py\n@@ -0,0 +1 @@\n+b\n"),
              Paths{"b/new.py"});
    EXPECT_EQ(paths("diff --git a/old.py a/old.py\ndeleted file mode 100644\n"
                    "index 6178079..0000000\n--- a/old.py\n+++ /dev/null\n@@ -1 +0,0 @@\n-b\n"),
              Paths{"a/old.py"});
    EXPECT_EQ(paths("diff --git a/b/new.py b/b/new.py\nnew file mode 100644\n"
                    "index 0000000..6178079\n--- /dev/null\n+++ b/b/new.py\n@@ -0,0 +1 @@\n+b\n"),
              Paths{"b/new.py"});
    const std::string cafe = "\"b/caf\\303\\251.py\"";
    EXPECT_EQ(paths("diff --git " + cafe + " " + cafe +
                    "\nnew file mode 100644\nindex 0000000..6178079\n--- /dev/null\n+++ " + cafe +
                    "\n@@ -0,0 +1 @@\n+b\n"),
              Paths{"b/caf\303\251.py"});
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
    // One too many of each side, which those two lines would be.
    for (const std::string head :
         {"--- a/c.py\n+++ b/c.py\n", "--- c.py\n+++ c.py\n", "--- /dev/null\n+++ b/c.py\n",
          "--- a/c.py\r\n+++ /dev/null\r\n"}) {
        SCOPED_TRACE(head);
        const std::string text =
            "--- a/a.py\n+++ b/a.py\n@@ -1,2 +1,2 @@\n-a\n+b\n" + head + "@@ -1 +1 @@\n-c\n+d\n";
        const auto two = parse_unified_diff(text);
        ASSERT_EQ(two.size(), 2U);
        EXPECT_EQ(two.at("a.py").hunks.at(0).lines.size(), 2U);
        EXPECT_TRUE(indexer::cut_short(two.at("a.py"), "b\nx\n"));
        EXPECT_EQ(two.at("c.py").hunks.at(0).lines.size(), 2U);
    }
    // As git counts it is the removed line `-- old` and the added `++ new`.
    const auto lines = parse_unified_diff("--- a/q.sql\n+++ b/q.sql\n@@ -1,2 +1,2 @@\n a\n--- old\n"
                                          "+++ new\n@@ -9 +9 @@\n-c\n+d\n");
    ASSERT_EQ(lines.size(), 1U);
    EXPECT_EQ(lines.at("q.sql").hunks.size(), 2U);
}

// `git diff -U0` ends a hunk in its last change, and two lines of that may read as a head does.
TEST(UnifiedDiff, TwoLinesThatReadLikeAHeadAreOfTheHunkThatTheNextOneGoesOnFrom) {
    for (const std::string hunks : {"@@ -4 +4 @@\n--- a/x\n+++ b/x\n@@ -9 +9 @@\n-c\n+d\n",
                                    "@@ -4,2 +4 @@\n-old\n--- a/x\n+++ b/x\n@@ -9 +8 @@\n-c\n+d\n",
                                    "@@ -4,0 +5,2 @@\n+new\n+more\n@@ -7,2 +9 @@\n-old\n"
                                    "--- a/x\n+++ b/x\n@@ -9,0 +11 @@\n+d\n"}) {
        SCOPED_TRACE(hunks);
        const auto text = "--- a/q.py\n+++ b/q.py\n" + hunks;
        const auto diff = parse_unified_diff(text);
        ASSERT_EQ(diff.size(), 1U);
        const auto& file = diff.at("q.py");
        EXPECT_FALSE(file.torn);
        for (const auto& hunk : file.hunks) {
            EXPECT_EQ(hunk.missing_before + hunk.missing_after, 0U);
        }
        EXPECT_EQ(file.hunks.back().lines.back().text, "d");
    }
    // Of git the next file begins with its `diff --git`, whatever stands around the two.
    const auto by_git = parse_unified_diff(
        "diff --git a/q.sql b/q.sql\nindex 587be6b..975fbec 100644\n--- a/q.sql\n+++ b/q.sql\n"
        "@@ -1,2 +1,2 @@\n a\n--- a/x\n+++ b/x\n@@ -9 +9 @@\n-c\n+d\n");
    ASSERT_EQ(by_git.size(), 1U);
    ASSERT_EQ(by_git.at("q.sql").hunks.size(), 2U);
    EXPECT_EQ(by_git.at("q.sql").hunks.front().lines.size(), 3U);
    // One too many of each side, counted by hand, whatever the numbers of the next file are.
    const std::string counted = "--- a/a.py\n+++ b/a.py\n@@ -4,2 +4,2 @@\n-a\n+b\n"
                                "--- a/c.py\n+++ b/c.py\n@@ -9 +9 @@\n-c\n+d\n";
    EXPECT_EQ(parse_unified_diff(counted).size(), 2U);
    // Of headers alone the next file is the next head.
    const std::string heads = "--- a/a.py\n+++ b/a.py\n@@ -4 +4 @@\n"
                              "--- a/c.py\n+++ b/c.py\n@@ -9 +9 @@\n";
    EXPECT_EQ(parse_unified_diff(heads).size(), 2U);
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
    EXPECT_EQ(changed(hunk, "a\nb\nc\nd\ngone\n"), (Ranges{{2, 3}, {5, 5}}))
        << "one more of it, or not applied and of old numbers";
    EXPECT_EQ(changed(hunk, "a\nb\ngone\nd\ngone\n"), (Ranges{{3, 3}})) << "it is where it says";
    EXPECT_EQ(changed(hunk + "@@ -9 +8 @@\n-was\n+gone\n", "a\nb\nc\nd\ne\nf\ng\ngone\n"),
              (Ranges{{2, 3}, {8, 8}}))
        << "a line that comes shows that it is applied";
}

// The end of a file goes: all that stays is the context above it, which stands there before the
// diff as well. The last line was on no list.
TEST(DiffLines, ThatEndAFileAreKnownByTheOldSideWhereTheyStillStand) {
    const std::string hunk = "@@ -1,3 +1 @@\n keep\n-gone1\n-gone2\n";
    EXPECT_EQ(changed(hunk, "keep\ngone1\ngone2\n"), (Ranges{{2, 3}})) << "not applied";
    EXPECT_EQ(changed(hunk, "keep\n"), (Ranges{{1, 2}})) << "applied";
    EXPECT_EQ(changed("@@ -1 +1,3 @@\n keep\n+new1\n+new2\n", "keep\nnew1\nnew2\n"),
              (Ranges{{2, 3}}))
        << "what comes there is on the new side alone";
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

// Neither side says more than the other: `return 2` stands in one function, and the `return 1` that
// it is to replace in another. Which of them the diff is about nobody knows.
TEST(DiffLines, WhoseSidesStandInTwoPlacesAreOfNeither) {
    const std::string text = "def one():\n    return 1\n\ndef two():\n    return 2\n";
    const std::string change = "-    return 1\n+    return 2\n";
    EXPECT_EQ(changed("@@ -12 +12 @@\n" + change, text), std::nullopt);
    EXPECT_EQ(changed("@@ -2 +5 @@\n" + change, text), std::nullopt) << "both at their numbers";
    EXPECT_EQ(changed("@@ -2 +2 @@\n" + change, text), (Ranges{{2, 2}})) << "not applied";
    EXPECT_EQ(changed("@@ -5 +5 @@\n" + change, text), (Ranges{{5, 5}})) << "applied";
    EXPECT_EQ(changed("@@ -12 +12 @@\n-    return 0\n+    return 2\n", text), (Ranges{{5, 5}}));
    EXPECT_EQ(changed("@@ -12 +12 @@\n-    return 1\n+    return 0\n", text), (Ranges{{2, 2}}));
    // What only comes, or only goes, has the lines around it on both sides.
    EXPECT_EQ(changed("@@ -12 +12,2 @@\n def two():\n+    return 2\n", text), (Ranges{{5, 5}}));
    EXPECT_EQ(changed("@@ -12,2 +12 @@\n def one():\n-    return 1\n", text), (Ranges{{2, 2}}));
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
