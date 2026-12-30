// Which references of a name in one function are proven, where not all of them mean the same: the
// edge that one of them makes says it of none (resolve/proven_refs.hpp).
#include "one_save.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// `open@3 Till.open, open@4 ?`: each reference of `path` that no edge tells the meaning of, by
/// its 1-based line, with what it is proven to mean, and where that begins if `lines`.
std::string apart(const Files& files, const std::string& path, bool lines = false) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto& resolver = g.resolver();
    const auto& text = files.at(path);
    const auto facts = test::extract(test::detect(path, text)->id(), text);
    std::string out;
    std::string last;
    for (const auto& [ref, to] : resolver.proven_refs(resolver.find(path).value())) {
        std::string means = "?";
        if (to.file != resolve::kNoFile) {
            const auto& there = resolver.surface(to.file);
            means = to.def == extract::kNone
                        ? std::string(resolver.path(to.file))
                        : std::string(there.str(there.defs.qualified_name[to.def])) +
                              (lines ? ":" + std::to_string(there.defs.range[to.def].start_line + 1)
                                     : "");
        }
        auto row = std::string(facts.str(facts.refs.name[ref])) + "@" +
                   std::to_string(facts.refs.range[ref].start_line + 1) + " " + means;
        if (row != last) { // `{ path }` may be two, what is written and what is read
            out += (out.empty() ? "" : ", ") + row;
        }
        last = std::move(row);
    }
    return out;
}

const std::string kTill = "export class Till { open() { return 1; } }\n"
                          "export class Door { open() { return 2; } }\n"
                          "export interface Opts { depth: number }\n"
                          "export interface Row { path: string }\n"
                          "export function till(): Till { return new Till(); }\n"
                          "export function door(): Door { return new Door(); }\n"
                          "export function take(o: Opts) { return o; }\n"
                          "export function open() { return 3; }\n";

/// Those of a TypeScript function with `body`, whose first line is the third.
std::string in_function(const std::string& body) {
    return apart({{"till.ts", kTill},
                  {"use.ts", "import { till, door, take, Row, open as start } from './till';\n"
                             "import { other, expect } from 'lib';\nexport function go(rows: "
                             "Row[]) {" +
                                 body + "\n}\n"}},
                 "use.ts");
}

TEST(ProvenRefs, OneThatNothingIsKnownOfStandsBesideAProvenOne) {
    EXPECT_EQ(in_function("till().open();\n  other().open();"), "open@3 Till.open, open@4 ?");
    EXPECT_EQ(in_function("other().open();\n  till().open();"), "open@3 ?, open@4 Till.open");
    EXPECT_EQ(in_function("take({ depth: 1 });\n  expect({ depth: 2 });"),
              "depth@3 Opts.depth, depth@4 ?");
    EXPECT_EQ(in_function("return rows.reduce((acc: any[], { path }: Row) => {\n"
                          "    acc.push({ path });\n    return acc;\n  }, []);"),
              "path@3 Row.path, path@4 ?");
}

TEST(ProvenRefs, TwoThatAreProvenToMeanAnotherEach) {
    EXPECT_EQ(in_function("till().open();\n  door().open();"),
              "open@3 Till.open, open@4 Door.open");
    EXPECT_EQ(in_function("till().open();\n  door().open();\n  other().open();"),
              "open@3 Till.open, open@4 Door.open, open@5 ?");
}

// PHP's `B\Till` and `Till` in one function, two classes of the name.
TEST(ProvenRefs, APathBeforeANameIsNoOtherName) {
    EXPECT_EQ(apart({{"src/A/Till.php", "<?php\nnamespace App\\A;\nclass Till {}\n"},
                     {"src/B/Till.php", "<?php\nnamespace App\\B;\nclass Till {}\n"},
                     {"src/use.php", "<?php\nnamespace App;\nuse App\\A\\Till;\nuse App\\B;\n"
                                     "function i(B\\Till $t,\n  Till $u) {}\n"}},
                    "src/use.php"),
              "B\\Till@5 App\\B\\Till, Till@6 App\\A\\Till");
}

// The usual case, for which nothing is kept.
TEST(ProvenRefs, WhereAllMeanTheSameTheEdgeSaysIt) {
    EXPECT_EQ(in_function("till().open();\n  till().open();"), "");
    EXPECT_EQ(in_function("other().open();\n  other().open();"), "");
    EXPECT_EQ(in_function("till().open();\n  other().shut();"), "") << "another name";
    EXPECT_EQ(in_function("till().open();\n}\nexport function on() {\n  other().open();"), "")
        << "another function";
    EXPECT_EQ(in_function("start();\n  start();"), "");
}

// `start()` makes an edge to `open`, by which a rename of `open` comes here.
TEST(ProvenRefs, AnEdgeThatIsWrittenByAnotherNameSaysNothingOfThisOne) {
    EXPECT_EQ(in_function("start();\n  other().open();"), "open@4 ?");
    EXPECT_EQ(in_function("start();\n  till().open();"), "open@4 Till.open");
}

TEST(ProvenRefs, InOtherLanguages) {
    const std::string till = "class Till:\n    def open(self):\n        return 1\n\n\n"
                             "def till() -> Till:\n    return Till()\n";
    EXPECT_EQ(apart({{"tills.py", till},
                     {"use.py", "from lib import other\nfrom tills import till\n\n\ndef go():\n"
                                "    till().open()\n    other().open()\n"}},
                    "use.py"),
              "open@6 Till.open, open@7 ?");
    EXPECT_EQ(apart({{"shop/Till.java", "package shop;\npublic class Till {\n"
                                        "  public Till own() { return this; }\n"
                                        "  public void open() {}\n}\n"},
                     {"shop/Use.java", "package shop;\nimport lib.Other;\npublic class Use {\n"
                                       "  void go(Till till) {\n    till.own().open();\n"
                                       "    Other.get().open();\n  }\n}\n"}},
                    "shop/Use.java"),
              "open@5 Till.open, open@6 ?");
    EXPECT_EQ(apart({{"go.mod", "module shop\n\ngo 1.21\n"},
                     {"till.go", "package shop\n\ntype Till struct{}\n\nfunc (t *Till) Open() {}\n"
                                 "\nfunc NewTill() *Till { return &Till{} }\n"},
                     {"use.go", "package shop\n\nimport \"example.com/lib\"\n\nfunc run() {\n"
                                "\tNewTill().Open()\n\tlib.Other().Open()\n}\n"}},
                    "use.go"),
              "Open@6 Till.Open, Open@7 ?");
    EXPECT_EQ(apart({{"Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
                     {"src/lib.rs", "use lib::other;\npub struct Till;\nimpl Till {\n"
                                    "    pub fn open(&self) {}\n}\npub fn till() -> Till {\n"
                                    "    Till\n}\npub fn go() {\n    till().open();\n"
                                    "    other().open();\n}\n"}},
                    "src/lib.rs"),
              "open@10 Till::open, open@11 ?");
    EXPECT_EQ(apart({{"till.rb", "class Till\n  def shut\n  end\nend\n"},
                     {"use.rb", "def go(other)\n  Till.new.shut\n  other.make.shut\nend\n"}},
                    "use.rb"),
              "shut@2 Till::shut, shut@3 ?");
}

// Of an overloaded method: which of the two it is nobody says, and that it is one of them is known
// of the first call alone.
TEST(ProvenRefs, OneOfSeveral) {
    EXPECT_EQ(apart({{"shop/Till.java", "package shop;\npublic class Till {\n"
                                        "  public void size(int a) {}\n"
                                        "  public void size(String a) {}\n}\n"},
                     {"shop/Use.java", "package shop;\nimport lib.Other;\npublic class Use {\n"
                                       "  void go(Till till) {\n    till.size(Other.any());\n"
                                       "    Other.get().size(Other.any());\n  }\n}\n"}},
                    "shop/Use.java", true),
              "size@5 Till.size:3, size@5 Till.size:4, size@6 ?");
}

/// What `use.ts` calls is written after it, comes to be proven, and is another's again.
const std::vector<test::Save> kSaves{
    {"proven",
     {{"till.ts", kTill},
      {"use.ts", "import { till } from './till';\nimport { other } from './lib';\n"
                 "export function go() {\n  till().open();\n  other().open();\n}\n"},
      {"lib.ts", "export function other(): any { return 1; }\n"}},
     {{"lib.ts", "import { Till } from './till';\n"
                 "export function other(): Till { return new Till(); }\n"}}},
    {"proven_of_another",
     {{"till.ts", kTill},
      {"use.ts", "import { till } from './till';\nimport { other } from './lib';\n"
                 "export function go() {\n  till().open();\n  other().open();\n}\n"},
      {"lib.ts", "import { Till } from './till';\n"
                 "export function other(): Till { return new Till(); }\n"}},
     {{"lib.ts", "import { Door } from './till';\n"
                 "export function other(): Door { return new Door(); }\n"}}},
    {"no_longer_proven",
     {{"till.ts", kTill},
      {"use.ts", "import { till } from './till';\nimport { other } from './lib';\n"
                 "export function go() {\n  till().open();\n  other().open();\n}\n"},
      {"lib.ts", "import { Till } from './till';\n"
                 "export function other(): Till { return new Till(); }\n"}},
     {{"lib.ts", "export function other(): any { return 1; }\n"}}}};

TEST(ProvenRefs, AfterASaveAreWhatAFreshGraphSays) {
    for (const auto& save : kSaves) {
        for (const auto start : {test::Start::extracted, test::Start::restored}) {
            SCOPED_TRACE(save.name + (start == test::Start::restored ? ", restored" : ""));
            test::leaves_what_a_fresh_graph_says(save, start);
        }
    }
}

// The rows of till.ts are others then, and nobody looks up what use.ts means again.
TEST(ProvenRefs, FollowADefinitionThatTakesAnotherRow) {
    test::Project files{{"till.ts", kTill},
                        {"use.ts", "import { till, door } from './till';\nexport function go() {\n"
                                   "  till().open();\n  door().open();\n}\n"}};
    test::ExtractedFiles extracted;
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files, extracted);
    files["till.ts"] = "export class Purse { count = 1; }\n" + kTill;
    test::feed(g, "till.ts", files["till.ts"], extracted);
    EXPECT_EQ(g.settle().size(), 1U) << "use.ts is looked up again: this proves nothing";
    EXPECT_EQ(test::differs(g, files, {}, extracted), "");
}

// C#'s `[Audit]` is an `AuditAttribute`, and so is one of another namespace beside it.
TEST(ProvenRefs, AnAttributeStandsBesideAnotherOfItsWholeName) {
    const auto in_use = [](const std::string& use) {
        return apart({{"Shop.cs", "namespace Shop;\npublic class AuditAttribute { }\n"},
                      {"Web.cs", "namespace Web;\npublic class AuditAttribute { }\n"},
                      {"Use.cs", use}},
                     "Use.cs");
    };
    const auto makes = [](const std::string& made) {
        return "namespace Web;\nclass A {\n  [Audit]\n  object F() {\n    return new " + made +
               "();\n  }\n}\n";
    };
    EXPECT_EQ(in_use(makes("Shop.AuditAttribute")),
              "Audit@3 Web.AuditAttribute, AuditAttribute@5 Shop.AuditAttribute");
    EXPECT_EQ(in_use(makes("AuditAttribute")), "") << "both are the same one";
    EXPECT_EQ(in_use("using Trail = Shop.AuditAttribute;\nnamespace Web;\nclass A {\n"
                     "  [Trail]\n  [Audit]\n  void F() { }\n}\n"),
              "Audit@5 Web.AuditAttribute")
        << "nothing there is written AuditAttribute";
}

} // namespace
