// An editor's buffer that is not the text the index read. What an edge proved of a reference goes
// on being so only while the buffer writes it as it was and takes its names from where it did.
#include "lsp_navigation_fixture.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class LspUnsaved : public LspNavigation {
protected:
    void SetUp() override {
        files_ = {{"moor/a.py", "def dock():\n    return 1\n"},
                  {"moor/b.py", "def dock():\n    return 2\n"},
                  {"moor/use.py", "from moor.a import dock\n\n\ndef run():\n    return dock()\n"},
                  {"moor/a.ts", "export function dock() { return 1; }\n"},
                  {"moor/b.ts", "export function dock() { return 2; }\n"},
                  {"moor/use.ts",
                   "import { dock } from './a';\nexport function run() {\n  return dock();\n}\n"},
                  {"moor/till.ts", "export class Till { moor() { return 1; } }\n"
                                   "export class Door { moor() { return 2; } }\n"
                                   "export function till(): Till { return new Till(); }\n"
                                   "export function door(): Door { return new Door(); }\n"},
                  {"moor/two.ts", "import { till, door } from './till';\nexport function two() {\n"
                                  "  till().moor();\n  door().moor();\n}\n"},
                  {"moor/typed.ts", "import { Till, Door } from './till';\n"
                                    "export function typed(it: Till) {\n  it.moor();\n}\n"},
                  {"moor/run.kt", "package moor\nclass Till { fun land() {} }\n"
                                  "class Door { fun land() {} }\nfun run(t: Till, d: Door) {\n"
                                  "  with(t) { land() }\n}\n"},
                  {"port/go.mod", "module shop\n"},
                  {"port/a/a.go", "package a\n\ntype Till struct{}\n\nfunc (t Till) Berth() {}\n\n"
                                  "type Door struct{}\n\nfunc (d Door) Berth() {}\n"},
                  {"port/use.go", "package main\n\nimport \"shop/a\"\n\nfunc run(t a.Till) {\n"
                                  "\tt.Berth()\n}\n"},
                  {"quay/a.py", "def tie():\n    return 1\n\n\nclass Rope:\n"
                                "    def knot(self):\n        return 1\n\n\nrope = Rope()\n"},
                  {"quay/b.py", "def tie():\n    return 2\n\n\nclass Rope:\n"
                                "    def knot(self):\n        return 2\n\n\nrope = Rope()\n"},
                  {"quay/twice.py", "from quay.a import tie, rope\n\ntie()\nrope.knot()\n\n\n"
                                    "def run(count=tie()):\n    return count\n\n\n"
                                    "from quay.b import tie, rope\n"},
                  {"quay/a.ts", "export function tie() { return 1; }\n"},
                  {"quay/block.ts", "import { tie } from './a';\nexport function run() {\n  {\n"
                                    "    function tie() { return 2; }\n  }\n  tie();\n}\n"},
                  {"quay/alias.ts", "import { tie as bind } from './a';\n"
                                    "export function run() {\n  bind();\n}\n"},
                  {"quay/hitch.ts", "export function hitch() { return 1; }\n"},
                  {"quay/both.ts", "import { hitch } from './hitch';\nexport function run() {\n"
                                   "  const other = hitch;\n  hitch();\n  return other;\n}\n"},
                  {"quay/gate.ts", "export class Gate { lift() { return 1; } }\n"},
                  {"quay/make.ts", "import { Gate } from './gate';\n"
                                   "export function make() { return new Gate(); }\n"},
                  {"quay/order.ts", "import { make } from './make';\nimport { tie } from './a';\n"
                                    "const gate = make();\nexport function run() {\n"
                                    "  gate.lift();\n  tie();\n}\n"},
                  {"quay/Cart.java", "class Cart {\n  void haul() {}\n"
                                     "  void run() { haul(); stow(); }\n  void stow() {}\n}\n"},
                  {"rust/Cargo.toml", "[package]\nname = \"quay\"\n"},
                  {"rust/src/lib.rs", "mod a;\nmod run;\n"},
                  {"rust/src/a.rs", "pub fn tether() {}\n"},
                  {"rust/src/run.rs", "use crate::a::tether;\npub fn run() {\n    tether();\n}\n"}};
        for (const auto& [path, text] : files_) {
            spit(repo() / path, text);
        }
        LspNavigation::SetUp();
        for (const auto& [path, text] : files_) {
            open(uri(path), text);
        }
    }

    /// The editor has `with` in place of the first `what` of the file, and saves nothing.
    void edit(const std::string& path, const std::string& what, const std::string& with) {
        auto& text = files_.at(path);
        const auto at = text.find(what);
        ASSERT_NE(at, std::string::npos) << path << " has no " << what;
        text.replace(at, what.size(), with);
        notify("textDocument/didChange", R"({"textDocument":{"uri":")" + uri(path) +
                                             R"(","version":)" + std::to_string(++version_) +
                                             R"(},"contentChanges":[{"text":)" + json_string(text) +
                                             "}]}");
    }

    std::vector<Loc> definition(const std::string& path, std::uint32_t line,
                                std::uint32_t character) {
        const Reply r = request("textDocument/definition", at(uri(path), line, character));
        EXPECT_EQ(r.error(), 0) << r.message();
        return locations(r);
    }

    std::vector<Loc> references(const std::string& path, std::uint32_t line,
                                std::uint32_t character) {
        const Reply r =
            request("textDocument/references", R"({"textDocument":{"uri":")" + uri(path) +
                                                   R"("},"position":)" + position(line, character) +
                                                   R"(,"context":{"includeDeclaration":true}})");
        EXPECT_EQ(r.error(), 0) << r.message();
        return locations(r);
    }

    Reply rename_to(const std::string& path, std::uint32_t line, std::uint32_t character,
                    const std::string& name) {
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + uri(path) +
                                                  R"("},"position":)" + position(line, character) +
                                                  R"(,"newName":)" + json_string(name) + "}");
    }

    /// What a rename from there writes; nullopt where it refuses.
    std::optional<std::vector<Loc>> renamed(const std::string& path, std::uint32_t line,
                                            std::uint32_t character,
                                            const std::string& name = "fresh") {
        const Reply r = rename_to(path, line, character, name);
        if (r.error() != 0) {
            return std::nullopt;
        }
        std::vector<Loc> out;
        for (const auto& [file, text] : files_) {
            const auto edits = r.result().require("changes").field(uri(file));
            if (!edits.present()) {
                continue;
            }
            for (const auto& each : edits.elements()) {
                const auto start = each.require("range").require("start");
                out.emplace_back(file, start.require("line").as_uint32(),
                                 start.require("character").as_uint32());
            }
        }
        std::ranges::sort(out);
        return out;
    }

    /// `calls`: "incomingCalls" of what is there, or "outgoingCalls".
    Reply hierarchy(const std::string& calls, const std::string& path, std::uint32_t line,
                    std::uint32_t character) {
        const Reply prepared =
            request("textDocument/prepareCallHierarchy", at(uri(path), line, character));
        rpc::MutDoc d;
        const std::string item = d.write(d.copy(prepared.result().elements().at(0)));
        return request("callHierarchy/" + calls, R"({"item":)" + item + "}");
    }

    /// Where the callers of what is there are defined, or what it calls.
    std::vector<Loc> hierarchy_ends(const std::string& calls, const std::string& path,
                                    std::uint32_t line, std::uint32_t character) {
        const Reply r = hierarchy(calls, path, line, character);
        std::vector<Loc> out;
        for (const auto& call : r.result().elements()) {
            const auto end = call.require(calls == "incomingCalls" ? "from" : "to");
            out.push_back(loc(end.require("uri"), end.require("selectionRange")));
        }
        std::ranges::sort(out);
        return out;
    }

    /// The 0-based lines where the one caller of what is there calls it.
    std::vector<std::uint32_t> called_on(const std::string& path, std::uint32_t line,
                                         std::uint32_t character) {
        const Reply incoming = hierarchy("incomingCalls", path, line, character);
        EXPECT_EQ(incoming.result().elements().size(), 1U) << dump(incoming);
        std::vector<std::uint32_t> out;
        for (const auto& range :
             incoming.result().elements().at(0).require("fromRanges").elements()) {
            out.push_back(range.require("start").require("line").as_uint32());
        }
        return out;
    }

    std::map<std::string, std::string> files_; // as the editor has them
    int version_ = 1;
};

using Places = std::vector<Loc>;

TEST_F(LspUnsaved, AnImportOfAnotherModuleIsFollowed) {
    EXPECT_EQ(definition("moor/use.py", 4, 12), (Places{{"moor/a.py", 0, 4}}));
    EXPECT_EQ(definition("moor/use.ts", 2, 10), (Places{{"moor/a.ts", 0, 16}}));
    edit("moor/use.py", "moor.a", "moor.b");
    edit("moor/use.ts", "./a", "./b");
    EXPECT_EQ(definition("moor/use.py", 4, 12), (Places{{"moor/b.py", 0, 4}}));
    EXPECT_EQ(definition("moor/use.ts", 2, 10), (Places{{"moor/b.ts", 0, 16}}));
}

// `dock()` stands as it did, and the edge below it goes to the other module still.
TEST_F(LspUnsaved, ARenameWritesWhatTheImportTakesNow) {
    edit("moor/use.py", "moor.a", "moor.b");
    edit("moor/use.ts", "./a", "./b");
    const Places python{{"moor/b.py", 0, 4}, {"moor/use.py", 0, 19}, {"moor/use.py", 4, 11}};
    EXPECT_EQ(renamed("moor/use.py", 4, 12), python);
    EXPECT_EQ(renamed("moor/b.py", 0, 5), python);
    EXPECT_EQ(renamed("moor/a.py", 0, 5), (Places{{"moor/a.py", 0, 4}}));
    const Places script{{"moor/b.ts", 0, 16}, {"moor/use.ts", 0, 9}, {"moor/use.ts", 2, 9}};
    EXPECT_EQ(renamed("moor/use.ts", 2, 10), script);
    EXPECT_EQ(renamed("moor/b.ts", 0, 17), script);
    EXPECT_EQ(renamed("moor/a.ts", 0, 17), (Places{{"moor/a.ts", 0, 16}}));
}

TEST_F(LspUnsaved, OfTwoOfOneNameInAFunctionEachGoesOnMeaningItsOwn) {
    edit("moor/two.ts", "import", "// said\nimport");
    const Places till{{"moor/till.ts", 0, 20}, {"moor/two.ts", 3, 9}, {"moor/typed.ts", 2, 5}};
    const Places door{{"moor/till.ts", 1, 20}, {"moor/two.ts", 4, 9}};
    EXPECT_EQ(references("moor/till.ts", 0, 21), till);
    EXPECT_EQ(references("moor/till.ts", 1, 21), door);
    EXPECT_EQ(renamed("moor/till.ts", 0, 21), till);
    EXPECT_EQ(renamed("moor/till.ts", 1, 21), door);
    EXPECT_EQ(called_on("moor/till.ts", 1, 21), std::vector<std::uint32_t>{4});
}

TEST_F(LspUnsaved, AVariableOfAnotherTypeHasItsMembers) {
    edit("moor/typed.ts", "it: Till", "it: Door");
    EXPECT_EQ(definition("moor/typed.ts", 2, 6), (Places{{"moor/till.ts", 1, 20}}));
    const Places till{{"moor/till.ts", 0, 20}, {"moor/two.ts", 2, 9}};
    const Places door{{"moor/till.ts", 1, 20}, {"moor/two.ts", 3, 9}, {"moor/typed.ts", 2, 5}};
    EXPECT_EQ(references("moor/till.ts", 0, 21), till);
    EXPECT_EQ(references("moor/till.ts", 1, 21), door);
    EXPECT_EQ(renamed("moor/till.ts", 0, 21), till);
    edit("port/use.go", "a.Till", "a.Door");
    const auto berth = renamed("port/a/a.go", 4, 14, "Fresh").value_or(Places{});
    EXPECT_EQ(std::ranges::count(berth, Loc{"port/use.go", 5, 3}), 0) << "it is Door's by now";
}

// `moor()` twice in one function: a jump goes to the one's method, and not to both.
TEST_F(LspUnsaved, AJumpGoesToWhatItsOwnPlaceMeans) {
    edit("moor/two.ts", "import", "// said\nimport");
    EXPECT_EQ(definition("moor/two.ts", 3, 10), (Places{{"moor/till.ts", 0, 20}}));
    EXPECT_EQ(definition("moor/two.ts", 4, 10), (Places{{"moor/till.ts", 1, 20}}));
    EXPECT_EQ(renamed("moor/two.ts", 4, 10),
              (Places{{"moor/till.ts", 1, 20}, {"moor/two.ts", 4, 9}}));
}

// Python runs a module from its top: the last import above the call is the one it has.
TEST_F(LspUnsaved, ACallMovedBelowAnotherImportMeansWhatThatBrings) {
    EXPECT_EQ(definition("quay/twice.py", 2, 1), (Places{{"quay/a.py", 0, 4}}));
    edit("quay/twice.py", "\n\nfrom quay.b import tie, rope\n", "");
    edit("quay/twice.py", "\n\ntie()", "\n\nfrom quay.b import tie, rope\n\ntie()");
    EXPECT_EQ(definition("quay/twice.py", 4, 1), (Places{{"quay/b.py", 0, 4}}));
    EXPECT_EQ(definition("quay/twice.py", 8, 15), (Places{{"quay/b.py", 0, 4}})) << "a default";
    // It writes all that is the one's, or nothing.
    const Places first{{"quay/a.py", 0, 4}, {"quay/twice.py", 0, 19}};
    EXPECT_EQ(renamed("quay/a.py", 0, 5).value_or(first), first);
    const Places last{{"quay/b.py", 0, 4},
                      {"quay/twice.py", 2, 19},
                      {"quay/twice.py", 4, 0},
                      {"quay/twice.py", 8, 14}};
    EXPECT_EQ(renamed("quay/b.py", 0, 5).value_or(last), last);
    const Places knot{{"quay/a.py", 5, 8}};
    EXPECT_EQ(renamed("quay/a.py", 5, 9).value_or(knot), knot);
    const Places its{{"quay/b.py", 5, 8}, {"quay/twice.py", 5, 5}};
    EXPECT_EQ(renamed("quay/b.py", 5, 9).value_or(its), its);
}

TEST_F(LspUnsaved, ABlockThatHasAFunctionOfTheNameCallsThatOne) {
    edit("moor/use.ts", "  return dock();",
         "  {\n    function dock() { return 3; }\n    dock();\n  }\n  return dock();");
    const Places dock{{"moor/a.ts", 0, 16}, {"moor/use.ts", 0, 9}, {"moor/use.ts", 6, 9}};
    EXPECT_EQ(renamed("moor/a.ts", 0, 17).value_or(dock), dock);
    // The function was there before: the call has come into its block.
    edit("quay/block.ts", "  }\n  tie();\n", "    tie();\n  }\n");
    const auto tie = renamed("quay/a.ts", 0, 17).value_or(Places{});
    EXPECT_EQ(std::ranges::count(tie, Loc{"quay/block.ts", 4, 4}), 0);
    edit("rust/src/run.rs", "    tether();", "    fn tether() {}\n    tether();");
    const auto tether = renamed("rust/src/a.rs", 0, 8).value_or(Places{});
    EXPECT_EQ(std::ranges::count(tether, Loc{"rust/src/run.rs", 3, 4}), 0);
}

// What sorts the imports, or moves a method past another, changes the meaning of nothing.
TEST_F(LspUnsaved, AnotherOrderOfWhatHasOneMeaningProvesNoLess) {
    edit("quay/order.ts", "import { make } from './make';\nimport { tie } from './a';\n",
         "import { tie } from './a';\nimport { make } from './make';\n");
    EXPECT_EQ(renamed("quay/gate.ts", 0, 20),
              (Places{{"quay/gate.ts", 0, 20}, {"quay/order.ts", 4, 7}}));
    edit("quay/Cart.java", "  void haul() {}\n  void run() { haul(); stow(); }\n  void stow() {}\n",
         "  void stow() {}\n  void haul() {}\n  void run() { haul(); stow(); }\n");
    EXPECT_EQ(renamed("quay/Cart.java", 2, 8),
              (Places{{"quay/Cart.java", 2, 7}, {"quay/Cart.java", 3, 15}}));
}

// The name in the block is as it was: what the block runs on is not.
TEST_F(LspUnsaved, ABlockThatRunsOnAnotherObjectHasItsMembers) {
    edit("moor/run.kt", "with(t)", "with(d)");
    const auto land = renamed("moor/run.kt", 1, 17).value_or(Places{});
    EXPECT_EQ(std::ranges::count(land, Loc{"moor/run.kt", 4, 12}), 0);
}

// An edit beside it proves no less, and a character of two UTF-16 units is two in every answer.
TEST_F(LspUnsaved, WhatStandsAsItDidIsAsProven) {
    edit("port/use.go", "import \"shop/a\"", "import (\n\t\"fmt\"\n\t\"shop/a\"\n)");
    edit("port/use.go", "\tt.Berth()", "\t/* é\xF0\x9F\x98\x80 */ t.Berth()\n\tfmt.Println()");
    EXPECT_EQ(renamed("port/a/a.go", 4, 14, "Fresh"),
              (Places{{"port/a/a.go", 4, 14}, {"port/use.go", 8, 13}}));
    const Reply refused = rename_to("port/a/a.go", 4, 14, "fresh");
    EXPECT_NE(refused.error(), 0) << dump(refused);
    EXPECT_NE(refused.message().find("hide a Go export at port/use.go:"), std::string::npos)
        << dump(refused);
    EXPECT_FALSE(refused.result().present()) << dump(refused);
}

TEST_F(LspUnsaved, WhatIsWrittenAnewIsReadInTheText) {
    edit("moor/use.py", "    return dock()\n", "    print(dock)\n    return dock() + dock()\n");
    const Places all{{"moor/a.py", 0, 4},
                     {"moor/use.py", 0, 19},
                     {"moor/use.py", 4, 10},
                     {"moor/use.py", 5, 11},
                     {"moor/use.py", 5, 20}};
    EXPECT_EQ(references("moor/a.py", 0, 5), all);
    EXPECT_EQ(renamed("moor/a.py", 0, 5), all);
    edit("moor/use.ts", "export", "export const more = () => dock();\nexport");
    EXPECT_EQ(references("moor/a.ts", 0, 17), (Places{{"moor/a.ts", 0, 16},
                                                      {"moor/use.ts", 0, 9},
                                                      {"moor/use.ts", 1, 26},
                                                      {"moor/use.ts", 3, 9}}));
}

TEST_F(LspUnsaved, WhatNoPlaceCallsAnyMoreIsNoCall) {
    const Loc dock{"moor/a.ts", 0, 16};
    const Loc run{"moor/use.ts", 1, 16};
    EXPECT_EQ(hierarchy_ends("outgoingCalls", "moor/use.ts", 1, 17), Places{dock});
    EXPECT_EQ(hierarchy_ends("incomingCalls", "moor/a.ts", 0, 17), Places{run});
    edit("moor/use.ts", "./a", "./b");
    EXPECT_EQ(std::ranges::count(hierarchy_ends("outgoingCalls", "moor/use.ts", 1, 17), dock), 0);
    EXPECT_EQ(std::ranges::count(hierarchy_ends("incomingCalls", "moor/a.ts", 0, 17), run), 0);
    // A call by another name has no place to look at, and is one still.
    const Places tie{{"quay/a.ts", 0, 16}};
    EXPECT_EQ(hierarchy_ends("outgoingCalls", "quay/alias.ts", 1, 17), tie);
    edit("quay/alias.ts", "import", "// said\nimport");
    EXPECT_EQ(hierarchy_ends("outgoingCalls", "quay/alias.ts", 2, 17), tie);
}

// `const other = hitch;` reads the function, and calls nothing.
TEST_F(LspUnsaved, WhatOnlyReadsAFunctionIsNoCallOfIt) {
    EXPECT_EQ(called_on("quay/hitch.ts", 0, 17), std::vector<std::uint32_t>{3});
    edit("quay/both.ts", "import", "// said\nimport");
    EXPECT_EQ(called_on("quay/hitch.ts", 0, 17), std::vector<std::uint32_t>{4});
    edit("quay/both.ts", "  hitch();", "  other();");
    EXPECT_EQ(hierarchy_ends("incomingCalls", "quay/hitch.ts", 0, 17), Places{});
    EXPECT_EQ(hierarchy_ends("outgoingCalls", "quay/both.ts", 2, 17), Places{});
    edit("moor/use.ts", "dock();", "dock;");
    EXPECT_EQ(hierarchy_ends("outgoingCalls", "moor/use.ts", 1, 17), Places{});
}

TEST_F(LspUnsaved, AnImportIsNoCallOfTheFunctionBelowIt) {
    EXPECT_EQ(called_on("moor/a.py", 0, 5), std::vector<std::uint32_t>{4});
    edit("moor/use.py", "def run", "# said\ndef run");
    EXPECT_EQ(called_on("moor/a.py", 0, 5), std::vector<std::uint32_t>{5});
}

} // namespace
} // namespace ulsp::test
