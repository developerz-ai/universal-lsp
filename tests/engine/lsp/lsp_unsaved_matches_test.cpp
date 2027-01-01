// Which definition of a text that is open is the one of the text that was indexed, and what is left
// of what the index said of a file where neither is there any more: an overload, a second
// definition of the name, an import that was deleted, a text of no language.
#include "lsp_unsaved_fixture.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class LspUnsavedMatches : public LspBuffers {
protected:
    void SetUp() override {
        show({{"moor/a.ts", "export function dock() { return 1; }\n"},
              {"moor/use.ts",
               "import { dock } from './a';\nexport function run() {\n  return dock();\n}\n"},
              {"moor/till.ts", "export class Till { moor() { return 1; } }\n"},
              {"moor/typed.ts", "import { Till } from './till';\n"
                                "export function typed(it: Till) {\n  it.moor();\n}\n"},
              {"berth.py", "class Till:\n    pass\n"},
              {"crane.py", "class Till:\n    pass\n"},
              {"user.py", "from berth import Till\nimport crane\n\n\n"
                          "def go(one: Till, two):\n    return one\n"},
              {"rows.py", "class Rows:\n    def sift(self, a):\n        return self\n\n"
                          "    def chain(self, xs):\n        return self.base.using(1).sift(xs)\n\n"
                          "    def plain(self, xs):\n        return xs.sift(1)\n"},
              {"other.py", "class Other:\n    def sift(self, a):\n        return a\n"},
              {"dock/vec.c", "struct vec { int size; };\n"
                             "void init(struct vec *it) { it->size = 1; }\n"},
              {"dock/trimmer.cpp", "int trimmer(int);\nint trimmer(int x) { return x; }\n"},
              {"quay/Hoist.java", "package quay;\nclass Hoist {\n  void lift(int a) {}\n"
                                  "  void lift(int a, int b) {}\n}\n"},
              {"quay/Crew.java", "package quay;\nclass Crew {\n  void go(Hoist h) { h.lift(1); }\n"
                                 "  void stop(Hoist h) { h.lift(1, 2); }\n}\n"}});
    }

    /// What is offered behind the first `before` of the file.
    std::vector<std::string> offered(const std::string& path, const std::string& before) {
        const auto [file, line, character] = spot(path, before);
        const auto end = character + static_cast<std::uint32_t>(before.size());
        const Reply r = request("textDocument/completion", at(uri(file), line, end));
        EXPECT_EQ(r.error(), 0) << r.message();
        std::vector<std::string> out;
        if (r.error() == 0 && !r.result().is_null()) {
            for (const auto& item : r.result().require("items").elements()) {
                out.emplace_back(item.require("label").as_string());
            }
        }
        return out;
    }

    /// Where the index has what is called `name`, as the editor shows it.
    Places symbols(const std::string& name) {
        const Reply r = request("workspace/symbol", R"({"query":")" + name + "\"}");
        EXPECT_EQ(r.error(), 0) << r.message();
        Places out;
        for (const auto& hit : r.result().elements()) {
            const auto place = hit.require("location");
            out.push_back(loc(place.require("uri"), place.require("range")));
        }
        std::ranges::sort(out);
        return out;
    }
};

// Both take the same: only their turn says which is which.
TEST_F(LspUnsavedMatches, ADeclarationAndABodyBelowAnOverloadThatWasTyped) {
    auto were = symbols("trimmer");
    ASSERT_FALSE(were.empty());
    edit("dock/trimmer.cpp", "int trimmer(int);", "int trimmer(double);\nint trimmer(int);");
    for (auto& [path, line, character] : were) {
        ++line;
    }
    EXPECT_EQ(symbols("trimmer"), were);
}

// With the parameters of the second, until that is changed too, the first is not the second.
TEST_F(LspUnsavedMatches, TheFirstOfTwoHasItsCallersWithTheParametersOfTheSecond) {
    edit("quay/Hoist.java", "lift(int a) ", "lift(int a, int b) ");
    const auto callers = [&](int nth) {
        const auto [path, line, character] = spot("quay/Hoist.java", "lift", nth);
        return hierarchy_ends("incomingCalls", path, line, character);
    };
    EXPECT_EQ(callers(0), Places{spot("quay/Crew.java", "go")});
    EXPECT_EQ(callers(1), Places{spot("quay/Crew.java", "stop")});
}

// What is called on the result of a call does not say on what, so nothing proves that it means what
// it did. But it was no more than a guess before, and is as good a one now.
TEST_F(LspUnsavedMatches, AGuessOfTheIndexStaysOneAfterAnEditElsewhere) {
    const auto ends = [&](const char* way, const std::string& path, const std::string& name) {
        const auto [file, line, character] = spot(path, name);
        return hierarchy_ends(way, file, line, character);
    };
    const auto check = [&](const std::string& edited) {
        EXPECT_EQ(ends("incomingCalls", "rows.py", "sift"),
                  (Places{spot("rows.py", "chain"), spot("rows.py", "plain")}))
            << edited;
        for (const char* caller : {"chain", "plain"}) {
            EXPECT_EQ(ends("outgoingCalls", "rows.py", caller),
                      (Places{spot("other.py", "sift"), spot("rows.py", "sift")}))
                << edited << ' ' << caller;
        }
    };
    check("as it was indexed");
    edit("rows.py", "class Rows", "# typed\nclass Rows");
    check("a comment above it");
    edit("rows.py", "# typed", "from os import sep as using");
    check("names that come from elsewhere");
}

// `it->size = 1` is a use of the field and no call of it, before an edit and after one.
TEST_F(LspUnsavedMatches, AFieldThatIsWrittenHasNoCallers) {
    const auto [path, line, character] = spot("dock/vec.c", "size");
    EXPECT_EQ(hierarchy_ends("incomingCalls", path, line, character), Places{});
    edit("dock/vec.c", "void init", "// typed\nvoid init");
    EXPECT_EQ(hierarchy_ends("incomingCalls", path, line, character), Places{});
}

// The item says which it was. One less is there, and nobody tells that it is another.
TEST_F(LspUnsavedMatches, AnItemOfAnOverloadThatWasDeletedIsNoneOfTheOthers) {
    const auto [path, line, character] = spot("quay/Hoist.java", "lift");
    const Reply prepared =
        request("textDocument/prepareCallHierarchy", at(uri(path), line, character));
    ASSERT_EQ(prepared.result().elements().size(), 1U) << dump(prepared);
    rpc::MutDoc d;
    const std::string params =
        R"({"item":)" + d.write(d.copy(prepared.result().elements().at(0))) + "}";
    edit("quay/Hoist.java", "lift(int a) ", "lift(long a) ");
    const Reply changed_in_place = request("callHierarchy/incomingCalls", params);
    EXPECT_FALSE(changed_in_place.result().is_null()) << dump(changed_in_place);
    edit("quay/Hoist.java", "  void lift(long a) {}\n", "");
    const Reply gone = request("callHierarchy/incomingCalls", params);
    EXPECT_TRUE(gone.result().is_null()) << dump(gone);
}

// The edges of the file are of a `Till` that nothing in the text brings any more.
TEST_F(LspUnsavedMatches, ATypeWhoseImportWasDeletedHasNoMembers) {
    EXPECT_EQ(offered("moor/typed.ts", "it."), std::vector<std::string>{"moor"});
    edit("moor/typed.ts", "import { Till } from './till';\n", "");
    EXPECT_EQ(offered("moor/typed.ts", "it."), std::vector<std::string>{});
}

// What `Till` alone means in the file is not what `crane.Till` in a string does.
TEST_F(LspUnsavedMatches, TwoTypesOfOneNameInStringsAreTwo) {
    edit("user.py", "two)", "two: \"crane.Till\")");
    const auto till = spot("berth.py", "Till");
    EXPECT_EQ(renamed(till), (Places{till, spot("user.py", "Till"), spot("user.py", "Till", 1)}))
        << refusal(till);
    const auto other = spot("crane.py", "Till");
    EXPECT_EQ(renamed(other), (Places{other, spot("user.py", "Till", 2)})) << refusal(other);
    create("new.py", "from berth import Till\nimport crane\n\n\n"
                     "def go(one: \"Till\", two: \"crane.Till\"):\n    return one\n");
    const auto jump = [&](int nth) {
        const auto [path, line, character] = spot("new.py", "Till", nth);
        return definition(path, line, character);
    };
    EXPECT_EQ(jump(1), Places{till});
    EXPECT_EQ(jump(2), Places{other});
}

// The editor shows bytes that are no source: nothing in them stands where the index had it.
TEST_F(LspUnsavedMatches, ATextOfNoLanguageHasNothingOfWhatWasIndexed) {
    const auto dock = spot("moor/a.ts", "dock");
    EXPECT_EQ(references(dock).size(), 3U);
    create("moor/use.ts", std::string(1, '\0') + files_.at("moor/use.ts"));
    EXPECT_EQ(references(dock), Places{dock});
    EXPECT_EQ(hierarchy_ends("incomingCalls", "moor/a.ts", 0, 16), Places{});
}

/// A comment at the end of a file changes no answer about it.
class LspCommentAtTheEnd : public LspBuffers {
protected:
    void SetUp() override {
        show(
            {{"lib/diff.ex",
              "defmodule Diff do\n  def go(quoted, wrap), do: run(quoted, &safe/2, wrap)\n"
              "  defp run(quoted, fun, wrap), do: fun.(quoted, wrap)\n"
              "  defp safe({:^, _, _} = name, _wrap), do: name\n"
              "  defp safe(name, _wrap), do: name\nend\n"},
             {"lib/trim.ex", "defmodule Trim do\n  def trim(n), do: trim(n, 1)\n"
                             "  def trim(n, 0), do: n\n  def trim(n, m), do: trim(n + m)\nend\n"},
             {"dock/kit.lua", "local M = {}\nfunction M.berth() return 1 end\n"
                              "return function() return M end\n"},
             {"dock/use.lua", "local n = require('dock.kit')()\nlocal berth = n.berth\n"
                              "local function go()\n  berth()\nend\n"},
             {"quay/Snap.java", "package quay;\nimport java.io.File;\nclass Snap {\n"
                                "  private final boolean exists;\n"
                                "  Snap(File file) { this.exists = file.exists(); }\n}\n"},
             {"shop/Pass.cs", "namespace Shop;\npublic class Pass {\n  public Pass() : this(1) {}\n"
                              "  public Pass(int n) {}\n}\n"}});
    }

    void comment(const std::string& path, const std::string& mark) {
        const std::string last = files_.at(path).substr(files_.at(path).size() - 8);
        edit(path, last, last + mark + " said\n");
    }
};

// The function that is handed on may be either clause, and both are renamed.
TEST_F(LspCommentAtTheEnd, AFunctionOfTwoClausesIsRenamedWhereItIsHandedOn) {
    const auto first = spot("lib/diff.ex", "safe", 1);
    ASSERT_EQ(renamed(first), all_of("safe")) << refusal(first);
    comment("lib/diff.ex", "#");
    EXPECT_EQ(renamed(first), all_of("safe")) << refusal(first);
}

// Beside one of another arity nothing but the edges says that the call is of one of the two
// clauses.
TEST_F(LspCommentAtTheEnd, AFunctionOfTwoClausesIsRenamedBesideOneOfAnotherArity) {
    const std::string path = "lib/trim.ex";
    const Places two{spot(path, "trim", 1), spot(path, "trim", 2), spot(path, "trim", 3)};
    ASSERT_EQ(renamed(two.back()), two) << refusal(two.back());
    comment(path, "#");
    EXPECT_EQ(renamed(two.back()), two) << refusal(two.back());
}

// The index has an edge from the constructor to the field: which of the two it is for says the
// text.
TEST_F(LspCommentAtTheEnd, AFieldHasNoUseInTheCallOfAMethodOfItsName) {
    const auto field = spot("quay/Snap.java", "exists");
    const Places uses{field, spot("quay/Snap.java", "exists", 1)};
    ASSERT_EQ(references(field), uses);
    comment("quay/Snap.java", "//");
    EXPECT_EQ(references(field), uses);
    const auto& [path, line, character] = field;
    EXPECT_EQ(hierarchy_ends("incomingCalls", path, line, character), Places{});
}

// `berth` is a variable, and the index guesses what it holds by its name.
TEST_F(LspCommentAtTheEnd, AFunctionThatAVariableHoldsIsCalledByThatName) {
    const auto [path, line, character] = spot("dock/use.lua", "go");
    const Places called{spot("dock/kit.lua", "berth")};
    ASSERT_EQ(hierarchy_ends("outgoingCalls", path, line, character), called);
    comment(path, "--");
    EXPECT_EQ(hierarchy_ends("outgoingCalls", path, line, character), called);
}

TEST_F(LspCommentAtTheEnd, AConstructorIsUsedByTheOneThatCallsItByAnotherWord) {
    const auto taking = spot("shop/Pass.cs", "Pass", 2);
    const Places uses{spot("shop/Pass.cs", "this"), taking};
    ASSERT_EQ(references(taking), uses);
    comment("shop/Pass.cs", "//");
    EXPECT_EQ(references(taking), uses);
}

/// The same of what is called in another way than `open()`.
class LspCommentBelowACall : public LspBuffers {
protected:
    void SetUp() override {} // each shows its own files

    /// What is called in `caller` is there before the edit and after it, and is `callee`.
    void calls(const Loc& caller, const Loc& callee, const std::string& mark) {
        const auto& [path, line, character] = caller;
        ASSERT_EQ(hierarchy_ends("outgoingCalls", path, line, character), Places{callee});
        edit(path, files_.at(path), files_.at(path) + mark + " said\n");
        EXPECT_EQ(hierarchy_ends("outgoingCalls", path, line, character), Places{callee});
    }

    const std::string cargo_ = "[package]\nname = \"quay\"\nversion = \"0.1.0\"\n";
};

TEST_F(LspCommentBelowACall, AMacroOfRustIsCalledThere) {
    show({{"Cargo.toml", cargo_},
          {"src/lib.rs", "macro_rules! moored {\n    ($e:expr) => { $e };\n}\npub mod wake;\n"},
          {"src/wake.rs", "pub fn dock() -> u8 {\n    moored!(1)\n}\n"}});
    calls(spot("src/wake.rs", "dock"), spot("src/lib.rs", "moored"), "//");
    edit("src/wake.rs", "    moored!(1)", "    1");
    const auto [path, line, character] = spot("src/wake.rs", "dock");
    EXPECT_EQ(hierarchy_ends("outgoingCalls", path, line, character), Places{});
}

// A base stands behind the `:` as a field does, and is called.
TEST_F(LspCommentBelowACall, ABaseOfCppIsMadeThere) {
    show({{"dock/shop.cpp", "struct Till {\n  int level;\n  Till(int n) : level(n) {}\n};\n"
                            "struct Shop : Till {\n  Shop() : Till(1) {}\n};\n"}});
    calls(spot("dock/shop.cpp", "Shop", 1), spot("dock/shop.cpp", "Till"), "//");
}

// The value in front says to the text that it is none of these, and did so to the index, which
// guesses all the same.
TEST_F(LspCommentBelowACall, AGuessOfAMethodOfALiteralStaysOne) {
    show({{"dock/grammar.lua", "local function rep(x)\n  return x\nend\nlocal g = rep(1)\n"
                               "return g\n"},
          {"dock/pad.lua", "local function pad(n)\n  return (' '):rep(n)\nend\nreturn pad\n"}});
    const auto rep = spot("dock/grammar.lua", "rep");
    const auto& [path, line, character] = rep;
    const auto uses = references(rep);
    const auto callers = hierarchy_ends("incomingCalls", path, line, character);
    ASSERT_NE(std::ranges::find(uses, spot("dock/pad.lua", "rep")), uses.end());
    ASSERT_NE(std::ranges::find(callers, spot("dock/pad.lua", "pad")), callers.end());
    calls(spot("dock/pad.lua", "pad"), rep, "--");
    EXPECT_EQ(references(rep), uses);
    EXPECT_EQ(hierarchy_ends("incomingCalls", path, line, character), callers);
}

// A module of the project is called as the other type's crate is, so that type is not proven to be
// from outside.
TEST_F(LspCommentBelowACall, AProvenCallIsNotToldWithOneOfATypeFromOutside) {
    show({{"Cargo.toml", cargo_},
          {"src/lib.rs", "pub mod lock;\npub mod wake;\n"},
          {"src/lock.rs", "pub struct Lock;\nimpl Lock {\n    pub fn new() -> Lock { Lock }\n}\n"
                          "pub mod futures {\n    pub struct Held;\n}\n"},
          {"src/wake.rs", "use crate::lock::Lock;\nuse futures::stream::FuturesUnordered;\n"
                          "pub fn go() {\n    let _lock = Lock::new();\n"
                          "    let _set = FuturesUnordered::new();\n}\n"}});
    const auto [path, line, character] = spot("src/lock.rs", "new");
    const std::vector<std::uint32_t> lines{3};
    ASSERT_EQ(called_on(path, line, character), lines);
    edit("src/wake.rs", "_set = FuturesUnordered::new();\n}\n",
         "_set = FuturesUnordered::new();\n}\n// said\n");
    EXPECT_EQ(called_on(path, line, character), lines);
}

// The first `verb` is a variable from there on.
TEST_F(LspCommentBelowACall, AVariableOfRubyIsNoUseOfTheMethodItIsNamedFor) {
    const std::string path = "app/route.rb";
    show({{path, "class Route\n  def verb\n    1\n  end\nend\nclass Desk\n"
                 "  def single(route)\n    verb = route.verb\n  end\nend\n"}});
    const auto method = spot(path, "verb");
    const Places uses{method, spot(path, "verb", 2)};
    for (const char* text : {"as it was saved", "edited"}) {
        EXPECT_EQ(references(method), uses) << text;
        EXPECT_EQ(called_on(path, 1, 6), std::vector<std::uint32_t>{7}) << text;
        edit(path, files_.at(path), files_.at(path) + "# said\n");
    }
}

} // namespace
} // namespace ulsp::test
