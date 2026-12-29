// What an import binds, and where: a loop's own binding, a Python `global`, an
// explicit `default`, a `require` some local shadows. A binding the file does not
// prove is a candidate or nothing, never a certain edge.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

void expect_no(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

const std::string kPy = "def f(): ...\n";
const std::string kScript = "export function f() {}\n";

// `for (let x = ...;;)`: the loop holds `x`, not the function around it.
TEST(ScriptImports, ALoopsInitializerIsTheLoops) {
    for (const std::string ext : {".js", ".ts"}) {
        SCOPED_TRACE(ext);
        const auto found = edges(
            {{"a" + ext, kScript},
             {"b" + ext, kScript},
             {"u" + ext, "const { f } = require('./b');\n"
                         "function go() { for (let { f } = require('./a'); false;) {} f(); }\n"
                         "function loop() { for (let { f } = require('./a'); false;) { f(); } }\n"
                         "function old() { for (var { f } = require('./a'); false;) {} f(); }\n"}});
        const auto call = [&ext](const std::string& from, const std::string& to) {
            std::string line = "u";
            line.append(ext).append(":").append(from).append(" -calls[resolved]-> ");
            return line.append(to).append(ext).append(":f");
        };
        expect(found, call("go", "b"));
        expect_no(found, call("go", "a"));
        expect(found, call("loop", "a"));
        expect(found, call("old", "a")); // a `var` is the function's
    }
}

// `function f(require)`: what it calls is the argument, no module loader.
TEST(ScriptImports, ARequireALocalShadowsIsNoImport) {
    for (const std::string ext : {".js", ".ts", ".tsx"}) {
        SCOPED_TRACE(ext);
        const auto found =
            edges({{"x" + ext, kScript},
                   {"u" + ext, "function one(require) { var m = require('./x'); m.f(); }\n"
                               "function two(require) { const { f } = require('./x'); f(); }\n"
                               "function three() { const require = load; const m = require('./x');"
                               " m.f(); }\n"}});
        expect_no(found, "-imports");
        expect_no(found, "-calls[resolved]");
        const auto plain =
            edges({{"x" + ext, kScript},
                   {"u" + ext, "function one() { var m = require('./x'); m.f(); }\n"}});
        std::string line = "u";
        line.append(ext).append(":one -calls[resolved]-> x").append(ext).append(":f");
        expect(plain, line);
    }
}

// `import * as members`: the module, and no export of it that is called the same.
TEST(ScriptImports, AModuleAsAWholeIsNoneOfItsExports) {
    for (const std::string ext : {".js", ".ts"}) {
        SCOPED_TRACE(ext);
        const auto found = edges(
            {{"members" + ext, "export const members = () => 1;\nexport const other = 2;\n"},
             {"u" + ext, "import * as members from './members';\nexport const api = { members };\n"
                         "function go() { return Object.keys(members); }\n"
                         "function run() { return members.members(); }\n"}});
        expect_no(found, "u" + ext + ":api -");
        expect_no(found, "u" + ext + ":go -");
        expect(found, "u" + ext + ":run -calls[resolved]-> members" + ext + ":members");
        expect_no(found, "u" + ext + ":run -reads");
    }
}

// `export * as shapes from`: a name for the module, whose members it gives.
TEST(ScriptImports, AModuleHandedOnUnderAName) {
    const Files files{
        {"pow.ts", "export function cube(n: number) { return n; }\nexport class Box { open() {} }\n"
                   "export const wrapped = wrap(cube);\n"},
        {"index.ts", "export * as math from './pow';\n"},
        {"again.ts", "import * as pow from './pow';\nexport { pow };\n"},
        {"far.ts", "export * from './index';\nexport { pow as power } from './again';\n"},
        {"u.ts", "import { math, power } from './far';\nimport { pow } from './again';\n"
                 "function a() { math.cube(1); }\nfunction b() { power.cube(1); }\n"
                 "function c() { pow.cube(1); }\nfunction d(x: math.Box) { x.open(); }\n"
                 "function e() { new math.Box().open(); }\nfunction f() { math.wrapped(1); }\n"}};
    const auto found = edges(files);
    expect(found, "u.ts:a -calls[resolved]-> pow.ts:cube");
    expect(found, "u.ts:b -calls[resolved]-> pow.ts:cube");
    expect(found, "u.ts:c -calls[resolved]-> pow.ts:cube");
    expect(found, "u.ts:d -calls[resolved]-> pow.ts:Box.open");
    expect(found, "u.ts:e -calls[resolved]-> pow.ts:Box.open");
    expect(found, "u.ts:f -calls[resolved]-> pow.ts:wrapped");
}

// `z.iso.date()`: z's module hands on another one as `iso`, two files down, and what that has is
// meant, whatever else is called `iso` or `date`.
TEST(ScriptImports, AModuleOfAModule) {
    const auto found = edges(
        {{"v4/iso.ts", "export function date() {}\n"
                       "export class Day { run() {} static make() {} }\n"
                       "export function day(): Day { return new Day(); }\n"
                       "export const held = new Day();\n"},
         {"other.ts", "export function date() {}\nexport class Day { run() {} static make() {} }\n"
                      "class Iso { date() {} }\nexport class Till { iso = new Iso(); }\n"},
         {"v4/external.ts", "export * as iso from './iso';\nimport * as two from './iso';\n"
                            "export { two, two as three };\n"},
         {"v4/index.ts", "import * as z from './external';\nexport * from './external';\n"
                         "export { z, z as default };\n"},
         {"index.ts", "export * from './v4/index';\n"},
         {"u.ts", "import * as z from './index';\nimport { z as named } from './index';\n"
                  "import whole from './v4/index';\nimport type { Till } from './other';\n"
                  "function a() { z.iso.date(); }\nfunction b() { z.two.date(); }\n"
                  "function c() { z.three.date(); }\nfunction d() { named.iso.date(); }\n"
                  "function e() { whole.iso.date(); }\nfunction f(d: z.iso.Day) { d.run(); }\n"
                  "function g() { new z.iso.Day().run(); }\nfunction h() { z.iso.Day.make(); }\n"
                  "function i() { z.iso.day().run(); }\nfunction j() { z.iso.held.run(); }\n"
                  "function k() { z.z.iso.date(); }\n"
                  // None of these is that module's.
                  "function l(z: any) { z.iso.date(); }\nfunction m(z: Till) { z.iso.date(); }\n"
                  "function n() { z.date(); }\nfunction o() { named.none.date(); }\n"}});
    for (const std::string by : {"a", "b", "c", "d", "e", "k"}) {
        expect(found, "u.ts:" + by + " -calls[resolved]-> v4/iso.ts:date");
    }
    for (const std::string by : {"f", "g", "i", "j"}) {
        expect(found, "u.ts:" + by + " -calls[resolved]-> v4/iso.ts:Day.run");
    }
    expect(found, "u.ts:h -calls[resolved]-> v4/iso.ts:Day.make");
    expect(found, "u.ts:i -calls[resolved]-> v4/iso.ts:day");
    expect(found, "u.ts:m -calls[resolved]-> other.ts:Iso.date");
    for (const std::string by : {"l", "n", "o"}) {
        expect_no(found, "u.ts:" + by + " -calls[resolved]");
    }
    expect_no(found, "[resolved]-> other.ts:date");
}

// `iso` of two `export *` is ambiguous where they mean two modules, whichever of them has a `date`,
// or one a module and the other a value; and the same module by two ways is that one.
TEST(ScriptImports, OfTwoModulesUnderOneNameNeitherIsProven) {
    const auto found = edges(
        {{"a/iso.ts", "export function date() {}\nexport class Day { run() {} }\n"},
         {"b/iso.ts", "export function time() {}\n"},
         {"a/index.ts", "export * as iso from './iso';\n"},
         {"b/index.ts", "export * as iso from './iso';\n"},
         {"c/index.ts", "export * as iso from '../a/iso';\n"},
         {"v/index.ts", "export const iso = { time() {} };\n"},
         {"two.ts", "export * from './a/index';\nexport * from './b/index';\n"},
         {"value.ts", "export * from './a/index';\nexport * from './v/index';\n"},
         {"same.ts", "export * from './a/index';\nexport * from './c/index';\n"},
         {"u.ts", "import * as two from './two';\nimport { iso } from './two';\n"
                  "import { iso as value } from './value';\nimport * as same from './same';\n"
                  "import { iso as one } from './same';\n"
                  "function a() { two.iso.date(); }\nfunction b() { iso.date(); }\n"
                  "function c(d: two.iso.Day) { d.run(); }\nfunction d(d: iso.Day) { d.run(); }\n"
                  "function e() { value.date(); }\n"
                  "function f() { same.iso.date(); }\nfunction g() { one.date(); }\n"}});
    for (const std::string by : {"a", "b", "c", "d", "e"}) {
        expect_no(found, "u.ts:" + by + " -calls[resolved]");
    }
    for (const std::string by : {"f", "g"}) {
        expect(found, "u.ts:" + by + " -calls[resolved]-> a/iso.ts:date");
    }
}

// `export { f } from` goes before an `f` that an `export * from` of the module has, also where it
// is of no file here.
TEST(ScriptImports, WhatAModuleNamesGoesBeforeItsStars) {
    const auto found =
        edges({{"pow.ts", "export function open() {}\n"},
               {"b.ts", "export * as till from './pow';\nexport function same() {}\n"
                        "export function far() {}\n"},
               {"a.ts", "export function same() {}\nexport class Till { static open() {} }\n"},
               {"index.ts", "export { same, Till as till } from './a';\nexport * from './b';\n"},
               {"outside.ts", "export { same } from 'lib';\nexport * from './b';\n"},
               {"u.ts", "import { till, same, far } from './index';\n"
                        "import { same as other, far as away } from './outside';\n"
                        "function a() { till.open(); }\nfunction b() { same(); }\n"
                        "function c() { far(); }\nfunction d() { other(); }\n"
                        "function e() { away(); }\n"}});
    expect(found, "u.ts:a -calls[resolved]-> a.ts:Till.open");
    expect_no(found, "u.ts:a -calls[resolved]-> pow.ts:open");
    expect(found, "u.ts:b -calls[resolved]-> a.ts:same");
    expect(found, "u.ts:c -calls[resolved]-> b.ts:far");
    expect_no(found, "u.ts:d -calls[resolved]");
    expect(found, "u.ts:e -calls[resolved]-> b.ts:far");
}

// What a barrel has for itself is none of its exports: the import of who uses it went to that, for
// certain.
TEST(ScriptImports, WhatABarrelKeepsHidesNothingThatItHandsOn) {
    const auto found = edges(
        {{"a.ts", "export function open() {}\nexport function shut() {}\nexport class Till {}\n"},
         {"star.ts", "export * from './a';\nfunction open() {}\ninterface Till { n: number }\n"
                     "function shut() {}\nexport { shut };\n"
                     "export function keep(t: Till) { open(); }\n"},
         {"named.ts", "export { open } from './a';\nfunction open() {}\n"
                      "export function keep() { open(); }\n"},
         {"none.ts", "export * from './gen';\nfunction open() {}\nexport const keep = open;\n"},
         {"u.ts", "import { open, shut, Till } from './star';\n"
                  "import { open as named } from './named';\n"
                  "import { open as none } from './none';\n"
                  "function a() { open(); }\nfunction b() { shut(); }\n"
                  "function c() { return new Till(); }\nfunction d() { named(); }\n"
                  "function e() { none(); }\n"}});
    expect(found, "u.ts:a -calls[resolved]-> a.ts:open");
    expect(found, "u.ts:b -calls[resolved]-> star.ts:shut");
    expect(found, "u.ts:c -instantiates[resolved]-> a.ts:Till");
    expect(found, "u.ts:d -calls[resolved]-> a.ts:open");
    expect_no(found, "u.ts:e -calls[resolved]");
    expect(found, "star.ts:keep -calls[resolved]-> star.ts:open");
    expect(found, "named.ts:keep -calls[resolved]-> named.ts:open");
}

// The definition that `export default` names is what others import without a name for it.
TEST(ScriptImports, ADefaultIsTheDefinitionItsModuleSays) {
    const Files files{
        {"a.ts", "export default class Till {\n  constructor(n: number) {}\n  open(): void {}\n"
                 "  static make(): Till { return new Till(1); }\n}\nexport class Drawer {}\n"},
        {"b.ts", "function start() {}\nexport default start;\n"},
        {"c.ts", "import start from './b';\nexport default start;\n"},
        {"d.ts", "export { default } from './a';\nexport { default as begin } from './c';\n"},
        {"e.ts", "function start() {}\nexport { start as default };\n"},
        // Named as what it is not, in its module and here.
        {"u.ts", "import Drawer from './a';\nimport run from './b';\n"
                 "function one(): Drawer { return new Drawer(1); }\n"
                 "function two(d: Drawer) { d.open(); Drawer.make().open(); }\n"
                 "function three() { run(); }\n"},
        {"v.ts",
         "import run from './c';\nimport Desk, { begin } from './d';\nimport go from './e';\n"
         "function one() { run(); }\nfunction two() { begin(); }\n"
         "function three(d: Desk) { d.open(); }\nfunction four() { go(); }\n"}};
    const auto found = edges(files);
    expect(found, "u.ts:one -instantiates[resolved]-> a.ts:Till");
    expect(found, "u.ts:one -references[resolved]-> a.ts:Till");
    expect(found, "u.ts:two -calls[resolved]-> a.ts:Till.open");
    expect(found, "u.ts:two -calls[resolved]-> a.ts:Till.make");
    expect(found, "u.ts:three -calls[resolved]-> b.ts:start");
    expect(found, "v.ts:one -calls[resolved]-> b.ts:start");
    expect(found, "v.ts:two -calls[resolved]-> b.ts:start");
    expect(found, "v.ts:three -calls[resolved]-> a.ts:Till.open");
    expect(found, "v.ts:four -calls[resolved]-> e.ts:start");
    expect_no(found, "-> a.ts:Drawer");
}

// Whichever way a file comes in, its importers follow what it says.
TEST(ScriptImports, ADefaultThatChangesIsFollowed) {
    const std::string both = "export class Till { open() {} }\nexport class Drawer { open() {} }\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"u.ts", "import Desk from './face';\nfunction go(d: Desk) { d.open(); }\n"},
                   {"face.ts", "export { default } from './a';\n"},
                   {"a.ts", both + "export default Till;\n"}});
    expect(test::reference_edges(g), "u.ts:go -calls[resolved]-> a.ts:Till.open");
    test::feed(g, "a.ts", both + "export default Drawer;\n");
    g.settle();
    expect(test::reference_edges(g), "u.ts:go -calls[resolved]-> a.ts:Drawer.open");
    expect_no(test::reference_edges(g), "-calls[resolved]-> a.ts:Till.open");
}

// Which definition a function without a name is, nothing says: the name it is imported under is a
// guess at it.
TEST(ScriptImports, AnExplicitDefaultIsNoNameOfTheModule) {
    const auto found =
        edges({{"a.ts", "export default function () {}\nexport function run() {}\n"},
               {"face.ts", "export { default as run } from './a';\n"},
               {"u.ts", "import { run } from './face';\nfunction go() { run(); }\n"},
               {"v.ts", "import { default as run } from './a';\nfunction go() { run(); }\n"}});
    expect_no(found, "go -calls[resolved]");
    expect_no(found, "-> a.ts:f");
    const auto named =
        edges({{"a.ts", "export function run() {}\n"},
               {"face.ts", "export { run } from './a';\n"},
               {"u.ts", "import { run } from './face';\nfunction go() { run(); }\n"}});
    expect(named, "u.ts:go -calls[resolved]-> a.ts:run");
}

// `global f` rebinds the module's `f` when `setup` runs, which the file does not
// order against `run`.
TEST(PythonImports, AGlobalImportIsTheModules) {
    const auto found = edges({{"a.py", kPy},
                              {"b.py", kPy},
                              {"u.py", "from a import f\n"
                                       "def setup():\n    global f\n    from b import f\n"
                                       "def run():\n    f()\n"}});
    expect_no(found, "u.py:run -calls[resolved]");
    expect(found, "u.py:run -calls_candidate[heuristic of 2]-> a.py:f");
    expect(found, "u.py:run -calls_candidate[heuristic of 2]-> b.py:f");
}

// `global f` is about `f` alone: what the same statement binds besides stays
// `setup`'s, and `len` elsewhere is the builtin, not `a.len`.
TEST(PythonImports, AGlobalEscapesWithItsNameAlone) {
    const auto found = edges({{"a.py", "def f(): ...\ndef len(x): ...\n"},
                              {"u.py", "def setup():\n    global f\n    from a import f, len\n"
                                       "    len([])\n"
                                       "def run():\n    f()\n    len([])\n"}});
    expect(found, "u.py:setup -calls[resolved]-> a.py:len");
    expect(found, "u.py:run -calls[resolved]-> a.py:f");
    expect_no(found, "u.py:run -calls[resolved]-> a.py:len");
    expect_no(found, "u.py:run -calls_candidate[heuristic of 1]-> a.py:len");
    // `import pkg.sub` binds `pkg`: `global pkg` is about it.
    const auto f =
        test::extract("python", "def setup():\n    global pkg\n    import pkg.sub, other\n");
    ASSERT_EQ(f.imports.bound_visible.size(), 2U);
    EXPECT_TRUE(f.imports.bound_visible[0].empty()) << f.str(f.imports.bound_names[0]);
    EXPECT_FALSE(f.imports.bound_visible[1].empty()) << f.str(f.imports.bound_names[1]);
}

TEST(PythonImports, ANonlocalImportIsTheEnclosingFunctions) {
    const auto found = edges({{"a.py", kPy},
                              {"b.py", kPy},
                              {"u.py", "def outer():\n    from a import f\n"
                                       "    def inner():\n        nonlocal f\n"
                                       "        from b import f\n"
                                       "    inner()\n    f()\n"
                                       "def other():\n    f()\n"}});
    expect_no(found, "u.py:outer -calls[resolved]-> a.py:f");
    expect(found, "u.py:outer -calls_candidate[heuristic of 2]-> b.py:f");
    expect_no(found, "u.py:other -calls[resolved]");
}

// `from pkg import mod as m`: the file is pkg/mod.py, whatever this one calls it.
TEST(PythonImports, ARenamedSubmoduleIsFoundByItsOwnName) {
    const auto found = edges({{"pkg/__init__.py", "\n"},
                              {"pkg/mod.py", "def f(): ...\n"},
                              {"u.py", "from pkg import mod as m\ndef go():\n    m.f()\n"}});
    expect(found, "u.py:go -calls[resolved]-> pkg/mod.py:f");
    const auto relative = edges({{"pkg/__init__.py", "\n"},
                                 {"pkg/mod.py", "def f(): ...\n"},
                                 {"pkg/u.py", "from . import mod as m\ndef go():\n    m.f()\n"}});
    expect(relative, "pkg/u.py:go -calls[resolved]-> pkg/mod.py:f");
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"pkg/__init__.py", "\n"},
                   {"u.py", "from pkg import mod as m\ndef go():\n    m.f()\n"}});
    test::feed(g, "pkg/mod.py", "def f(): ...\n");
    g.settle();
    expect(test::reference_edges(g), "u.py:go -calls[resolved]-> pkg/mod.py:f");
}

// A class body is no scope of a method: a class it declares is not the method's
// bare name, nor is a builtin of the name.
TEST(PythonNames, ANestedClassIsNoBareNameOfAMethod) {
    const auto found = edges({{"u.py", "class Outer:\n    class str:\n        pass\n"
                                       "    made = str()\n"
                                       "    def m(self):\n        return str(42)\n"}});
    expect(found, "u.py:Outer.made -calls[resolved]-> u.py:Outer.str");
    expect_no(found, "u.py:Outer.m -calls");
}

// `import A hiding (f)` says which name of A is not meant.
TEST(HaskellImports, AHiddenNameIsNotTaken) {
    const std::string both = "f :: Int -> Int\nf x = x\ng :: Int -> Int\ng x = x\n";
    const std::string use = "one :: Int -> Int\none x = f x\ntwo :: Int -> Int\ntwo x = g x\n";
    std::string note = "{- but\n";
    for (int i = 0; i < 20'000; ++i) {
        note += "  a note\n";
    }
    const auto found =
        edges({{"A.hs", "module A where\n" + both},
               {"B.hs", "module B where\n" + both},
               {"U.hs", "module U where\nimport A hiding (f)\nimport B (f)\n" + use},
               {"V.hs",
                "module V where\nimport A as X " + note + "-}\n  hiding (f, h)\nimport B\n" + use},
               {"W.hs", "module W where\nimport A (f, hiding)\nimport B hiding (f)\n" + use}});
    expect(found, "U.hs:one -calls[resolved]-> B.hs:f");
    expect_no(found, "U.hs:one -calls[resolved]-> A.hs:f");
    expect_no(found, "V.hs:one -calls[resolved]");
    expect(found, "W.hs:one -calls[resolved]-> A.hs:f");
}

// A comment before the names may say `hiding` too, and hides none.
TEST(HaskellImports, AWordOfACommentHidesNoName) {
    const std::string both = "f :: Int -> Int\nf x = x\ng :: Int -> Int\ng x = x\n";
    for (const std::string line :
         {"import A {- hiding (g) -} (f)", "import A -- hiding (f)\n  (f)",
          "import A as X {- not hiding -} {- hiding -} (f)", "import A (f) -- hiding (f)"}) {
        const auto found = edges({{"A.hs", "module A where\n" + both},
                                  {"B.hs", "module B where\n" + both},
                                  {"U.hs", "module U where\n" + line +
                                               "\nimport B hiding (f)\none :: Int -> Int\n"
                                               "one x = f x\n"}});
        expect(found, "U.hs:one -calls[resolved]-> A.hs:f");
    }
    for (const std::string line :
         {"import A {- g -} hiding (f)", "import A {- hiding (g) -} hiding {- (g) -} (f)",
          "import A as X {- a -} {- b -}\n  hiding -- g\n  (f, hiding)"}) {
        const auto found =
            edges({{"A.hs", "module A where\n" + both},
                   {"B.hs", "module B where\n" + both},
                   {"U.hs", "module U where\n" + line +
                                "\nimport B (f)\none :: Int -> Int\none x = f x\n"}});
        expect(found, "U.hs:one -calls[resolved]-> B.hs:f");
    }
}

// `import {Till as Box}`: `Box` is a name here, and `Till` is none.
TEST(SolidityImports, AnotherNameIsTheOneThatIsBound) {
    const std::string a = "contract Till {}\nlibrary Sums { function add() internal {} }\n";
    const std::string b = "contract Desk {}\nlibrary Rows { function add() internal {} }\n";
    const std::string use = "contract One is Till { function run() public { Sums.add(); } }\n"
                            "contract Two is Box { function run() public { Rest.add(); } }\n";
    const auto two = edges({{"a.sol", a},
                            {"b.sol", b},
                            {"u.sol", "import {Till as Box, Sums as Rest} from \"./a.sol\";\n"
                                      "import {Desk as Till, Rows as Sums} from \"./b.sol\";\n" +
                                          use}});
    expect(two, "u.sol:One -extends[resolved]-> b.sol:Desk");
    expect(two, "u.sol:One.run -calls[resolved]-> b.sol:Rows.add");
    expect(two, "u.sol:Two -extends[resolved]-> a.sol:Till");
    expect(two, "u.sol:Two.run -calls[resolved]-> a.sol:Sums.add");
    // Each other's, of one file.
    const auto swapped =
        edges({{"a.sol", a + "contract Box {}\n"},
               {"u.sol", "import {Till as Box, Box as Till, Sums} from \"./a.sol\";\n"
                         "contract One is Till { function run() public { Sums.add(); } }\n"
                         "contract Two is Box {}\n"}});
    expect(swapped, "u.sol:One -extends[resolved]-> a.sol:Box");
    expect(swapped, "u.sol:Two -extends[resolved]-> a.sol:Till");
    expect(swapped, "u.sol:One.run -calls[resolved]-> a.sol:Sums.add");
}

// Between any two words of it a comment may stand, or a line of spaces: what is bound is the same.
TEST(SolidityImports, ACommentBetweenTheNamesChangesNone) {
    const std::vector<std::string> all{"Till as Box, Desk",
                                       "Till as /* a till */ Box, Desk",
                                       "Till /* a till */ as Box, Desk",
                                       "Till as // Desk as\n  Box, Desk",
                                       "/* 1 */ Till /* 2 */ /* 3 */ as /* 4 */ Box /* 5 */, Desk",
                                       "Till as" + std::string(200, ' ') + "Box, Desk",
                                       "Till as Box, Desk /* a desk */",
                                       "Till as Box, Desk // a desk\n"};
    for (const auto& names : all) {
        SCOPED_TRACE(names);
        const auto f = test::extract("solidity", "import {" + names + "} from \"./a.sol\";\n");
        std::map<std::string, std::string> bound; // what each is in its module
        for (std::size_t k = 0; k < f.imports.bound_names.size(); ++k) {
            bound.emplace(f.str(f.imports.bound_names[k]), f.str(f.imports.exported_names[k]));
        }
        EXPECT_EQ(bound, (std::map<std::string, std::string>{{"Box", "Till"}, {"Desk", ""}}));
    }
    const std::string sums = "library Till { function add() internal {} }\n"
                             "library Box { function add() internal {} }\n";
    for (const std::string between : {" /* a till */ ", " // a till\n"}) {
        const auto found =
            edges({{"a.sol", sums},
                   {"u.sol", "import {Till as" + between +
                                 "Box} from \"./a.sol\";\n"
                                 "contract One { function run() public { Box.add(); } }\n"}});
        expect(found, "u.sol:One.run -calls[resolved]-> a.sol:Till.add");
    }
}

// `import shop.Till as Desk`, where shop has a `Desk` too, in the same file: `Desk.open()` is
// Till's.
TEST(RenamedImports, AreNotWhatTheirModuleCallsByThatName) {
    const auto kotlin = edges(
        {{"shop.kt", "package shop\nobject Till { fun open() {} }\nobject Desk { fun open() {} }\n"
                     "class Row { companion object { fun of() {} } }\n"
                     "class Line { companion object { fun of() {} } }\n"},
         {"use.kt", "package use\nimport shop.Till as Desk\nimport shop.Row as Line\n"
                    "fun one() { Desk.open() }\nfun two() { Line.of() }\n"},
         {"plain.kt", "package plain\nimport shop.Desk\nimport shop.Line\n"
                      "fun one() { Desk.open() }\nfun two() { Line.of() }\n"}});
    expect(kotlin, "use.kt:one -calls[resolved]-> shop.kt:Till.open");
    expect(kotlin, "use.kt:two -calls[resolved]-> shop.kt:Row.of");
    expect_no(kotlin, "use.kt:one -calls[resolved]-> shop.kt:Desk.open");
    expect_no(kotlin, "use.kt:two -calls[resolved]-> shop.kt:Line.of");
    expect(kotlin, "plain.kt:one -calls[resolved]-> shop.kt:Desk.open");
    expect(kotlin, "plain.kt:two -calls[resolved]-> shop.kt:Line.of");
    const auto scala = edges({{"shop.scala", "package shop\nobject Till { def open(): Int = 1 }\n"
                                             "object Desk { def open(): Int = 1 }\n"},
                              {"use.scala", "package use\nimport shop.{Till => Desk}\n"
                                            "class Use { def one(): Int = Desk.open() }\n"}});
    expect(scala, "use.scala:Use.one -calls[resolved]-> shop.scala:Till.open");
    expect_no(scala, "use.scala:Use.one -calls[resolved]-> shop.scala:Desk.open");
}

} // namespace
