// An answer whose searches take all the time there is still has what it knew before them: the
// source that was asked for, and the uses the index lists. On a busy machine `explore` read five
// files, looked for their tests until the deadline, and then showed none of them.
#include "../core/looked_at_clock.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <string_view>

namespace {

using std::chrono::milliseconds;
using ulsp::test::spit;

std::size_t times(std::string_view text, std::string_view what) {
    std::size_t n = 0;
    for (auto at = text.find(what); at != text.npos; at = text.find(what, at + 1)) {
        ++n;
    }
    return n;
}

/// N of "the deadline stopped the search for the name: N files were not read"; 0: none says it.
int unread(std::string_view text) {
    constexpr std::string_view before = "the deadline stopped the search for the name: ";
    const auto at = text.find(before);
    return at == std::string_view::npos
               ? 0
               : std::stoi(std::string(text.substr(at + before.size(), std::size_t{8})));
}

/// The files of EngineMcpLate that a search for `open_till` reads one by one.
constexpr int late_files = 300;

class EngineMcpLate : public ulsp::test::McpFixture {
protected:
    /// `open_till` is called for certain in one file, and written in 300 where nothing says what
    /// it means there: each of those is a look at the clock at least.
    void SetUp() override {
        spit(repo() / "app/till.py", "def open_till():\n    return 1\n\n\n"
                                     "def shut_till():\n    return 2\n");
        spit(repo() / "app/desk.py", "from app.till import open_till, shut_till\n\n\n"
                                     "def desk():\n    open_till()\n    return shut_till()\n");
        for (int i = 0; i < late_files; ++i) {
            const auto n = std::to_string(100 + i);
            spit(repo() / ("late/m" + n + ".py"),
                 "def run" + n + "(plugin):\n    return plugin.open_till()\n");
        }
        start(true, deadline_);
    }

    milliseconds deadline_ = ulsp::mcp::default_deadline;

    /// `query`, answered while a clock looked at `looks` times is not past the deadline.
    ulsp::render::Frame explored(const std::string& query, int looks) {
        auto& host = session_->workspace("");
        const ulsp::test::LookedAtClock clock;
        const ulsp::mcp::ToolEnv env{
            host.latest(), repo(), ulsp::mcp::Deadline(clock, milliseconds{looks}),
            nullptr,       &host,  {}};
        ulsp::mcp::ExploreParams asked;
        asked.query = query;
        return ulsp::mcp::explore(env, asked);
    }
};

TEST_F(EngineMcpLate, HalfOfADeadlineIsHalfOfWhatIsLeft) {
    ulsp::core::FakeClock clock;
    const ulsp::mcp::Deadline whole(clock, milliseconds{800});
    const auto half = whole.half();
    EXPECT_EQ(half.left(), milliseconds{400});
    clock.advance(milliseconds{399});
    EXPECT_FALSE(half.passed());
    clock.advance(milliseconds{1});
    EXPECT_TRUE(half.passed());
    EXPECT_FALSE(whole.passed());
    EXPECT_EQ(whole.half().left(), milliseconds{200});
    clock.advance(milliseconds{400});
    EXPECT_TRUE(whole.half().passed()) << "of nothing left there is no half";

    std::stop_source gone;
    const ulsp::mcp::Deadline called(clock, milliseconds{800}, gone.get_token());
    const auto of_called = called.half();
    gone.request_stop();
    EXPECT_TRUE(of_called.passed()) << "whoever asked has gone";
}

TEST_F(EngineMcpLate, ExploreShowsTheSourceWhenItsSearchesTookAllTheTime) {
    for (const int looks : {0, 1, 20, 100, 200}) {
        SCOPED_TRACE(looks);
        const auto f = explored("open_till shut_till", looks);
        EXPECT_EQ(f.status, "partial") << f.summary;
        EXPECT_EQ(times(f.body, "**`app/till.py`** — open_till(function), shut_till(function)"), 1U)
            << f.body;
        EXPECT_EQ(times(f.body, "\n1\tdef open_till():\n2\t    return 1\n"), 1U) << f.body;
        EXPECT_EQ(times(f.body, "\n5\tdef shut_till():\n6\t    return 2\n"), 1U) << f.body;
        EXPECT_NE(f.summary.find("; source for 2,"), std::string::npos) << f.summary;
    }
}

// What an edge says needs no search: it is not lost to one that did not end.
TEST_F(EngineMcpLate, ExploreListsTheUsesItKnowsWhenItsSearchesTookAllTheTime) {
    const auto f = explored("open_till shut_till", 0);
    EXPECT_NE(f.body.find("**Uses of `open_till`** (301; 300 uncertain, each the only fit)\n\n"
                          "- app/desk.py:5\n- late/m100.py:2 (uncertain)\n"),
              std::string::npos)
        << f.body;
    EXPECT_NE(f.body.find("**Uses of `shut_till`** (1)\n\n"
                          "- app/desk.py:6 in `desk`: `return shut_till()`\n"),
              std::string::npos)
        << f.body;
}

// Seven symbols each said of the same 2,170 files that they were not read, and of the same tests
// that nobody had looked for them.
TEST_F(EngineMcpLate, WhatHoldsForEachSymbolIsSaidOnceInEachList) {
    const auto f = explored("open_till shut_till", 0);
    const auto uses = f.body.find("**Uses of `");
    ASSERT_NE(uses, std::string::npos) << f.body;
    constexpr std::string_view why =
        "; unexplained: unknown, the deadline stopped the search for the name: "
        "306 files were not read";
    const std::string_view blast = std::string_view(f.body).substr(0, uses);
    EXPECT_EQ(times(blast, why), 1U) << blast;
    EXPECT_EQ(times(blast, "; tests unknown: the deadline stopped the walk to them  #"), 1U)
        << blast;
    EXPECT_EQ(times(blast, "; unexplained: as above; tests unknown: as above  #"), 1U) << blast;
    // The first of a list says it whole, whatever stands in another list or was cut from it.
    const std::string_view listed = std::string_view(f.body).substr(uses);
    EXPECT_EQ(times(listed, why), 1U) << listed;
    EXPECT_EQ(times(listed, "; unexplained: as above\n"), 1U) << listed;
}

// The first search is as long as the repository is large. The second asks about the same names and
// lists what it finds, so it has its turn.
TEST_F(EngineMcpLate, NoSearchOfExploreTakesTheTimeOfTheNext) {
    const auto f = explored("open_till", 200);
    EXPECT_EQ(f.status, "partial");
    const auto uses = f.body.find("**Uses of `open_till`**");
    ASSERT_NE(uses, std::string::npos) << f.body;
    const int left = unread(std::string_view(f.body).substr(uses));
    EXPECT_GT(left, 0) << f.body;
    EXPECT_LT(left, late_files) << "none was read" << f.body;
}

TEST_F(EngineMcpLate, ExploreWithTimeForAllOfItSaysNothingOfADeadline) {
    const auto f = explored("open_till shut_till", 1'000'000);
    EXPECT_EQ(f.status, "ok");
    EXPECT_EQ(f.body.find("deadline"), std::string::npos) << f.body;
}

/// The tools themselves, on a clock that a look at it moves on.
class EngineMcpLateTools : public EngineMcpLate {
protected:
    void SetUp() override {
        // 300 callers to walk, and as many documents to read. The file of those callers is the last
        // that a search comes to: each place in it is a look at the clock.
        std::string callers = "from app.till import open_till\n";
        for (int i = 0; i < 300; ++i) {
            const auto n = std::to_string(100 + i);
            callers += "\n\ndef step" + n + "():\n    return open_till()\n";
            spit(repo() / ("docs/d" + n + ".md"), "# Page " + n + "\n\nNothing of note.\n");
        }
        spit(repo() / "zoo/steps.py", callers);
        spit(repo() / "tests/test_till.py",
             "def test_opens(plugin):\n    assert plugin.open_till() == 1\n");
        tool_clock_ = &looked_at_;
        deadline_ = milliseconds{250};
        EngineMcpLate::SetUp();
    }

    const ulsp::test::LookedAtClock looked_at_;
};

// The dependents are found first. Which tests run them is asked in the time after that.
TEST_F(EngineMcpLateTools, TheWalkOfImpactLeavesTimeForTheTests) {
    const auto r = call("impact", R"({"handles":["open_till"]})");
    EXPECT_TRUE(r.text.starts_with("status: partial\n")) << r.text;
    EXPECT_NE(r.text.find("; the deadline stopped the walk, there may be more"), std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("tests/test_till.py:2"), std::string::npos) << r.text;
}

// The documents that name a symbol are one line of the answer, and what uses it is more.
TEST_F(EngineMcpLateTools, TheDocumentsLeaveTimeForTheUses) {
    const auto r = call("symbol", R"({"handle":"open_till"})");
    EXPECT_TRUE(r.text.starts_with("status: partial\n")) << r.text;
    EXPECT_NE(r.text.find("\n1\tdef open_till():\n"), std::string::npos) << r.text;
    EXPECT_GT(unread(r.text), 0) << r.text;
    EXPECT_LT(unread(r.text), late_files) << "none was read" << r.text;
}

// A frame that nobody came to was counted, and was neither in the workspace nor outside of it.
TEST_F(EngineMcpLateTools, TheFramesThatWereNotLookedAtAreCounted) {
    std::string trace;
    for (int i = 0; i < 300; ++i) {
        trace += "  File \\\"app/desk.py\\\", line 5, in desk\\n";
    }
    const auto r = call("trace_to_symbols", R"({"trace":")" + trace + "\"}");
    EXPECT_TRUE(r.text.starts_with("status: partial\n")) << r.text;
    EXPECT_NE(r.text.find(" not looked at in time\n"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("\nthe deadline came before the last "), std::string::npos) << r.text;
}

/// A diff takes `lost_till` out of a file, and the last file that a search comes to still calls it.
class EngineMcpLateGone : public EngineMcpLateTools {
protected:
    void SetUp() override {
        spit(repo() / "zoo/test_zoo.py",
             "from app.till import lost_till\n\n\ndef test_lost():\n    assert lost_till()\n");
        spit(repo() / "app/shop.py", "from app.desk import desk\n\n\ndef shop():\n    desk()\n");
        EngineMcpLateTools::SetUp();
    }

    ulsp::test::ToolCall impact(const std::string& more) {
        return call("impact", R"({"diff":"--- a/app/till.py\n+++ b/app/till.py\n@@ -4,7 +4,3 @@\n)"
                              R"( \n def shut_till():\n     return 2\n-\n-\n-def lost_till():\n)"
                              R"(-    return 3\n")" +
                                  more + "}");
    }
};

// The time was over before that file, and the answer was that no code writes the name.
TEST_F(EngineMcpLateGone, ASearchThatWasCutDoesNotSayThatNobodyUsesWhatIsGone) {
    const auto r = impact("");
    EXPECT_TRUE(r.text.starts_with("status: partial\n")) << r.text;
    EXPECT_NE(
        r.text.find("1 definition is gone, and no use of it was found in the files that there "
                    "was time for; who still writes what the diff takes away was not looked for in "
                    "every file in time\n"),
        std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("\ngone (1):\n- 1 of which no use was found in the files that there was "
                          "time for: lost_till\n"),
              std::string::npos)
        << r.text;
}

// Who writes the name is a guess, and one more dependent where those are followed: the next answer
// may have found it, before the place where this list ends.
TEST_F(EngineMcpLateGone, AListOfGuessesFromASearchThatWasCutHasNoNextPage) {
    const auto guessed = impact(R"(,"limit":1,"allow_heuristic":true)");
    EXPECT_TRUE(guessed.text.starts_with("status: partial\n")) << guessed.text;
    EXPECT_NE(guessed.text.find(" more (the deadline cut the search: ask again, without a cursor)"),
              std::string::npos)
        << guessed.text;
    for (const auto& next : guessed.next()) {
        EXPECT_EQ(next.arguments.find("cursor"), std::string::npos) << next.arguments;
    }
    // What is proven is the same list each time.
    const auto proven = impact(R"(,"limit":1)");
    EXPECT_NE(proven.text.find("(1 listed)"), std::string::npos) << proven.text;
    EXPECT_TRUE(std::ranges::any_of(proven.next(), [](const auto& next) {
        return next.arguments.find("cursor") != std::string::npos;
    })) << proven.text;
}

// Nor are the tests that were found those to run.
TEST_F(EngineMcpLateGone, TheTestsToRunAreAllWhereWhoUsesWhatIsGoneIsNotKnown) {
    const auto r = impact(R"(,"list":"tests")");
    EXPECT_TRUE(r.text.starts_with("status: partial\nsummary: every test file (")) << r.text;
    EXPECT_NE(r.text.find(": who still writes what the diff takes away was not looked for in every "
                          "file in time"),
              std::string::npos)
        << r.text;
    EXPECT_NE(r.text.find("\n- zoo/test_zoo.py\n"), std::string::npos) << r.text;
}

} // namespace
