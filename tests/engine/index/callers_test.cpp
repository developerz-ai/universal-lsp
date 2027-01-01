// Who uses a constructor (engine/index/callers.hpp). `new Till(3)` names the class, so the
// constructor itself has no edge: an answer read off its edges alone says that nothing
// depends on it. In every language that has one, what makes an instance uses it.
#include "engine/index/architecture.hpp"
#include "engine/index/callers.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <string>
#include <string_view>

namespace ulsp::test {
namespace {

struct Case {
    std::string_view path;
    std::string_view text;
    std::string_view constructor;
    std::string_view user; // "" the file itself: its language's functions hold no calls
};

constexpr std::array cases{
    Case{"till/a.py",
         "class Till:\n    def __init__(self, n):\n        self.n = n\n\n\n"
         "def make():\n    return Till(3)\n",
         "Till.__init__", "make"},
    Case{"till/a.ts",
         "export class Till {\n  constructor(private n: number) {}\n}\n"
         "export function make() {\n  return new Till(3);\n}\n",
         "Till.constructor", "make"},
    Case{"till/b.js",
         "export class Till {\n  constructor(n) {}\n}\n"
         "export function make() {\n  return new Till(3);\n}\n",
         "Till.constructor", "make"},
    Case{"till/a.rb",
         "class Till\n  def initialize(n)\n    @n = n\n  end\nend\n\n"
         "def make\n  Till.new(3)\nend\n",
         "Till::initialize", "make"},
    Case{"till/A.java",
         "class Till {\n  Till(int n) {}\n}\nclass Use {\n"
         "  Till make() {\n    return new Till(3);\n  }\n}\n",
         "Till.Till", "Use.make"},
    Case{"till/a.cs",
         "class Till {\n  public Till(int n) {}\n}\nclass Use {\n"
         "  Till Make() {\n    return new Till(3);\n  }\n}\n",
         "Till.Till", "Use.Make"},
    Case{"till/a.php",
         "<?php\nclass Till {\n  public function __construct($n) {}\n}\n"
         "function make() {\n  return new Till(3);\n}\n",
         "Till::__construct", "make"},
    Case{"till/a.cpp",
         "class Till {\npublic:\n  explicit Till(int n);\n};\n"
         "Till::Till(int n) {}\nTill make() {\n  return Till(3);\n}\n",
         "Till::Till", "make"},
    Case{"till/a.kt",
         "class Till {\n  constructor(n: Int) {}\n}\n"
         "fun make(): Till {\n  return Till(3)\n}\n",
         "Till.constructor", "make"},
    Case{"till/a.swift",
         "class Till {\n  init(n: Int) {}\n}\n"
         "func make() -> Till {\n  return Till(n: 3)\n}\n",
         "Till.init", "make"},
    Case{"till/a.dart", "class Till {\n  Till(int n) {}\n}\nTill make() {\n  return Till(3);\n}\n",
         "Till.Till", ""},
};

class Callers : public IndexFixture {
protected:
    void settle() {
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    /// The nodes of `name` in `path`.
    std::vector<std::uint32_t> nodes(std::string_view path, std::string_view name) const {
        std::vector<std::uint32_t> out;
        for (const auto row :
             indexer::resolve_symbol(*snap_, std::string(path) + ":" + std::string(name))) {
            out.push_back(snap_->row_node(row));
        }
        return out;
    }

    /// Names of what depends on `seeds`, a file as "".
    std::vector<std::string> dependents(std::vector<std::uint32_t> seeds) const {
        std::vector<std::string> out;
        for (const auto& item : indexer::impact(*snap_, std::move(seeds), 1, false).items) {
            out.push_back(indexer::view(*snap_, item.node).name);
        }
        std::ranges::sort(out);
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(Callers, WhatMakesAnInstanceUsesItsConstructor) {
    for (const auto& c : cases) {
        spit(repo() / c.path, std::string(c.text));
    }
    settle();
    for (const auto& c : cases) {
        SCOPED_TRACE(std::string(c.path));
        const auto seeds = nodes(c.path, c.constructor);
        ASSERT_FALSE(seeds.empty());
        const auto found = dependents(seeds);
        EXPECT_NE(std::ranges::find(found, c.user), found.end())
            << "found " << found.size() << " dependents";
        const auto uses = indexer::uses_of(*snap_, seeds.front());
        EXPECT_TRUE(std::ranges::any_of(uses, [](const auto& e) {
            return analysis::graph::is_call(e.kind) && indexer::certain(e);
        }));
        EXPECT_EQ(indexer::construction_sites(*snap_, seeds.front()).size(), 1U);
    }
}

// `super(3)` runs it by no name: a use of it all the same, and a place to show.
TEST_F(Callers, ASubclassesConstructorUsesItsBases) {
    constexpr std::array chained{
        Case{"till/A.java",
             "class Till {\n  Till(int n) {}\n}\nclass Sub extends Till {\n"
             "  Sub() {\n    super(3);\n  }\n}\n",
             "Till.Till", "Sub.Sub"},
        Case{"till/a.cs",
             "class Till {\n  public Till(int n) {}\n}\nclass Sub : Till {\n"
             "  public Sub() : base(3) {}\n}\n",
             "Till.Till", "Sub.Sub"},
        Case{"till/a.kt",
             "open class Till {\n  constructor(n: Int) {}\n}\nclass Sub : Till {\n"
             "  constructor() : super(3) {}\n}\n",
             "Till.constructor", "Sub.constructor"},
        Case{"till/a.ts",
             "export class Till {\n  constructor(private n: number) {}\n}\n"
             "export class Sub extends Till {\n  constructor() {\n    super(3);\n  }\n}\n",
             "Till.constructor", "Sub.constructor"},
    };
    for (const auto& c : chained) {
        spit(repo() / c.path, std::string(c.text));
    }
    settle();
    for (const auto& c : chained) {
        SCOPED_TRACE(std::string(c.path));
        const auto seeds = nodes(c.path, c.constructor);
        ASSERT_FALSE(seeds.empty());
        EXPECT_EQ(dependents(seeds), std::vector{std::string(c.user)});
        const auto sites = indexer::construction_sites(*snap_, seeds.front());
        ASSERT_EQ(sites.size(), 1U);
        EXPECT_TRUE(sites.front().certain);
    }
}

// `start()` after `import { open as start }`: the edge says that `go` calls `open`, and a
// search of its text for `open` that it does not.
TEST_F(Callers, AUseByTheNameAnImportGivesIsASite) {
    struct Renamed {
        std::string test;
        std::string definition;                                 // "path:name"
        std::vector<std::pair<std::string, std::string>> files; // the last one uses it
        std::uint32_t line;                                     // of the use there, 0-based
    };

    const std::vector<Renamed> renamed{
        {"Python",
         "py/a.py:open_a",
         {{"py/a.py", "def open_a():\n    return 1\n"},
          {"py/b.py", "from py.a import open_a as start\n\n\ndef go():\n    return start()\n"}},
         4},
        {"PythonPackage",
         "pkg2/a.py:open_b",
         {{"pkg2/a.py", "def open_b():\n    return 1\n"},
          {"pkg2/__init__.py", "from pkg2.a import open_b as start\n"},
          {"use.py", "from pkg2 import start\n\n\ndef go():\n    return start()\n"}},
         4},
        {"Script",
         "js/a.js:openC",
         {{"js/a.js", "export function openC() {\n  return 1;\n}\n"},
          {"js/b.js", "import { openC as start } from './a';\n"
                      "export function go() {\n  return start();\n}\n"}},
         2},
        {"ScriptBarrel",
         "ts/a.ts:openD",
         {{"ts/a.ts", "export function openD() {\n  return 1;\n}\n"},
          {"ts/index.ts", "export { openD as start } from './a';\n"},
          {"ts/b.ts", "import { start } from './index';\n"
                      "export function go() {\n  return start();\n}\n"}},
         2},
        {"Kotlin",
         "kt/A.kt:openE",
         {{"kt/A.kt", "package kt\nfun openE(): Int = 1\n"},
          {"kt/B.kt", "package other\nimport kt.openE as start\nfun go(): Int = start()\n"}},
         2},
        {"Rust",
         "rs/src/a.rs:open_f",
         {{"rs/Cargo.toml", "[package]\nname = \"rs\"\n"},
          {"rs/src/lib.rs", "pub mod a;\npub mod b;\n"},
          {"rs/src/a.rs", "pub fn open_f() -> i32 { 1 }\n"},
          {"rs/src/b.rs", "use crate::a::{open_f as start};\npub fn go() -> i32 { start() }\n"}},
         1},
        {"KotlinInfix",
         "infix/a.kt:Int.open_f",
         {{"infix/a.kt", "package shop\ninfix fun Int.open_f(n: Int) = true\n"},
          {"infix/b.kt", "package app\nimport shop.open_f as start\nfun go() = 4 start 5\n"}},
         2},
    };
    for (const auto& c : renamed) {
        for (const auto& [path, text] : c.files) {
            spit(repo() / path, text);
        }
    }
    settle();
    for (const auto& c : renamed) {
        SCOPED_TRACE(c.test);
        const auto rows = indexer::resolve_symbol(*snap_, c.definition);
        ASSERT_EQ(rows.size(), 1U);
        const auto sites = indexer::alias_sites(*snap_, snap_->row_node(rows.front()));
        ASSERT_EQ(sites.size(), 1U);
        EXPECT_EQ(snap_->files()[sites[0].file]->path, c.files.back().first);
        EXPECT_EQ(sites[0].line, c.line);
        EXPECT_EQ(sites[0].as, "start");
        EXPECT_TRUE(sites[0].certain);
    }
}

TEST_F(Callers, AnInstanceIsMadeByTheNameAnImportGivesTheClass) {
    spit(repo() / "till/a.py", "class Till:\n    def __init__(self, n):\n        self.n = n\n");
    spit(repo() / "till/b.py", "from till.a import Till as Drawer\n\n\n"
                               "def make():\n    return Drawer(3)\n");
    settle();
    const auto made =
        indexer::construction_sites(*snap_, nodes("till/a.py", "Till.__init__").front());
    ASSERT_EQ(made.size(), 1U);
    EXPECT_EQ(made[0].line, 4U);
    EXPECT_EQ(made[0].as, "Drawer");
}

// A name of its own that an import gives something else, in a function that uses both.
TEST_F(Callers, AnotherImportsNameIsNoAliasOfThis) {
    spit(repo() / "till/a.py", "def open_till():\n    return 1\n");
    spit(repo() / "till/b.py", "def shut_till():\n    return 1\n");
    spit(repo() / "till/c.py", "from json import dumps as text\n"
                               "from till.a import open_till as start\n"
                               "from till.b import shut_till as stop\n\n\n"
                               "def go():\n    text(1)\n    start()\n    stop()\n");
    settle();
    const auto sites = indexer::alias_sites(*snap_, nodes("till/a.py", "open_till").front());
    ASSERT_EQ(sites.size(), 1U);
    EXPECT_EQ(sites[0].as, "start");
}

// One function makes a `Till` of each of two: both lines were given as certain for either. In each
// of these the first runs the constructor of the other class.
TEST_F(Callers, OfTwoClassesOfANameEachLineIsOfTheOneItMakes) {
    struct Two {
        std::string constructor;                                // "path:name"
        std::vector<std::pair<std::string, std::string>> files; // the last one uses it
        std::uint32_t line;                                     // of the use there, 0-based
    };

    const std::vector<Two> all{
        {"rb/till.rb:Shop::Till::initialize",
         {{"rb/till.rb", "module Shop\n  class Till\n    def initialize(a); end\n  end\nend\n"},
          {"rb/use.rb", "require_relative 'till'\nclass Till\n  def initialize; end\nend\n"
                        "def both\n  Till.new\n  Shop::Till.new(1)\nend\n"}},
         6},
        {"py/one.py:Till.__init__",
         {{"py/one.py", "class Till:\n    def __init__(self, a): pass\n"},
          {"py/two.py", "class Till:\n    def __init__(self): pass\n"},
          {"py/use.py",
           "from py import one, two\n\n\ndef both():\n    two.Till()\n    one.Till(1)\n"}},
         5},
        {"ts/one.ts:Till.constructor",
         {{"ts/one.ts", "export class Till { constructor(a: number) {} }\n"},
          {"ts/two.ts", "export class Till { constructor() {} }\n"},
          {"ts/use.ts", "import * as one from './one';\nimport * as two from './two';\n"
                        "export function both() {\n  new two.Till();\n  new one.Till(1);\n}\n"}},
         4},
        {"js/one.js:Till.constructor",
         {{"js/one.js", "export class Till { constructor(a) {} }\n"},
          {"js/two.js", "export class Till { constructor() {} }\n"},
          {"js/use.js", "import * as one from './one';\nimport * as two from './two';\n"
                        "export function both() {\n  new two.Till();\n  new one.Till(1);\n}\n"}},
         4},
        {"src/one/Till.java:Till.Till",
         {{"src/one/Till.java", "package one;\npublic class Till {\n  public Till(int n) {}\n}\n"},
          {"src/two/Till.java", "package two;\npublic class Till {\n  public Till() {}\n}\n"},
          {"src/app/Use.java", "package app;\nclass Use {\n  void both() {\n    new two.Till();\n"
                               "    new one.Till(1);\n  }\n}\n"}},
         4},
        {"kt/One.kt:Till.constructor",
         {{"kt/One.kt", "package first\nclass Till {\n  constructor(n: Int) {}\n}\n"},
          {"kt/Two.kt", "package second\nclass Till {\n  constructor() {}\n}\n"},
          {"kt/Use.kt", "package app\nfun both() {\n  second.Till()\n  first.Till(1)\n}\n"}},
         3},
        // By the names their imports give them, of which none is `Till`.
        {"as/one.ts:Till.constructor",
         {{"as/one.ts", "export class Till { constructor(a: number) {} }\n"},
          {"as/two.ts", "export class Till { constructor() {} }\n"},
          {"as/use.ts",
           "import { Till as One } from './one';\nimport { Till as Two } from './two';\n"
           "export function both() {\n  new Two();\n  new One(1);\n}\n"}},
         4},
    };
    for (const auto& c : all) {
        for (const auto& [path, text] : c.files) {
            spit(repo() / path, text);
        }
    }
    settle();
    for (const auto& c : all) {
        SCOPED_TRACE(c.constructor);
        const auto rows = indexer::resolve_symbol(*snap_, c.constructor);
        ASSERT_EQ(rows.size(), 1U);
        const auto sites = indexer::construction_sites(*snap_, snap_->row_node(rows.front()));
        ASSERT_EQ(sites.size(), 1U);
        EXPECT_EQ(snap_->files()[sites[0].file]->path, c.files.back().first);
        EXPECT_EQ(sites[0].line, c.line);
        EXPECT_TRUE(sites[0].certain);
    }
}

// The same of functions that imports give another name. Where both come through one file that hands
// them on, no import says which is which: neither line is certain.
TEST_F(Callers, OfTwoFunctionsOfANameEachLineIsOfTheOneItsImportNames) {
    spit(repo() / "a.ts", "export function open() {}\n");
    spit(repo() / "b.ts", "export function open() {}\n");
    spit(repo() / "use.ts", "import { open as first } from './a';\n"
                            "import { open as second } from './b';\n"
                            "export function both() {\n  second();\n  first();\n}\n");
    spit(repo() / "hub.ts", "export { open as first } from './a';\n"
                            "export { open as second } from './b';\n");
    spit(repo() / "far.ts", "import { first, second } from './hub';\n"
                            "export function both() {\n  second();\n  first();\n}\n");
    settle();
    using Sites = std::map<std::pair<std::string, std::uint32_t>, bool>;
    Sites found;
    for (const auto& s : indexer::alias_sites(*snap_, nodes("a.ts", "open").front())) {
        found[{snap_->files()[s.file]->path, s.line}] = s.certain;
    }
    EXPECT_EQ(found,
              (Sites{{{"far.ts", 2}, false}, {{"far.ts", 3}, false}, {{"use.ts", 4}, true}}));
}

// A name that one import takes from its file is not asked of what the file imports beside it: there
// `build` is what another module calls this.
TEST_F(Callers, WhatAnotherFileHandsOnByTheNameIsNotTaken) {
    spit(repo() / "z.ts", "export function open() {}\n");
    spit(repo() / "a.ts", "export { open as build, open } from './z';\n");
    spit(repo() / "b.ts", "export function build() {}\n");
    spit(repo() / "use.ts", "import { open } from './a';\n"
                            "import { build as start } from './b';\n"
                            "export function both() {\n  open();\n  start();\n}\n");
    spit(repo() / "till/z.py", "def open_till():\n    return 1\n");
    spit(repo() / "till/a.py",
         "from till.z import open_till\nfrom till.z import open_till as build\n");
    spit(repo() / "till/b.py", "def build():\n    return 2\n");
    spit(repo() / "till/use.py",
         "from till.a import open_till\nfrom till.b import build as start\n\n\n"
         "def both():\n    open_till()\n    start()\n");
    settle();
    const auto sites = [&](const std::string& path, const std::string& name) {
        std::map<std::string, std::uint32_t> out;
        for (const auto& s : indexer::alias_sites(*snap_, nodes(path, name).front())) {
            out[snap_->files()[s.file]->path] = s.line;
        }
        return out;
    };
    using Sites = std::map<std::string, std::uint32_t>;
    EXPECT_EQ(sites("z.ts", "open"), Sites{});
    EXPECT_EQ(sites("b.ts", "build"), (Sites{{"use.ts", 4}}));
    EXPECT_EQ(sites("till/z.py", "open_till"), Sites{});
    EXPECT_EQ(sites("till/b.py", "build"), (Sites{{"till/use.py", 6}}));
}

// `port.step()` may run any method that overrides Port's: it uses each of them, and none
// for certain. Of what overrides Port's the certain edge leads the other way.
TEST_F(Callers, ACallOfTheOverriddenMethodMayRunTheOverride) {
    spit(repo() / "till/a.py", "class Port:\n    def step(self): ...\n\n\n"
                               "class Mid(Port):\n    def step(self): ...\n\n\n"
                               "class Low(Mid):\n    def step(self): super().step()\n\n\n"
                               "class Duck:\n    def step(self): ...\n\n\n"
                               "def drive(p: Port):\n    p.step()\n\n\n"
                               "def lower(p: Low):\n    p.step()\n");
    settle();
    const auto low = nodes("till/a.py", "Low.step").front();
    const auto over = indexer::overridden_by(*snap_, low);
    ASSERT_EQ(over.size(), 2U);
    EXPECT_EQ(indexer::view(*snap_, over[0]).line, 6U) << "the nearest first";
    const auto certain_of = [&](std::uint32_t node) {
        std::map<std::string, bool> out;
        for (const auto& e : indexer::uses_of(*snap_, node)) {
            if (analysis::graph::is_call(e.kind)) {
                out[std::string(indexer::view(*snap_, e.node).name)] = indexer::certain(e);
            }
        }
        return out;
    };
    using Users = std::map<std::string, bool>;
    EXPECT_EQ(certain_of(low), (Users{{"drive", false}, {"lower", true}}))
        << "its own super().step() runs Mid's";
    EXPECT_EQ(certain_of(nodes("till/a.py", "Duck.step").front()), Users{});
    EXPECT_EQ(dependents(nodes("till/a.py", "Port.step")),
              (std::vector<std::string>{"Low.step", "Mid.step", "drive"}));
    // Asked of many, each user is given once.
    indexer::UsesWalk walk(*snap_);
    const auto calls = [&](std::uint32_t node) {
        return std::ranges::count_if(
            walk.uses_of(node), [](const auto& e) { return analysis::graph::is_call(e.kind); });
    };
    EXPECT_EQ(calls(nodes("till/a.py", "Mid.step").front()), 2) << "Low.step and drive";
    EXPECT_EQ(calls(low), 1) << "lower; drive was given with Mid's";
}

// What a method calls is no matter of what overrides it: `Sub.run` changes along with
// `Base.run`, and has no part in `leaf`.
TEST_F(Callers, OnlyWhatOverridesTheChangeItselfChangesAlong) {
    spit(repo() / "till/a.py", "def leaf():\n    return 1\n\n\n"
                               "class Base:\n    def run(self):\n        return leaf()\n\n\n"
                               "class Sub(Base):\n    def run(self):\n        return 2\n\n\n"
                               "class Deep(Sub):\n    def run(self):\n        return 3\n");
    spit(repo() / "tests/test_sub.py", "from till.a import Deep\n\n\n"
                                       "def test_deep():\n    assert Deep().run() == 3\n");
    settle();
    using Names = std::vector<std::string>;
    const auto names = [&](std::uint32_t node) {
        Names out;
        for (const auto& item : indexer::impact(*snap_, {node}, 5, false).items) {
            out.push_back(indexer::view(*snap_, item.node).name);
        }
        std::ranges::sort(out);
        return out;
    };
    const auto leaf = nodes("till/a.py", "leaf").front();
    const auto run = nodes("till/a.py", "Base.run").front();
    EXPECT_EQ(names(leaf), Names{"Base.run"});
    EXPECT_EQ(names(run), (Names{"Deep.run", "Sub.run", "test_deep"}));
    const std::vector<std::uint32_t> asked{leaf, run};
    const auto tests = indexer::tests_reaching(*snap_, asked, 3, {});
    EXPECT_EQ(tests[0].files, Names{});
    EXPECT_EQ(tests[1].files, Names{"tests/test_sub.py"});
}

TEST_F(Callers, AnInheritedConstructorIsRunByItsSubclasses) {
    spit(repo() / "till/a.py", "class Till:\n    def __init__(self, n):\n        self.n = n\n\n\n"
                               "class Sub(Till):\n    pass\n\n\n"
                               "class SubSub(Sub):\n    pass\n\n\n"
                               "class Own(Till):\n    def __init__(self):\n        self.n = 1\n\n\n"
                               "def plain():\n    return Till(3)\n\n\n"
                               "def sub():\n    return Sub(3)\n\n\n"
                               "def subsub():\n    return SubSub(3)\n\n\n"
                               "def own():\n    return Own()\n\n\n"
                               "def named(till: Till):\n    return till\n");
    settle();
    EXPECT_EQ(dependents(nodes("till/a.py", "Till.__init__")),
              (std::vector<std::string>{"plain", "sub", "subsub"}))
        << "`named` spells the class and makes none; `Own` runs its own";
    EXPECT_EQ(dependents(nodes("till/a.py", "Own.__init__")), std::vector<std::string>{"own"});
}

TEST_F(Callers, AMethodNamedAsItsClassIsAConstructorWhereTheLanguageSaysSo) {
    spit(repo() / "till/a.py", "class Till:\n    def Till(self):\n        return 1\n\n\n"
                               "def make():\n    return Till()\n");
    settle();
    EXPECT_TRUE(dependents(nodes("till/a.py", "Till.Till")).empty());
}

TEST_F(Callers, AConstructorOfAUsedClassIsReferenced) {
    spit(repo() / "till/a.js", "class Till {\n  constructor(n) {}\n}\n"
                               "class Idle {\n  constructor(n) {}\n}\n"
                               "export function make() {\n  return new Till(3);\n}\n");
    settle();
    std::vector<std::string> names;
    for (const auto r : indexer::unreferenced(*snap_, *registry_, {false, {"till/"}})) {
        names.emplace_back(snap_->symbols().qualified_name(r));
    }
    EXPECT_EQ(std::ranges::count(names, "Till.constructor"), 0);
    EXPECT_EQ(std::ranges::count(names, "Idle"), 1);
}

} // namespace
} // namespace ulsp::test
