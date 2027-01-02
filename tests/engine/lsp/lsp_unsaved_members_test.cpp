// Which of several functions of one name a place means, or goes with, while a part of it is typed
// and not saved: an overload, a static one, one of a `const` object, one of a trait that another
// file calls otherwise.
#include "lsp_unsaved_fixture.hpp"

#include <algorithm>
#include <string>

namespace ulsp::test {
namespace {

class LspUnsavedMembers : public LspBuffers {
protected:
    void SetUp() override {
        show({{"hold/keel.cpp", "int trim() { return 1; }\nint list() { return trim(); }\n"},
              {"hold/wide.hpp", "#pragma once\nint moor(long a);\n"},
              {"hold/exact.hpp", "#pragma once\nint moor(int a);\n"},
              {"hold/use.cpp", "#include \"wide.hpp\"\nint go() { return moor(1); }\n"},
              {"hold/own.cpp", "int heel(long a) { return 1; }\nint go() { return heel(1); }\n"},
              {"hold/heel.hpp", "#pragma once\nint heel(int a);\n"},
              {"hold/Keel.scala",
               "class Keel {\n  def trim(): Int = 1\n  def list(): Int = trim()\n}\n"},
              {"bay/base.ts", "export class Base {\n  veer() { return 1; }\n}\n"},
              {"bay/late.ts", "import { Base } from './base';\nexport class Late extends Base {\n"
                              "  static heel() { return 2; }\n}\n"},
              {"bay/pick.ts", "export function pick(a: string): string;\n"
                              "export function pick(a: number): number;\n"
                              "export function pick(a: any): any { return a; }\n"},
              {"bay/chosen.ts", "import { pick } from './pick';\npick(1);\n"},
              {"quay/Base.java", "package quay;\nclass Base {\n  static void moor() {}\n}\n"},
              {"quay/Late.java", "package quay;\nclass Late extends Base {\n}\n"},
              {"dock/base.hpp", "#pragma once\nstruct Base {\n  virtual void stow() const;\n};\n"},
              {"dock/late.hpp", "#pragma once\n#include \"base.hpp\"\nstruct Late : Base {\n};\n"},
              {"quay/Hoist.java", "package quay;\nclass Hoist {\n  void lift(int a) {}\n"
                                  "  void lift(int a, int b) {}\n}\n"},
              {"quay/Crew.java",
               "package quay;\nclass Crew {\n  void go(Hoist h) { h.lift(1); }\n}\n"},
              {"cove/tow.py", "def tow(rope):\n    return rope\n"},
              {"cove/use.py", "from cove.tow import tow\n\n\ndef go():\n    return tow(rope=1)\n"},
              {"rust/Cargo.toml", "[package]\nname = \"quay\"\nversion = \"0.1.0\"\n"},
              {"rust/src/lib.rs", "pub mod far;\npub mod facade;\npub mod store;\n"},
              {"rust/src/far.rs", "pub trait Load {\n    fn load(&self);\n}\n"},
              {"rust/src/facade.rs", "pub use crate::far::Load as Alias;\n"},
              {"rust/src/store.rs", "use crate::facade;\npub struct Store;\n"}});
    }

    Places jump(const Loc& from) {
        const auto& [path, line, character] = from;
        return definition(path, line, character);
    }

    Places implementations(const Loc& from) {
        const auto& [path, line, character] = from;
        const Reply r = request("textDocument/implementation", at(uri(path), line, character));
        EXPECT_EQ(r.error(), 0) << r.message();
        return locations(r);
    }

    /// A rename from there does not write `other`, whether it goes through or asks about it.
    void leaves(const Loc& from, const Loc& other) {
        const auto places = renamed(from).value_or(Places{});
        EXPECT_EQ(std::ranges::find(places, other), places.end());
    }
};

// C++ takes the one that fits best of all that it sees, and nobody has asked which that is since.
TEST_F(LspUnsavedMembers, ACallMayBeOfAnOverloadThatAnotherHeaderBrings) {
    const auto wide = spot("hold/wide.hpp", "moor");
    edit("hold/use.cpp", "int go", "#include <vector>\nint go");
    EXPECT_EQ(renamed(wide), (Places{spot("hold/use.cpp", "moor"), wide})) << refusal(wide);
    edit("hold/use.cpp", "<vector>", "\"exact.hpp\"");
    refused_for(wide, "hold/use.cpp:3");
    refused_for(spot("hold/exact.hpp", "moor"), "hold/use.cpp:3");
    const auto own = spot("hold/own.cpp", "heel");
    EXPECT_EQ(renamed(own), (Places{own, spot("hold/own.cpp", "heel", 1)})) << refusal(own);
    edit("hold/own.cpp", "int heel", "#include \"heel.hpp\"\nint heel");
    refused_for(spot("hold/own.cpp", "heel", 1), "hold/own.cpp:3"); // below the `#include`
}

// The one above has the place that the other had when the file was read.
TEST_F(LspUnsavedMembers, AnOverloadThatIsTypedAboveOneThatTakesNothing) {
    edit("hold/keel.cpp", "int trim()", "int trim(int by) { return by; }\nint trim()");
    edit("hold/Keel.scala", "  def trim()", "  def trim(by: Int): Int = by\n  def trim()");
    for (const std::string path : {"hold/keel.cpp", "hold/Keel.scala"}) {
        const auto own = spot(path, "trim", 1);
        const auto call = spot(path, "trim", 2);
        EXPECT_EQ(jump(call), Places{own}) << path;
        leaves(own, spot(path, "trim"));
        const auto why = refusal(own);
        EXPECT_EQ(why.find("may go with it"), std::string::npos) << why;
    }
}

// `lift(int)` is one of the two by now, and nobody tells which: a rename of neither may take what
// called that.
TEST_F(LspUnsavedMembers, AnOverloadOfOtherParametersIsNotTheOneThatWasTypedInItsPlace) {
    const auto call = spot("quay/Crew.java", "lift");
    edit("quay/Hoist.java", "lift(int a) {}", "lift(char a) {}\n  void lift(long a) {}");
    leaves(spot("quay/Hoist.java", "lift"), call);
    leaves(spot("quay/Hoist.java", "lift", 1), call);
    edit("quay/Hoist.java", "  void lift(char a) {}\n", "");
    const auto its = spot("quay/Hoist.java", "lift");
    EXPECT_EQ(renamed(its), (Places{call, its})) << refusal(its);
}

// Each of them by hand, and nobody who calls it: it is the function that it was.
TEST_F(LspUnsavedMembers, TheOverloadsOfAFunctionThatAllGotAnotherName) {
    for (int i = 0; i < 3; ++i) {
        edit("bay/pick.ts", "function pick", "function choose");
    }
    for (int i = 0; i < 3; ++i) {
        const auto found = references(spot("bay/pick.ts", "choose", i));
        for (const int use : {0, 2}) { // `./pick` is a file
            const auto place = spot("bay/chosen.ts", "pick", use);
            EXPECT_NE(std::ranges::find(found, place), found.end()) << i << " " << use;
        }
        // It says `pick` there: no edit of `choose` is one of it.
        const auto why = refusal(spot("bay/pick.ts", "choose", i));
        EXPECT_NE(why.find("bay/chosen.ts"), std::string::npos) << i << " " << why;
    }
}

// An object has none of the static functions of its class.
TEST_F(LspUnsavedMembers, AStaticMethodIsNotTheOneThatAnObjectHasOfTheBase) {
    edit("bay/late.ts", "  static heel() { return 2; }\n}\n",
         "  static heel() { return 2; }\n  static veer() { return 3; }\n}\n"
         "export const of = (it: Late) => it.veer() + Late.veer();\n");
    const auto base = spot("bay/base.ts", "veer");
    const auto own = spot("bay/late.ts", "veer");
    const auto on_an_object = spot("bay/late.ts", "veer", 1);
    const auto on_the_class = spot("bay/late.ts", "veer", 2);
    EXPECT_EQ(jump(on_an_object), Places{base});
    EXPECT_EQ(jump(on_the_class), Places{own});
    EXPECT_EQ(renamed(own), (Places{own, on_the_class})) << refusal(own);
}

// `static void moor()` in both: which one runs says the class that it is called on.
TEST_F(LspUnsavedMembers, AStaticMethodOfJavaImplementsNothing) {
    edit("quay/Late.java", "{\n}", "{\n  static void moor() {}\n}");
    EXPECT_EQ(implementations(spot("quay/Base.java", "moor")), Places{});
    leaves(spot("quay/Base.java", "moor"), spot("quay/Late.java", "moor"));
    leaves(spot("quay/Late.java", "moor"), spot("quay/Base.java", "moor"));
}

TEST_F(LspUnsavedMembers, AMethodOfAnObjectThatIsNotConstIsAnother) {
    const auto base = spot("dock/base.hpp", "stow");
    edit("dock/late.hpp", "{\n}", "{\n  void stow();\n}");
    EXPECT_EQ(implementations(base), Places{});
    leaves(base, spot("dock/late.hpp", "stow"));
    edit("dock/late.hpp", "stow();", "stow() const override;");
    EXPECT_EQ(implementations(base), Places{spot("dock/late.hpp", "stow")});
    EXPECT_EQ(renamed(base), (Places{base, spot("dock/late.hpp", "stow")})) << refusal(base);
}

// The call is what it was, wherever it stands by now.
TEST_F(LspUnsavedMembers, ALabelBindsWhatItDidInACallThatStandsAsItDid) {
    edit("cove/use.py", "from", "# said\nfrom");
    EXPECT_EQ(jump(spot("cove/use.py", "rope")), Places{spot("cove/tow.py", "rope")});
    edit("cove/use.py", "tow(rope", "tow(line");
    EXPECT_EQ(jump(spot("cove/use.py", "line")), Places{});
}

// The function is the same below a comment, and what its callers name is where it stands by now.
TEST_F(LspUnsavedMembers, ALabelBindsAParameterWhoseFileWasEdited) {
    edit("cove/tow.py", "def tow", "# said\ndef tow");
    const auto rope = spot("cove/tow.py", "rope");
    const auto label = spot("cove/use.py", "rope");
    EXPECT_EQ(jump(label), Places{rope});
    EXPECT_EQ(references(rope), (Places{rope, spot("cove/tow.py", "rope", 1), label}));
    EXPECT_EQ(references(label), references(rope));
    edit("cove/use.py", "from", "# said\nfrom");
    const auto moved = spot("cove/use.py", "rope");
    EXPECT_EQ(jump(moved), Places{rope});
    EXPECT_EQ(references(rope), (Places{rope, spot("cove/tow.py", "rope", 1), moved}));
    edit("cove/tow.py", "(rope)", "(rope, /)"); // by its place alone
    EXPECT_EQ(jump(moved), Places{});
    EXPECT_EQ(references(rope), (Places{rope, spot("cove/tow.py", "rope", 1)}));
    edit("cove/tow.py", "(rope, /)", "(line)");
    EXPECT_EQ(jump(moved), Places{});
}

// Another file hands the trait on by a name that says nothing of it.
TEST_F(LspUnsavedMembers, AnImplOfATraitByTheNameThatAnotherFileGivesIt) {
    edit("rust/src/store.rs", "pub struct Store;\n",
         "pub struct Store;\nimpl facade::Alias for Store {\n    fn load(&self) {}\n}\n");
    const auto trait = spot("rust/src/far.rs", "load");
    const auto own = spot("rust/src/store.rs", "load");
    EXPECT_EQ(implementations(trait), Places{own});
    for (const auto& from : {trait, own}) {
        EXPECT_EQ(renamed(from), (Places{trait, own})) << refusal(from);
    }
}

/// Two methods of one name, of which one was typed, or deleted, and not saved.
class LspUnsavedNamesakes : public LspBuffers {
protected:
    void SetUp() override {
        show({{"quay/Till.java",
               "package quay;\nclass Till {\n  void open(int a) {}\n  void own() { open(2); }\n"
               "  void me() { this.open(3); }\n  void loose(Object o) { o.open(1); }\n"
               "  void both(Object o) { o.open(4); open(5); }\n}\n"},
              {"quay/Till.swift",
               "class Till {\n  func open(_ a: Int) {}\n  func own() { open(2) }\n"
               "  func me() { self.open(3) }\n  func loose(o: Any) { o.open(1) }\n"
               "  func both(o: Any) { o.open(4); open(5) }\n}\n"},
              {"bay/till.ts", "export class Till {\n  open(a: number) { return a; }\n}\n"},
              {"bay/use.ts", "import { Till } from './till';\n"
                             "export function sure(t: Till) { return t.open(1); }\n"},
              {"bay/gate.ts", "export class Gate {\n  static shut(a: number) { return a; }\n"
                              "  shut(a: number) { return a; }\n}\n"},
              {"bay/pass.ts", "import { Gate } from './gate';\nexport function pass(g: Gate) {\n"
                              "  return g.shut(1) + Gate.shut(2);\n}\n"},
              {"lib/till.rb", "class Till\n  def tow(a)\n    a\n  end\nend\n"},
              {"lib/use.rb", "require_relative 'till'\n\ndef sure\n  till = Till.new\n"
                             "  till.tow(1)\nend\n"}});
    }

    Places callers(const Loc& from) {
        const auto& [path, line, character] = from;
        return hierarchy_ends("incomingCalls", path, line, character);
    }
};

// Which of the two `open(2)` calls by now nobody has looked at: it may be the one it was.
TEST_F(LspUnsavedNamesakes, AMethodKeepsItsCallersWhenAnOverloadIsTyped) {
    struct Case {
        std::string path;
        std::string line;
        std::vector<std::string> typed;
    };

    for (const auto& [path, line, typed] :
         {Case{"quay/Till.java",
               "  void open(int a) {}\n",
               {"  void open(String s) {}\n", "  void open(String s, int b) {}\n"}},
          Case{"quay/Till.swift",
               "  func open(_ a: Int) {}\n",
               {"  func open(_ s: String) {}\n", "  func open(_ s: String, _ b: Int) {}\n"}}}) {
        const auto expect = [&, file = path] {
            auto own = Places{spot(file, "own"), spot(file, "me()"), spot(file, "both")};
            std::ranges::sort(own);
            return own;
        };
        EXPECT_EQ(callers(spot(path, "open")), expect()) << path;
        for (const auto& each : typed) {
            edit(path, line, line + each);
            EXPECT_EQ(callers(spot(path, "open")), expect()) << each;
            edit(path, line + each, line);
        }
    }
}

// A rename of the one wrote the uses of the other, which are in files that nobody edited.
TEST_F(LspUnsavedNamesakes, AStaticMethodHasNothingOfTheOneOfTheInstances) {
    edit("bay/till.ts", "  open", "  static open(a: string) { return a; }\n  open");
    edit("lib/till.rb", "  def tow", "  def self.tow(a)\n    a\n  end\n\n  def tow");

    struct Case {
        Loc typed;
        Loc own;
        Loc use;
        Loc caller;
    };

    for (const auto& [typed, own, use, caller] :
         {Case{spot("bay/till.ts", "open"), spot("bay/till.ts", "open", 1),
               spot("bay/use.ts", "open"), spot("bay/use.ts", "sure")},
          Case{spot("lib/till.rb", "tow"), spot("lib/till.rb", "tow", 1), spot("lib/use.rb", "tow"),
               spot("lib/use.rb", "sure")}}) {
        EXPECT_EQ(renamed(own), (Places{own, use})) << refusal(own);
        EXPECT_EQ(callers(own), Places{caller});
        EXPECT_EQ(renamed(typed), Places{typed}) << refusal(typed);
        EXPECT_EQ(callers(typed), Places{});
    }
}

// `Gate.shut(2)` is of nobody then, and as good as meant: no rename goes past it (LspInSight). Each
// of the two is proven to mean what is there, and nothing else.
TEST_F(LspUnsavedNamesakes, AMethodHasNoProofOfAStaticOneThatWasDeleted) {
    const auto of_object = spot("bay/pass.ts", "shut");
    const auto of_class = spot("bay/pass.ts", "shut", 1);
    const auto means = [&](const Loc& use) {
        const auto& [path, line, character] = use;
        return definition(path, line, character);
    };
    edit("bay/gate.ts", "  static shut(a: number) { return a; }\n", "");
    const auto own = spot("bay/gate.ts", "shut");
    EXPECT_EQ(means(of_object), Places{own});
    EXPECT_EQ(means(of_class), Places{});
    EXPECT_EQ(references(own), (Places{own, of_object, of_class}));
    EXPECT_NE(refusal(own).find("bay/pass.ts:3"), std::string::npos) << refusal(own);
    edit("bay/gate.ts", "  shut", "  static shut"); // the other one again, or this one made so
    EXPECT_EQ(means(of_object), Places{});
    EXPECT_EQ(means(of_class), Places{spot("bay/gate.ts", "shut")});
}

} // namespace
} // namespace ulsp::test
