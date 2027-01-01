// What an answer says of a symbol is what the graph knows of it: a type has references where a
// function has callers, a route that is too long is offered with the hops it needs, and a call
// that can mean every one of the changed overloads is proven to reach the change.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& answer, std::string_view text) {
    return answer.text.find(text) != std::string::npos;
}

class EngineMcpVerdicts : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "gate/guard.rs", "pub enum Access { Read, Write }\npub struct Unnamed;\n");
        spit(repo() / "gate/lib.rs", "mod guard;\nuse guard::Access;\n"
                                     "pub fn may(x: Access) -> bool { true }\n"
                                     "pub fn must(x: Access) -> bool { true }\n");
        spit(repo() / "gate/hooks.ts",
             "export function onOpen() {}\nexport const all = [onOpen];\n");
        std::string chain;
        for (int i = 0; i < 15; ++i) {
            chain += "def hop" + std::to_string(i) + "():\n    return hop" + std::to_string(i + 1) +
                     "()\n\n\n";
        }
        spit(repo() / "gate/chain.py", chain + "def hop15():\n    return 1\n");
        spit(repo() / "gate/row.cpp",
             "struct Row {\n  int& cellAt(int i);\n  const int& cellAt(int i) const;\n};\n"
             "int readCell(Row& r) { return r.cellAt(1); }\n");
        spit(repo() / "gate/a.ts", "export function open(x: number) { return x; }\n"
                                   "export class Gate { shut() {} }\nexport type Id = string;\n");
        spit(repo() / "gate/index.ts", "export { open as start } from './a';\n"
                                       "export { Gate, type Id } from './a';\n");
        spit(repo() / "gate/again.ts", "export { Gate } from './index';\n");
        spit(repo() / "gate/other.ts", "export { Gate } from 'elsewhere';\n");
        spit(repo() / "gate/user.ts", "import { Gate } from './again';\nnew Gate().shut();\n");
        spit(repo() / "shop/a.py", "def fetch():\n    return 1\n\n\nclass Shop:\n    pass\n");
        spit(repo() / "shop/__init__.py", "from .a import fetch, Shop as Store\n"
                                          "__all__ = ['fetch', 'Store']\n");
        spit(repo() / "shop/use.py", "from shop import fetch\n\n\ndef go():\n    return fetch()\n");
        spit(repo() / "shop/more.py",
             "from shop.a import Shop\n\n\ndef more():\n    return Shop()\n");
        spit(repo() / "shop/typed.py",
             "from shop.a import Shop\n\n\ndef typed(s: Shop):\n    return s\n");
        spit(repo() / "bolts/Cargo.toml", "[package]\nname = \"bolts\"\nversion = \"0.1.0\"\n");
        spit(repo() / "bolts/src/lib.rs", "pub mod a;\npub use a::{Bolt, Nut};\n"
                                          "pub use a::Wing as Flap;\n");
        spit(repo() / "bolts/src/a.rs", "pub struct Bolt;\npub struct Nut;\npub struct Wing;\n");
        spit(repo() / "gate/pick.ts", "export function pick(a: string): string;\n"
                                      "export function pick(a: number): number;\n"
                                      "export function pick(a: any): any {\n  return a;\n}\n");
        spit(repo() / "gate/picks.ts", "import { pick } from './pick';\n"
                                       "export function picks() {\n  return pick(1);\n}\n");
        spit(repo() / "gate/far.py", "import json\n\n\ndef load(f):\n    return f\n\n\n"
                                     "def far(f):\n    a = json.load(f)\n    b = load(f)\n"
                                     "    return [a, b, load(b)]\n");
        // More than a reference may have candidates, so no edge records the uses of the name.
        std::string pots;
        for (int i = 0; i < 40; ++i) {
            pots +=
                "class Pot" + std::to_string(i) + ":\n    def _stir(self):\n        return 1\n\n\n";
        }
        spit(repo() / "gate/pots.py", pots);
        spit(repo() / "gate/twice.py", "def twice(p):\n    return p._stir(p._stir())\n");
        std::string hub = "def hub():\n    return 1\n";
        for (int i = 0; i < 12; ++i) {
            hub += "\n\ndef near" + std::to_string(i) + "():\n    return hub()\n";
        }
        spit(repo() / "core/hub.py", hub);
        std::string users = "from core.hub import hub\n";
        for (int i = 0; i < 14; ++i) {
            users += "\n\ndef user" + std::to_string(i) + "():\n    return hub()\n";
        }
        spit(repo() / "core/users.py", users);
        start();
    }

    /// Renames `handle` and expects every one of `texts` in the file `path` after it.
    void renames(const std::string& handle,
                 const std::vector<std::pair<std::string, std::string>>& texts,
                 const std::string& now_called = "Fresh") {
        const auto r = call("rename", R"({"handle":")" + handle + R"(","new_name":")" + now_called +
                                          R"(","apply":true})");
        EXPECT_TRUE(has(r, "status: applied")) << r.text;
        for (const auto& [path, text] : texts) {
            const auto now = slurp(repo() / path);
            EXPECT_NE(now.find(text), std::string::npos) << path << "\n" << now << r.text;
        }
        for (const auto& file : ulsp::test::fs::recursive_directory_iterator(repo())) {
            if (file.is_regular_file()) { // the watcher says what the tool wrote
                const auto path = file.path().lexically_relative(repo()).generic_string();
                write_file(path, slurp(file.path()));
            }
        }
        (void)call("settle", R"({"timeout_ms":8000})");
    }
};

TEST_F(EngineMcpVerdicts, ExploreCountsTheReferencesOfAType) {
    const auto r = call("explore", R"({"query":"Access"})");
    EXPECT_TRUE(has(r, "`Access` (gate/guard.rs:1) — 2 references in `gate/lib.rs`")) << r.text;
    const auto made = call("explore", R"({"query":"Shop"})");
    EXPECT_TRUE(has(made, "`Shop` (shop/a.py:5) — 1 caller in `shop/more.py`, 1 reference in "
                          "`shop/typed.py`; "))
        << made.text;
    const auto none = call("explore", R"({"query":"Unnamed"})");
    EXPECT_TRUE(has(none, "0 references proven, unexplained: none found")) << none.text;
}

TEST_F(EngineMcpVerdicts, ExploreTellsOfUsesThatAreNoCalls) {
    const auto r = call("explore", R"({"query":"onOpen"})");
    EXPECT_TRUE(has(r, "0 callers proven, 1 other use,")) << r.text;
}

TEST_F(EngineMcpVerdicts, PathOffersTheHopsItNeeds) {
    const auto r = call("path", R"({"from":"hop0","to":"hop7"})");
    EXPECT_TRUE(has(r, "summary: the shortest path is 7 hops, over max_hops 6\n")) << r.text;
    const auto next = r.next();
    ASSERT_EQ(next.size(), 1U) << r.text;
    const auto longer = call(next.front().tool, next.front().arguments);
    EXPECT_TRUE(has(longer, "summary: 7 hops from hop0 to hop7\n")) << longer.text;
}

TEST_F(EngineMcpVerdicts, PathOffersAHalfWayPointPastTheMost) {
    const auto r = call("path", R"({"from":"hop0","to":"hop15"})");
    EXPECT_TRUE(has(r, "summary: the shortest path is 15 hops, over max_hops 6\n")) << r.text;
    const auto next = r.next();
    ASSERT_EQ(next.size(), 1U) << r.text;
    const auto half = call(next.front().tool, next.front().arguments);
    EXPECT_TRUE(has(half, "summary: 12 hops from hop0 to #")) << half.text;
}

TEST_F(EngineMcpVerdicts, ImpactOfAllOverloadsIsProvenAndSaysWhy) {
    const auto r = call("impact", R"({"handles":["Row::cellAt"]})");
    EXPECT_TRUE(has(r, "dependents (1 certain; ")) << r.text;
    EXPECT_TRUE(has(r, "readCell")) << r.text;
    EXPECT_TRUE(has(r, "(any of its 2)")) << r.text;
    EXPECT_TRUE(has(r, "any of its N: ")) << r.text;
    EXPECT_FALSE(has(r, "unexplained (changed symbols with no proven dependents)")) << r.text;
}

// A file that hands a name on uses it: `export { open } from './a'` does not compile once `a`
// calls it otherwise. Two of one file get two names: one that is taken there is refused.
TEST_F(EngineMcpVerdicts, ARenameWritesWhatHandsTheNameOn) {
    renames("gate/a.ts:open", {{"gate/index.ts", "export { Fresh as start } from './a';"}});
    renames("gate/a.ts:Gate",
            {{"gate/index.ts", "export { Door, type Id } from './a';"},
             {"gate/again.ts", "export { Door } from './index';"},
             {"gate/user.ts", "import { Door } from './again';\nnew Door()"},
             {"gate/other.ts", "export { Gate } from 'elsewhere';"}},
            "Door");
    renames("gate/a.ts:Id", {{"gate/index.ts", "export { Door, type Key } from './a';"}}, "Key");
    renames("shop/a.py:fetch", {{"shop/__init__.py", "from .a import Fresh, Shop as Store\n"
                                                     "__all__ = ['Fresh', 'Store']\n"},
                                {"shop/use.py", "from shop import Fresh\n"}});
    renames("shop/a.py:Shop", {{"shop/__init__.py", "from .a import Fresh, Booth as Store\n"}},
            "Booth");
    renames("Bolt", {{"bolts/src/lib.rs", "pub use a::{Pin, Nut};"}}, "Pin");
    renames("Wing", {{"bolts/src/lib.rs", "pub use a::Vane as Flap;"}}, "Vane");
}

// `a::{b::Bolt}` is `b`'s, and `export { shut as open }` gives a name of its own.
TEST_F(EngineMcpVerdicts, ARenameLeavesWhatHandsAnotherOn) {
    write_file("bolts/src/lib.rs", "pub mod a;\npub use a::{b::Bolt, Nut};\n");
    write_file("bolts/src/a.rs", "pub mod b;\npub struct Bolt;\npub struct Nut;\n");
    write_file("bolts/src/a/b.rs", "pub struct Bolt;\n");
    write_file("gate/shut.ts", "export function open() {}\nexport function shut() {}\n");
    write_file("gate/names.ts", "export { shut as open } from './shut';\n");
    (void)call("settle", R"({"timeout_ms":8000})");
    const auto rust = call("rename", R"({"handle":"bolts/src/a.rs:Bolt","new_name":"Fresh"})");
    EXPECT_TRUE(has(rust, "status: preview\n")) << rust.text;
    EXPECT_TRUE(has(rust, "\n+pub struct Fresh;")) << rust.text;
    EXPECT_FALSE(has(rust, "+pub use a::")) << rust.text;
    const auto script = call("rename", R"({"handle":"gate/shut.ts:open","new_name":"fresh"})");
    EXPECT_TRUE(has(script, "status: preview\n")) << script.text;
    EXPECT_TRUE(has(script, "\n+export function fresh() {}")) << script.text;
    EXPECT_FALSE(has(script, "+export { shut as fresh }")) << script.text;
}

// Nothing is left to explain, and who deletes it breaks that file all the same.
TEST_F(EngineMcpVerdicts, WhatHandsTheNameOnIsToldAsThat) {
    const auto r = call("relations", R"({"handle":"gate/a.ts:Id","direction":"references"})");
    EXPECT_TRUE(has(r, "summary: 0 references proven within 1 hop\n")) << r.text;
    EXPECT_TRUE(has(r, "unexplained: none, but 1 import or export of it: gate/index.ts:2\n"))
        << r.text;
    const auto gone =
        call("edit_symbol", R"({"handle":"gate/a.ts:Id","op":"delete","apply":true})");
    EXPECT_TRUE(has(gone, "status: refused")) << gone.text;
    EXPECT_TRUE(has(gone, "gate/index.ts:2  export { Gate, type Id } from './a';  (imports it)"))
        << gone.text;
}

TEST_F(EngineMcpVerdicts, OverloadsAreRenamedWithTheirCalls) {
    renames("gate/pick.ts:pick", {{"gate/pick.ts", "export function Fresh(a: string): string;\n"
                                                   "export function Fresh(a: number): number;\n"
                                                   "export function Fresh(a: any): any {"},
                                  {"gate/picks.ts", "import { Fresh } from './pick';"},
                                  {"gate/picks.ts", "return Fresh(1);"}});
}

// Which of the signatures it means nobody has to know, to know that it calls `pick`.
TEST_F(EngineMcpVerdicts, ACallOfAnyOverloadIsACaller) {
    const auto r = call("relations", R"({"handle":"gate/pick.ts:pick"})");
    EXPECT_TRUE(has(r, "summary: 1 callers within 1 hop (1 certain, 0 uncertain)")) << r.text;
    EXPECT_TRUE(has(r, "  1 calls  function picks (gate/picks.ts:2) #")) << r.text;
    EXPECT_TRUE(has(r, " (any of its 3)  at line 3\n")) << r.text;
    EXPECT_TRUE(has(r, "any of its N: ")) << r.text;
    EXPECT_TRUE(has(r, "unexplained: no other use found in the indexed files")) << r.text;
    // Of the first alone it may be: the name has it proven, not the handle.
    const auto one = call("relations", R"({"handle":"gate/pick.ts:pick","allow_heuristic":true})");
    EXPECT_TRUE(has(one, "1 certain")) << one.text;
}

// What is opened next is the call, not the top of the function it is in.
TEST_F(EngineMcpVerdicts, RelationsSaysWhereTheUseIs) {
    const auto in = call("relations", R"({"handle":"gate/far.py:load"})");
    EXPECT_TRUE(has(in, "  1 calls  function far (gate/far.py:8) #")) << in.text;
    EXPECT_TRUE(has(in, "  at lines 10, 11\n")) << "line 9 is json's\n" << in.text;
    const auto out = call("relations", R"({"handle":"gate/far.py:far","direction":"callees"})");
    EXPECT_TRUE(has(out, "  at lines 10, 11 of the subject\n")) << out.text;
}

TEST_F(EngineMcpVerdicts, ALineWithTwoUsesIsListedOnce) {
    const auto r = call("relations", R"({"handle":"Pot0._stir"})");
    EXPECT_TRUE(has(r, "unexplained: 2 uses of the name: gate/twice.py:2 (2 uses)\n")) << r.text;
}

// A hub's dependents name each path dozens of times.
TEST_F(EngineMcpVerdicts, ALongListOfDependentsIsByFile) {
    const auto r = call("impact", R"({"handles":["hub"],"depth":1})");
    EXPECT_TRUE(has(r, "\nfiles (2):\n- core/users.py (14)\n- core/hub.py (12)\n")) << r.text;
    EXPECT_TRUE(has(r, "\ncore/hub.py (12)\n  1 calls  function near0 :5 #")) << r.text;
    EXPECT_TRUE(has(r, "\ncore/users.py (14)\n  1 calls  function user0 :4 #")) << r.text;
    const auto first = call("impact", R"({"handles":["hub"],"depth":1,"limit":5})");
    ASSERT_FALSE(first.next().empty()) << first.text;
    const auto rest = call("impact", first.next().back().arguments);
    EXPECT_TRUE(has(rest, "):\ncore/hub.py (12)\n  1 calls  function near5 :")) << rest.text;
}

// Its users stand under their file as well, and the line of a use is in that file.
TEST_F(EngineMcpVerdicts, ALongListOfUsersNamesEachPathOnce) {
    const auto r = call("relations", R"({"handle":"hub"})");
    EXPECT_TRUE(has(r, "\ncore/hub.py\n  1 calls  function near0 :5 #")) << r.text;
    EXPECT_TRUE(has(r, "\ncore/users.py\n  1 calls  function user0 :4 #")) << r.text;
    EXPECT_TRUE(has(r, "  at line 5\n")) << r.text;
    EXPECT_FALSE(has(r, "function user1 (core/users.py:")) << r.text;
    // Each page has the path of its first line, and is written as the others are.
    const auto first = call("relations", R"({"handle":"hub","limit":13})");
    const auto calls = first.next();
    const auto more = std::ranges::find_if(calls, [](const auto& one) {
        return one.tool == "relations" && one.arguments.find("\"cursor\"") != std::string::npos;
    });
    ASSERT_NE(more, calls.end()) << first.text;
    const auto rest = call("relations", more->arguments);
    EXPECT_TRUE(has(rest, "\ncore/users.py\n  1 calls  function user1 :")) << rest.text;
    // A short list has a place a line that stands alone.
    const auto few = call("relations", R"({"handle":"gate/far.py:load"})");
    EXPECT_TRUE(has(few, "function far (gate/far.py:8) #")) << few.text;
}

// It is one of the files counted: a line that is missing reads as a list that is cut.
TEST_F(EngineMcpVerdicts, AChangedFileWithNoDependentInItIsListedToo) {
    write_file("core/lone.py", "def lone():\n    return 1\n");
    std::string crowd = "from core.lone import lone\n";
    for (int i = 0; i < 21; ++i) {
        crowd += "\n\ndef one" + std::to_string(i) + "():\n    return lone()\n";
    }
    write_file("core/crowd.py", crowd);
    (void)call("settle", R"({"timeout_ms":8000})");
    const auto r = call("impact", R"({"handles":["lone"],"depth":1})");
    EXPECT_TRUE(has(r, "\nfiles (2):\n- core/crowd.py (21)\n- core/lone.py (0)\n")) << r.text;
}

// The first lines of a file that is new: they change nothing that is indexed, and what was cut off
// may. It was "the change names nothing indexed", as of a diff that is all there.
TEST_F(EngineMcpVerdicts, ADiffThatIsCutInANewFileIsNoWholeAnswer) {
    const auto of = [&](const std::string& count) {
        return call("impact", R"({"diff":"--- /dev/null\n+++ b/core/new.py\n@@ -0,0 +1)" + count +
                                  R"( @@\n+# the desk\n"})");
    };
    const auto cut = of(",9");
    EXPECT_TRUE(cut.text.starts_with("status: partial\n")) << cut.text;
    EXPECT_TRUE(has(cut, "; the diff is cut short\n")) << cut.text;
    EXPECT_TRUE(has(cut, "\nthe diff is cut short at core/new.py: ")) << cut.text;
    EXPECT_FALSE(has(cut, "retry_after")) << cut.text;
    EXPECT_TRUE(of("").text.starts_with("status: not_found\n")) << "and this one is whole";
}

} // namespace
