// A file that an editor has and the disk has not, `:e new.ts`: it calls and is called, imports and
// is imported, and what it says of a value is as good as what an indexed file says.
#include "lsp_unsaved_fixture.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

class LspNeverSaved : public LspBuffers {
protected:
    void SetUp() override {
        show({{"bay/a.ts", "export function total(x: number) { return x; }\n"
                           "export class Till { run() { return 1; } }\n"},
              {"bay/b.ts", "export class Till { run() { return 2; } }\n"},
              {"cove/__init__.py", ""},
              {"cove/a.py", "class Till:\n    def run(self):\n        return 1\n\n\n"
                            "def dock():\n    return 1\n"},
              {"cove/b.py", "class Till:\n    def run(self):\n        return 2\n"}});
    }

    Places jump(const Loc& from) {
        const auto& [path, line, character] = from;
        return definition(path, line, character);
    }

    Places callers(const Loc& from) {
        const auto& [path, line, character] = from;
        return hierarchy_ends("incomingCalls", path, line, character);
    }

    /// What is offered behind the `kit.` of the `kit.m` at `from`.
    std::vector<std::string> offered(const Loc& from) {
        const auto& [path, line, character] = from;
        const Reply r = request("textDocument/completion", at(uri(path), line, character + 4));
        EXPECT_EQ(r.error(), 0) << r.message();
        std::vector<std::string> labels;
        if (r.error() == 0) {
            for (const auto& item : r.result().require("items").elements()) {
                labels.emplace_back(item.require("label").as_string());
            }
        }
        return labels;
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

    /// The places of `name` in the file, by which of them they are.
    Places places(const std::string& path, const std::string& name, const std::vector<int>& nths) {
        Places out;
        for (const int nth : nths) {
            out.push_back(spot(path, name, nth));
        }
        return out;
    }
};

using Links = std::vector<std::pair<std::uint32_t, std::string>>;

TEST_F(LspNeverSaved, ItCallsWhatAnIndexedFileHas) {
    create("bay/new.ts", "import { total } from './a';\n"
                         "export function late() { return total(2); }\ntotal(3);\n");
    EXPECT_EQ(callers(spot("bay/a.ts", "total")),
              (Places{{"bay/new.ts", 0, 0}, spot("bay/new.ts", "late")}));
}

TEST_F(LspNeverSaved, ItIsCalledByAnotherThatIsNotSavedEither) {
    create("bay/more.ts", "export function brisk() { return 1; }\n");
    create("bay/most.ts", "import { brisk } from './more';\n"
                          "export function deep() { return brisk(); }\n");
    EXPECT_EQ(jump(spot("bay/most.ts", "brisk", 1)), Places{spot("bay/more.ts", "brisk")});
    EXPECT_EQ(callers(spot("bay/more.ts", "brisk")), Places{spot("bay/most.ts", "deep")});
    EXPECT_EQ(renamed(spot("bay/more.ts", "brisk() {")), all_of("brisk"))
        << refusal(spot("bay/more.ts", "brisk"));
}

TEST_F(LspNeverSaved, ItsImportsAreLinks) {
    create("bay/more.ts", "export function brisk() { return 1; }\n");
    create("bay/new.ts", "import { total } from './a';\nimport { brisk } from './more';\n"
                         "import { gone } from './gone';\n");
    EXPECT_EQ(links("bay/new.ts"), (Links{{0, "bay/a.ts"}, {1, "bay/more.ts"}}));
    create("cove/new.py", "from cove.a import dock\nfrom . import b\n");
    EXPECT_EQ(links("cove/new.py"), (Links{{0, "cove/a.py"}, {1, "cove/b.py"}}));
}

// `static veer()` beside `veer()`: what the name is asked of says which.
TEST_F(LspNeverSaved, AStaticMethodIsNotTheOneOfTheInstances) {
    create("bay/new.ts", "export class Quay {\n  static veer() { return 1; }\n"
                         "  veer() { return 2; }\n  static one() { return this.veer(); }\n"
                         "  two() { return [1].map(() => this.veer()); }\n"
                         "  three(other: Quay) { return other.veer() + Quay.veer(); }\n}\n");
    const auto type = places("bay/new.ts", "veer", {0, 2, 5});
    const auto object = places("bay/new.ts", "veer", {1, 3, 4});
    for (const auto& from : type) {
        EXPECT_EQ(renamed(from), type) << refusal(from);
    }
    for (const auto& from : object) {
        EXPECT_EQ(renamed(from), object) << refusal(from);
    }
}

TEST_F(LspNeverSaved, AnOverloadHasTheCallsThatPassWhatItTakes) {
    create("quay/Cart.java", "package quay;\nclass Cart {\n  int add = 0;\n  void add(int a) {}\n"
                             "  void add(String b, int c) {}\n  void one() { add(1); }\n"
                             "  void two() { this.add(\"x\", this.add); }\n}\n");
    EXPECT_EQ(callers(spot("quay/Cart.java", "add(int")), Places{spot("quay/Cart.java", "one")});
    EXPECT_EQ(callers(spot("quay/Cart.java", "add(String")), Places{spot("quay/Cart.java", "two")});
    EXPECT_EQ(renamed(spot("quay/Cart.java", "add(int")), places("quay/Cart.java", "add", {1, 3}))
        << refusal(spot("quay/Cart.java", "add(int"));
}

// However it is laid out, `this::hold` is the method, and a field has its name.
TEST_F(LspNeverSaved, WhatStandsBehindTwoColonsIsTheMethodOfJava) {
    create("quay/Bay.java", "package quay;\nclass Bay {\n  int hold;\n  int hold() { return 1; }\n"
                            "  Run a() { return this::hold; }\n"
                            "  Run b() { return this:: hold; }\n"
                            "  Run c() { return this:: /* it */ hold; }\n"
                            "  int d() { return hold; }\n}\n");
    const auto method = places("quay/Bay.java", "hold", {1, 2, 3, 4});
    for (const auto& from : method) {
        EXPECT_EQ(jump(from), places("quay/Bay.java", "hold", {1}));
        EXPECT_EQ(renamed(from), method) << refusal(from);
    }
    EXPECT_EQ(jump(spot("quay/Bay.java", "hold", 5)), places("quay/Bay.java", "hold", {0}));
}

// `run(1)` is no call of the method, which takes nothing: the property holds what it calls.
TEST_F(LspNeverSaved, APropertyOfKotlinIsCalledWhereNoFunctionTakesWhatIsPassed) {
    create("dock/Crew.kt", "package dock\nclass Crew {\n  val run: (Int) -> Int = { it }\n"
                           "  fun run(): Int = 1\n  fun one() = run(1)\n  fun two() = run()\n}\n");
    EXPECT_EQ(jump(spot("dock/Crew.kt", "run", 2)), places("dock/Crew.kt", "run", {0}));
    EXPECT_EQ(jump(spot("dock/Crew.kt", "run", 3)), places("dock/Crew.kt", "run", {1}));
}

// Each takes one argument, and whether `1` is a `String` nobody works out in such a text.
TEST_F(LspNeverSaved, APropertyOfKotlinStaysBesideAFunctionThatTakesAsMany) {
    create("dock/Crew.kt", "package dock\nclass Crew {\n  val run: (Int) -> Int = { it }\n"
                           "  fun run(x: String): Int = 1\n  fun one() = run(1)\n}\n");
    EXPECT_EQ(jump(spot("dock/Crew.kt", "run", 2)), places("dock/Crew.kt", "run", {0, 1}));
    EXPECT_EQ(renamed(spot("dock/Crew.kt", "run", 1)), std::nullopt);
}

// PHP has a property and a method of one name side by side, and no way from the one to the other.
TEST_F(LspNeverSaved, APropertyOfPhpIsNoMethodOfItsName) {
    create("quay/till.php", "<?php\nclass Other {\n  public function map() { return 1; }\n}\n"
                            "function read(Other $other) { return $other->map; }\n"
                            "function call(Other $other) { return $other->map(); }\n");
    EXPECT_EQ(jump(spot("quay/till.php", "map", 1)), Places{});
    EXPECT_EQ(jump(spot("quay/till.php", "map", 2)), places("quay/till.php", "map", {0}));
    EXPECT_EQ(renamed(spot("quay/till.php", "map")), places("quay/till.php", "map", {0, 2}))
        << refusal(spot("quay/till.php", "map"));
    // The base has the property.
    create("quay/more.php", "<?php\nclass Base {\n  public $reef = 1;\n}\n"
                            "class Late extends Base {\n  public function reef() { return 1; }\n}\n"
                            "function read_it(Late $late) { return $late->reef; }\n");
    EXPECT_EQ(jump(spot("quay/more.php", "reef", 2)), places("quay/more.php", "reef", {0}));
}

// The module that `kit` is no index has: what it exports is offered all the same.
TEST_F(LspNeverSaved, AModuleHasWhatItExportsForAnotherThatIsNotSavedEither) {
    create("bay/kit.ts", "export function moor() { return 1; }\n");
    create("bay/new.ts", "import * as kit from './kit';\nexport const go = () => kit.m;\n");
    EXPECT_EQ(offered(spot("bay/new.ts", "kit.m")), std::vector<std::string>{"moor"});
}

// A module of ECMAScript keeps what it does not export. One of CommonJS says what it hands out in
// more ways than are read here.
TEST_F(LspNeverSaved, AModuleHasNothingThatItDoesNotExport) {
    create("bay/kit.ts", "export function moor() { return 1; }\nfunction heel() { return 2; }\n"
                         "function late() { return heel(); }\nexport { late };\n");
    create("bay/new.ts", "import * as kit from './kit';\nexport const go = () => kit.m;\n"
                         "export const no = () => kit.heel();\n"
                         "export const yes = () => kit.late();\n");
    EXPECT_EQ(offered(spot("bay/new.ts", "kit.m")), (std::vector<std::string>{"late", "moor"}));
    EXPECT_EQ(jump(spot("bay/new.ts", "heel")), Places{});
    EXPECT_EQ(jump(spot("bay/new.ts", "late")), Places{spot("bay/kit.ts", "late")});
    create("bay/old.js", "function trim() { return 1; }\nmodule.exports = { trim };\n");
    create("bay/new.js", "import * as kit from './old';\nconst go = () => kit.t;\n");
    EXPECT_EQ(offered(spot("bay/new.js", "kit.t")), std::vector<std::string>{"trim"});
}

// One that exports nothing is a module for what it takes. `module.exports` beside an `import` is
// what a compiler is given.
TEST_F(LspNeverSaved, AModuleThatOnlyTakesHandsOutNothing) {
    create("bay/kit.ts", "import { total } from './a';\nfunction heel() { return total(1); }\n");
    create("bay/new.ts", "import * as kit from './kit';\nexport const go = () => kit.m;\n");
    EXPECT_EQ(offered(spot("bay/new.ts", "kit.m")), std::vector<std::string>{});
    create("bay/old.js", "import { total } from './a';\nfunction trim() { return total(1); }\n"
                         "module.exports = { trim };\n");
    create("bay/new.js", "import * as kit from './old';\nconst go = () => kit.t;\n");
    EXPECT_EQ(offered(spot("bay/new.js", "kit.t")), std::vector<std::string>{"trim"});
}

// What `1` is nobody works out in a text that no index has.
TEST_F(LspNeverSaved, OfTwoOverloadsThatTakeAsManyNoneIsProven) {
    create("quay/Crate.java", "package quay;\nclass Crate {\n  void put(int a) {}\n"
                              "  void put(String b) {}\n  void one() { put(1); }\n}\n");
    EXPECT_EQ(jump(spot("quay/Crate.java", "put", 2)), places("quay/Crate.java", "put", {0, 1}));
    refused_for(spot("quay/Crate.java", "put"), "quay/Crate.java:5");
    refused_for(spot("quay/Crate.java", "put", 1), "quay/Crate.java:5");
}

// A parameter without a name is its type alone, of however many words that is.
TEST_F(LspNeverSaved, TwoFunctionsWhoseParametersHaveNoNameAreTwo) {
    create("hold/step.cpp", "void step(unsigned int) {}\nvoid step(unsigned long) {}\n");
    EXPECT_EQ(renamed(spot("hold/step.cpp", "step")), std::nullopt);
    EXPECT_EQ(renamed(spot("hold/step.cpp", "step", 1)), std::nullopt);
    create("hold/pace.cpp", "void pace(unsigned int);\nvoid pace(unsigned int n) {}\n");
    EXPECT_EQ(renamed(spot("hold/pace.cpp", "pace")).value_or(Places{}).size(), 2U)
        << refusal(spot("hold/pace.cpp", "pace"));
}

// Each of two that are built on the same two: by every way there are 2^24 of the last.
TEST_F(LspNeverSaved, ABaseIsLookedAtOnce) {
    constexpr int levels = 24;
    std::string text;
    for (int i = 0; i < levels; ++i) {
        const auto up = std::to_string(i + 1);
        for (const std::string side : {"A", "B"}) {
            text +=
                "interface " + side + std::to_string(i) + " extends A" + up + ", B" + up + " {}\n";
        }
    }
    text += "interface A24 { far(): number }\ninterface B24 {}\n"
            "export function go(a: A0) { return a.far(); }\n";
    create("bay/new.ts", text);
    EXPECT_EQ(renamed(spot("bay/new.ts", "far")), all_of("far"))
        << refusal(spot("bay/new.ts", "far"));
}

// The file imports a `Till` of its own accord, and means the other by `shop.Till`.
TEST_F(LspNeverSaved, ATypeOfAModuleIsNotTheOneThatIsImportedByItsName) {
    create("bay/new.ts", "import { Till } from './b';\nimport * as shop from './a';\n"
                         "export const till = new Till();\n"
                         "export function go(g: shop.Till) { return g.run(); }\n"
                         "export function own(g: Till) { return g.run(); }\n");
    EXPECT_EQ(jump(spot("bay/new.ts", "run")), Places{spot("bay/a.ts", "run")});
    EXPECT_EQ(jump(spot("bay/new.ts", "run", 1)), Places{spot("bay/b.ts", "run")});
    create("cove/new.py", "import cove.a as shop\nfrom cove.b import Till\n\n\n"
                          "def go(g: shop.Till):\n    return g.run()\n\n\n"
                          "def own(g: Till):\n    return g.run()\n");
    EXPECT_EQ(jump(spot("cove/new.py", "run")), Places{spot("cove/a.py", "run")});
    EXPECT_EQ(jump(spot("cove/new.py", "run", 1)), Places{spot("cove/b.py", "run")});
}

// `q: Till` is of what the module has by the name once it was read.
TEST_F(LspNeverSaved, AClassWhoseNameIsGivenAValueIsNotProven) {
    const std::string go = "\n\ndef go(q: Till):\n    return q.run()\n";
    const auto run = spot("cove/a.py", "run");
    create("cove/none.py",
           "try:\n    from cove.a import Till\nexcept ImportError:\n    Till = None\n" + go);
    create("cove/first.py", "Till = None\nfrom cove.a import Till\n" + go);
    create("cove/said.py", "from cove.a import Till\n\nTill: type\n" + go);
    const auto proven = (Places{run, spot("cove/first.py", "run"), spot("cove/none.py", "run"),
                                spot("cove/said.py", "run")});
    EXPECT_EQ(renamed(run), proven) << refusal(run);

    create("cove/own.py",
           "from far import wrap\n\n\nclass Till:\n    def run(self):\n        return 3\n\n\n"
           "Till = wrap(Till)\n" +
               go);
    refused_for(spot("cove/own.py", "run"), "cove/own.py:13");
    edit("cove/own.py", "Till = wrap(Till)\n", "");
    EXPECT_EQ(renamed(spot("cove/own.py", "run")).value_or(Places{}).size(), 2U);

    create("cove/two.py", "import cove.b\nfrom cove.a import Till\n\nTill = cove.b.Till\n" + go);
    refused_for(run, "cove/two.py:8");
    edit("cove/two.py", "Till = cove.b.Till", "");
    EXPECT_EQ(renamed(run).value_or(Places{}).size(), 5U) << refusal(run);
    create("cove/two.py",
           "import cove.b\nfrom cove.a import Till\n\nif cove.b:\n    Till = cove.b.Till\n" + go);
    refused_for(run, "cove/two.py:9");
}

// The scopes of Python know both names, as they know a variable.
TEST_F(LspNeverSaved, AClassAndItsMethodAreImplementedInItsOwnText) {
    const std::string body = "def run(self):\n        return 1\n";
    create("cove/new.py", "class Base:\n    " + body + "\n\nclass Child(Base):\n    " + body);
    for (const std::string name : {"Base", "run"}) {
        const auto below = spot("cove/new.py", name == "run" ? "run" : "Child", name == "run");
        EXPECT_EQ(implementations(spot("cove/new.py", name)), Places{below}) << name;
    }
    create("cove/inner.py", "def go():\n    class Inner:\n        pass\n\n"
                            "    class Late(Inner):\n        pass\n");
    EXPECT_EQ(implementations(spot("cove/inner.py", "Inner")),
              Places{spot("cove/inner.py", "Late")});
}

} // namespace
} // namespace ulsp::test
