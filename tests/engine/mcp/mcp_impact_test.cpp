// `limit` cuts the list of dependents and nothing else. The counts, the files, the tests
// and the risk are of the whole walk: "0 tests" from the part of it that was listed sends
// an agent to change what a test covers without running it. What it cuts is on the pages
// after.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

class EngineMcpImpact : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        // 30 callers in a file that sorts before the test, which is called last.
        spit(repo() / "big/core.py", "def target():\n    return 1\n");
        std::string callers = "from big.core import target\n";
        for (int i = 0; i < 30; ++i) {
            callers += "\n\ndef c" + std::to_string(100 + i) + "():\n    return target()\n";
        }
        spit(repo() / "big/callers.py", callers);
        spit(repo() / "tests/test_target.py", "from big.callers import c129\n\n\n"
                                              "def test_it():\n    assert c129() == 1\n");
        start();
    }
};

bool has(const ToolCall& answer, std::string_view text) {
    return answer.text.find(text) != std::string::npos;
}

TEST_F(EngineMcpImpact, TheLimitCutsTheListAndNothingElse) {
    const auto whole = call("impact", R"({"handles":["target"]})");
    const auto cut = call("impact", R"({"handles":["target"],"limit":5})");
    ASSERT_TRUE(has(whole, "tests (1 proven):\n- tests/test_target.py")) << whole.text;
    EXPECT_TRUE(has(cut, "tests (1 proven):\n- tests/test_target.py")) << cut.text;
    const auto risk = [](const ToolCall& answer) {
        const auto at = answer.text.find("\nrisk: ") + 1;
        return answer.text.substr(at, answer.text.find('\n', at) - at);
    };
    EXPECT_EQ(risk(cut), risk(whole));
    EXPECT_TRUE(has(cut, "(5 listed)")) << cut.text;
    EXPECT_FALSE(has(whole, " listed)")) << whole.text;
    EXPECT_TRUE(has(cut, " more\n")) << cut.text;
    EXPECT_FALSE(has(cut, "past depth")) << "the depth cut nothing\n" << cut.text;
}

// The next page goes on with the list. A smaller depth, which was offered before, leaves
// the direct dependents of a hub as many as they were.
TEST_F(EngineMcpImpact, WhatTheLimitCutIsOnTheNextPage) {
    const auto first = call("impact", R"({"handles":["target"],"limit":20})");
    const auto count = first.text.find("→ ") + std::string_view("→ ").size();
    const auto all = first.text.substr(count, first.text.find(" dependents") - count);
    EXPECT_TRUE(has(first, "(20 listed)")) << first.text;
    ASSERT_EQ(first.next().size(), 1U) << first.text;
    const auto rest = call("impact", first.next().front().arguments);
    EXPECT_TRUE(has(rest, all + " dependents")) << rest.text;
    EXPECT_TRUE(has(rest, "(21-" + all + " listed)")) << rest.text;
    EXPECT_FALSE(has(rest, "risk: ")) << "said on the first page\n" << rest.text;
    EXPECT_TRUE(rest.next().empty()) << rest.text;
}

TEST_F(EngineMcpImpact, TheDepthSaysThatMoreIsPastIt) {
    const auto near = call("impact", R"({"handles":["target"],"depth":1})");
    EXPECT_TRUE(has(near, "; more past depth 1")) << near.text;
    // It bounds what is listed. The test is two calls further, and breaks all the same.
    EXPECT_TRUE(has(near, "\ntests (1 proven):\n- tests/test_target.py\n")) << near.text;
}

/// `Crew._aid` and its one proven caller, `users` that call it on a value nothing types, and 40
/// methods of that name: past the 32 candidates a reference may have, no edge records those.
class EngineMcpImpactTests : public ulsp::test::McpFixture {
protected:
    void index(const std::vector<std::pair<std::string, std::string>>& users) {
        ulsp::test::fs::remove_all(repo());
        spit(repo() / "pkg/crew.py", "class Crew:\n    def _aid(self):\n        return 1\n\n"
                                     "    def near(self):\n        return self._aid()\n");
        for (int i = 0; i < 40; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / ("many/m" + n + ".py"),
                 "class M" + n + ":\n    def _aid(self):\n        return 1\n");
        }
        for (const auto& [path, text] : users) {
            spit(repo() / path, text);
        }
        clock_.pass(std::chrono::hours{1});
        start();
    }

    /// No answer has a number of tests that reads as "there is none".
    static void expect_no_zero(const ToolCall& answer) {
        for (const std::string_view zero :
             {" 0 tests", "tests 0", "tests (0", "tests: 0", "no tests"}) {
            EXPECT_FALSE(has(answer, zero)) << zero << "\n" << answer.text;
        }
    }
};

constexpr const char* kDiff = "--- a/pkg/crew.py\\n+++ b/pkg/crew.py\\n@@ -3 +3 @@\\n"
                              "-        return 1\\n+        return 2\\n";

// An agent that writes a diff by hand gets the lines right and the numbers wrong: `near` stands at
// line 6, and the answer was about it, with a risk class and its tests.
TEST_F(EngineMcpImpactTests, ADiffIsAboutTheLinesItHasAndNotTheirNumbers) {
    index({});
    const auto of = [&](const std::string& hunk, const std::string& more = {}) {
        return call("impact", R"({"diff":"--- a/pkg/crew.py\n+++ b/pkg/crew.py\n@@ -6 +6 @@\n)" +
                                  hunk + "\"" + more + "}");
    };
    const auto changed = [](const ToolCall& r) { return r.text.substr(0, r.text.find("\nrisk:")); };
    const auto moved = of("-        return 1\\n+        return 2\\n");
    EXPECT_TRUE(has(moved, "\nchanged (1):\n")) << moved.text;
    EXPECT_NE(changed(moved).find("Crew._aid (pkg/crew.py:2)"), std::string::npos) << moved.text;

    const std::string elsewhere = "-        return 7\\n+        return 8\\n";
    const auto whole = of(elsewhere);
    EXPECT_TRUE(has(whole, "\nchanged (4):\n- file pkg/crew.py")) << whole.text;
    EXPECT_NE(changed(whole).find("the lines of the diff are not those of pkg/crew.py as it is "
                                  "indexed: every definition of it is taken as changed"),
              std::string::npos)
        << whole.text;
    EXPECT_NE(
        whole.text.substr(0, whole.text.find("\nindex:")).find("the diff does not fit 1 file"),
        std::string::npos)
        << whole.text;
    const auto tests = of(elsewhere, R"(,"list":"tests")");
    EXPECT_TRUE(has(tests, "the lines of the diff are not those of pkg/crew.py")) << tests.text;
}

// The index is of the text after the diff, where `aid` is `help`. Who still calls it breaks for
// sure, and the answer was "0 dependents", and that no code of a test file writes a changed name.
TEST_F(EngineMcpImpactTests, WhatTheDiffRenamesIsLookedForByTheNameItHad) {
    index({{"pkg/ship.py", "def help():\n    return 1\n\n\ndef near():\n    return 2\n"},
           {"tests/test_aid.py", "from pkg.ship import aid\n\n\ndef test_a():\n    aid()\n"}});
    const std::string diff = R"("diff":"--- a/pkg/ship.py\n+++ b/pkg/ship.py\n@@ -1,2 +1,2 @@\n)"
                             R"(-def aid():\n+def help():\n     return 1\n")";
    const auto r = call("impact", "{" + diff + "}");
    EXPECT_TRUE(has(r,
                    "gone (1):\n- function aid (pkg/ship.py:1 before the diff), still written at "
                    "tests/test_aid.py:1, 5\n"))
        << r.text;
    EXPECT_TRUE(has(r, "- possible: tests/test_aid.py:1, 5\n")) << r.text;
    EXPECT_TRUE(has(r, "1 definition is gone, still written in 1 file")) << r.text;
    EXPECT_FALSE(has(r, "no code of a test file in the index writes")) << r.text;
    const auto tests = call("impact", "{" + diff + R"(,"list":"tests"})");
    EXPECT_TRUE(has(tests, "\n- tests/test_aid.py\n")) << tests.text;
    // Followed, it is a dependent like any other guess, and so is what the test is asked with.
    const auto wide = call("impact", "{" + diff + R"(,"allow_heuristic":true})");
    EXPECT_TRUE(has(wide, "function test_a ")) << wide.text;
    ASSERT_FALSE(r.next().empty()) << r.text;
    EXPECT_NE(r.next().front().arguments.find("pkg/ship.py"), std::string::npos)
        << "no handle names what is gone: " << r.text;
}

// The header counts lines that an output limit took away: the answer is about a part of the diff.
TEST_F(EngineMcpImpactTests, ADiffThatIsCutInAHunkSaysSo) {
    index({{"tests/test_other.py", "def test_other():\n    assert 1\n"}});
    const std::string diff = R"("diff":"--- a/pkg/crew.py\n+++ b/pkg/crew.py\n@@ -1,6 +1,6 @@\n)"
                             R"( class Crew:\n     def _aid(self):\n-        return 1\n")";
    const auto r = call("impact", "{" + diff + "}");
    EXPECT_TRUE(has(r, "Crew._aid (pkg/crew.py:2)")) << r.text;
    EXPECT_TRUE(has(r, "; the diff is cut short\n")) << r.text;
    EXPECT_TRUE(has(r, "\nthe diff is cut short at pkg/crew.py: ")) << r.text;
    const auto tests = call("impact", "{" + diff + R"(,"list":"tests"})");
    EXPECT_TRUE(has(tests, "the diff is cut short at pkg/crew.py: ")) << tests.text;
    EXPECT_TRUE(has(tests, "summary: every test file (1) to run, ")) << tests.text;
    for (const auto& answer : {r, tests}) { // and the same call has no more to say in a second
        EXPECT_TRUE(answer.text.starts_with("status: partial\n")) << answer.text;
        EXPECT_FALSE(has(answer, "retry_after")) << answer.text;
    }
}

// Three lines of a test call it, and no edge says so: the headline and the risk said "0 tests",
// and an agent changed the method without running the one file that tests it.
TEST_F(EngineMcpImpactTests, ATestThatOnlyWritesTheNameIsPossibleInEveryAnswer) {
    index({{"tests/test_crew.py", "def test_it(crew):\n    assert crew._aid()\n\n\n"
                                  "def test_more(crew):\n    assert crew._aid() == 1\n"}});
    for (const auto& answer : {call("impact", R"({"handles":["Crew._aid"]})"),
                               call("impact", std::string(R"({"diff":")") + kDiff + R"("})"),
                               call("impact", R"({"files_ranges":["pkg/crew.py:3"]})")}) {
        const auto summary = answer.text.substr(0, answer.text.find("\nindex:"));
        EXPECT_NE(summary.find("; tests: none proven, 1 possible"), std::string::npos)
            << answer.text;
        EXPECT_TRUE(has(answer, ", tests none proven, 1 possible)\n")) << answer.text;
        EXPECT_TRUE(has(answer, "\ntests (none proven, 1 possible):\n"
                                "- possible: tests/test_crew.py:2, 6\n"))
            << answer.text;
        expect_no_zero(answer);
    }
    const auto open = call("explore", R"({"query":"Crew._aid"})");
    EXPECT_TRUE(has(open, "; tests: none proven, 1 possible: `tests/test_crew.py:2, 6`"))
        << open.text;
    expect_no_zero(open);
}

TEST_F(EngineMcpImpactTests, NoTestFoundIsUnknownInEveryAnswer) {
    index({{"tests/test_other.py", "def test_other():\n    assert 1\n"}});
    const auto impact = call("impact", R"({"handles":["Crew._aid"]})");
    EXPECT_TRUE(has(impact, "; tests: unknown")) << impact.text;
    EXPECT_TRUE(has(impact, ", tests unknown)\n")) << impact.text;
    EXPECT_TRUE(has(impact, "\ntests (unknown):\n- no edge leads to a test, and no code of a test "
                            "file in the index writes a changed name."))
        << impact.text;
    expect_no_zero(impact);
    const auto open = call("explore", R"({"query":"Crew._aid"})");
    EXPECT_TRUE(has(
        open,
        "; tests unknown: no proven call leads to one, and none in the index writes the name  #"))
        << open.text;
    expect_no_zero(open);
}

// Of the tests that run a function, proven edges find under half in the projects where that was
// recorded (docs/engine/evals.md), and "1 proven" was read as "that is the one to run".
TEST_F(EngineMcpImpactTests, TheProvenTestsSayWhereTheOthersAre) {
    index({{"tests/test_crew.py", "from pkg.crew import Crew\n\n\ndef test_it():\n"
                                  "    assert Crew()._aid()\n"}});
    const auto impact = call("impact", R"({"handles":["Crew._aid"]})");
    EXPECT_TRUE(has(impact,
                    "tests (1 proven):\n- tests/test_crew.py\n- a wider list of tests to run: "
                    "the same call with \"list\":\"tests\"\n"))
        << impact.text;
    // One that says it anyway says it once.
    const auto listed = call("impact", R"({"handles":["Crew._aid"],"list":"tests"})");
    EXPECT_FALSE(has(listed, "a wider list of tests to run")) << listed.text;
}

// Guesses alone lead to most of the tests there are, and the list read as if it were a short one.
TEST_F(EngineMcpImpactTests, AListOfMostTestsSaysSo) {
    std::vector<std::pair<std::string, std::string>> files{
        {"pkg/till.py", "class Till(Desk):\n    def shut(self):\n        return 1\n"},
        {"pkg/door.py", "class Door(Desk):\n    def shut(self):\n        return 2\n"},
        {"tests/test_till.py", "from pkg.till import Till\n\n\n"
                               "def test_till():\n    assert Till().shut()\n"}};
    for (int i = 100; i < 130; ++i) { // the last eight have nothing to do with it
        files.emplace_back("tests/test_any" + std::to_string(i) + ".py",
                           i < 122 ? "def test_any(x):\n    assert x.shut()\n"
                                   : "def test_any():\n    assert 1\n");
    }
    index(files);
    const auto tests = call("impact", R"({"handles":["Till.shut"],"list":"tests"})");
    EXPECT_TRUE(has(tests, "summary: 23 test files to run, 1 of them tied to the change by proven "
                           "edges; 23 of all 31 test files are selected\n"))
        << tests.text;
    // No less are where the answer has room for five.
    const auto few = call("impact", R"({"handles":["Till.shut"],"list":"tests","limit":5})");
    EXPECT_TRUE(has(few, "; 23 of all 31 test files are selected\n")) << few.text;
    EXPECT_TRUE(has(few, "\n- ... 18 more (the same call with cursor ")) << few.text;
}

TEST_F(EngineMcpImpactTests, AnIndexWithoutATestSaysSo) {
    index({});
    const auto impact = call("impact", R"({"handles":["Crew._aid"]})");
    EXPECT_TRUE(has(impact, "; tests: none in the index")) << impact.text;
    EXPECT_FALSE(has(impact, "a wider list of tests to run")) << impact.text;
    const auto open = call("explore", R"({"query":"Crew._aid"})");
    EXPECT_TRUE(has(open, "; no test file in the index  #")) << open.text;
}

// More than may be parsed for it: how many files were left is said, never that there are none.
TEST_F(EngineMcpImpactTests, TestFilesThatWereNotReadAreCounted) {
    std::string padding;
    while (padding.size() < std::size_t{600} << 10) {
        padding += "# nothing is said here\n";
    }
    std::vector<std::pair<std::string, std::string>> tests;
    for (int i = 0; i < 8; ++i) { // files of one text are read once
        const auto n = std::to_string(i);
        tests.emplace_back("tests/test_big" + n + ".py",
                           "def test_big" + n + "(crew):\n    assert crew._aid()\n" + padding);
    }
    index(tests);
    const auto impact = call("impact", R"({"handles":["Crew._aid"]})");
    EXPECT_TRUE(has(impact, "tests (unknown):\n- not read: 8 test files that may write the name\n"))
        << impact.text;
    // Of the symbol it is asked about `explore` reads more, and says how much it did not.
    const auto open = call("explore", R"({"query":"Crew._aid"})");
    EXPECT_TRUE(has(open, "; tests: none proven, 1 possible: `tests/test_big0.py:2` (not read: 7 "
                          "test files that may write the name)  #"))
        << open.text;
}

// A guess is followed on request, and stays a guess.
TEST_F(EngineMcpImpactTests, AGuessedTestIsNeverCountedAsProven) {
    index({{"pkg/till.py", "class Till:\n    def _shut(self):\n        return 1\n"},
           {"pkg/door.py", "class Door:\n    def _shut(self):\n        return 2\n"},
           {"tests/test_till.py", "def test_it(till):\n    assert till._shut()\n"}});
    for (const std::string allow : {"false", "true"}) {
        SCOPED_TRACE(allow);
        const auto impact =
            call("impact", R"({"handles":["Till._shut"],"allow_heuristic":)" + allow + "}");
        EXPECT_TRUE(has(impact, "; tests: none proven, 1 possible")) << impact.text;
        EXPECT_TRUE(has(impact, "- possible: tests/test_till.py:2 (a guessed edge)\n"))
            << impact.text;
        EXPECT_TRUE(has(impact, "\nrisk: medium (")) << "as without a test\n" << impact.text;
    }
}

/// `base` and what uses it: 30 functions, and 500 tests with names that fill an answer. The one
/// that calls it itself sorts last.
class EngineMcpImpactRoom : public ulsp::test::McpFixture {
protected:
    static constexpr int kTests = 500;

    void SetUp() override {
        spit(repo() / "src/base.ts", "export function base(): number {\n  return 1;\n}\n");
        std::string users = "import { base } from './base';\n";
        for (int i = 0; i < 30; ++i) {
            users +=
                "export function user" + std::to_string(100 + i) + "() {\n  return base();\n}\n";
        }
        spit(repo() / "src/users.ts", users);
        for (int i = 0; i < kTests; ++i) {
            spit(repo() / ("test/some_longer_test_file_name_number_" + std::to_string(1000 + i) +
                           ".test.ts"),
                 "import { user100 } from '../src/users';\nit('works', () => {\n  "
                 "user100();\n});\n");
        }
        spit(repo() / "test/zz_nearest.test.ts",
             "import { base } from '../src/base';\nit('works', () => {\n  base();\n});\n");
        clock_.pass(std::chrono::hours{1});
        start();
    }

    static constexpr const char* kBase =
        "--- a/src/base.ts\\n+++ b/src/base.ts\\n@@ -2 +2 @@\\n-  return 1;\\n+  return 2;\\n";
};

// The tests stood before the dependents, by their names, and took the whole answer: of 30
// dependents none was seen, and the cursor that leads to them was cut off with them.
TEST_F(EngineMcpImpactRoom, ManyTestsTakeNoRoomFromTheDependents) {
    const auto r = call("impact", std::string(R"({"diff":")") + kBase + "\"}");
    EXPECT_FALSE(has(r, "[truncated")) << r.text;
    for (int i = 0; i < 30; ++i) {
        EXPECT_TRUE(has(r, "function user" + std::to_string(100 + i))) << i << r.text;
    }
    EXPECT_LT(r.text.find("\ndependents ("), r.text.find("\ntests (")) << r.text;
    EXPECT_TRUE(has(r, "tests (501 proven):\n- test/zz_nearest.test.ts\n")) << "the nearest first\n"
                                                                            << r.text;
    EXPECT_TRUE(has(r, " more (the same call with \"list\":\"tests\" has every one)")) << r.text;
    EXPECT_FALSE(has(r, "a wider list of tests to run")) << "said once\n" << r.text;
    EXPECT_TRUE(has(r, "files (")) << r.text;
}

TEST_F(EngineMcpImpactRoom, EveryTestToRunIsOnAPageOfTheTestsList) {
    auto page = call("impact", std::string(R"({"list":"tests","diff":")") + kBase + "\"}");
    EXPECT_TRUE(has(page, "501 test files to run, 501 of them tied to the change")) << page.text;
    EXPECT_TRUE(has(page, "nearest first):\n- test/zz_nearest.test.ts\n")) << page.text;
    std::set<std::string> found;
    for (int pages = 0; pages < 20; ++pages) {
        EXPECT_FALSE(has(page, "[truncated")) << page.text;
        for (std::size_t at = page.text.find("\n- test/"); at != std::string::npos;
             at = page.text.find("\n- test/", at + 1)) {
            const auto begin = at + 3;
            found.insert(page.text.substr(begin, page.text.find('\n', begin) - begin));
        }
        if (page.next().empty()) {
            break;
        }
        page = call("impact", page.next().front().arguments);
    }
    EXPECT_EQ(found.size(), 501U);
}

// Asked by the symbols of the diff, the next page was one of a shorter list: that nobody knows what
// a path outside the index breaks was gone with the diff.
TEST_F(EngineMcpImpactRoom, ThePagesOfAnUnboundedDiffAreAskedByTheDiff) {
    const std::string diff =
        std::string(kBase) + "--- a/bun.lock\\n+++ b/bun.lock\\n@@ -1 +1 @@\\n" + "-a\\n+b\\n";
    const auto r = call("impact", R"({"list":"tests","diff":")" + diff + "\"}");
    EXPECT_TRUE(has(r, "every test file (503) to run")) << r.text;
    EXPECT_TRUE(has(r, " more (the same call with cursor \"p")) << r.text;
    const auto next = r.next();
    ASSERT_EQ(next.size(), 1U) << r.text;
    EXPECT_EQ(next.front().tool, "impact");
    EXPECT_NE(next.front().arguments.find(diff), std::string::npos) << r.text;
    const auto page = call("impact", next.front().arguments);
    EXPECT_TRUE(has(page, "every test file (503) to run")) << page.text;
}

// The same list as `ulsp affected`: a lockfile bounds nothing, though it is no symbol.
TEST_F(EngineMcpImpactRoom, OfAChangeThatNothingBoundsTheListSaysWhy) {
    const auto r = call("impact", R"({"list":"tests","files_ranges":["bun.lock"]})");
    EXPECT_TRUE(has(r, "every test file (503) to run, 0 of them tied")) << r.text;
    EXPECT_TRUE(has(r, "bun.lock is not indexed, so what depends on it is unknown")) << r.text;
    EXPECT_TRUE(has(r, "- test/some_longer_test_file_name_number_1000.test.ts\n")) << r.text;
}

/// 30 functions, each with a test, and no time to look for them.
class EngineMcpImpactCut : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "src/base.ts", "export function base(): number {\n  return 1;\n}\n");
        for (int i = 0; i < 30; ++i) {
            const auto n = std::to_string(100 + i);
            spit(repo() / ("test/base" + n + ".test.ts"),
                 "import { base } from '../src/base';\nexport function run" + n +
                     "() {\n  return base();\n}\nit('works', () => {\n  run" + n + "();\n});\n");
        }
        clock_.pass(std::chrono::hours{1});
        start(true, std::chrono::milliseconds{0});
    }
};

// A cursor into a list that the deadline cut is a place in another one by the next answer.
TEST_F(EngineMcpImpactCut, AListTheDeadlineCutHasNoNextPage) {
    for (const std::string of : {R"("files_ranges":["src/base.ts:2"])", R"("handles":["base"])"}) {
        const auto r = call("impact", R"({"list":"tests","limit":10,)" + of + "}");
        EXPECT_TRUE(r.text.starts_with("status: partial\n")) << r.text;
        EXPECT_TRUE(has(r, " more (the deadline cut the search: ask again, without a cursor)\n"))
            << r.text;
        auto next = r.next();
        // Where the disk was not looked at since the start, that comes first.
        std::erase_if(next, [](const auto& call) { return call.tool == "settle"; });
        ASSERT_EQ(next.size(), 1U) << r.text;
        EXPECT_EQ(next.front().tool, "impact");
        EXPECT_EQ(next.front().arguments.find("cursor"), std::string::npos) << r.text;
        EXPECT_NE(next.front().arguments.find(of), std::string::npos) << r.text;
        EXPECT_NE(next.front().arguments.find(R"("list":"tests")"), std::string::npos) << r.text;
    }
}

/// 200 functions with names so long that they alone fill an answer, and 60 tests of them.
class EngineMcpImpactFull : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "src/base.ts", "export function base(): number {\n  return 1;\n}\n");
        std::string users = "import { base } from './base';\n";
        for (int i = 0; i < 200; ++i) {
            users += "export function user" + std::to_string(100 + i) + std::string(90, 'x') +
                     "() {\n  return base();\n}\n";
        }
        spit(repo() / "src/users.ts", users);
        for (int i = 0; i < 60; ++i) {
            spit(repo() / ("test/number_" + std::to_string(100 + i) + ".test.ts"),
                 "import { base } from '../src/base';\nit('works', () => {\n  base();\n});\n");
        }
        clock_.pass(std::chrono::hours{1});
        start();
    }
};

// The other way round: the dependents end early enough for the tests, the files and the cursor.
TEST_F(EngineMcpImpactFull, ManyDependentsLeaveTheirRoomToTheTests) {
    const auto r = call("impact", R"({"limit":200,"files_ranges":["src/base.ts:2"]})");
    EXPECT_FALSE(has(r, "[truncated")) << r.text;
    EXPECT_TRUE(has(r, "\ntests (60 proven):\n- test/number_100.test.ts\n")) << r.text;
    EXPECT_TRUE(has(r, "\nfiles (62):\n")) << r.text;
    ASSERT_FALSE(r.next().empty()) << r.text;
    EXPECT_NE(r.next().front().arguments.find("cursor"), std::string::npos) << r.text;
}

class EngineMcpImpactRails : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "app/models/line.rb", "class Line < ActiveRecord::Base\nend\n");
        spit(repo() / "app/models/order.rb",
             "class Order < ActiveRecord::Base\n  has_many :lines\n\n  def size\n"
             "    lines.count\n  end\nend\n");
        for (const auto& [name, call] :
             {std::pair{"size", "Order.new.size"}, std::pair{"sign", "Order.new.sign"}}) {
            spit(repo() / "test" / (std::string(name) + "_test.rb"),
                 "class OrderTest < Minitest::Test\n  def test_" + std::string(name) +
                     "\n    assert " + call + "\n  end\nend\n");
        }
        start();
    }
};

// Order has lines: what names Order was a proven dependent of Line, and all that has an order too.
TEST_F(EngineMcpImpactRails, WhatHasAnAssociationIsFollowedToWhatCallsIt) {
    const auto r = call("impact", R"({"handles":["app/models/line.rb:Line"],"depth":3})");
    EXPECT_TRUE(has(r, "app/models/order.rb")) << r.text;
    EXPECT_TRUE(has(r, "tests (1 proven, 1 possible):\n- test/size_test.rb\n"
                       "- possible: test/sign_test.rb (a guessed edge)\n"))
        << r.text;
    const auto relations = [&](const std::string& depth) {
        return call("relations", R"({"handle":"app/models/line.rb:Line",)"
                                 R"("direction":"references","depth":)" +
                                     depth + "}");
    };
    const auto far = relations("3");
    EXPECT_TRUE(has(far, "app/models/order.rb")) << far.text;
    EXPECT_TRUE(has(far, "test/size_test.rb")) << far.text;
    EXPECT_FALSE(has(far, "test/sign_test.rb")) << far.text;
    const auto near = relations("1");
    EXPECT_TRUE(has(near, "app/models/order.rb")) << near.text;
    EXPECT_FALSE(has(near, "size")) << "of one hop the edges are told as they are\n" << near.text;
}

} // namespace
