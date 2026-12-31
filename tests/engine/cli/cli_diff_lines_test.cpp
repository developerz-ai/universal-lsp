// A diff names lines, and the index has the lines of one text: the one it was made from. After an
// edit that is the diff's old side, for a patch that nobody applied it is too, and a diff written
// by hand has numbers that are no file's. The definition that stands at such a number is not the
// one that changed.
#include "cli_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;

const std::string kApp = "def one():\n    return 1\n\n\n" // `two` is at 5
                         "def two():\n    return 2\n\n\n"
                         "def three():\n    return 3\n";
const std::string kEdited = "def one():\n    a = 1\n    b = 2\n    c = 3\n    d = 4\n"
                            "    return a + b + c + d\n\n\n" // `two` is at 9
                            "def two():\n    return 22\n\n\n"
                            "def three():\n    return 3\n";
const std::string kFile = "--- a/app.py\n+++ b/app.py\n";
/// The part of `git diff` that is about `two`.
const std::string kTwo = "@@ -5,3 +9,3 @@ def one():\n"
                         " def two():\n-    return 2\n+    return 22\n \n";
const std::string kOne = "@@ -2 +2,5 @@ def one():\n-    return 1\n+    a = 1\n+    b = 2\n"
                         "+    c = 3\n+    d = 4\n+    return a + b + c + d\n";
constexpr std::string_view kNote = "the lines of the diff are not those of app.py as it is indexed";

class CliDiffLines : public CliFixture {
protected:
    void SetUp() override {
        fs::remove_all(repo());
        spit(repo() / "app.py", kApp);
        for (const std::string name : {"one", "two", "three"}) {
            spit(repo() / ("tests/test_" + name + ".py"), "from app import " + name +
                                                              "\n\n\ndef test_" + name +
                                                              "():\n    assert " + name + "()\n");
        }
        ASSERT_EQ(run({"init"}).exit, Exit::ok);
    }

    /// The names that `impact` says changed.
    std::string changed(const std::string& diff) {
        const auto r = run({"impact", "--diff", "-"}, diff);
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        std::string out;
        std::istringstream lines(r.out);
        for (std::string line; std::getline(lines, line);) {
            std::istringstream words(line);
            std::string first;
            std::string kind;
            std::string name;
            if (words >> first >> kind >> name && first == "changed") {
                out += (out.empty() ? "" : " ") + name;
            }
        }
        return out;
    }
};

// Nobody ran `ulsp sync` between the edit and the question: the index has the old side.
TEST_F(CliDiffLines, AnEditIsHeldAgainstTheTextThatWasIndexed) {
    spit(repo() / "app.py", kEdited);
    const std::string diff = kFile + kOne + kTwo;
    EXPECT_EQ(changed(diff), "one two") << "`three` stands at the new lines of `two`";
    EXPECT_EQ(run({"affected", "--sure", "--diff", "-"}, diff).out,
              "tests/test_one.py\ntests/test_two.py\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(changed(diff), "one two");
}

// The bytes of the old text are put together again, with the line ends it had, and without one at
// its end. `end`: with core.autocrlf git writes the lines of such a file without the `\r`.
TEST_F(CliDiffLines, TheTextThatWasIndexedMayHaveAnyLineEnds) {
    spit(repo() / "app.py", "def one():\r\n    return 1\r\n\r\ndef two():\r\n    return 2");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    spit(repo() / "app.py", "def one():\r\n    a = 1\r\n    b = 1\r\n    return 11\r\n\r\n"
                            "def two():\r\n    return 22\r\n");
    for (const std::string end : {"\r\n", "\n"}) {
        const std::string diff = kFile + "@@ -2 +2,3 @@\n-    return 1" + end + "+    a = 1" + end +
                                 "+    b = 1" + end + "+    return 11" + end +
                                 "@@ -5 +7 @@\n-    return 2\n\\ No newline at end of file\n" +
                                 "+    return 22" + end;
        EXPECT_EQ(changed(diff), "one two");
    }
}

// "What would this patch break", asked before it is applied.
TEST_F(CliDiffLines, APatchThatIsNotAppliedChangesWhatItTakesOut) {
    EXPECT_EQ(changed(kFile + kTwo), "two");
}

// Of a patch by hand the lines are right more often than their numbers.
TEST_F(CliDiffLines, LinesThatStandElsewhereAreFoundInTheOnePlaceTheyHave) {
    const std::string diff = kFile + "@@ -1,3 +1,3 @@" + kTwo.substr(kTwo.find('\n'));
    EXPECT_EQ(changed(diff), "two");
    spit(repo() / "app.py", kEdited);
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(changed(diff), "two") << "applied";
}

// Which definition it is cannot be known, so each may be: said, and never one of them as if it was.
TEST_F(CliDiffLines, LinesTheFileDoesNotHaveChangeAllOfItAndAreTold) {
    for (const auto& [name, hunk] : std::vector<std::pair<std::string, std::string>>{
             {"another file's", "@@ -5,3 +5,3 @@\n def slug():\n-    x\n+    y\n \n"},
             {"blank ones alone", "@@ -40,2 +40,3 @@\n \n \n+x = 1\n"},
             {"no numbers", "@@ def two @@\n def two():\n-    return 2\n+    return 22\n"},
             {"more than the header counts",
              "@@ -5,2 +5,2 @@\n def two():\n-    return 2\n+    return 22\n \n \n def three():\n"
              "-    return 3\n+    return 33\n"}}) {
        SCOPED_TRACE(name);
        const std::string diff = kFile + hunk;
        EXPECT_EQ(changed(diff), "app.py one two three");
        const auto impact = run({"impact", "--diff", "-"}, diff);
        EXPECT_NE(impact.out.find(kNote), std::string::npos) << impact.out;
        const auto affected = run({"affected", "--diff", "-"}, diff);
        EXPECT_NE(affected.err.find(kNote), std::string::npos) << affected.err;
        for (const std::string_view verb : {"impact", "affected"}) {
            const auto json = run({verb, "--diff", "-", "--json"}, diff).json();
            const auto whole = json.root().require("data").field("taken_whole");
            ASSERT_TRUE(whole.present()) << verb;
            ASSERT_EQ(whole.elements().size(), 1U) << verb;
            EXPECT_EQ(whole.elements()[0].as_string(), "app.py");
        }
    }
    const auto fits = run({"impact", "--diff", "-"}, kFile + kTwo);
    EXPECT_EQ(fits.out.find(kNote), std::string::npos) << fits.out;
}

// It changed again after the diff was taken: neither side is what was indexed.
TEST_F(CliDiffLines, AFileThatIsNeitherSideOfTheDiffChangesWhole) {
    spit(repo() / "app.py", "import re\n" + kEdited);
    EXPECT_EQ(changed(kFile + kTwo), "app.py one two three") << "`three` stands at its numbers";
    fs::remove(repo() / "app.py");
    EXPECT_EQ(changed(kFile + kTwo), "app.py one two three") << "gone since";
}

// `git diff | head`, an output limit: what stood after the cut may have been a change of anything,
// and the answer was that of a whole diff, with exit 0.
TEST_F(CliDiffLines, ADiffThatIsCutInAHunkIsNoWholeOne) {
    const std::string whole = kFile +
                              "@@ -1,10 +1,10 @@\n def one():\n-    return 1\n+    return 11\n"
                              " \n \n def two():\n     return 2\n \n \n def three():\n"
                              "-    return 3\n+    return 33\n";
    const auto lines = [&](std::size_t count) {
        std::size_t at = 0;
        for (; count != 0; --count) {
            at = whole.find('\n', at) + 1;
        }
        return whole.substr(0, at);
    };
    constexpr std::string_view note = "the diff is cut short at app.py";
    for (const auto& diff : {lines(6), lines(8), lines(14)}) {
        SCOPED_TRACE(diff);
        const auto affected = run({"affected", "--diff", "-"}, diff);
        EXPECT_EQ(affected.exit, Exit::verdict_false);
        EXPECT_NE(affected.err.find(note), std::string::npos) << affected.err;
        EXPECT_NE(affected.out.find("tests/test_one.py\n"), std::string::npos)
            << "what is there is judged all the same: " << affected.out;
        const auto impact = run({"impact", "--diff", "-"}, diff);
        EXPECT_EQ(impact.exit, Exit::verdict_false);
        EXPECT_NE(impact.out.substr(0, impact.out.find('\n')).find(note), std::string::npos)
            << impact.out;
        // It may have been a change of what `core.py` is tested by: every test is safe to run.
        EXPECT_NE(affected.err.find("every test file is listed: " + std::string(note) +
                                    ", so what else changed is unknown"),
                  std::string::npos)
            << affected.err;
        EXPECT_EQ(std::ranges::count(affected.out, '\n'), 3) << affected.out;
        const auto json = run({"affected", "--diff", "-", "--json"}, diff).json();
        const auto cut = json.root().require("data").field("cut");
        ASSERT_TRUE(cut.present());
        ASSERT_EQ(cut.elements().size(), 1U);
        EXPECT_EQ(cut.elements()[0].as_string(), "app.py");
    }
    const auto fits = run({"affected", "--diff", "-"}, whole);
    EXPECT_EQ(fits.exit, Exit::ok) << fits.err;
    EXPECT_EQ(fits.err.find(note), std::string::npos) << fits.err;
    // In the middle of the name of the next file: which that was nobody knows.
    const auto name = run({"affected", "--diff", "-"}, whole + "diff --git a/core.py b/co");
    EXPECT_EQ(name.exit, Exit::verdict_false) << name.err;
    EXPECT_NE(name.err.find("the diff is cut short at core.py"), std::string::npos) << name.err;
}

// The same where the file has blank lines behind the cut: what was cut off may have replaced them.
TEST_F(CliDiffLines, BlankLinesBehindACutAreNoContext) {
    spit(repo() / "app.py", "def one():\n    return 11\n\n\n\n\n\n\n\n\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"affected", "--diff", "-"},
                       kFile + "@@ -1,10 +1,10 @@\n def one():\n-    return 1\n+    return 11\n");
    EXPECT_EQ(r.exit, Exit::verdict_false);
    EXPECT_NE(r.err.find("the diff is cut short at app.py"), std::string::npos) << r.err;
}

TEST_F(CliDiffLines, ADiffThatIsCutInAHeadIsNoWholeOne) {
    const auto r = run({"affected", "--diff", "-"}, "diff --git a/app.py b/app.py\n--- a/app.py\n");
    EXPECT_EQ(r.exit, Exit::verdict_false);
    EXPECT_NE(r.err.find("the diff is cut short at app.py"), std::string::npos) << r.err;
}

// A patch without context, not applied, whose numbers are old: `two` has the line that `one` is to
// get, and it was `two` that changed.
TEST_F(CliDiffLines, WhereEachSideStandsInAnotherDefinitionAllOfTheFileChanges) {
    const std::string diff = kFile + "@@ -40 +40 @@\n-    return 1\n+    return 2\n";
    EXPECT_EQ(changed(diff), "app.py one two three");
    EXPECT_NE(run({"impact", "--diff", "-"}, diff).out.find(kNote), std::string::npos);
}

// `diff.strip()`: the blank line of context at the end is gone, and nothing with it.
TEST_F(CliDiffLines, ABlankLineAtTheEndIsNoLoss) {
    const auto strip = [](std::string diff) {
        diff.erase(diff.find_last_not_of(" \n") + 1);
        return diff;
    };
    const auto affected = run({"affected", "--diff", "-"}, strip(kFile + kTwo));
    EXPECT_EQ(affected.exit, Exit::ok) << affected.err;
    EXPECT_EQ(affected.err.find("cut"), std::string::npos) << affected.err;
    EXPECT_EQ(changed(strip(kFile + kTwo)), "two");
}

// `git format-patch` signs with `-- `, `git log -p` goes on with the next commit.
TEST_F(CliDiffLines, WhatStandsAfterTheLastHunkIsNoLineOfIt) {
    EXPECT_EQ(changed(kFile + kTwo + "-- \n2.43.0\n\n"), "two");
    EXPECT_EQ(changed(kFile + kTwo + "\ncommit 1f2e\nAuthor: a\n\n    - one\n- two\n"), "two");
}

// A definition put in between two others leaves both as they are; a decorator is of the next one.
TEST_F(CliDiffLines, ABlankLineAtItsEndKeepsAChangeFromTheNextDefinition) {
    EXPECT_EQ(changed(kFile + "@@ -3,3 +3,7 @@ def one():\n \n \n+def mid():\n+    return 5\n+\n+\n"
                              " def two():\n"),
              "app.py");
    EXPECT_EQ(changed(kFile + "@@ -3,3 +3,4 @@ def one():\n \n \n+@cached\n def two():\n"),
              "app.py two");
}

// An import above the first line is code of the file: no definition has it, and who imports the
// file runs it. It was a change of the definition on line 1, and of nothing else.
TEST_F(CliDiffLines, WhatComesAboveTheFirstLineIsOfTheFile) {
    const std::string imports = "@@ -1,2 +1,5 @@\n+import os\n+\n+\n def one():\n     return 1\n";
    EXPECT_EQ(changed(kFile + imports), "app.py");
    EXPECT_EQ(changed(kFile + "@@ -1,2 +1,3 @@\n+@cached\n def one():\n     return 1\n"),
              "app.py one")
        << "no blank line keeps it from the definition";
    EXPECT_EQ(changed(kFile + imports +
                      "@@ -9,2 +12,3 @@ def two():\n def three():\n     return 3\n+three()\n"),
              "app.py three")
        << "the file once, whatever else of it changed";
    spit(repo() / "app.py", "import os\n\n\n" + kApp);
    EXPECT_EQ(changed(kFile + imports), "app.py") << "applied, not indexed";
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(changed(kFile + imports), "app.py") << "indexed";
    EXPECT_EQ(changed(kFile + "@@ -1,5 +1,2 @@\n-import os\n-\n-\n def one():\n     return 1\n"),
              "app.py")
        << "to be taken out";
    spit(repo() / "app.py", kApp);
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    EXPECT_EQ(changed(kFile + "@@ -1,5 +1,2 @@\n-import os\n-\n-\n def one():\n     return 1\n"),
              "app.py")
        << "taken out";
}

} // namespace
} // namespace ulsp::test
