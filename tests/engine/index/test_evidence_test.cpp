// What an answer knows of the tests a change may break (engine/index/test_evidence.hpp): which are
// proven, which only may, and that nothing found is no "none". "0 tests" was printed for a method
// that three places of a test file call, for no edge led there, and was taken for a fact.
#include "../../analysis/endless_text.hpp"
#include "../../analysis/held_clock.hpp"
#include "engine/index/test_evidence.hpp"
#include "engine/render/tests.hpp"
#include "index/far_tests.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using indexer::TestsKnown;
using Files = std::vector<std::pair<std::string, std::string>>;

class TestEvidence : public IndexFixture {
protected:
    /// A repository of `files` alone, and of `namesakes` classes that have a method `_aid` too:
    /// past the 32 candidates a reference may have, no edge records it.
    void load(const Files& files, int namesakes = 0) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        for (int i = 0; i < namesakes; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / ("many/m" + n + ".py"),
                 "class M" + n + ":\n    def _aid(self):\n        return 1\n");
        }
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    indexer::TestEvidence of(const std::vector<std::string>& changed, bool allow_heuristic = false,
                             std::function<bool()> expired = nullptr) const {
        std::vector<std::uint32_t> seeds;
        for (const auto& spec : changed) {
            const auto rows = indexer::resolve_symbol(*snap_, spec);
            EXPECT_FALSE(rows.empty()) << spec;
            for (const auto row : rows) {
                seeds.push_back(snap_->row_node(row));
            }
        }
        const auto im = indexer::impact(*snap_, seeds, 3, allow_heuristic);
        return indexer::test_evidence(*snap_, im, {.root = repo(), .expired = std::move(expired)});
    }

    /// `path:line,line` of each possible test, a guess marked.
    std::vector<std::string> possible(const indexer::TestEvidence& tests) const {
        std::vector<std::string> out;
        for (const auto& test : tests.possible) {
            std::string line(test.path(*snap_));
            for (const auto at : test.lines) {
                line += (at == test.lines.front() ? ":" : ",") + std::to_string(at + 1);
            }
            out.push_back(line + (test.clue == indexer::TestClue::guessed_edge ? " guess" : "") +
                          (test.clue == indexer::TestClue::instance ? " instance" : "") +
                          (test.clue == indexer::TestClue::string ? " string" : ""));
        }
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

using Lines = std::vector<std::string>;

TEST_F(TestEvidence, NamesOverLimitTestsEvenWithoutIndexedTests) {
    const std::string padding(4U << 20, '\n');
    // The name begins in one block that is read and ends in the next.
    const std::string late = padding.substr(3) + "target()\n" + std::string(9, '\n');
    load({{"pkg/target.py", "def target():\n    return 1\n\n\ndef user():\n    return target()\n"},
          {"src/lib.rs", "#[test]\nfn runs_target() { target(); }\n" + padding},
          {"tests/test_late.py", late},
          {"tests/test_none.py", "def test_it():\n    assert a_target()\n" + padding},
          {"tests/test_user.py", padding + "def test_it():\n    assert user()\n"}});
    const auto tests = of({"target"});
    EXPECT_FALSE(tests.any_indexed);
    EXPECT_TRUE(tests.proven.empty());
    EXPECT_FALSE(tests.complete());
    EXPECT_EQ(possible(tests), (Lines{"src/lib.rs", "tests/test_late.py"}));
    for (const auto& each : tests.possible) {
        EXPECT_EQ(each.clue, indexer::TestClue::bounded_prefix);
    }
    EXPECT_EQ(tests.known(), TestsKnown::possible);
    EXPECT_EQ(tests.over_limit, (Lines{"tests/test_user.py"})) << "it runs what calls the change";
    EXPECT_EQ(of({"user"}).over_limit, Lines{});
}

TEST_F(TestEvidence, AnExpiredInlineTestDiscoveryRemainsUnknown) {
    load({{"pkg/target.py", "def target():\n    return 1\n"},
          {"src/lib.rs", "#[test]\nfn checks() {}\n" + std::string(4U << 20, '\n')}});
    unsigned checks = 0;
    const auto tests = of({"target"}, false, [&] { return ++checks > 1; });
    EXPECT_FALSE(tests.complete());
    EXPECT_EQ(tests.over_limit, (Lines{"src/lib.rs"}));
    EXPECT_EQ(tests.known(), TestsKnown::unknown);
}

// What is read of such a file is cut off anywhere, and need not end for the parser.
TEST_F(TestEvidence, AnOversizedFileWithoutAnEndIsNamedAndNotReadForEver) {
    const std::string padding(4U << 20, '\n');
    const std::string test = "#[test]\nfn runs_target() { target(); }\n" + padding;
    load({{"pkg/target.py", "def target():\n    return 1\n"},
          {"src/a.rs", test},
          {"src/b.tsx", analysis::test::endless_tsx() + padding + "target();\n"},
          {"src/c.rs", test}});
    // The parser's time is over in the second file, or what is left of the search's is.
    for (const int look : {50, 100}) {
        const analysis::test::HeldClock clock{std::chrono::milliseconds{look}};
        const auto tests = of({"target"});
        ASSERT_EQ(tests.possible.size(), 1U) << look;
        EXPECT_EQ(tests.possible.front().path(*snap_), "src/a.rs") << look;
        EXPECT_EQ(tests.over_limit, (Lines{"src/b.tsx", "src/c.rs"}))
            << look << ": one limit for all of them";
        EXPECT_FALSE(tests.complete()) << look;
    }
}

/// `Crew._aid`, one proven caller, and a test that calls it on a value nothing types.
Files crew(const std::string& test) {
    return {{"pkg/crew.py", "class Crew:\n    def _aid(self):\n        return 1\n\n"
                            "    def near(self):\n        return self._aid()\n"},
            {"tests/test_crew.py", test}};
}

TEST_F(TestEvidence, APlaceInATestThatNoEdgeExplainsIsAPossibleTest) {
    load(crew("def test_it(crew):\n    assert crew._aid()\n    assert crew._aid() == 1\n"), 40);
    const auto tests = of({"Crew._aid"});
    EXPECT_TRUE(tests.proven.empty());
    EXPECT_EQ(possible(tests), Lines{"tests/test_crew.py:2,3"});
    EXPECT_EQ(tests.known(), TestsKnown::possible);
    EXPECT_EQ(tests.describe(), "none proven, 1 possible");
}

// The whole name of the module stands in none of them. An edge proves the call; a list has none.
TEST_F(TestEvidence, ATestThatNamesAModuleByAPartOfItsNameIsTold) {
    const auto told = [&](const std::string& body) {
        load({{"mix.exs", "defmodule Shop.MixProject do\n  use Mix.Project\nend\n"},
              {"lib/desk.ex", "defmodule Shop.Desk.Braces do\n  def open(x), do: x\nend\n"},
              {"test/desk_test.exs", "defmodule Shop.DeskTest do\n  use ExUnit.Case\n"
                                     "  alias Shop.Desk\n  test \"opens\" do\n    assert " +
                                         body + "\n  end\nend\n"}});
        return of({"Shop.Desk.Braces"});
    };
    EXPECT_EQ(told("Desk.Braces.open(1)").proven, Lines{"test/desk_test.exs"});
    const auto listed = told("[Desk.Braces] != []");
    EXPECT_TRUE(listed.proven.empty());
    EXPECT_EQ(possible(listed), Lines{"test/desk_test.exs:5"});
}

// Nobody was found, which proves nothing: a test may name what depends on the change.
TEST_F(TestEvidence, NoneFoundIsUnknownAndNeverNone) {
    load(crew("def test_other():\n    assert 1\n"), 40);
    const auto tests = of({"Crew._aid"});
    EXPECT_TRUE(tests.possible.empty());
    EXPECT_EQ(tests.known(), TestsKnown::unknown);
    EXPECT_EQ(tests.describe(), "unknown");
    EXPECT_EQ(tests.unread, 0U);
}

TEST_F(TestEvidence, AnIndexWithoutATestSaysThatOfItself) {
    load({{"pkg/crew.py", "def aid():\n    return 1\n"}});
    const auto tests = of({"aid"});
    EXPECT_EQ(tests.known(), TestsKnown::none_indexed);
    EXPECT_EQ(tests.describe(), "none in the index");
}

// A guess ties a test to the change, and proves nothing: it is told, and not as proven.
TEST_F(TestEvidence, ATestThatOnlyAGuessLeadsToIsPossible) {
    load(crew("def test_it(crew):\n    \"\"\"One.\"\"\"\n    assert crew._aid()\n"), 1);
    for (const bool allow : {false, true}) {
        SCOPED_TRACE(allow);
        const auto tests = of({"Crew._aid"}, allow);
        EXPECT_TRUE(tests.proven.empty());
        EXPECT_EQ(possible(tests), Lines{"tests/test_crew.py:3 guess"});
        EXPECT_EQ(tests.describe(), "none proven, 1 possible");
    }
}

// To find the lines a file is read for each: of a name guessed in thousands, all are told and the
// first 50 have theirs.
TEST_F(TestEvidence, OfVeryManyGuessesTheFirstHaveTheirLines) {
    auto files = crew("def test_it(crew):\n    assert crew._aid()\n");
    for (int i = 0; i < 60; ++i) {
        files.emplace_back("tests/test_more" + std::to_string(i) + ".py",
                           "def test_more(crew):\n    assert crew._aid()\n");
    }
    load(files, 1);
    const auto tests = of({"Crew._aid"});
    ASSERT_EQ(tests.possible.size(), 61U);
    EXPECT_EQ(
        std::ranges::count_if(tests.possible, [](const auto& test) { return test.lines.empty(); }),
        11);
    EXPECT_FALSE(tests.possible.front().lines.empty());
}

// One test proven says nothing of the others.
TEST_F(TestEvidence, APossibleTestIsToldBesideAProvenOne) {
    auto files = crew("def test_it(crew):\n    assert crew._aid()\n");
    files.emplace_back("tests/test_near.py", "from pkg.crew import Crew\n\n\n"
                                             "def test_near():\n    crew = Crew()\n"
                                             "    assert crew._aid()\n");
    load(files, 40);
    const auto tests = of({"Crew._aid"});
    EXPECT_EQ(tests.proven, Lines{"tests/test_near.py"});
    EXPECT_EQ(possible(tests), Lines{"tests/test_crew.py:2"});
    EXPECT_EQ(tests.known(), TestsKnown::proven);
    EXPECT_EQ(tests.describe(), "1 proven, 1 possible");
}

// The program's own places are no tests, and `relations` lists them.
TEST_F(TestEvidence, APlaceOutsideTheTestsIsNone) {
    auto files = crew("def test_other():\n    assert 1\n");
    files.emplace_back("pkg/late.py", "def late(crew):\n    return crew._aid()\n");
    load(files, 40);
    EXPECT_EQ(of({"Crew._aid"}).known(), TestsKnown::unknown);
}

// A deadline that is over before a test file was read: how many is said, and never that there is
// none.
TEST_F(TestEvidence, ASearchThatWasCutSaysHowManyFilesItLeft) {
    load(crew("def test_it(crew):\n    assert crew._aid()\n"), 40);
    const auto tests = of({"Crew._aid"}, false, [] { return true; });
    EXPECT_EQ(tests.known(), TestsKnown::unknown);
    EXPECT_EQ(tests.unread, 1U) << "the one test file, and none of the other 41";
}

// Of several changed names each is looked for, and a file is listed once.
TEST_F(TestEvidence, EveryChangedNameIsLookedFor) {
    auto files = crew("def test_it(crew, till):\n    crew._aid()\n    till._bid()\n");
    files.emplace_back("pkg/till.py", "class Till:\n    def _bid(self):\n        return 1\n");
    files.emplace_back("tests/test_till.py", "def test_till(till):\n    till._bid()\n");
    for (int i = 0; i < 40; ++i) {
        const auto n = std::to_string(i);
        files.emplace_back("more/m" + n + ".py",
                           "class T" + n + ":\n    def _bid(self):\n        return 1\n");
    }
    load(files, 40);
    EXPECT_EQ(possible(of({"Crew._aid", "Till._bid"})),
              (Lines{"tests/test_crew.py:2,3", "tests/test_till.py:2"}));
}

// Rust's tests stand in the file they test: its path says nothing, and the function that a test in
// it calls had "0 tests".
TEST_F(TestEvidence, ATestInAFileOfTheProgramIsATest) {
    load({{"Cargo.toml", "[package]\nname = \"x\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "pub fn size() -> u32 {\n    1\n}\n\npub fn twice() -> u32 {\n"
                         "    size() * 2\n}\n\n#[cfg(test)]\nmod tests {\n    use super::*;\n\n"
                         "    #[test]\n    fn doubles() {\n        assert_eq!(twice(), 2);\n    }\n"
                         "}\n"}});
    const auto tests = of({"size"});
    EXPECT_EQ(tests.proven, Lines{"src/lib.rs"});
    EXPECT_EQ(tests.describe(), "1 proven");
}

// Of a file that no path calls a test, what stands in its tests counts and nothing beside it.
TEST_F(TestEvidence, APlaceBesideATestOfTheSameFileIsNone) {
    auto files = crew("def test_other():\n    assert 1\n");
    files.emplace_back("pkg/checks.py", "def late(crew):\n    return crew._aid()\n\n\n"
                                        "def test_own():\n    assert 1\n");
    files.emplace_back("pkg/more.py", "def test_own(crew):\n    assert crew._aid()\n");
    load(files, 40);
    EXPECT_EQ(possible(of({"Crew._aid"})), Lines{"pkg/more.py:2"});
}

// `describe "#_aid"` writes the name in a string alone. It is told where nothing better is, for a
// method is called through what a framework makes of it.
TEST_F(TestEvidence, AStringOfATestCountsWhereNothingElseDoes) {
    load(crew("def test_it(patch):\n    patch(\"pkg.crew.Crew._aid\")\n"), 40);
    const auto tests = of({"Crew._aid"});
    EXPECT_EQ(possible(tests), Lines{"tests/test_crew.py:2 string"});
    EXPECT_EQ(tests.known(), TestsKnown::possible);
}

// An answer that names three of thirty names those worth a look: a place that writes the name
// before a guess, and one with a place before a guess some hops away.
TEST_F(TestEvidence, TheStrongestClueIsFirst) {
    load({{"pkg/till.py", "class Till:\n    def _shut(self):\n        return 1\n\n\n"
                          "class Door:\n    def _shut(self):\n        return 2\n\n\n"
                          "def leave(x):\n    x._shut()\n"},
          {"tests/test_a_far.py",
           "from pkg.till import leave\n\n\ndef test_far(x):\n    leave(x)\n"},
          {"tests/test_near.py", "def test_near(x):\n    x._shut()\n"}});
    EXPECT_EQ(possible(of({"Till._shut"}, true)),
              (Lines{"tests/test_near.py:2 guess", "tests/test_a_far.py guess"}));
    const auto node = snap_->row_node(indexer::resolve_symbol(*snap_, "Till._shut").front());
    const auto each = indexer::test_evidence(*snap_, std::span(&node, 1), 3, {.root = repo()});
    EXPECT_EQ(possible(each.front()),
              (Lines{"tests/test_near.py:2 guess", "tests/test_a_far.py guess"}));
}

// `explore` asks of each symbol apart, within a few hops: the same words for each.
TEST_F(TestEvidence, SymbolsAskedTogetherAreToldApart) {
    auto files = crew("def test_it(crew):\n    assert crew._aid()\n");
    files.emplace_back(
        "tests/test_near.py",
        "from pkg.crew import Crew\n\n\ndef test_near():\n    assert Crew().near()\n");
    load(files, 40);
    const auto node = [&](std::string_view spec) {
        return snap_->row_node(indexer::resolve_symbol(*snap_, spec).front());
    };
    const std::vector<std::uint32_t> asked{node("Crew._aid"), node("Crew.near"),
                                           node("many/m1.py:M1._aid")};
    const auto each = indexer::test_evidence(*snap_, asked, 3, {.root = repo()});
    ASSERT_EQ(each.size(), 3U);
    EXPECT_EQ(each[0].proven, Lines{"tests/test_near.py"});
    EXPECT_EQ(possible(each[0]), Lines{"tests/test_crew.py:2"});
    EXPECT_EQ(each[1].proven, Lines{"tests/test_near.py"});
    EXPECT_EQ(possible(each[1]), Lines{});
    EXPECT_EQ(each[2].describe(), "none proven, 1 possible");
}

// The depth is how far an answer lists what depends on a change. A test six calls away breaks as
// one that stands beside it does, and was not told.
TEST_F(TestEvidence, AProvenTestIsFoundHoweverFar) {
    std::string chain = "def c0():\n    return 1\n";
    for (int i = 1; i < 7; ++i) {
        const auto n = std::to_string(i);
        chain += "\n\ndef c" + n + "():\n    return c" + std::to_string(i - 1) + "()\n";
    }
    load({{"pkg/chain.py", chain},
          {"tests/test_far.py", "from pkg.chain import c6\n\n\ndef test_far():\n    assert c6()\n"},
          {"tests/test_near.py",
           "from pkg.chain import c0\n\n\ndef test_near():\n    assert c0()\n"},
          {"tests/test_other.py", "def test_other():\n    assert 1\n"}});
    const Lines both{"tests/test_near.py", "tests/test_far.py"};
    EXPECT_EQ(of({"c0"}).proven, both);
    const auto node = snap_->row_node(indexer::resolve_symbol(*snap_, "c0").front());
    EXPECT_EQ(
        indexer::test_evidence(*snap_, std::span(&node, 1), 3, {.root = repo()}).front().proven,
        both);
    // What the answer lists of the dependents ends where it was asked to.
    const auto im = indexer::impact(*snap_, {node}, 3, false);
    EXPECT_TRUE(im.deeper);
    EXPECT_LE(im.items.back().depth, 3U);
}

/// Middleware as a web framework runs it: nothing but the server's `app.call` calls any, and
/// `call` is every one's. `Cover.close` is reached from the test that makes a Logger.
Files middleware() {
    return {
        {"web/cover.py", "class Cover:\n    def __init__(self, body):\n"
                         "        self.body = body\n\n"
                         "    def close(self):\n        return self.body.close()\n"},
        {"web/logger.py", "from web.cover import Cover\n\n\nclass Logger:\n"
                          "    def __init__(self, app):\n        self.app = app\n\n"
                          "    def call(self, env):\n        return Cover(self.app.call(env))\n"},
        {"web/plain.py", "class Plain:\n    def call(self, env):\n        return env\n\n"
                         "    def close(self):\n        return 0\n"},
        {"tests/test_logger.py", "from web.logger import Logger\nfrom tests.server import get\n\n\n"
                                 "def test_logs():\n    assert get(Logger(None))\n"},
        {"tests/test_plain.py", "from web.plain import Plain\nfrom tests.server import get\n\n\n"
                                "def test_plain():\n    assert get(Plain())\n"}};
}

// No edge leads from the test to `Cover.close`: the server gets an app, and calls its `call`.
TEST_F(TestEvidence, ATestThatMakesWhatRunsItIsPossible) {
    load(middleware());
    const auto tests = of({"Cover.close"});
    EXPECT_TRUE(tests.proven.empty());
    EXPECT_EQ(possible(tests), Lines{"tests/test_logger.py instance"});
    const auto node = snap_->row_node(indexer::resolve_symbol(*snap_, "Cover.close").front());
    const auto each = indexer::test_evidence(*snap_, std::span(&node, 1), 3, {.root = repo()});
    EXPECT_EQ(possible(each.front()), Lines{"tests/test_logger.py instance"});
}

// Why a test may run the change is the same for every one of them, and was half of the list.
TEST_F(TestEvidence, WhyATestIsPossibleIsSaidOnce) {
    auto files = middleware();
    files.emplace_back("tests/test_more.py",
                       "from web.logger import Logger\nfrom tests.server import get\n\n\n"
                       "def test_more():\n    assert get(Logger(None))\n");
    load(files);
    const auto tests = of({"Cover.close"});
    EXPECT_EQ(possible(tests),
              (Lines{"tests/test_logger.py instance", "tests/test_more.py instance"}));
    EXPECT_EQ(render::test_lines(*snap_, tests, "- ", 20, ""),
              "- possible: tests/test_logger.py (makes an instance of a class that leads there)\n"
              "- possible: tests/test_more.py (as above)\n");
}

// Who calls a method that alone has its name the edges say: what makes an instance adds nothing.
TEST_F(TestEvidence, AnInstanceIsNoClueToAMethodWhoseCallsAreAllKnown) {
    auto files = middleware();
    files[0].second += "\n    def only_here(self):\n        return 2\n";
    load(files);
    EXPECT_EQ(possible(of({"Cover.only_here"})), Lines{});
}

// Of what most of a program stands on, the walk ends after so many edges, and the answer says it: a
// list that is short and does not say so is read as whole.
TEST_F(TestEvidence, AWalkThatRanOutOfStepsSaysSo) {
    std::string chain = "def c0():\n    return 1\n";
    for (int i = 1; i < 40; ++i) {
        const auto n = std::to_string(i);
        chain += "\n\ndef c" + n + "():\n    return c" + std::to_string(i - 1) + "()\n";
    }
    load({{"pkg/chain.py", chain},
          {"tests/test_far.py",
           "from pkg.chain import c39\n\n\ndef test_far():\n    assert c39()\n"}});
    const auto node = snap_->row_node(indexer::resolve_symbol(*snap_, "c0").front());
    const indexer::TestFiles files(*snap_);
    const auto whole = indexer::tests_to_the_end(*snap_, files, std::span(&node, 1), 1000, {});
    EXPECT_EQ(whole.proven.size(), 1U);
    EXPECT_FALSE(whole.bounded);
    const auto part = indexer::tests_to_the_end(*snap_, files, std::span(&node, 1), 20, {});
    EXPECT_TRUE(part.proven.empty());
    EXPECT_TRUE(part.bounded);
    EXPECT_FALSE(part.cut) << "no deadline had a part in it";

    indexer::TestEvidence told;
    told.bounded = true;
    EXPECT_FALSE(told.complete());
    EXPECT_NE(render::tests_open(told).find("more depends on this than the walk to its tests"),
              std::string::npos);
    told.proven = {"tests/test_near.py"};
    EXPECT_EQ(told.describe(), "1 proven, maybe more");
}

TEST_F(TestEvidence, AWalkThatWasStoppedSaysSo) {
    load(middleware());
    const auto tests = of({"Cover.close"}, false, [] { return true; });
    EXPECT_TRUE(tests.cut);
    EXPECT_FALSE(tests.complete());
}

} // namespace
} // namespace ulsp::test
