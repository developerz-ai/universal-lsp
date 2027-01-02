// The uses `explore` lists of a name asked for exactly. An agent that reads "12 of 20" goes back to
// a text search and reads all 20 again: the list is whole, it says so, and what only has the same
// name is one line below it.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <tuple>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& r, std::string_view text) {
    return r.text.find(text) != std::string::npos;
}

std::size_t count(const ToolCall& r, std::string_view text) {
    std::size_t n = 0;
    for (auto at = r.text.find(text); at != std::string::npos; at = r.text.find(text, at + 1)) {
        ++n;
    }
    return n;
}

class EngineMcpCallSites : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        // Three definitions of one name. Of Env's: 24 calls, on lines 8, 11, 14, ...
        std::string env = "module Kettle\n  module Env\n    def set_mark(name, value)\n"
                          "      marks[name] = value\n    end\n\n";
        for (int i = 0; i < 24; ++i) {
            env += "    def step_" + std::to_string(i) + "\n      set_mark(:step, " +
                   std::to_string(i) + ")\n    end\n";
        }
        spit(repo() / "lib/kettle/env.rb", env + "  end\nend\n");
        spit(repo() / "lib/kettle/reply.rb",
             "module Kettle\n  class Reply\n    def set_mark(name)\n      name\n    end\n\n"
             "    def close\n      set_mark(:closed)\n    end\n  end\nend\n");
        spit(repo() / "lib/kettle/mock.rb",
             "module Kettle\n  class Mock\n    def set_mark(name)\n      name\n    end\n"
             "  end\nend\n");
        spit(repo() / "lib/kettle/lid.py", "class Lid:\n    def seal(self):\n        return 1\n\n\n"
                                           "def shut():\n    return Lid().seal()\n");
        spit(repo() / "tests/test_lid.py", "from lib.kettle.lid import Lid\n\n\n"
                                           "def test_seal():\n    lid = Lid()\n    lid.seal()\n"
                                           "    assert lid.seal()\n");
        start();
    }
};

TEST_F(EngineMcpCallSites, EveryCallIsListedHoweverTheMethodIsNamed) {
    for (const std::string query :
         {"Kettle::Env#set_mark", "Kettle::Env::set_mark", "Kettle::Env set_mark",
          "set_mark callers in Kettle::Env", "what calls Kettle::Env#set_mark"}) {
        SCOPED_TRACE(query);
        const auto r = call("explore", R"({"query":")" + query + R"("})");
        EXPECT_TRUE(has(r, "**Uses of `Kettle::Env::set_mark`** (24")) << r.text;
        for (int i = 0; i < 24; ++i) {
            const auto n = std::to_string(i);
            const auto site = "- lib/kettle/env.rb:" + std::to_string(8 + 3 * i) +
                              " in `Kettle::Env::step_" + n + "`";
            EXPECT_TRUE(has(r, site)) << site << " in\n" << r.text;
        }
        EXPECT_TRUE(has(r, "- that is all 24; unexplained: none")) << r.text;
    }
}

// `cold?` and `chill!` stand beside a `cold` and a `chill`: the mark says which is meant, but for
// the one that ends a question.
TEST_F(EngineMcpCallSites, AMarkAtTheEndOfANameIsHeeded) {
    write_file("lib/kettle/lid.rb",
               "module Kettle\n  class Lid\n"
               "    def cold?\n      true\n    end\n\n    def cold\n      1\n    end\n\n"
               "    def chill!\n      self\n    end\n\n    def chill\n      2\n    end\n\n"
               "    def lift\n      cold?\n      cold\n      chill!\n      chill\n    end\n"
               "  end\nend\n");
    for (const auto& [query, name, line] : {std::tuple{"Kettle::Lid#cold?", "cold?", 20},
                                            {"Kettle::Lid#cold", "cold", 21},
                                            {"who calls Kettle::Lid#cold?", "cold", 21},
                                            {"Kettle::Lid#chill!", "chill!", 22},
                                            {"Kettle::Lid chill!", "chill!", 22},
                                            {"Kettle::Lid#chill", "chill", 23}}) {
        SCOPED_TRACE(query);
        const auto r = call("explore", R"({"query":")" + std::string(query) + R"("})");
        EXPECT_TRUE(has(r, "**Uses of `Kettle::Lid::" + std::string(name) + "`** (1")) << r.text;
        EXPECT_TRUE(
            has(r, "- lib/kettle/lid.rb:" + std::to_string(line) + " in `Kettle::Lid::lift`"))
            << r.text;
    }
}

// Whatever an answer has room for, the list is whole and says so: with no room for the code of
// each line it is `path:3,17,40`. That line lost, an agent searches the text for the name again.
TEST_F(EngineMcpCallSites, NoBudgetTakesTheLineThatSaysWhetherTheListIsWhole) {
    for (const std::string budget : {"2000", "3000", "4000", "24000"}) {
        SCOPED_TRACE(budget);
        const auto r =
            call("explore", R"({"query":"Kettle::Env#set_mark","budget_chars":)" + budget + "}");
        EXPECT_TRUE(has(r, "\n- that is all 24; unexplained: none found")) << r.text;
        const bool code = count(r, "`: `set_mark(:step, ") == 24;
        EXPECT_NE(code, has(r, "\n- lib/kettle/env.rb:8,11,14,17,20,")) << r.text;
        EXPECT_TRUE(code || has(r, ",74,77\n- that is all")) << r.text;
        EXPECT_TRUE(has(r, "def set_mark(name, value)")) << r.text;
    }
}

TEST_F(EngineMcpCallSites, WhatOnlyHasTheSameNameIsOneLineAfterTheUses) {
    const auto r = call("explore", R"({"query":"Kettle::Env#set_mark"})");
    EXPECT_EQ(count(r, "**Uses of `"), 1U) << r.text;
    EXPECT_FALSE(has(r, "- `Kettle::Reply::set_mark` (")) << r.text;
    EXPECT_TRUE(has(r, "2 other definitions of `set_mark`, whose uses are not above: "
                       "lib/kettle/mock.rb:3, lib/kettle/reply.rb:3\n"))
        << r.text;
    EXPECT_LT(r.text.find("**Uses of `"), r.text.find("2 other definitions of `set_mark`"));
}

// Nothing says which of the three is meant: each is.
TEST_F(EngineMcpCallSites, ABareNameMeansEachOfItsDefinitions) {
    const auto r = call("explore", R"({"query":"set_mark"})");
    EXPECT_TRUE(has(r, "- `Kettle::Env::set_mark` (lib/kettle/env.rb:3)")) << r.text;
    EXPECT_TRUE(has(r, "- `Kettle::Reply::set_mark` (lib/kettle/reply.rb:3)")) << r.text;
    EXPECT_FALSE(has(r, "other definitions of `set_mark`")) << r.text;
}

// A few have their code, and a test file all its lines.
TEST_F(EngineMcpCallSites, AFewHaveTheirCodeAndATestFileItsLines) {
    const auto r = call("explore", R"({"query":"Lid.seal"})");
    EXPECT_TRUE(has(r, "- lib/kettle/lid.py:7 in `shut`: `return Lid().seal()`\n"
                       "- tests: tests/test_lid.py:6,7\n"
                       "- that is all 3; unexplained: none"))
        << r.text;
}

// Too many for their code are still all there: a line for each file.
TEST_F(EngineMcpCallSites, ManyAreALineForEachFile) {
    std::string calls = "from lib.kettle.lid import shut\n";
    std::string lines;
    for (int i = 0; i < 30; ++i) {
        calls += "\n\ndef a_caller_with_a_name_of_some_length_" + std::to_string(i) +
                 "():\n    return shut()\n";
        lines += (i == 0 ? ":" : ",") + std::to_string(5 + 4 * i);
    }
    for (const std::string file : {"one", "two", "three"}) {
        write_file("many/" + file + ".py", calls);
    }
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("explore", R"({"query":"lib/kettle/lid.py:shut"})");
    EXPECT_TRUE(has(r, "- many/one.py" + lines + "\n- many/three.py" + lines + "\n- many/two.py" +
                           lines + "\n- that is all 90; unexplained: none"))
        << r.text;
}

// A list that is not whole says what is missing, and what has it.
TEST_F(EngineMcpCallSites, AHubSaysHowManyAreNotListed) {
    for (int i = 0; i < 45; ++i) {
        write_file("many/a_directory_with_a_name_of_some_length/a_module_too_" +
                       std::to_string(100 + i) + ".py",
                   "from lib.kettle.lid import shut\n\n\n"
                   "def a_caller_with_a_name_of_some_length():\n    shut()\n");
    }
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("explore", R"({"query":"lib/kettle/lid.py:shut"})");
    EXPECT_TRUE(has(r, "- 40 of 45 listed: `relations` with direction references has the rest; "
                       "unexplained: "))
        << r.text;
    EXPECT_FALSE(has(r, "that is all")) << r.text;
}

// Beside the list: a place the name is written that no edge explains is no silence.
TEST_F(EngineMcpCallSites, AUseNoEdgeExplainsIsToldWithTheList) {
    for (int i = 0; i < 40; ++i) { // past the candidates a reference may have, no edge records it
        write_file("kinds/k" + std::to_string(i) + ".py",
                   "class K" + std::to_string(i) + ":\n    def brew(self):\n        return 1\n");
    }
    write_file("kinds/pot.py", "class Pot:\n    def brew(self):\n        return 1\n\n"
                               "    def twice(self):\n        return self.brew() * 2\n\n\n"
                               "def late(x):\n    return x.brew()\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("explore", R"({"query":"Pot.brew"})");
    EXPECT_TRUE(
        has(r, "- kinds/pot.py:6 in `Pot.twice`: `return self.brew() * 2`\n"
               "- that is the only one known; unexplained: 1 use of the name: kinds/pot.py:10"))
        << r.text;
}

// What is the same of every guess stands above them. Where they differ each says it of its own.
TEST_F(EngineMcpCallSites, WhatEveryGuessMayMeanIsSaidOnce) {
    write_file("pans/pans.py", "class Wok:\n    def sizzle(self):\n        return 1\n\n\n"
                               "class Pan:\n    def sizzle(self):\n        return 2\n");
    for (const std::string n : {"1", "2", "3", "4"}) {
        write_file("pans/cook" + n + ".py", "def cook(x):\n    return x.sizzle()\n");
    }
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto alike = call("explore", R"({"query":"Wok.sizzle"})");
    EXPECT_TRUE(has(alike, "**Uses of `Wok.sizzle`** (4; 4 uncertain, each 1 of 2 fits)\n\n"
                           "- pans/cook1.py:2 in `cook` (uncertain): `return x.sizzle()`\n"))
        << alike.text;
    EXPECT_EQ(count(alike, "of 2 fits"), 1U) << alike.text;
}

// One that differs had all the others say theirs again, in each of their lines.
TEST_F(EngineMcpCallSites, WhatMostGuessesMayMeanIsSaidOnceToo) {
    write_file("pans/pans.py", "class Wok:\n    def sizzle(self):\n        return 1\n\n\n"
                               "class Pan:\n    def sizzle(self):\n        return 2\n\n\n"
                               "class Lid:\n    sizzle = 3\n");
    for (const std::string n : {"1", "2", "3", "4"}) {
        write_file("pans/cook" + n + ".py", "def cook(x):\n    return x.sizzle()\n");
    }
    write_file("pans/cook5.py", "def taken(x):\n    return x.sizzle\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("explore", R"({"query":"Wok.sizzle"})");
    EXPECT_TRUE(has(r, "**Uses of `Wok.sizzle`** (5; 5 uncertain, most 1 of 2 fits)\n\n"
                       "- pans/cook1.py:2 in `cook` (uncertain): `return x.sizzle()`\n"))
        << r.text;
    EXPECT_TRUE(
        has(r, "- pans/cook5.py:2 in `taken` (uncertain, 1 of 3 fits): `return x.sizzle`\n"))
        << r.text;
    EXPECT_EQ(count(r, "of 2 fits"), 1U) << r.text;
}

// `x.sizzle()` may mean either, so both sections had every line of it. The second one names the
// symbol under which they stand, for the budget may cut the lines and never that. A few are listed
// again: saying where they are is no shorter.
TEST_F(EngineMcpCallSites, AGuessThatMayMeanSeveralOfTheSymbolsIsListedOnce) {
    write_file("pans/pans.py", "class Wok:\n    def sizzle(self):\n        return 1\n\n"
                               "    def wash(self):\n        return 1\n\n\n"
                               "class Pan:\n    def sizzle(self):\n        return 2\n\n"
                               "    def wash(self):\n        return 2\n\n\n"
                               "def own():\n    return Pan().sizzle()\n");
    for (const std::string n : {"1", "2", "3", "4"}) {
        write_file("pans/cook" + n + ".py", "def cook(x):\n    return x.sizzle()\n");
    }
    write_file("pans/sink.py", "def clean(x):\n    x.wash()\n    return x.wash()\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("explore", R"({"query":"Wok.sizzle Pan.sizzle"})");
    EXPECT_TRUE(has(r, "**Uses of `Wok.sizzle`** (4; 4 uncertain, each 1 of 2 fits)\n\n"
                       "- pans/cook1.py:2 in `cook` (uncertain): `return x.sizzle()`\n"))
        << r.text;
    EXPECT_TRUE(has(r, "**Uses of `Pan.sizzle`** (5; 4 uncertain, each 1 of 2 fits)\n\n"
                       "- pans/pans.py:18 in `own`: `return Pan().sizzle()`\n"
                       "- 4 of the uncertain uses of `Wok.sizzle`: each may mean this one too\n"
                       "- that is all 5"))
        << r.text;
    EXPECT_EQ(count(r, "pans/cook1.py:2"), 1U) << r.text;

    const auto few = call("explore", R"({"query":"Wok.wash Pan.wash"})");
    EXPECT_EQ(count(few, "- pans/sink.py:2 in `clean`"), 2U) << few.text;
    EXPECT_FALSE(has(few, "each may mean this one too")) << few.text;
}

// Two guesses in one line are two: the line is listed for each of the names, and no `sizzle` may
// mean a `wash`.
TEST_F(EngineMcpCallSites, TwoNamesInOneLineAreNotOneGuess) {
    write_file("pans/pans.py", "class Wok:\n    def sizzle(self):\n        return 1\n\n\n"
                               "class Sink:\n    def wash(self):\n        return 1\n\n\n"
                               "class Pan:\n    def sizzle(self):\n        return 2\n\n"
                               "    def wash(self):\n        return 2\n");
    for (const std::string n : {"1", "2", "3", "4"}) {
        write_file("pans/cook" + n + ".py", "def cook(x, y):\n    return x.sizzle() + y.wash()\n");
    }
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("explore", R"({"query":"Wok.sizzle Sink.wash"})");
    EXPECT_FALSE(has(r, "each may mean this one too")) << r.text;
    EXPECT_EQ(count(r, "- pans/cook1.py:2 in `cook` (uncertain)"), 2U) << r.text;
}

TEST_F(EngineMcpCallSites, RelationsSaysWhenItsListIsWhole) {
    const auto whole =
        call("relations", R"({"handle":"Lid.seal","direction":"callers","allow_heuristic":true})");
    EXPECT_TRUE(has(whole, "unexplained: none found in the indexed files")) << whole.text;
}

} // namespace
