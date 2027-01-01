// Who calls whom, what is built on what, where an import leads and what a value has, in a buffer
// that is not saved: each is of the text as it stands, and not of the one that was indexed.
#include "lsp_unsaved_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

class LspUnsavedEdges : public LspBuffers {
protected:
    void SetUp() override {
        show(
            {{"bay/till.ts", "export class Till { moor() { return 1; } }\n"
                             "export class Door { moor() { return 2; } }\n"
                             "export class Gate { moor() { return 3; } }\n"
                             "export function till(): Till { return new Till(); }\n"
                             "export function door(): Door { return new Door(); }\n"},
             {"bay/a.ts", "export class Base { ride() { return 1; } }\n"
                          "export function dock() { return 1; }\n"},
             {"bay/b.ts", "export class Other { drop() { return 2; } }\n"
                          "export function tie() { return 2; }\n"},
             {"bay/two.ts", "import { till, door } from './till';\nexport function two() {\n"
                            "  till().moor();\n  door().moor();\n}\n"},
             {"bay/use.ts", "import { Base, dock } from './a';\nexport class Mine extends Base {}\n"
                            "export function run() {\n  return dock();\n}\n"
                            "export function idle(other: any) {\n  return other;\n}\n"},
             {"bay/block.ts", "import { dock } from './a';\nexport function run() {\n  {\n"
                              "    function dock() { return 2; }\n    dock();\n  }\n"
                              "  return dock();\n}\n"},
             {"bay/talk.ts", "export class Talk { log(said: string) { return said; } }\n"},
             {"cove/__init__.py", ""},
             {"cove/a.py", "class Base:\n    def ride(self):\n        return 1\n\n\n"
                           "def dock():\n    return 1\n"},
             {"cove/b.py", "class Other:\n    def drop(self):\n        return 2\n\n\n"
                           "def tie():\n    return 2\n"},
             {"cove/fast.pyi", "def speed(n: int) -> int: ...\n"},
             {"cove/use.py",
              "from cove.a import Base, dock\nfrom cove.fast import speed\n\n\n"
              "class Mine(Base):\n    pass\n\n\ndef run():\n    return dock() + speed(1)\n"},
             {"quay/Base.java", "package quay;\nclass Base {\n  void ride() {}\n}\n"},
             {"quay/Other.java", "package quay;\nclass Other {\n  void drop() {}\n}\n"},
             {"quay/Mine.java", "package quay;\nclass Mine extends Base {}\n"},
             {"dock/Cart.swift", "struct Cart {\n  func pick(at a: Int) {}\n"
                                 "  func pick(to a: Int) {}\n  func go() { pick(at: 1) }\n}\n"},
             {"dock/till.cpp", "int one();\nint two();\nstruct Till {\n"
                               "  int open(int a) & { return one(); }\n"
                               "  int open(int a) && { return two(); }\n};\n"},
             {"quay/Hatch.java", "package quay;\npublic class Hatch {\n"
                                 "  public boolean isOpen() { return true; }\n}\n"},
             {"quay/ashore.kts", "package quay\nval hatch = Hatch()\nprintln(hatch.isOpen)\n"
                                 "fun other() = 1\n"},
             {"quay/Cart.java", "package quay;\nclass Cart {\n  void add(int a) {}\n"
                                "  void add(String b, int c) {}\n  void one() { add(1); }\n"
                                "  void two() { add(\"x\", 2); }\n}\n"}});
    }

    Places jump(const Loc& from) {
        const auto& [path, line, character] = from;
        return definition(path, line, character);
    }

    Places calls(const std::string& which, const Loc& from) {
        const auto& [path, line, character] = from;
        return hierarchy_ends(which, path, line, character);
    }

    /// `which`: "supertypes" of what is there, or "subtypes".
    Places types(const std::string& which, const Loc& from) {
        const auto& [path, line, character] = from;
        const Reply prepared =
            request("textDocument/prepareTypeHierarchy", at(uri(path), line, character));
        rpc::MutDoc d;
        const std::string item = d.write(d.copy(prepared.result().elements().at(0)));
        const Reply r = request("typeHierarchy/" + which, R"({"item":)" + item + "}");
        Places out;
        for (const auto& end : r.result().elements()) {
            out.push_back(loc(end.require("uri"), end.require("selectionRange")));
        }
        std::ranges::sort(out);
        return out;
    }

    /// The item of a call hierarchy of what is there.
    std::string item_at(const Loc& from) {
        const auto& [path, line, character] = from;
        const Reply prepared =
            request("textDocument/prepareCallHierarchy", at(uri(path), line, character));
        rpc::MutDoc d;
        return d.write(d.copy(prepared.result().elements().at(0)));
    }

    /// What is called by the one that `item` is of.
    std::vector<std::string> called_by(const std::string& item) {
        const Reply r = request("callHierarchy/outgoingCalls", R"({"item":)" + item + "}");
        std::vector<std::string> out;
        for (const auto& call : r.result().elements()) {
            out.emplace_back(call.require("to").require("name").as_string());
        }
        return out;
    }

    Places implementations(const Loc& from) {
        const auto& [path, line, character] = from;
        return locations(request("textDocument/implementation", at(uri(path), line, character)));
    }

    /// The line of each link and the file it goes to.
    std::vector<std::pair<std::uint32_t, std::string>> links(const std::string& path) {
        const Reply r = request("textDocument/documentLink",
                                R"({"textDocument":{"uri":")" + uri(path) + R"("}})");
        std::vector<std::pair<std::uint32_t, std::string>> out;
        for (const auto& link : r.result().elements()) {
            out.emplace_back(link.require("range").require("start").require("line").as_uint32(),
                             relative(link.require("target").as_string()));
        }
        return out;
    }

    /// What a completion offers behind the first `what`.
    std::set<std::string> offered(const std::string& path, const std::string& what) {
        const auto [file, line, character] = spot(path, what);
        const auto behind = character + static_cast<std::uint32_t>(what.size());
        const Reply r = request("textDocument/completion", at(uri(path), line, behind));
        std::set<std::string> out;
        for (const auto& item : r.result().require("items").elements()) {
            out.emplace(item.require("label").as_string());
        }
        return out;
    }
};

using Links = std::vector<std::pair<std::uint32_t, std::string>>;

// The edges of a function are of all that it writes: which of two methods of one name a call means
// is said of each place, in a file that nobody changed too.
TEST_F(LspUnsavedEdges, EachOfTwoCallsMeansItsOwnInASavedFile) {
    const Loc till = spot("bay/till.ts", "moor");
    const Loc door = spot("bay/till.ts", "moor", 1);
    const Loc first = spot("bay/two.ts", "moor");
    const Loc second = spot("bay/two.ts", "moor", 1);
    EXPECT_EQ(jump(first), Places{till});
    EXPECT_EQ(jump(second), Places{door});
    EXPECT_EQ(references("bay/two.ts", std::get<1>(second), std::get<2>(second)),
              (Places{door, second}));
    EXPECT_EQ(renamed("bay/two.ts", std::get<1>(second), std::get<2>(second)),
              (Places{door, second}));
}

TEST_F(LspUnsavedEdges, ACallInABlockMeansTheFunctionOfTheBlock) {
    EXPECT_EQ(jump(spot("bay/block.ts", "dock();")), Places{spot("bay/block.ts", "dock() {")});
    EXPECT_EQ(jump(spot("bay/block.ts", "dock();", 1)), Places{spot("bay/a.ts", "dock")});
    edit("bay/use.ts", "  return dock();",
         "  {\n    function dock() { return 3; }\n    dock();\n  }\n  return dock();");
    EXPECT_EQ(jump(spot("bay/use.ts", "dock();")), Places{spot("bay/use.ts", "dock() {")});
    EXPECT_EQ(jump(spot("bay/use.ts", "dock();", 1)), Places{spot("bay/a.ts", "dock")});
}

TEST_F(LspUnsavedEdges, ATypeIsBuiltOnWhatItSaysNow) {
    const auto check = [&](const std::string& use, const std::string& a, const std::string& b) {
        const Loc mine = spot(use, "Mine");
        const Loc base = spot(a, "Base");
        const Loc other = spot(b, "Other");
        EXPECT_EQ(types("supertypes", mine), Places{other}) << use;
        EXPECT_EQ(types("subtypes", base), Places{}) << use;
        EXPECT_EQ(types("subtypes", other), Places{mine}) << use;
        EXPECT_EQ(implementations(base), Places{}) << use;
        EXPECT_EQ(implementations(other), Places{mine}) << use;
    };
    edit("bay/use.ts", "extends Base", "extends Other");
    edit("bay/use.ts", "import", "import { Other } from './b';\nimport");
    check("bay/use.ts", "bay/a.ts", "bay/b.ts");
    edit("cove/use.py", "Mine(Base)", "Mine(Other)");
    edit("cove/use.py", "from", "from cove.b import Other\nfrom");
    check("cove/use.py", "cove/a.py", "cove/b.py");
    edit("quay/Mine.java", "extends Base", "extends Other");
    check("quay/Mine.java", "quay/Base.java", "quay/Other.java");
}

// A line that is moved, or a type that only the buffer has, changes nothing of the others.
TEST_F(LspUnsavedEdges, ATypeThatOnlyTheBufferHasIsBuiltOnOthersToo) {
    edit("bay/use.ts", "import", "// said\nimport");
    EXPECT_EQ(types("supertypes", spot("bay/use.ts", "Mine")), Places{spot("bay/a.ts", "Base")});
    edit("bay/use.ts", "export function run", "class Fresh extends Mine {}\nexport function run");
    EXPECT_EQ(types("supertypes", spot("bay/use.ts", "Fresh")), Places{spot("bay/use.ts", "Mine")});
    EXPECT_EQ(types("subtypes", spot("bay/use.ts", "Mine")), Places{spot("bay/use.ts", "Fresh")});
    EXPECT_EQ(types("subtypes", spot("bay/a.ts", "Base")), Places{spot("bay/use.ts", "Mine")});
}

TEST_F(LspUnsavedEdges, WhatIsCalledAnewIsACall) {
    edit("bay/use.ts", "import", "import { Other, tie } from './b';\nimport");
    edit("bay/use.ts", "other: any) {\n  return other;",
         "other: Other) {\n  tie();\n  return other.drop();");
    const Loc idle = spot("bay/use.ts", "idle");
    const Loc tie = spot("bay/b.ts", "tie");
    const Loc drop = spot("bay/b.ts", "drop");
    EXPECT_EQ(calls("outgoingCalls", idle), (Places{drop, tie}));
    EXPECT_EQ(calls("incomingCalls", tie), Places{idle});
    EXPECT_EQ(calls("incomingCalls", drop), Places{idle});
    EXPECT_EQ(called_on("bay/b.ts", std::get<1>(tie), std::get<2>(tie)),
              std::vector<std::uint32_t>{std::get<1>(spot("bay/use.ts", "tie();"))});
    EXPECT_EQ(calls("outgoingCalls", spot("bay/use.ts", "run")), Places{spot("bay/a.ts", "dock")})
        << "it stands as it did";
    edit("cove/use.py", "from", "from cove.b import tie as bind\nfrom");
    edit("cove/use.py", "def run", "def fresh():\n    return bind()\n\n\ndef run");
    const Loc fresh = spot("cove/use.py", "fresh");
    EXPECT_EQ(calls("incomingCalls", spot("cove/b.py", "tie")), Places{fresh}) << "by an alias";
    EXPECT_EQ(calls("outgoingCalls", fresh), Places{spot("cove/b.py", "tie")});
}

// Neither end of a call has to be in the index.
TEST_F(LspUnsavedEdges, AFunctionThatOnlyTheBufferHasCallsAndIsCalled) {
    edit("bay/use.ts", "  return dock();", "  fresh();\n  return dock();");
    edit("bay/use.ts", "export function idle",
         "function fresh() { dock(); }\nexport function idle");
    const Loc fresh = spot("bay/use.ts", "fresh() {");
    const Loc run = spot("bay/use.ts", "run");
    const Loc dock = spot("bay/a.ts", "dock");
    EXPECT_EQ(calls("outgoingCalls", run), (Places{dock, fresh}));
    EXPECT_EQ(calls("outgoingCalls", fresh), Places{dock});
    EXPECT_EQ(calls("incomingCalls", fresh), Places{run});
    EXPECT_EQ(calls("incomingCalls", dock), (Places{Loc{"bay/block.ts", 1, 16}, run, fresh}));
}

// `console` is no `Talk`. A name alone proves no call: the jump may offer what has it.
TEST_F(LspUnsavedEdges, WhatOnlyHasTheNameIsNotCalled) {
    edit("bay/use.ts", "  return other;", "  console.log(\"said\");\n  return other;");
    EXPECT_EQ(calls("outgoingCalls", spot("bay/use.ts", "idle")), Places{});
}

TEST_F(LspUnsavedEdges, ALinkGoesWhereTheImportSaysNow) {
    EXPECT_EQ(links("cove/use.py"), (Links{{0, "cove/a.py"}, {1, "cove/fast.pyi"}}))
        << "a stub, as the jump at the name goes there";
    EXPECT_EQ(links("bay/use.ts"), (Links{{0, "bay/a.ts"}}));
    edit("bay/use.ts", "import",
         "import { tie } from './b';\nimport { gone } from './gone';\nimport");
    EXPECT_EQ(links("bay/use.ts"), (Links{{0, "bay/b.ts"}, {2, "bay/a.ts"}}));
    edit("bay/use.ts", "'./a'", "'./till'");
    EXPECT_EQ(links("bay/use.ts"), (Links{{0, "bay/b.ts"}, {2, "bay/till.ts"}}));
    edit("cove/use.py", "cove.a", "cove.b");
    EXPECT_EQ(links("cove/use.py"), (Links{{0, "cove/b.py"}, {1, "cove/fast.pyi"}}));
}

TEST_F(LspUnsavedEdges, AValueHasTheMembersOfATypeThatIsImportedAnew) {
    edit("bay/two.ts", "till, door", "till, door, Gate");
    edit("bay/two.ts", "export function two",
         "export function three(g: Gate) {\n  g.moor();\n}\nexport function two");
    EXPECT_EQ(jump(spot("bay/two.ts", "moor")), Places{spot("bay/till.ts", "moor", 2)});
    edit("bay/two.ts", "g.moor();", "g.");
    EXPECT_TRUE(offered("bay/two.ts", "  g.").contains("moor"));
    edit("cove/use.py", "from", "from cove.b import Other\nfrom");
    edit("cove/use.py", "def run():\n", "def three(o: Other):\n    o.\n\n\ndef run():\n");
    EXPECT_TRUE(offered("cove/use.py", "    o.").contains("drop"));
}

// A saved file has no guess for such a name, and what the text proves is none.
TEST_F(LspUnsavedEdges, AMemberThatIsWrittenAnewInPythonHasADefinition) {
    edit("cove/use.py", "from", "from cove.b import Other\nfrom");
    edit("cove/use.py", "def run():\n",
         "def three(o: Other, any):\n    o.drop()\n    any.drop()\n\n\ndef run():\n");
    EXPECT_EQ(jump(spot("cove/use.py", "drop")), Places{spot("cove/b.py", "drop")});
    EXPECT_EQ(jump(spot("cove/use.py", "drop", 1)), Places{});
}

TEST_F(LspUnsavedEdges, AnInstanceHasTheMembersOfTheBaseItIsBuiltOnNow) {
    edit("bay/use.ts", "import", "import { Other } from './b';\nimport");
    edit("bay/use.ts", "other: any) {\n  return other;", "other: Mine) {\n  other.");
    auto labels = offered("bay/use.ts", "  other.");
    EXPECT_TRUE(labels.contains("ride") && !labels.contains("drop"));
    edit("bay/use.ts", "extends Base", "extends Other");
    labels = offered("bay/use.ts", "  other.");
    EXPECT_TRUE(labels.contains("drop") && !labels.contains("ride"));
}

// An item is found again by all that tells it from the others of its name, saved or not.
TEST_F(LspUnsavedEdges, AnOverloadHasItsOwnCallers) {
    const Loc one = spot("quay/Cart.java", "one");
    const Loc two = spot("quay/Cart.java", "two");
    EXPECT_EQ(calls("incomingCalls", spot("quay/Cart.java", "add")), Places{one});
    EXPECT_EQ(calls("incomingCalls", spot("quay/Cart.java", "add", 1)), Places{two});
}

// Kotlin calls Java's `isOpen()` by what reads it, in no function here: the file itself calls.
TEST_F(LspUnsavedEdges, AScriptGoesOnCallingWhatItReads) {
    const Loc open = spot("quay/Hatch.java", "isOpen");
    const Places before = calls("incomingCalls", open);
    ASSERT_EQ(before.size(), 1U);
    EXPECT_EQ(std::get<0>(before.front()), "quay/ashore.kts");
    edit("quay/ashore.kts", "other() = 1", "other() = 2");
    EXPECT_EQ(calls("incomingCalls", open), before);
}

// Swift's labels are part of what a method is called: the call passes as many as it did.
TEST_F(LspUnsavedEdges, ACallWithAnotherLabelIsOfAnotherMethod) {
    const Loc at = spot("dock/Cart.swift", "pick(at a");
    EXPECT_EQ(jump(spot("dock/Cart.swift", "pick(at: 1")), Places{at});
    EXPECT_EQ(calls("incomingCalls", at), Places{spot("dock/Cart.swift", "go")});
    edit("dock/Cart.swift", "pick(at: 1", "pick(to: 1");
    const Loc to = spot("dock/Cart.swift", "pick(to a");
    EXPECT_EQ(jump(spot("dock/Cart.swift", "pick(to: 1")), Places{to});
    EXPECT_EQ(calls("incomingCalls", at), Places{});
    EXPECT_EQ(calls("incomingCalls", to), Places{spot("dock/Cart.swift", "go")});
}

TEST_F(LspUnsavedEdges, AnItemIsOfItsOverloadWhereAnotherWasTypedAboveIt) {
    const std::string item = item_at(spot("quay/Cart.java", "add"));
    const auto called = [&] { return called_by(item); };
    edit("quay/Cart.java", "  void add(int a) {}",
         "  void add(long far) { two(); }\n  void add(int a) { one(); }");
    EXPECT_EQ(called(), std::vector<std::string>{"one"});
    // None has its parameters any more: the one at its place is it, with others.
    edit("quay/Cart.java", "  void add(long far) { two(); }\n  void add(int a)",
         "  void add(char a)");
    EXPECT_EQ(called(), std::vector<std::string>{"one"});
}

// Two that differ in nothing but the object that they are called on change places.
TEST_F(LspUnsavedEdges, AnItemIsOfItsOverloadByWhatItSaysOfTheObject) {
    const std::string first = item_at(spot("dock/till.cpp", "open"));
    const std::string second = item_at(spot("dock/till.cpp", "open", 1));
    edit("dock/till.cpp",
         "  int open(int a) & { return one(); }\n  int open(int a) && { return two(); }\n",
         "  int open(int a) && { return two(); }\n  int open(int a) & { return one(); }\n");
    EXPECT_EQ(called_by(first), std::vector<std::string>{"one"});
    EXPECT_EQ(called_by(second), std::vector<std::string>{"two"});
}

} // namespace
} // namespace ulsp::test
