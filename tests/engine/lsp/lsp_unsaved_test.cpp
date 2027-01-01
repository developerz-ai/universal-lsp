// An editor's buffer that is not the text the index read. What an edge proved of a reference goes
// on being so only while the buffer writes it as it was and takes its names from where it did.
#include "lsp_unsaved_fixture.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class LspUnsaved : public LspBuffers {
protected:
    void SetUp() override {
        show({{"moor/a.py", "def dock():\n    return 1\n"},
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
              {"rust/src/run.rs", "use crate::a::tether;\npub fn run() {\n    tether();\n}\n"}});
    }
};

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
    refused_for({"port/a/a.go", 4, 14}, "port/use.go:6"); // it is Door's by now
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
    EXPECT_EQ(renamed("quay/a.py", 0, 5), (Places{{"quay/a.py", 0, 4}, {"quay/twice.py", 0, 19}}));
    const Places last{{"quay/b.py", 0, 4},
                      {"quay/twice.py", 2, 19},
                      {"quay/twice.py", 4, 0},
                      {"quay/twice.py", 8, 14}};
    EXPECT_EQ(renamed("quay/b.py", 0, 5), last);
    // Of which module the variable is, whose member that is, nothing proves.
    refused_for({"quay/a.py", 5, 9}, "quay/twice.py:6");
    refused_for({"quay/b.py", 5, 9}, "quay/twice.py:6");
}

TEST_F(LspUnsaved, ABlockThatHasAFunctionOfTheNameCallsThatOne) {
    edit("moor/use.ts", "  return dock();",
         "  {\n    function dock() { return 3; }\n    dock();\n  }\n  return dock();");
    const Places dock{{"moor/a.ts", 0, 16}, {"moor/use.ts", 0, 9}, {"moor/use.ts", 6, 9}};
    EXPECT_EQ(renamed("moor/a.ts", 0, 17), dock);
    // The function was there before: the call has come into its block.
    edit("quay/block.ts", "  }\n  tie();\n", "    tie();\n  }\n");
    EXPECT_EQ(renamed("quay/a.ts", 0, 17), (Places{{"quay/a.ts", 0, 16},
                                                   {"quay/alias.ts", 0, 9},
                                                   {"quay/block.ts", 0, 9},
                                                   {"quay/order.ts", 1, 9},
                                                   {"quay/order.ts", 5, 2}}));
    edit("rust/src/run.rs", "    tether();", "    fn tether() {}\n    tether();");
    EXPECT_EQ(renamed("rust/src/a.rs", 0, 8),
              (Places{{"rust/src/a.rs", 0, 7}, {"rust/src/run.rs", 0, 14}}));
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
    refused_for({"moor/run.kt", 1, 17}, "moor/run.kt:5");
}

// An edit beside it proves no less, and a character of two UTF-16 units is two in every answer.
TEST_F(LspUnsaved, WhatStandsAsItDidIsAsProven) {
    edit("port/use.go", "import \"shop/a\"", "import (\n\t\"fmt\"\n\t\"shop/a\"\n)");
    edit("port/use.go", "\tt.Berth()", "\t/* é\xF0\x9F\x98\x80 */ t.Berth()\n\tfmt.Println()");
    EXPECT_EQ(renamed("port/a/a.go", 4, 14),
              (Places{{"port/a/a.go", 4, 14}, {"port/use.go", 8, 13}}));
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

// The import that gives the name is led to another module, which has such a function too.
TEST_F(LspUnsaved, AnotherNameIsACallOfWhatItsImportTakesNow) {
    const Loc run{"quay/alias.ts", 1, 16};
    EXPECT_EQ(std::ranges::count(hierarchy_ends("incomingCalls", "quay/a.ts", 0, 17), run), 1);
    edit("quay/alias.ts", "{ tie as bind } from './a'", "{ dock as bind } from '../moor/a'");
    EXPECT_EQ(std::ranges::count(hierarchy_ends("incomingCalls", "quay/a.ts", 0, 17), run), 0);
    EXPECT_EQ(std::ranges::count(hierarchy_ends("incomingCalls", "moor/a.ts", 0, 17), run), 1);
    EXPECT_EQ(hierarchy_ends("outgoingCalls", "quay/alias.ts", 1, 17),
              (Places{{"moor/a.ts", 0, 16}}));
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
    // The same by the name that the import gives it.
    edit("quay/alias.ts", "  bind();", "  const other = bind;");
    EXPECT_EQ(hierarchy_ends("outgoingCalls", "quay/alias.ts", 1, 17), Places{});
}

TEST_F(LspUnsaved, AnImportIsNoCallOfTheFunctionBelowIt) {
    EXPECT_EQ(called_on("moor/a.py", 0, 5), std::vector<std::uint32_t>{4});
    edit("moor/use.py", "def run", "# said\ndef run");
    EXPECT_EQ(called_on("moor/a.py", 0, 5), std::vector<std::uint32_t>{5});
}

} // namespace
} // namespace ulsp::test
