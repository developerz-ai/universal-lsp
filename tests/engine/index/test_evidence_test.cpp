// What an answer knows of the tests a change may break (engine/index/test_evidence.hpp): which are
// proven, which only may, and that nothing found is no "none". "0 tests" was printed for a method
// that three places of a test file call, for no edge led there, and was taken for a fact.
#include "engine/index/test_evidence.hpp"
#include "index_fixture.hpp"

#include <algorithm>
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
            std::string line = snap_->files()[test.file]->path;
            for (const auto at : test.lines) {
                line += (at == test.lines.front() ? ":" : ",") + std::to_string(at + 1);
            }
            out.push_back(line + (test.clue == indexer::TestClue::guessed_edge ? " guess" : "") +
                          (test.clue == indexer::TestClue::string ? " string" : ""));
        }
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

using Lines = std::vector<std::string>;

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

} // namespace
} // namespace ulsp::test
