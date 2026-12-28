// `limit` cuts the list of dependents and nothing else. The counts, the files, the tests
// and the risk are of the whole walk: "0 tests" from the part of it that was listed sends
// an agent to change what a test covers without running it. What it cuts is on the pages
// after.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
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
                            "file writes a changed name."))
        << impact.text;
    expect_no_zero(impact);
    const auto open = call("explore", R"({"query":"Crew._aid"})");
    EXPECT_TRUE(
        has(open, "; tests unknown: no proven call leads to one, and none writes the name  #"))
        << open.text;
    expect_no_zero(open);
}

TEST_F(EngineMcpImpactTests, AnIndexWithoutATestSaysSo) {
    index({});
    const auto impact = call("impact", R"({"handles":["Crew._aid"]})");
    EXPECT_TRUE(has(impact, "; tests: none in the index")) << impact.text;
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

TEST_F(EngineMcpImpactTests, SettledEditRetainsTestEvidenceAcrossDependentPages) {
    index({{"pkg/till.py", "class Till:\n    def _shut(self):\n        return 1\n"},
           {"pkg/door.py", "class Door:\n    def _shut(self):\n        return 2\n"},
           {"tests/test_till.py", "def test_it(till):\n    assert till._shut()\n"}});
    const auto old = call("impact", R"({"handles":["Till._shut"]})");
    ASSERT_TRUE(has(old, "tests: none proven, 1 possible")) << old.text;
    extracting_.close();
    write_file("tests/test_current.py", "from pkg.till import Till\n\n\n"
                                        "def test_current():\n    assert Till()._shut()\n");
    const auto waiting = call("settle", R"({"timeout_ms":200})");
    EXPECT_TRUE(waiting.text.starts_with("status: partial\n")) << waiting.text;
    extracting_.open();
    const auto settled = call("settle", R"({"timeout_ms":8000})");
    ASSERT_TRUE(settled.text.starts_with("status: ok\n")) << settled.text;
    const auto strict = call("impact", R"({"handles":["Till._shut"],"limit":1})");
    EXPECT_TRUE(has(strict, "dependents (1 certain, +1 uncertain not followed")) << strict.text;
    EXPECT_TRUE(has(strict, "function test_current")) << strict.text;
    EXPECT_FALSE(has(strict, "function test_it")) << strict.text;
    EXPECT_TRUE(has(strict, "- possible: tests/test_till.py:2 (a guessed edge)\n")) << strict.text;
    const auto callers = call("relations", R"({"handle":"Till._shut","allow_heuristic":true})");
    EXPECT_TRUE(has(callers, "(candidate 1 of 2)  at line 2")) << callers.text;
    const auto first = call("impact", R"({"handles":["Till._shut"],"allow_heuristic":true,)"
                                      R"("files_ranges":["missing.py"],"limit":1})");
    ASSERT_TRUE(first.text.starts_with("status: ok\n")) << first.text;
    EXPECT_TRUE(has(first, "pending 0 files")) << first.text;
    EXPECT_TRUE(has(first, "not indexed (1):\n- missing.py")) << first.text;
    EXPECT_TRUE(has(first, "tests (1 proven, 1 possible):\n- tests/test_current.py\n"
                           "- possible: tests/test_till.py:2 (a guessed edge)\n"))
        << first.text;
    EXPECT_TRUE(has(first, "dependents (1 certain, 1 uncertain")) << first.text;
    EXPECT_TRUE(has(first, "function test_current")) << first.text;
    EXPECT_FALSE(has(first, "function test_it")) << first.text;
    const auto calls = first.next();
    const auto page = std::ranges::find_if(calls, [](const auto& c) {
        return c.tool == "impact" && c.arguments.find("\"cursor\"") != std::string::npos;
    });
    ASSERT_NE(page, calls.end()) << first.text;
    EXPECT_NE(page->arguments.find(R"("files_ranges":["missing.py"])"), std::string::npos)
        << page->arguments;
    const auto next = call("impact", page->arguments);
    EXPECT_TRUE(next.text.starts_with("status: ok\n")) << next.text;
    EXPECT_TRUE(has(next, "dependents (1 certain, 1 uncertain")) << next.text;
    EXPECT_TRUE(has(next, "function test_it (tests/test_till.py:1)")) << next.text;
    EXPECT_TRUE(has(next, "(uncertain)")) << next.text;
    EXPECT_TRUE(has(next, "; tests: 1 proven, 1 possible")) << next.text;
    EXPECT_TRUE(has(next, "not indexed: missing.py")) << next.text;
    EXPECT_FALSE(has(next, "function test_current")) << next.text;
    EXPECT_TRUE(next.next().empty()) << next.text;
}

TEST_F(EngineMcpImpactTests, SettledEditReportsAUseWithoutAnEdgeAsPossibleOnly) {
    const auto near = "from pkg.crew import Crew\n\n\ndef test_near():\n    assert Crew().near()\n";
    index({{"tests/test_near.py", near}});
    const auto before = call("impact", R"({"handles":["Crew._aid"]})");
    ASSERT_TRUE(has(before, "tests (1 proven):\n- tests/test_near.py\n")) << before.text;
    write_file("tests/test_dynamic.py", "def test_dynamic(crew):\n    assert crew._aid()\n");
    const auto settled = call("settle", R"({"timeout_ms":8000})");
    ASSERT_TRUE(settled.text.starts_with("status: ok\n")) << settled.text;
    const std::string args = R"({"handles":["Crew._aid"],"allow_heuristic":)";
    for (const auto* allow : {"false", "true"}) {
        const auto after = call("impact", args + allow + "}");
        EXPECT_TRUE(has(after, "tests (1 proven, 1 possible):\n- tests/test_near.py\n"
                               "- possible: tests/test_dynamic.py:2\n"))
            << after.text;
        EXPECT_FALSE(has(after, "function test_dynamic")) << after.text;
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
    EXPECT_TRUE(r.next().empty()) << r.text;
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
