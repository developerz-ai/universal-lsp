// What an import statement says of a name: which file it takes it from, through the packages that
// hand it on. A file that uses one symbol may import another of its name, and a rename of the
// first wrote that statement as proven.
#include "engine/index/callers.hpp"
#include "name_uses_fixture.hpp"

#include <set>
#include <string>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

class NameImports : public NameUses {
protected:
    /// The listed sites of it, with a `?` where they are not proven.
    Lines sites(const std::string& spec) const {
        Lines out;
        for (const auto& s : indexer::settled_sites(*snap_, node(spec), {.root = repo()})) {
            out.insert(at(s.file, s.line) + (s.certain ? "" : "?"));
        }
        return out;
    }

    void load_stars() {
        load({{"shop/__init__.py",
               "from .tills import *\nfrom .deep import *\n\n__all__ = [\"mint\"]\n"},
              {"shop/tills.py", "def mint():\n    pass\n\n\ndef _low():\n    pass\n"},
              {"shop/deep/__init__.py", "from .er import *\nfrom shop import *\n"},
              {"shop/deep/er.py", "def far():\n    pass\n"},
              {"other.py", "def mint():\n    pass\n\n\ndef far():\n    pass\n\n\n"
                           "def _low():\n    pass\n"},
              {"use.py", "from shop import mint\nfrom shop import far as away\n"
                         "from shop import _low\n"},
              {"besides.py", "from other import mint\n"}});
    }
};

TEST_F(NameImports, AStarOfAPackageHandsOnWhatItsModulesHave) {
    load_stars();
    EXPECT_EQ(taken("shop/tills.py:mint"), (Lines{"shop/__init__.py:4", "use.py:1"}));
    EXPECT_EQ(taken("shop/deep/er.py:far"), Lines{"use.py:2"}) << "a star of a star";
    EXPECT_EQ(unexplained("shop/tills.py:mint"), Lines{});
    EXPECT_EQ(unexplained("shop/deep/er.py:far"), Lines{});
}

TEST_F(NameImports, WhatAPackageHandsOnIsNoUseOfItsNamesake) {
    load_stars();
    EXPECT_EQ(taken("other.py:mint"), Lines{"besides.py:1"});
    EXPECT_EQ(unexplained("other.py:mint"), Lines{});
    EXPECT_EQ(unexplained("other.py:far"), Lines{});
}

// Python gives it for an `__all__` alone, and tills.py has none.
TEST_F(NameImports, AStarDoesNotSayThatItHandsOnALowName) {
    load_stars();
    EXPECT_EQ(unexplained("shop/tills.py:_low"), Lines{"use.py:3"});
}

TEST_F(NameImports, OfTwoStarsThatHaveItTheLastIsMeant) {
    load({{"two/__init__.py", "from .a import *\nfrom .b import *\n"},
          {"two/a.py", "def both():\n    pass\n"},
          {"two/b.py", "def both():\n    pass\n"},
          {"use.py", "from two import both\n"}});
    EXPECT_EQ(told("two/a.py:both"), Lines{});
    EXPECT_EQ(taken("two/b.py:both"), Lines{"use.py:1"});
}

// `from pkg import run` was a proven use of the package's own, which its last statement hides.
TEST_F(NameImports, AStarBelowADefinitionMayBindTheNameAgain) {
    const std::string run = "def run():\n    pass\n\n\n";
    const auto unproven = [&](const std::string& init, const std::string& spec) {
        load({{"pkg/__init__.py", init},
              {"pkg/impl.py", run},
              {"pkg/other.py", run},
              {"pkg/bare.py", "LIMIT = 3\n"},
              {"pkg/thin.py", "from lib import *\n"},
              {"pkg/given.py", "from lib import run\n"},
              {"use.py", "from pkg import run as start\n"}});
        return unexplained(spec).contains("use.py:1");
    };
    const std::string own = "pkg/__init__.py:run";
    const std::string impl = "pkg/impl.py:run";
    EXPECT_FALSE(unproven(run + "from .impl import *\n", impl));
    EXPECT_TRUE(taken(impl).contains("use.py:1"));
    EXPECT_FALSE(taken(own).contains("use.py:1"));
    EXPECT_TRUE(unproven(run + "from .thin import *\n", own));
    EXPECT_FALSE(unproven(run + "from .bare import *\n", own));
    EXPECT_FALSE(unproven("from .impl import *\n\n\n" + run, own));
    // A library's, below what is ours and above it.
    EXPECT_TRUE(unproven(run + "from lib import *\n", own));
    EXPECT_TRUE(unproven("from .impl import *\nfrom lib import *\n", impl));
    EXPECT_TRUE(unproven("from .impl import run\nfrom lib import *\n", impl));
    EXPECT_FALSE(unproven("from lib import *\nfrom .impl import *\n", impl));
    EXPECT_FALSE(unproven("from lib import *\nfrom .impl import run\n", impl));
    // One by name, another by the star below it.
    EXPECT_FALSE(unproven("from .other import run\nfrom .impl import *\n", impl));
    EXPECT_TRUE(taken(impl).contains("use.py:1"));
    EXPECT_FALSE(taken("pkg/other.py:run").contains("use.py:1"));
    // The star of a file that has the library's by name.
    EXPECT_TRUE(unproven("from .impl import *\nfrom .given import *\n", impl));
    EXPECT_FALSE(taken(impl).contains("use.py:1"));
    EXPECT_FALSE(unproven("from .given import *\nfrom .impl import *\n", impl));
    // And what the library is asked for by name, above and below it.
    EXPECT_TRUE(unproven("from .impl import *\nfrom lib import run\n", impl));
    EXPECT_FALSE(taken(impl).contains("use.py:1"));
    EXPECT_FALSE(unproven("from lib import run\nfrom .impl import *\n", impl));
}

// The code that uses the name below, beside the import that takes it.
TEST_F(NameImports, AUseOfANameThatALibraryMayBindAgainIsNotProven) {
    const std::string run = "def run():\n    pass\n\n\n";
    load({{"pkg/__init__.py", run + "from lib import *\n"},
          {"own.py", run + "run()\nfrom lib import *\nrun()\n"},
          {"sure.py", "from lib import *\n\n\n" + run + "run()\n"},
          {"use.py", "from pkg import run\n\nrun()\n"},
          {"late.py", "from sure import run\nfrom lib import *\n\nrun()\n"},
          {"near.py", "from sure import run\n\nrun()\n"}});
    EXPECT_EQ(sites("pkg/__init__.py:run"), (Lines{"use.py:1?", "use.py:3?"}));
    EXPECT_EQ(sites("own.py:run"), (Lines{"own.py:5", "own.py:7?"}));
    const auto found = sites("sure.py:run");
    for (const auto* line : {"sure.py:8", "near.py:1", "near.py:3", "late.py:4?"}) {
        EXPECT_TRUE(found.contains(line)) << line;
    }
}

// `from shop import models, views`: what `models` is the package says, and not views.py.
TEST_F(NameImports, TheOtherNamesOfAStatementSayNothingOfOne) {
    const std::string till = "class Till:\n    pass\n";
    load({{"shop/__init__.py", ""},
          {"shop/models.py", till},
          {"shop/views.py", "from accounts import models\n"},
          {"accounts/__init__.py", ""},
          {"accounts/models.py", till},
          {"use.py", "from shop import models, views\n\nmodels.Till()\n"}});
    EXPECT_EQ(sites("shop/models.py:Till"), Lines{"use.py:3"});
    EXPECT_EQ(sites("accounts/models.py:Till"), Lines{});
}

// Up to 3.13 Python looks an annotation up where it stands, from 3.14 on once the module is there:
// a rename of the class below wrote `till: Drawer`, which 3.13 has no name for there. A base and a
// call are looked up where they stand by both.
TEST_F(NameImports, AnAnnotationThatTwoPythonsReadApartIsOpen) {
    const std::string till = "class Till:\n    pass\n";
    load({{"kit.py", till},
          {"use.py", "from kit import Till\n\n\ndef line(till: Till):\n    return till\n\n\n"
                     "class Drawer(Till):\n    pass\n\n\n" +
                         till}});
    EXPECT_EQ(sites("use.py:Till"), Lines{"use.py:4?"});
    const auto kit = sites("kit.py:Till");
    EXPECT_TRUE(kit.contains("use.py:1"));
    EXPECT_TRUE(kit.contains("use.py:8"));
    EXPECT_FALSE(kit.contains("use.py:4"));
    EXPECT_TRUE(found("kit.py:Till").contains("use.py:4")) << "asked about in a rename of either";
}

// `m` is `a` above and `b` below, `Till` a class of `a` and then one of the file.
TEST_F(NameImports, SoIsOneBehindANameThatIsBoundTwice) {
    const std::string till = "class Till:\n    class Kind:\n        pass\n";
    const auto open = [&](const std::string& spec, const std::string& place) {
        const auto its = sites(spec);
        EXPECT_FALSE(its.contains(place)) << spec << " is proven at " << place;
        EXPECT_TRUE(its.contains(place + "?") || found(spec).contains(place)) << spec << place;
    };
    load(
        {{"a.py", till},
         {"b.py", till},
         {"use.py", "import a as m\n\n\ndef one(x: m.Till):\n    return 1\n\n\n"
                    "def two(x: m.Till | None):\n    return m.Till()\n\n\nimport b as m\n"},
         {"part.py", "from a import Till\n\n\ndef one(x: Till.Kind):\n    return 1\n\n\n" + till}});
    for (const std::string spec : {"a.py:Till", "b.py:Till"}) {
        open(spec, "use.py:4");
        open(spec, "use.py:8");
    }
    open("a.py:Till.Kind", "part.py:4");
    open("part.py:Till.Kind", "part.py:4");
    EXPECT_TRUE(sites("b.py:Till").contains("use.py:9")) << "a function runs with all of it there";
}

TEST_F(NameImports, AnAnnotationMeansWhatTheModuleHasInTheEndWhereItSaysSo) {
    const auto told = [&](const std::string& head, const std::string& type) {
        load({{"kit.py", "class Till:\n    pass\n"},
              {"use.py", head + "from kit import Till\n\n\ndef line(till: " + type +
                             "):\n    return till\n\n\nclass Till:\n    pass\n"}});
        return sites("use.py:Till");
    };
    EXPECT_EQ(told("from __future__ import annotations\n", "Till"), Lines{"use.py:5"});
    EXPECT_EQ(told("from __future__ import (\n    annotations,\n)\n", "Till"), Lines{"use.py:7"});
    EXPECT_EQ(told("", "\"Till\""), Lines{"use.py:4"});
    EXPECT_EQ(told("from __future__ import division\n", "Till"), Lines{"use.py:5?"});
}

// `f()` is what the star binds. It proved the statement above the star, so a rename of a.py's `f`
// wrote `from b import g` and left the call.
TEST_F(NameImports, AStarBelowAnImportByNameTakesItsPlace) {
    const std::string f = "def f():\n    pass\n";
    load({{"a.py", f},
          {"b.py", f},
          {"use.py", "from b import f\nfrom a import *\n\nf()\n"},
          {"later.py", "from b import f\nfrom a import *\n\n\ndef one():\n    f()\n"},
          {"outer.py", "from lib import f\nfrom a import *\n\nf()\n"},
          {"above.py", "from a import *\nfrom b import f\n\nf()\n"}});
    EXPECT_EQ(sites("a.py:f"), (Lines{"later.py:6", "outer.py:4", "use.py:4"}));
    EXPECT_EQ(sites("b.py:f"), (Lines{"above.py:2", "above.py:4"}));
    EXPECT_EQ(taken("b.py:f"), (Lines{"later.py:1", "use.py:1"}));
}

// `open` is there what the file calls `low`.
TEST_F(NameImports, ACommentBeforeAnAliasIsNoneOfTheStatement) {
    load({{"a.py", "def open():\n    pass\n\n\ndef low():\n    pass\n"},
          {"use.py", "from a import (\n    open as start,\n    low as  # it opens\n    open,\n)\n\n"
                     "start()\nopen()\n"}});
    EXPECT_FALSE(sites("a.py:open").contains("use.py:4"));
    EXPECT_FALSE(taken("a.py:open").contains("use.py:4"));
}

// Which of the two runs the file does not say, and what a function of it imports it has not.
TEST_F(NameImports, OfTwoImportsOfOneNameNeitherIsProven) {
    load({{"bank/__init__.py", "try:\n    from .fast import run\nexcept ImportError:\n"
                               "    from .slow import run\n\n\ndef load():\n"
                               "    from .fast import walk\n    return walk\n"},
          {"bank/fast.py", "def run():\n    pass\n\n\ndef walk():\n    pass\n"},
          {"bank/slow.py", "def run():\n    pass\n"},
          {"use.py", "from bank import run\nfrom bank import walk\n"}});
    EXPECT_EQ(unexplained("bank/fast.py:run"), Lines{"use.py:1"});
    EXPECT_EQ(unexplained("bank/slow.py:run"), Lines{"use.py:1"});
    EXPECT_EQ(unexplained("bank/fast.py:walk"), Lines{"use.py:2"});
}

TEST_F(NameImports, AFileThatUsesOneMayImportAnother) {
    load({{"a.py", "class Till:\n    pass\n"},
          {"b.py", "class Till:\n    pass\n"},
          {"hand/__init__.py", "from b import Till\n"},
          {"near.py", "import a\nfrom b import Till\n\n\ndef one():\n    a.Till()\n\n\n"
                      "def other():\n    Till()\n"},
          {"far.py", "import a\nfrom hand import Till\n\n\ndef one():\n    a.Till()\n\n\n"
                     "def other():\n    Till()\n"}});
    EXPECT_EQ(sites("a.py:Till"), (Lines{"far.py:6", "near.py:6"}));
    EXPECT_EQ(sites("b.py:Till"), (Lines{"far.py:2", "far.py:10", "near.py:2", "near.py:10"}));
}

TEST_F(NameImports, AFileOfAnotherLanguageMayToo) {
    load({{"src/a.ts", "export class Purse {}\n"},
          {"src/b.ts", "export class Purse {}\n"},
          {"src/hand.ts", "export * from './b';\n"},
          {"src/use.ts", "import * as a from './a';\nimport { Purse } from './hand';\n"
                         "export function one() {\n  return new a.Purse();\n}\n"
                         "export function other() {\n  return new Purse();\n}\n"},
          {"lib.rs", "mod ra;\nmod rb;\nmod ruse;\n"},
          {"ra.rs", "pub struct Coin;\n"},
          {"rb.rs", "pub struct Coin;\n"},
          {"ruse.rs", "use crate::ra;\nuse crate::rb::Coin;\n\npub fn one() -> ra::Coin {\n"
                      "    ra::Coin\n}\n\npub fn other() -> Coin {\n    Coin\n}\n"}});
    EXPECT_EQ(sites("src/a.ts:Purse"), Lines{"src/use.ts:4"});
    EXPECT_EQ(sites("src/b.ts:Purse"), (Lines{"src/use.ts:2", "src/use.ts:7"}));
    EXPECT_EQ(sites("ra.rs:Coin"), (Lines{"ruse.rs:4", "ruse.rs:5"}));
    EXPECT_EQ(sites("rb.rs:Coin"), (Lines{"ruse.rs:2", "ruse.rs:8", "ruse.rs:9"}));
}

// By its last name alone each `mod` was both, and a rename of the one `f` wrote the import of the
// other: `import { g } from './b/mod'`.
TEST_F(NameImports, OfTwoFilesOfOneNameAStatementNamesTheOneItSays) {
    const auto use = [](const std::string& a, const std::string& b) {
        return "import * as other from '" + a + "';\nimport { f } from '" + b +
               "';\nexport const one = () => other.f();\nexport const two = () => f();\n";
    };
    load(
        {{"tsconfig.json", R"({"compilerOptions": {"paths": {"@one/*": ["./a/*"], "@b/*": ["./a/*"],
                                                               "@two/*": ["./b/*"]}}})"},
         {"a/mod.ts", "export function f() {}\n"},
         {"b/mod.ts", "export function f() {}\n"},
         {"use.ts", use("./a/mod", "./b/mod")},
         {"b/near.ts", use("../a/mod", "./mod")},
         {"mapped.ts", use("@one/mod", "@two/mod")},
         {"crossed.ts", use("./b/mod", "@b/mod")}});
    EXPECT_EQ(sites("a/mod.ts:f"),
              (Lines{"b/near.ts:3", "crossed.ts:2", "crossed.ts:4", "mapped.ts:3", "use.ts:3"}));
    EXPECT_EQ(sites("b/mod.ts:f"), (Lines{"b/near.ts:2", "b/near.ts:4", "crossed.ts:3",
                                          "mapped.ts:2", "mapped.ts:4", "use.ts:2", "use.ts:4"}));
}

TEST_F(NameImports, OfTwoModulesOfOneNameToo) {
    const std::string python = "def f():\n    pass\n";
    const std::string rust = "pub fn f() {}\n";
    load(
        {{"p/__init__.py", ""},
         {"p/a/__init__.py", ""},
         {"p/a/mod.py", python},
         {"p/b/__init__.py", ""},
         {"p/b/mod.py", python},
         {"p/near.py", "from .a import mod\nfrom .b.mod import f\n\n\ndef one():\n    mod.f()\n\n\n"
                       "def two():\n    f()\n"},
         {"far.py", "import p.a.mod\nfrom p.b.mod import f\n\n\ndef one():\n    p.a.mod.f()\n\n\n"
                    "def two():\n    f()\n"},
         {"lib.rs", "mod a;\nmod b;\nmod user;\n"},
         {"a/mod.rs", "pub mod shop;\n"},
         {"a/shop.rs", rust},
         {"b/mod.rs", "pub mod shop;\n"},
         {"b/shop.rs", rust},
         {"user.rs", "use crate::a::shop;\nuse crate::b::{shop::f};\n\npub fn one() {\n"
                     "    shop::f()\n}\n\npub fn two() {\n    f()\n}\n"}});
    EXPECT_EQ(sites("p/a/mod.py:f"), (Lines{"far.py:6", "p/near.py:6"}));
    EXPECT_EQ(sites("p/b/mod.py:f"),
              (Lines{"far.py:2", "far.py:10", "p/near.py:2", "p/near.py:10"}));
    EXPECT_EQ(sites("a/shop.rs:f"), Lines{"user.rs:5"});
    EXPECT_EQ(sites("b/shop.rs:f"), (Lines{"user.rs:2", "user.rs:9"}));
}

// `./gen/mod`, which git ignores, may hand on the one or have its own; a barrel of both has
// neither.
TEST_F(NameImports, WhatAModuleHasThatIsNotToldIsNotProven) {
    load({{"a/mod.ts", "export function f() {}\n"},
          {"use.ts", "import * as a from './a/mod';\nimport { f } from './gen/mod';\n"
                     "export const one = () => a.f();\n"},
          {"types.d.ts", "declare module 'bunny' {\n  export function kind(): void;\n}\n"},
          {"kinds.ts", "import { kind } from 'bunny';\nexport const one = () => kind();\n"},
          {"c/one.ts", "export function both() {}\n"},
          {"c/two.ts", "export function both() {}\n"},
          {"c/index.ts", "export * from './one';\nexport * from './two';\n"},
          {"both.ts", "import * as one from './c/one';\nimport { both } from './c';\n"
                      "export const run = () => one.both();\n"}});
    EXPECT_EQ(sites("a/mod.ts:f"), (Lines{"use.ts:2?", "use.ts:3"}));
    EXPECT_EQ(sites("c/one.ts:both"), (Lines{"both.ts:2?", "both.ts:3"}));
    EXPECT_EQ(sites("types.d.ts:kind"), (Lines{"kinds.ts:1", "kinds.ts:2"}));
}

// `hand` uses one `Purse` itself and hands on the other; a package's later `*` binds `Coin` again.
// Neither file that takes the name from there was the first one's, and its rename wrote both.
TEST_F(NameImports, WhatAFileImportsIsNotAlwaysWhatItHandsOn) {
    load({{"src/a.ts", "export class Purse {}\n"},
          {"src/b.ts", "export class Purse {}\n"},
          {"src/hand.ts", "import { Purse } from './a';\nexport * from './b';\n"
                          "export const own = new Purse();\n"},
          {"src/use.ts", "import { Purse } from './hand';\n"},
          {"pk/a.py", "class Coin:\n    pass\n"},
          {"pk/b.py", "class Coin:\n    pass\n"},
          {"pk/__init__.py", "from .a import Coin\nfrom .b import *\n"},
          {"use.py", "from pk import Coin\n"}});
    EXPECT_EQ(taken("src/a.ts:Purse"), Lines{});
    EXPECT_EQ(taken("pk/a.py:Coin"), Lines{"pk/__init__.py:1"});
    // ECMAScript hands on by `*` what `hand` does not export itself, and importing is not
    // exporting.
    EXPECT_FALSE(unexplained("src/a.ts:Purse").contains("src/use.ts:1"));
    EXPECT_EQ(taken("src/b.ts:Purse"), Lines{"src/use.ts:1"});
    EXPECT_EQ(taken("pk/b.py:Coin"), Lines{"use.py:1"}) << "Python runs that statement last";
}

// `from fast import Drawer` fails, and what stands below it is defined for another reason.
TEST_F(NameImports, ANameThatIsImportedOrElseDefinedIsNotProven) {
    load({{"above.py", "try:\n    from fast import pack\nexcept ImportError:\n"
                       "    def pack():\n        pass\n\n\npack()\n"},
          {"quick.py", "def wrap():\n    pass\n"},
          {"ours.py", "try:\n    from quick import wrap\nexcept ImportError:\n"
                      "    def wrap():\n        pass\n\n\nwrap()\n"}});
    EXPECT_EQ(sites("above.py:pack"), (Lines{"above.py:2?", "above.py:8?"}));
    EXPECT_TRUE(sites("ours.py:wrap").contains("ours.py:2?"));
}

// The alias is what the file has, and its own class is what it calls by the name.
TEST_F(NameImports, ANameTakenUnderAnotherIsNoneOfTheFile) {
    load({{"tills.py", "class Till:\n    pass\n"},
          {"own.py", "from tills import Till as Base\n\n\nclass Till(Base):\n    pass\n\n\n"
                     "def run():\n    Base()\n    Till()\n"}});
    EXPECT_EQ(sites("own.py:Till"), Lines{"own.py:10"});
    EXPECT_EQ(sites("tills.py:Till"), Lines{});
    EXPECT_TRUE(indexer::alias_sites(*snap_, node("own.py:Till")).empty());
    EXPECT_EQ(indexer::alias_sites(*snap_, node("tills.py:Till")).size(), 2U);
}

} // namespace
} // namespace ulsp::test
