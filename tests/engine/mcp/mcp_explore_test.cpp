// What `explore` leads with, asked as someone new to the code asks: two words of a name,
// a topic, a slip of the keyboard, nothing at all. The thing meant comes first, code before
// what explains it, and a query nothing here answers says so.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& r, std::string_view text) {
    return r.text.find(text) != std::string::npos;
}

/// Both are in the answer, `first` before every `then`.
testing::AssertionResult leads(const ToolCall& r, std::string_view first, std::string_view then) {
    const auto at = r.text.find(first);
    const auto other = r.text.find(then);
    if (at == std::string::npos || other == std::string::npos || at > other) {
        return testing::AssertionFailure() << first << " does not come before " << then << " in\n"
                                           << r.text;
    }
    return testing::AssertionSuccess();
}

/// `first` is in the answer, and `other` is absent or later.
testing::AssertionResult leads_or_stands_alone(const ToolCall& r, std::string_view first,
                                               std::string_view other) {
    return has(r, other) ? leads(r, first, other) : leads(r, first, "\nnext: ");
}

class EngineMcpExplore : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "app/session_manager.py",
             "class SessionManager:\n    def __init__(self, store):\n        self.store = store\n\n"
             "    def expire(self, session):\n        return self.store.drop(session)\n");
        spit(repo() / "app/request.py",
             "class Request:\n    session = None\n    manager = None\n\n\n"
             "class Response:\n    session = None\n");
        spit(repo() / "app/worker_pool.go", "package app\n\nfunc worker_pool() int { return 1 }\n");
        spit(repo() / "app/errors.py", "class AuthenticationError(Exception):\n    pass\n\n\n"
                                       "def check_authentication(user):\n"
                                       "    raise AuthenticationError(user)\n");
        spit(repo() / "docs/authentication.md",
             "# Authentication\n\nHow a user signs in.\n\n## Authentication\n\nMore.\n");
        spit(repo() / "docs/setup.md", "# Installation\n\nRun the installer.\n");
        spit(repo() / "config/authentication.yml", "authentication:\n  ttl: 3\n");
        for (const std::string pump : {"pump", "pump_alt"}) {
            spit(repo() / "plant" / pump / "valve.py",
                 "class Valve:\n    def open_valve(self):\n        \"\"\"Lets pressure off.\"\"\"\n"
                 "        self.turn()\n        self.log()\n        return self\n\n"
                 "    def turn(self):\n        return self\n\n    def log(self):\n"
                 "        return self\n\n\ndef valve_of(plant):\n    return Valve()\n");
        }
        spit(repo() / "app/delivery.py", "def cost():\n    return 1\n");
        spit(repo() / "app/handler.py", "def cost():\n    return 2\n");
        spit(repo() / "app/till.py",
             "class Till:\n    def __init__(self, n):\n        self.n = n\n\n\n"
             "def open_till():\n    return Till(1)\n");
        spit(repo() / "app/desk.py",
             "from app.till import Till as Drawer, open_till as unlock\n\n\n"
             "def desk():\n    unlock()\n    return Drawer(3)\n");
        start();
    }
};

TEST_F(EngineMcpExplore, TheNameTwoWordsSpellComesFirst) {
    for (const std::string query : {"session manager", "Session Manager", "session manager?",
                                    "how does the session manager expire a session"}) {
        SCOPED_TRACE(query);
        const auto r = call("explore", R"({"query":")" + query + R"("})");
        EXPECT_TRUE(has(r, "status: ok")) << r.text;
        EXPECT_TRUE(
            leads(r, "- `SessionManager` (app/session_manager.py:1)", "**`app/request.py`**"));
        // `Session Manager` names the fields `session` and `manager` too, the other three do not.
        EXPECT_TRUE(leads_or_stands_alone(r, "- `SessionManager` (app/session_manager.py:1)",
                                          "- `Request"));
        EXPECT_TRUE(has(r, "1\tclass SessionManager:")) << r.text;
        // The source comes in the order of the list, however often the fields are matched.
        EXPECT_TRUE(leads_or_stands_alone(r, "\n**`app/session_manager.py`** — ",
                                          "\n**`app/request.py`** — "));
    }
    EXPECT_TRUE(leads(call("explore", R"({"query":"worker pool"})"), "- `worker_pool` (",
                      "**Source Code**"));
}

TEST_F(EngineMcpExplore, TheBestMatchSurvivesAOneFileBudget) {
    const auto r =
        call("explore", R"({"query":"Session Manager","max_files":1,"budget_chars":5000})");
    ASSERT_FALSE(r.is_error) << r.text;
    EXPECT_TRUE(has(r, "status: ok")) << r.text;
    EXPECT_TRUE(has(r, "**`app/session_manager.py`**")) << r.text;
    EXPECT_TRUE(has(r, "1\tclass SessionManager:")) << r.text;
    EXPECT_FALSE(has(r, "**`app/request.py`**")) << r.text;
    EXPECT_FALSE(has(r, "2\t    session = None")) << r.text;
}

TEST_F(EngineMcpExplore, TheBestMatchSourcePrecedesSeveralWeakerMatches) {
    const auto r =
        call("explore", R"({"query":"Session Manager","max_files":2,"budget_chars":5000})");
    ASSERT_FALSE(r.is_error) << r.text;
    EXPECT_TRUE(has(r, "status: ok")) << r.text;
    EXPECT_TRUE(leads(r, "**`app/session_manager.py`**", "**`app/request.py`**"));
    EXPECT_TRUE(has(r, "1\tclass SessionManager:")) << r.text;
    EXPECT_TRUE(has(r, "2\t    session = None")) << r.text;
}

// Ruby ends names with `!` and `?`. Beside other words a `?` ends the question.
TEST_F(EngineMcpExplore, AMarkAtTheEndOfTheOnlyWordIsOfTheName) {
    write_file("lib/helpers.rb", "module Helpers\n  def let(name)\n    name\n  end\n\n"
                                 "  def let!(name)\n    let(name)\n  end\n\n"
                                 "  def cart?\n    1\n  end\nend\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    EXPECT_TRUE(leads(call("explore", R"({"query":"let!"})"),
                      "- `Helpers::let!` (lib/helpers.rb:6)", "- lib/helpers.rb: Helpers::let:2"));
    EXPECT_TRUE(leads(call("explore", R"({"query":"let"})"), "- `Helpers::let` (lib/helpers.rb:2)",
                      "- lib/helpers.rb: Helpers::let!:6"));
    EXPECT_TRUE(has(call("explore", R"({"query":"cart?"})"), "- `Helpers::cart?` ("));
    EXPECT_TRUE(leads(call("explore", R"({"query":"session manager?"})"),
                      "- `SessionManager` (app/session_manager.py:1)", "**Source Code**"));
}

TEST_F(EngineMcpExplore, CodeComesBeforeItsDocumentsAndSettings) {
    for (const std::string query : {"authentication", "how does authentication work"}) {
        SCOPED_TRACE(query);
        const auto r = call("explore", R"({"query":")" + query + R"("})");
        EXPECT_TRUE(
            leads(r, "- `AuthenticationError` (app/errors.py:1)", "docs/authentication.md"));
        EXPECT_TRUE(leads(r, "**`app/errors.py`**", "**`docs/authentication.md`**"));
        EXPECT_TRUE(leads(r, "**`app/errors.py`**", "**`config/authentication.yml`**"));
        EXPECT_FALSE(has(r, "- `Authentication` (")) << "nothing calls a heading\n" << r.text;
    }
    // Asked for by its whole name, the key is what is meant, and code that is called nearly so is
    // no part of the answer.
    EXPECT_TRUE(leads_or_stands_alone(call("explore", R"({"query":"authentication.ttl"})"),
                                      "- `authentication.ttl` (config/authentication.yml:2)",
                                      "app/errors.py"));
    // Nothing else is called so: then the heading is the answer.
    const auto r = call("explore", R"({"query":"installation"})");
    EXPECT_TRUE(has(r, "status: ok")) << r.text;
    EXPECT_TRUE(has(r, "**`docs/setup.md`**")) << r.text;
}

TEST_F(EngineMcpExplore, NothingAskedForIsHereIsNotFound) {
    for (const std::string query :
         {"asdf qwer", "zxcv", "a", "how does the flurb gronk", "the of", "xqzt wvkj plmb"}) {
        SCOPED_TRACE(query);
        const auto r = call("explore", R"({"query":")" + query + R"("})");
        EXPECT_TRUE(
            r.text.starts_with("status: not_found\nsummary: no symbol matches \"" + query + "\"\n"))
            << r.text;
        EXPECT_FALSE(has(r, "**Source Code**")) << r.text;
    }
}

TEST_F(EngineMcpExplore, OneWrongLetterStillFindsALongName) {
    for (const auto& [query, meant] :
         {std::pair{"SesionManager", "- `SessionManager` (app/session_manager.py:1)"},
          std::pair{"authenticatoin", "- `AuthenticationError` (app/errors.py:1)"},
          std::pair{"AuthentcationError", "- `AuthenticationError` (app/errors.py:1)"}}) {
        SCOPED_TRACE(query);
        const auto r = call("explore", R"({"query":")" + std::string(query) + R"("})");
        EXPECT_TRUE(has(r, "status: ok")) << r.text;
        EXPECT_TRUE(leads(r, meant, "**Source Code**"));
    }
}

// The answer was `ok` and about whatever has some of the letters, a page of it in a large
// repository, and did not say which name it had not found.
TEST_F(EngineMcpExplore, ANameSpelledWrongIsAnsweredForTheNearestAndSaysSo) {
    const auto r = call("explore", R"({"query":"SessionManager.exprie"})");
    EXPECT_TRUE(r.text.starts_with("status: ok\nsummary: no symbol is called "
                                   "\"SessionManager.exprie\", this is about "
                                   "SessionManager.expire; "))
        << r.text;
    EXPECT_TRUE(leads(r,
                      "\nNo symbol is called `SessionManager.exprie`. This is about the nearest "
                      "name, `SessionManager.expire`.\n",
                      "- `SessionManager.expire` (app/session_manager.py:5)"));
    EXPECT_TRUE(has(r, "**`app/session_manager.py`** — SessionManager.expire(method)\n")) << r.text;
    // Beside others it is named, and they are answered for.
    const auto two = call("explore", R"({"query":"open_till SessionManager.exprie"})");
    EXPECT_TRUE(has(two, "; no exact match for \"SessionManager.exprie\" (nearest: "
                         "SessionManager.expire)\n"))
        << two.text;
    EXPECT_TRUE(leads(two, "- `open_till` (app/till.py:6)", "**Source Code**"));
    // Of another class, or with another word in it, it is no slip: nobody knows what was meant.
    for (const std::string query : {"Response.expire", "session_manager_registry"}) {
        const auto far = call("explore", R"({"query":")" + query + R"("})");
        EXPECT_FALSE(has(far, "this is about")) << far.text;
        EXPECT_TRUE(has(far, "; no exact match for \"" + query + "\"\n")) << far.text;
    }
}

// `#abcdef` was taken for the word, and answered with what has it in its name.
TEST_F(EngineMcpExplore, AHandleOfNothingIsNoWordToLookFor) {
    write_file("app/hex.py", "def abcdef_of(n):\n    return n\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    for (const auto& [tool, argument] :
         {std::pair{"explore", "query"}, std::pair{"symbol", "handle"}}) {
        const auto r = call(tool, std::string(R"({")") + argument + R"(":"#abcdef"})");
        EXPECT_TRUE(r.text.starts_with("status: not_found\nsummary: no symbol matches "
                                       "\"#abcdef\"\n"))
            << r.text;
        EXPECT_TRUE(has(r, "\nNo definition has this handle now: a rename or a move gives another. "
                           "Ask by name.\n"))
            << r.text;
        EXPECT_FALSE(has(r, "abcdef_of")) << r.text;
    }
}

TEST_F(EngineMcpExplore, AWordNothingHereSaysIsNamedBesideTheAnswer) {
    const auto r = call("explore", R"({"query":"how does the session flurb expire"})");
    EXPECT_TRUE(has(r, "status: ok")) << r.text;
    EXPECT_TRUE(has(r, "; no name, path or doc comment here has \"flurb\"\n")) << r.text;
    EXPECT_FALSE(has(call("explore", R"({"query":"what calls check_authentication"})"),
                     "no name, path or doc comment here has"));
}

TEST_F(EngineMcpExplore, OfTwoCopiesOfAFileOneIsShownAndTheOtherNamed) {
    const auto r = call("explore", R"({"query":"how is pressure let off by a valve"})");
    EXPECT_TRUE(has(r, "**`plant/pump/valve.py`**")) << r.text;
    EXPECT_FALSE(has(r, "**`plant/pump_alt/valve.py`**")) << r.text;
    EXPECT_FALSE(has(r, "(plant/pump_alt/valve.py:")) << "nor in the blast radius\n" << r.text;
    EXPECT_TRUE(
        has(r, "- plant/pump_alt/valve.py defines nearly the same as plant/pump/valve.py\n"))
        << r.text;
    // Asked for by name, both are what is meant.
    const auto named = call("explore", R"({"query":"open_valve"})");
    EXPECT_TRUE(has(named, "(plant/pump/valve.py:2)")) << named.text;
    EXPECT_TRUE(has(named, "(plant/pump_alt/valve.py:2)")) << named.text;
}

// The source of three of a name is shown. The call for the rest was the same question once more.
TEST_F(EngineMcpExplore, WhatIsLeftOutOfANameIsAskedForByItsHandle) {
    std::vector<std::string> files;
    for (const std::string dir : {"a", "b", "c", "d", "e"}) {
        files.push_back("bells/" + dir + "/bell.py");
        write_file(files.back(), "def ring():\n    return '" + dir + "'\n");
    }
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("explore", R"({"query":"ring"})");
    const auto next = r.next();
    ASSERT_FALSE(next.empty()) << r.text;
    ASSERT_EQ(next.front().tool, "explore") << r.text;
    const auto rest = call("explore", next.front().arguments);
    for (const auto& file : files) {
        const std::string source = "\n**`" + file + "`** — ring(function)\n";
        EXPECT_NE(has(r, source), has(rest, source)) << file << "\n" << r.text << rest.text;
    }
}

// `path:name` is how every other tool takes a symbol, and how answers write one.
TEST_F(EngineMcpExplore, APathAndANameMeanThatDefinition) {
    for (const std::string query : {"app/handler.py:cost", "./app/handler.py:cost"}) {
        SCOPED_TRACE(query);
        const auto r = call("explore", R"({"query":")" + query + R"("})");
        EXPECT_TRUE(leads(r, "- `cost` (app/handler.py:1)", "**Source Code**"));
        EXPECT_FALSE(has(r, "- `cost` (app/delivery.py:1)")) << r.text;
        EXPECT_FALSE(has(r, "no exact match")) << r.text;
    }
    const auto member =
        call("explore", R"({"query":"app/session_manager.py:SessionManager.expire"})");
    EXPECT_TRUE(has(member, "- `SessionManager.expire` (app/session_manager.py:5)")) << member.text;
    // A line, a column or a range is a place in the file.
    for (const std::string query :
         {"app/handler.py:1", "app/handler.py:1:5", "app/handler.py:1-2"}) {
        SCOPED_TRACE(query);
        const auto r = call("explore", R"({"query":")" + query + R"("})");
        EXPECT_TRUE(has(r, "**`app/handler.py`**")) << r.text;
        EXPECT_FALSE(has(r, "no exact match")) << r.text;
    }
    // The name is not there: the file is, and the answer says what it did not find.
    const auto gone = call("explore", R"({"query":"app/handler.py:gone"})");
    EXPECT_TRUE(has(gone, "**`app/handler.py`**")) << gone.text;
    EXPECT_TRUE(has(gone, "; no exact match for \"app/handler.py:gone\"\n")) << gone.text;
}

// The walk to the tests of a symbol everything calls is as long as the program is large. The
// deadline ends it, and the answer names what is missing.
TEST_F(EngineMcpExplore, WhatTheDeadlineCutsIsSaid) {
    auto& host = session_->workspace("");
    const ulsp::core::SystemClock clock;
    const ulsp::mcp::ToolEnv env{
        host.latest(), repo(), ulsp::mcp::Deadline(clock, std::chrono::milliseconds{0}),
        nullptr,       &host,  {}};
    ulsp::mcp::ExploreParams asked;
    asked.query = "open_till";
    const auto f = ulsp::mcp::explore(env, asked);
    EXPECT_EQ(f.status, "partial");
    EXPECT_NE(f.body.find("; tests unknown: the deadline stopped the walk to them  #"),
              std::string::npos)
        << f.body;
}

// What an agent reads "source for 4" for is not to open the files. The frames around the blocks
// take of the budget too, and a block that got none of it has no line of its symbol.
TEST_F(EngineMcpExplore, TheSourceItCountsIsTheSourceItShows) {
    std::string query;
    std::vector<std::string> names;
    for (const std::string one : {"amber", "birch", "cedar", "dogwood", "elder", "fir"}) {
        names.push_back(one + "_of_the_wood");
        query += names.back() + " ";
        write_file("app/a/directory/whose/path/is/longer/than/the/code/" + one + ".py",
                   "def " + names.back() + "(root, branch):\n    leaves = root.grow(branch)\n" +
                       "    return leaves.count() + branch.count()\n");
    }
    const auto r = call("explore", R"({"budget_chars":2000,"query":")" + query + R"("})");
    std::size_t shown = 0;
    const auto rest = r.text.find("next: explore ");
    ASSERT_NE(rest, std::string::npos) << r.text;
    for (const auto& name : names) {
        const bool here = has(r, "\n1\tdef " + name + "(");
        shown += here ? 1U : 0U;
        EXPECT_NE(here, r.text.find(name, rest) != std::string::npos) << name << r.text;
    }
    EXPECT_TRUE(has(r, "; source for " + std::to_string(shown) + " (truncated to budget), "))
        << shown << "\n"
        << r.text;
}

// The callers above the list and the places in it are one set: a caller that writes the
// name its import gives is not dropped from the second.
TEST_F(EngineMcpExplore, UsesByAnImportsNameAreAmongTheUses) {
    const auto open = call("explore", R"({"query":"open_till"})");
    EXPECT_TRUE(has(open, "- `open_till` (app/till.py:6) — 1 caller in ")) << open.text;
    EXPECT_TRUE(has(open, "**Uses of `open_till`** (1)\n\n"
                          "- app/desk.py:5 in `desk`: `unlock()`\n"))
        << open.text;
    const auto made = call("explore", R"({"query":"Till.__init__"})");
    EXPECT_TRUE(has(made, "- app/desk.py:6 in `desk`: `return Drawer(3)`\n")) << made.text;
    EXPECT_TRUE(has(made, "- app/till.py:7 in `open_till`: `return Till(1)`\n")) << made.text;
}

} // namespace
