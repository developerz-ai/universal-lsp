// What an answer makes of an edge that is only a guess (ADR 0010): never a caller, never hidden.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::test::McpFixture;

class EngineMcpGuesses : public McpFixture {
protected:
    void SetUp() override { start(); }
};

// ADR 0010 (#152): impact and relations walk certain edges, count the
// guesses, and follow them only on request. `x.fetch()` on an untyped
// receiver is a candidate call to both fetch methods, never a caller. Where nothing
// is certain the guesses are the answer, marked: a zero that only counts them was
// read as "nobody calls it".
TEST_F(EngineMcpGuesses, ImpactAndRelationsFollowGuessesOnlyOnRequest) {
    write_file("pkg/guesses.py", "class Alpha:\n    def fetch(self):\n        return 1\n\n\n"
                                 "class Beta:\n    def fetch(self):\n        return 2\n\n\n"
                                 "def guess(x):\n    return x.fetch()\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);

    const auto callers = call("relations", R"({"handle":"Alpha.fetch"})");
    EXPECT_FALSE(callers.is_error) << callers.text;
    EXPECT_NE(callers.text.find("summary: 0 callers proven within 1 hop (+1 uncertain)"),
              std::string::npos)
        << callers.text;
    EXPECT_NE(callers.text.find("  1 calls_candidate  function guess (pkg/guesses.py:11)"),
              std::string::npos)
        << callers.text;
    EXPECT_NE(callers.text.find("(candidate 1 of 2)"), std::string::npos) << callers.text;
    // Further than one hop only on request: a guess of a guess is no answer.
    const auto deep = call("relations", R"({"handle":"Alpha.fetch","depth":2})");
    EXPECT_NE(deep.text.find("function guess"), std::string::npos) << deep.text;
    EXPECT_NE(deep.text.find("\"allow_heuristic\":true"), std::string::npos) << deep.text;
    const auto all = call("relations", R"({"handle":"Alpha.fetch","allow_heuristic":true})");
    EXPECT_NE(all.text.find("summary: 1 callers within 1 hop (0 certain, 1 uncertain)"),
              std::string::npos)
        << all.text;
    EXPECT_NE(all.text.find("function guess"), std::string::npos) << all.text;

    const auto impact = call("impact", R"({"handles":["Alpha.fetch"]})");
    EXPECT_NE(impact.text.find("dependents (0 certain, +1 uncertain not followed; depth ≤ 3)"),
              std::string::npos)
        << impact.text;
    EXPECT_NE(impact.text.find("  uncertain (1, none proven):\n"
                               "  - calls_candidate function guess (pkg/guesses.py:11)"),
              std::string::npos)
        << impact.text;
    const auto symbol = call("symbol", R"({"handle":"Alpha.fetch"})");
    EXPECT_NE(symbol.text.find("- calls_candidate function guess (pkg/guesses.py:11)"),
              std::string::npos)
        << symbol.text;
    // One order in every answer: what may use it, then what no edge explains.
    const auto trace =
        call("trace_to_symbols", R"({"trace":"  File \"pkg/guesses.py\", line 3, in fetch\n"})");
    for (const auto& answer : {callers.text, impact.text, symbol.text, trace.text}) {
        const auto guess = answer.find("function guess (");
        const auto open = answer.find("unexplained: ");
        ASSERT_NE(guess, std::string::npos) << answer;
        ASSERT_NE(open, std::string::npos) << answer;
        EXPECT_LT(guess, open) << answer;
        EXPECT_EQ(answer.find("function guess (", guess + 1), std::string::npos) << answer;
    }
    const auto wide = call("impact", R"({"handles":["Alpha.fetch"],"allow_heuristic":true})");
    EXPECT_NE(wide.text.find("dependents (0 certain, 1 uncertain; depth ≤ 3)"), std::string::npos)
        << wide.text;
    EXPECT_NE(wide.text.find("function guess"), std::string::npos) << wide.text;
    EXPECT_TRUE(call("impact", R"({"handles":["Alpha.fetch"],"allow_heuristic":1})").is_error);
}

// `on(x.fetch)` calls nothing. It is no caller, and an edge explains it: an answer about callers
// that says neither would have "none found" beside a use.
TEST_F(EngineMcpGuesses, AGuessedUseThatIsNoCallIsCountedBesideAZero) {
    write_file("pkg/guesses.py", "class Alpha:\n    def fetch(self):\n        return 1\n\n\n"
                                 "class Beta:\n    def fetch(self):\n        return 2\n\n\n"
                                 "def hook(x, on):\n    on(x.fetch)\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto callers = call("relations", R"({"handle":"Alpha.fetch"})");
    EXPECT_NE(callers.text.find("0 callers proven within 1 hop; +1 uncertain other use\n"),
              std::string::npos)
        << callers.text;
    const auto open = call("explore", R"({"query":"Alpha.fetch"})");
    EXPECT_NE(open.text.find("0 callers proven, +1 uncertain other use, unexplained: "),
              std::string::npos)
        << open.text;
    // Asked for every use, it is listed; and in `symbol`, which is about all of them.
    for (const auto& all :
         {call("relations", R"({"handle":"Alpha.fetch","direction":"references"})"),
          call("symbol", R"({"handle":"Alpha.fetch"})")}) {
        EXPECT_NE(all.text.find("function hook (pkg/guesses.py:11)"), std::string::npos)
            << all.text;
    }
}

// `test_fetch` is tied to `fetch` by its name alone. Its call is told, and is no second use.
TEST_F(EngineMcpGuesses, ATestNamedAfterItsSubjectIsNoUseBesideItsCall) {
    write_file("tests/test_guesses.py", "from pkg.guesses import fetch\n\n\n"
                                        "def test_fetch():\n    assert fetch()\n");
    write_file("pkg/guesses.py", "def fetch():\n    return 1\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    for (const auto& r : {call("relations", R"({"handle":"pkg/guesses.py:fetch"})"),
                          call("explore", R"({"query":"pkg/guesses.py:fetch"})")}) {
        EXPECT_NE(r.text.find("tests/test_guesses.py"), std::string::npos) << r.text;
        EXPECT_EQ(r.text.find("uncertain other use"), std::string::npos) << r.text;
    }
}

// A proven use is listed before the guesses, wherever its file stands in the alphabet.
TEST_F(EngineMcpGuesses, ExploreListsProvenUsesBeforeGuesses) {
    write_file("pkg/guesses.py", "class Alpha:\n    def fetch(self):\n        return 1\n\n\n"
                                 "class Beta:\n    def fetch(self):\n        return 2\n");
    write_file("pkg/a_guess.py", "def guess(x):\n    return x.fetch()\n");
    write_file("pkg/z_sure.py",
               "from pkg.guesses import Alpha\n\n\ndef sure():\n    return Alpha().fetch()\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto open = call("explore", R"({"query":"Alpha.fetch"})");
    const auto sure = open.text.find("- pkg/z_sure.py:5 in `sure`");
    const auto guess = open.text.find("- pkg/a_guess.py:2 in `guess` (uncertain, 1 of 2 fits)");
    ASSERT_NE(sure, std::string::npos) << open.text;
    ASSERT_NE(guess, std::string::npos) << open.text;
    EXPECT_LT(sure, guess) << open.text;
}

// `error.message` may be any `message` there is: that is one guess, and one line, after what is
// known. Paged, each line comes once.
TEST_F(EngineMcpGuesses, WhatOneGuessMayMeanIsOneLine) {
    std::string code;
    for (const char* name : {"A", "B", "C", "D", "E"}) {
        code += "class " + std::string(name) + ":\n    def message(self):\n        return 1\n\n\n";
    }
    write_file("pkg/errors.py", code + "def sure():\n    return 1\n\n\n"
                                       "def told(error):\n    return error.message() + sure()\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const std::string line = "method message: 5 definitions, pkg/errors.py:2 #";
    const auto callees =
        call("relations", R"({"handle":"told","direction":"callees","allow_heuristic":true})");
    const auto symbol = call("symbol", R"({"handle":"told"})");
    for (const auto& answer : {callees.text, symbol.text}) {
        const auto guess = answer.find(line);
        ASSERT_NE(guess, std::string::npos) << answer;
        EXPECT_LT(answer.find("sure (pkg/errors.py"), guess) << answer;
        EXPECT_NE(answer.find(", +2", guess), std::string::npos) << answer;
        EXPECT_EQ(answer.find("method E.message"), std::string::npos) << answer;
    }
    const auto first = call("relations", R"({"handle":"told","direction":"callees",)"
                                         R"("allow_heuristic":true,"limit":1})");
    EXPECT_EQ(first.text.find(line), std::string::npos) << first.text;
    std::string more;
    for (const auto& next : first.next()) {
        more = next.arguments.find("cursor") == std::string::npos ? more : next.arguments;
    }
    ASSERT_NE(more, "") << first.text;
    const auto rest = call("relations", more);
    EXPECT_NE(rest.text.find(line), std::string::npos) << rest.text;
    EXPECT_EQ(rest.text.find("function sure (pkg"), std::string::npos) << rest.text;

    // Five callers of one name are five, whatever each may have meant.
    code.clear();
    for (const char* name : {"One", "Two", "Three", "Four", "Five"}) {
        code += "class " + std::string(name) +
                ":\n    def run(self, e):\n        return e.message()\n\n\n";
    }
    write_file("pkg/callers.py", code);
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto callers = call("relations", R"({"handle":"A.message"})");
    for (const char* name : {"One.run", "Two.run", "Three.run", "Four.run", "Five.run"}) {
        EXPECT_NE(callers.text.find(name), std::string::npos) << name << callers.text;
    }
}

// One proven caller is an answer: the guesses beside it stay a count.
TEST_F(EngineMcpGuesses, GuessesBesideAProvenCallerAreCounted) {
    write_file("pkg/guesses.py", "class Alpha:\n    def fetch(self):\n        return 1\n\n\n"
                                 "class Beta:\n    def fetch(self):\n        return 2\n\n\n"
                                 "def guess(x):\n    return x.fetch()\n\n\n"
                                 "def sure():\n    return Alpha().fetch()\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto callers = call("relations", R"({"handle":"Alpha.fetch"})");
    EXPECT_NE(callers.text.find("function sure"), std::string::npos) << callers.text;
    EXPECT_EQ(callers.text.find("function guess"), std::string::npos) << callers.text;
    EXPECT_NE(callers.text.find("+1 uncertain not followed"), std::string::npos) << callers.text;
    const auto impact = call("impact", R"({"handles":["Alpha.fetch"]})");
    EXPECT_EQ(impact.text.find("function guess"), std::string::npos) << impact.text;
}

} // namespace
