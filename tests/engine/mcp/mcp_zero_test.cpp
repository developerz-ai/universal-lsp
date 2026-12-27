// A zero is a claim about the index, so every answer that reports one says what
// of the code it does not account for: the uses of the name no edge explains, or
// that there are none. One wording (engine/render/uses.hpp) in every tool.
#include "engine/core/clock.hpp"
#include "engine/mcp/tool_env.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <tuple>
#include <vector>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& r, std::string_view text) {
    return r.text.find(text) != std::string::npos;
}

/// `kib` KiB of a file that say nothing.
std::string comments(std::size_t kib) {
    std::string out;
    while (out.size() < kib << 10) {
        out += "# nothing is said here\n";
    }
    return out;
}

class EngineMcpZero : public ulsp::test::McpFixture {
protected:
    /// `_spare` is called on a value nothing types, and by a name 40 functions have: past
    /// the 32 candidates a reference may have, so no edge records it. `_idle` is not used;
    /// `_asked` is spelled by a string alone.
    void SetUp() override {
        spit(repo() / "pkg/tools.py", "def _spare():\n    return 1\n\n\n"
                                      "def _idle():\n    return 2\n\n\n"
                                      "def _asked():\n    return 3\n");
        for (int i = 0; i < 40; ++i) {
            spit(repo() / ("many/m" + std::to_string(i) + ".py"), "def _spare():\n    return 1\n");
        }
        spit(repo() / "pkg/late.py", "def late(plugin):\n    return plugin._spare()\n");
        spit(repo() / "pkg/names.py", "HOOK = \"pkg.tools._asked\"\n");
        spit(repo() / "pkg/pools.py", "class Store:\n    def drain(self):\n        return 1\n\n"
                                      "    def close(self):\n        return self.drain()\n\n\n"
                                      "class Queue:\n    def drain(self):\n        return 2\n\n"
                                      "    def stop(self):\n        return self.drain()\n");
        spit(repo() / "pkg/till.py",
             "class Till:\n    def __init__(self, n):\n        self.n = n\n\n\n"
             "def open_till():\n    return Till(3)\n");
        spit(repo() / "pkg/till.ts",
             "export class Drawer {\n  constructor(n: number) {}\n}\n\n"
             "export function openDrawer() {\n  return new Drawer(3);\n}\n");
        spit(repo() / "ui/ahead.hpp", "#pragma once\nnamespace ui {\nclass Widget;\n"
                                      "void draw(const Widget& w);\n}\n");
        spit(repo() / "ui/widget.hpp", "#pragma once\nnamespace ui {\n"
                                       "class Widget { public: int size() const { return 1; } };\n"
                                       "}\n");
        spit(repo() / "ui/keep.cpp", "#include \"ahead.hpp\"\n"
                                     "void keep(const ui::Widget& w) { ui::draw(w); }\n");
        spit(repo() / "web/store.js", "export default function createStore(n) {\n"
                                      "  return n;\n}\n");
        spit(repo() / "web/boot.js", "import make from './store';\n"
                                     "export function boot() {\n  return make(1);\n}\n");
        spit(repo() / "web/crate.js", "export default function openCrate(n) {\n  return n;\n}\n");
        spit(repo() / "web/idle.js", "import crate from './crate';\n");
        spit(repo() / "web/desk.js", "module.exports = function openDesk(n) {\n  return n;\n};\n");
        spit(repo() / "web/shop.js", "const desk = require('./desk');\n"
                                     "function _shop() {\n  return desk(1);\n}\n");
        clock_.pass(std::chrono::hours{1});
        start();
    }
};

constexpr std::string_view used = "unexplained: 1 use of the name: pkg/late.py:2";
constexpr std::string_view unused = "unexplained: none found in the indexed files";
constexpr std::string_view spelled =
    "unexplained: none, but 1 string spells the name: pkg/names.py:1";

/// `class Widget;` is all its users see of it. Nobody calls a class: the answer counts the
/// uses it has, and its next step lists them.
TEST_F(EngineMcpZero, AClassThatIsOnlyDeclaredWhereItIsUsedHasItsUsers) {
    for (const std::string handle : {"ui/widget.hpp:ui::Widget", "ui::Widget"}) {
        const auto calls = call("relations", R"({"handle":")" + handle + "\"}");
        EXPECT_TRUE(has(calls, "0 callers proven within 1 hop; 2 other uses (2 references)"))
            << calls.text;
        EXPECT_TRUE(has(calls, R"(next: relations {"handle":")" + handle +
                                   R"(","direction":"references"})"))
            << calls.text;
        const auto uses =
            call("relations", R"({"handle":")" + handle + R"(","direction":"references"})");
        EXPECT_TRUE(has(uses, unused)) << "that the list is whole is said: " << uses.text;
        EXPECT_TRUE(has(uses, "keep (ui/keep.cpp:2)")) << uses.text;
        EXPECT_TRUE(has(uses, "draw (ui/ahead.hpp:4)")) << uses.text;
    }
    // Used by nothing at all, it has no such step.
    EXPECT_FALSE(has(call("relations", R"({"handle":"_idle"})"), R"("direction":"references")"));
}

TEST_F(EngineMcpZero, RelationsSaysWhatAZeroLeavesOpen) {
    const auto spare = call("relations", R"({"handle":"pkg/tools.py:_spare"})");
    EXPECT_TRUE(
        has(spare, "summary: 0 callers proven within 1 hop; 1 unexplained use of the name\n"))
        << spare.text;
    EXPECT_TRUE(has(spare, used)) << spare.text;
    const auto idle = call("relations", R"({"handle":"_idle"})");
    EXPECT_TRUE(has(idle, "summary: 0 callers proven within 1 hop\n")) << idle.text;
    EXPECT_TRUE(has(idle, unused)) << idle.text;
    const auto asked = call("relations", R"({"handle":"_asked"})");
    EXPECT_TRUE(has(asked, spelled)) << asked.text;
}

TEST_F(EngineMcpZero, SymbolExploreAndImpactSayTheSame) {
    const auto symbol = call("symbol", R"({"handle":"pkg/tools.py:_spare"})");
    EXPECT_TRUE(has(symbol, "callers: 0 proven, ")) << symbol.text;
    EXPECT_TRUE(has(symbol, used)) << symbol.text;
    const auto open = call("explore", R"({"query":"pkg/tools.py:_spare"})");
    EXPECT_TRUE(has(open, "- `_spare` (pkg/tools.py:1) — 0 callers proven, " + std::string(used)))
        << open.text;
    const auto none = call("explore", R"({"query":"_idle"})");
    EXPECT_TRUE(has(none, "- `_idle` (pkg/tools.py:5) — 0 callers proven, " + std::string(unused)))
        << none.text;
    const auto impact = call("impact", R"({"handles":["pkg/tools.py:_spare","_idle"]})");
    EXPECT_TRUE(has(impact, "uses of 1 changed names no edge explains")) << impact.text;
    EXPECT_TRUE(has(impact, "1 use of the name: pkg/late.py:2")) << impact.text;
}

// A method and its one proven caller, and a use no edge explains: each answer that lists the
// first tells of the second, or that it did not look.
TEST_F(EngineMcpZero, OneCallerProvenHidesNoOtherUse) {
    for (int i = 0; i < 40; ++i) { // past the 32 candidates a reference may have
        const std::string n = std::to_string(i);
        write_file("many/m" + n + ".py",
                   "class M" + n + ":\n    def _aid(self):\n        return 1\n");
    }
    write_file("pkg/crew.py", "class Crew:\n    def _aid(self):\n        return 1\n\n"
                              "    def near(self):\n        return self._aid()\n");
    write_file("pkg/late.py", "def late(plugin):\n    return plugin._aid()\n");

    const auto relations = call("relations", R"({"handle":"Crew._aid"})");
    EXPECT_TRUE(has(relations, "summary: 1 callers within 1 hop (1 certain, 0 uncertain); "
                               "1 unexplained use of the name\n"))
        << relations.text;
    EXPECT_TRUE(has(relations, used)) << relations.text;
    EXPECT_LT(relations.text.find("near (pkg/crew.py"), relations.text.find(used))
        << "proven first: " << relations.text;
    const auto symbol = call("symbol", R"({"handle":"Crew._aid"})");
    EXPECT_TRUE(has(symbol, "callers: 1, ")) << symbol.text;
    EXPECT_TRUE(has(symbol, used)) << symbol.text;
    const auto trace =
        call("trace_to_symbols", R"({"trace":"  File \"pkg/crew.py\", line 3, in _aid\n"})");
    EXPECT_TRUE(has(trace, "    caller: ")) << trace.text;
    EXPECT_TRUE(has(trace, used)) << trace.text;

    const auto open = call("explore", R"({"query":"Crew._aid"})");
    EXPECT_TRUE(has(open, " — 1 caller in `pkg/crew.py`; " + std::string(used))) << open.text;

    const auto deep = call("relations", R"({"handle":"Crew._aid","depth":2})");
    EXPECT_TRUE(has(deep, "unexplained: not looked for past one hop: ")) << deep.text;
    const auto impact = call("impact", R"({"handles":["Crew._aid"]})");
    EXPECT_TRUE(
        has(impact, "unexplained: looked for in tests alone, for 1 changed name: `relations` "))
        << impact.text;

    // Counter-example: nothing is left open. The tool that lists the callers says so, for a list
    // that does not is checked with a text search; the others have no line for it.
    const auto whole = call("relations", R"({"handle":"Store.drain"})");
    EXPECT_TRUE(has(whole, unused)) << whole.text;
    const auto card = call("symbol", R"({"handle":"Store.drain"})");
    EXPECT_FALSE(has(card, "unexplained")) << card.text;
    const auto drain = call("explore", R"({"query":"Store.drain"})");
    EXPECT_TRUE(has(drain, " — 1 caller in `pkg/pools.py`; tests unknown: ")) << drain.text;
}

// A file was saved and the watcher has said nothing: the index is complete by its own
// account. "none found" would be wrong in every answer.
TEST_F(EngineMcpZero, ASaveTheWatcherHasNotToldOfIsNoZeroInAnyAnswer) {
    spit(repo() / "pkg/names.py", "def later(plugin):\n    return plugin._idle()\n");
    for (const auto& [tool, arguments] : {std::pair{"relations", R"({"handle":"_idle"})"},
                                          std::pair{"symbol", R"({"handle":"_idle"})"},
                                          std::pair{"explore", R"({"query":"_idle"})"},
                                          std::pair{"impact", R"({"handles":["_idle"]})"}}) {
        const auto r = call(tool, arguments);
        EXPECT_TRUE(has(r, "pending 0 files")) << r.text;
        EXPECT_TRUE(has(r, "1 use of the name: pkg/names.py:2")) << tool << "\n" << r.text;
    }
    const auto map = call("map", R"({"mode":"unreferenced","focus":["pkg/tools.py"]})");
    EXPECT_FALSE(has(map, "function _idle (")) << map.text;
}

// `explore` is about more than the zero: it parses a few files for it and says what it left,
// where `relations`, asked about nothing else, reads them all.
TEST_F(EngineMcpZero, ExploreSaysWhichFilesItLeftToRelations) {
    const std::string padding = comments(600);
    for (const std::string n : {"1", "2", "3"}) {
        write_file("shelf/late" + n + ".py",
                   "def late" + n + "(plugin):\n    return plugin._shelf()\n" + padding);
    }
    for (int i = 0; i < 40; ++i) { // past the 32 candidates a reference may have
        write_file("many/m" + std::to_string(i) + ".py", "def _shelf():\n    return 1\n");
    }
    const auto open = call("explore", R"({"query":"many/m0.py:_shelf"})");
    EXPECT_TRUE(has(open, "unexplained: at least 1 use of the name: shelf/late1.py:2; 2 files "
                          "that may use the name were not read: `relations` reads all"))
        << open.text;
    const auto callers = call("relations", R"({"handle":"many/m0.py:_shelf"})");
    EXPECT_TRUE(has(callers, "unexplained: 3 uses of the name: ")) << callers.text;
}

// `json.load` beside `load`: the edge speaks for the function, and which of the two is
// meant is read in the text. Not to have read it is no doubt about the edge.
TEST_F(EngineMcpZero, AUseNotLookedAtIsNotCalledUncertain) {
    const std::string both = "import json\nfrom pkg.io import load\n\n\n"
                             "def read(f):\n    return json.load(f), load(f)\n";
    write_file("pkg/io.py", "def load(f):\n    return f\n");
    for (int i = 0; i < 12; ++i) {        // more than all scans of one answer read
        const auto n = std::to_string(i); // files of one text are read once
        write_file("pkg/reader" + n + ".py", both + "# " + n + "\n" + comments(600));
    }
    const auto left = call("explore", R"({"query":"pkg/io.py:load"})");
    EXPECT_TRUE(has(left, " unchecked: their files are past what `explore` reads")) << left.text;
    EXPECT_TRUE(has(left, "pkg/reader11.py:6 in `read` (unchecked)")) << left.text;
    EXPECT_TRUE(has(left, "pkg/reader0.py:6 in `read`: ")) << left.text;
    EXPECT_FALSE(has(left, "uncertain")) << left.text;
    write_file("pkg/reader.py", both);
    const auto looked = call("explore", R"({"query":"pkg/io.py:load"})");
    EXPECT_TRUE(has(looked, "pkg/reader.py:6 in `read`: ")) << looked.text;
}

TEST_F(EngineMcpZero, UnreferencedListsOnlyWhatNothingNames) {
    const auto r = call("map", R"({"mode":"unreferenced","focus":["pkg/tools.py"]})");
    EXPECT_TRUE(has(r, "function _idle (pkg/tools.py:5)")) << r.text;
    EXPECT_FALSE(has(r, "function _spare (")) << r.text;
    EXPECT_FALSE(has(r, "function _asked (")) << r.text;
    EXPECT_TRUE(has(r, "left out: 2 more")) << r.text;
}

TEST_F(EngineMcpZero, ReferencesListsEveryKindOfUse) {
    const auto r = call("relations", R"({"handle":"Store.drain","direction":"references"})");
    EXPECT_TRUE(has(r, "summary: 1 references within 1 hop")) << r.text;
    EXPECT_TRUE(has(r, "method Store.close (pkg/pools.py:5)")) << r.text;
}

TEST_F(EngineMcpZero, UsesAreGroupedBySymbolNotByName) {
    const auto r = call("explore", R"({"query":"Store.drain Queue.drain"})");
    const auto uses = [&](const std::string& name) {
        const auto at = r.text.find("**Uses of `" + name + "`**");
        return at == std::string::npos ? std::string()
                                       : r.text.substr(at, r.text.find("\n\n**", at + 4) - at);
    };
    const std::string store = uses("Store.drain");
    const std::string queue = uses("Queue.drain");
    EXPECT_NE(store.find("pkg/pools.py:6"), std::string::npos) << r.text;
    EXPECT_EQ(store.find("pkg/pools.py:14"), std::string::npos) << r.text;
    EXPECT_NE(queue.find("pkg/pools.py:14"), std::string::npos) << r.text;
    EXPECT_EQ(queue.find("pkg/pools.py:6"), std::string::npos) << r.text;
}

// `new Drawer(3)` and `Till(3)`: a use of the class, a call of its constructor, and never
// "0 callers" above a list of the places that make one.
TEST_F(EngineMcpZero, WhatMakesAnInstanceIsACallerInEveryAnswer) {
    for (const auto& [name, user, at] :
         {std::tuple{"Drawer", "openDrawer", "pkg/till.ts:6"},
          std::tuple{"Drawer.constructor", "openDrawer", "pkg/till.ts:6"},
          std::tuple{"Till", "open_till", "pkg/till.py:7"},
          std::tuple{"Till.__init__", "open_till", "pkg/till.py:7"}}) {
        SCOPED_TRACE(name);
        const std::string quoted = "\"" + std::string(name) + "\"";
        const auto open = call("explore", "{\"query\":" + quoted + "}");
        EXPECT_TRUE(has(open, " — 1 caller in ")) << open.text;
        EXPECT_FALSE(has(open, "0 callers proven")) << open.text;
        EXPECT_TRUE(has(open, "- " + std::string(at) + " in `" + user + "`")) << open.text;
        const auto callers =
            call("relations", "{\"handle\":" + quoted + ",\"direction\":\"callers\"}");
        EXPECT_TRUE(has(callers, "summary: 1 callers")) << callers.text;
        EXPECT_TRUE(has(callers, user)) << callers.text;
        const auto symbol = call("symbol", "{\"handle\":" + quoted + "}");
        EXPECT_TRUE(has(symbol, "callers: 1")) << symbol.text;
        const auto impact = call("impact", "{\"handles\":[" + quoted + "]}");
        EXPECT_TRUE(has(impact, user)) << impact.text;
    }
}

// `export default`: who imports it calls it something else, so the text has no use of the
// name, and the graph none where nothing uses it. Every answer names the import; a delete is
// refused for it.
TEST_F(EngineMcpZero, AnImportUnderAnotherNameIsNoZeroInAnyAnswer) {
    constexpr std::string_view imported = "1 import under another name: web/idle.js:1";
    const std::string idle = R"({"handle":"openCrate"})";
    const auto relations = call("relations", idle);
    EXPECT_TRUE(has(relations, "summary: 0 callers proven within 1 hop; 1 import under another "
                               "name\n"))
        << relations.text;
    for (const auto& r :
         {relations, call("symbol", idle), call("explore", R"({"query":"openCrate"})"),
          call("impact", R"({"handles":["openCrate"]})")}) {
        EXPECT_TRUE(has(r, imported)) << r.text;
    }
    // A call of what it imports is one of the definition that the module names.
    const std::string handle = R"("handle":"createStore")";
    const auto called = call("relations", "{" + handle + "}");
    EXPECT_TRUE(has(called, "summary: 1 callers within 1 hop (1 certain, 0 uncertain); "
                            "1 import under another name\n"))
        << called.text;
    EXPECT_TRUE(has(called, "calls  function boot (web/boot.js:2)")) << called.text;
    const auto unreferenced = call("map", R"({"mode":"unreferenced","focus":["web/"]})");
    EXPECT_TRUE(has(unreferenced, "_shop (web/shop.js:2)")) << unreferenced.text;
    // `module.exports = function openDesk() {}` is two definitions: `exports`, and it.
    EXPECT_FALSE(has(unreferenced, "web/desk.js")) << unreferenced.text;
    EXPECT_TRUE(has(unreferenced, "left out: 2 more")) << unreferenced.text;

    const auto gone = call("edit_symbol", "{" + handle + R"(,"op":"delete","apply":true})");
    EXPECT_TRUE(gone.text.starts_with("status: refused\n")) << gone.text;
    EXPECT_TRUE(has(gone, "- web/boot.js:1  import make from './store';  "
                          "(imports it under another name)\n"))
        << gone.text;
    const auto renamed = call("rename", "{" + handle + R"(,"new_name":"openStore","apply":true})");
    EXPECT_TRUE(renamed.text.starts_with("status: applied\n")) << renamed.text;
    EXPECT_TRUE(has(renamed, "imported under another name, which stays (1):\n"
                             "- web/boot.js:1  import make from './store';\n"))
        << renamed.text;
}

/// A clock on which every look takes a millisecond: a deadline is so many looks at it.
class LookedAtClock final : public ulsp::core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::time_point{
            std::chrono::milliseconds{looks_.fetch_add(1)}};
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override { return {}; }

private:
    mutable std::atomic<std::int64_t> looks_{0};
};

// A repository of 16,000 files took 212 s and said "0 definitions", however often it was asked.
TEST_F(EngineMcpZero, MapGoesOnWhereTheDeadlineStoppedIt) {
    for (int i = 0; i < 30; ++i) {
        const auto n = std::to_string(i);
        std::string text = "def _idle" + n + "():\n    return 1\n";
        for (int k = 0; k < 20; ++k) { // each a look at the clock, unless the file is known
            text += "# _idle" + n + "\n";
        }
        write_file("idle/m" + n + ".py", text);
    }
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    auto& host = session_->workspace("");
    const LookedAtClock clock;
    ulsp::mcp::SessionState session;
    const ulsp::render::Call again{"map", {{"mode", R"("unreferenced")"}}};
    const auto ask = [&] {
        const ulsp::mcp::ToolEnv env{.snap = host.latest(),
                                     .root = repo(),
                                     .deadline =
                                         ulsp::mcp::Deadline(clock, std::chrono::milliseconds{300}),
                                     .session = &session,
                                     .host = &host,
                                     .cache_dir = {},
                                     .before = nullptr,
                                     .cut_short = false,
                                     .call = again};
        ulsp::mcp::MapParams p;
        p.mode = "unreferenced";
        p.focus = {"idle/"};
        return ulsp::mcp::map(env, p);
    };
    auto frame = ask();
    int calls = 1;
    for (; frame.status == "partial" && calls < 50; ++calls) {
        EXPECT_TRUE(frame.summary.starts_with("unfinished: 30 of 30 definitions "))
            << frame.summary;
        EXPECT_NE(frame.body.find("the same call goes on from there"), std::string::npos)
            << frame.body;
        EXPECT_EQ(frame.next, std::vector{again});
        EXPECT_EQ(frame.retry_after_s, 1);
        frame = ask();
    }
    EXPECT_GT(calls, 1);
    EXPECT_EQ(frame.status, "ok") << frame.body;
    EXPECT_TRUE(frame.summary.starts_with("30 definitions with no use found ")) << frame.summary;
    EXPECT_NE(frame.body.find("function _idle29 (idle/m29.py:1)"), std::string::npos) << frame.body;
}

} // namespace
