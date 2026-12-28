// One import statement that names several modules is what a statement for each of them is: every
// name has its own module. In Python and ECMAScript all of them had the first one's, so a call of
// the second was an edge, certain, to what the first has of that name. In Lua and SCSS only the
// first was an import, or none.
#include "analysis/parse/query_runner.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;
using Lines = std::vector<std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

/// Each import: the module, the names, and the text it stands at.
Lines imports(const std::string& language, const std::string& text) {
    const auto f = test::extract(language, text);
    Lines out;
    for (std::uint32_t i = 0; i < f.imports.size(); ++i) {
        std::string line(f.str(f.imports.spec[i]));
        for (std::uint32_t k = 0; k < f.imports.bound_count[i]; ++k) {
            line += " " + std::string(f.str(f.imports.bound_names[f.imports.first_bound[i] + k]));
        }
        const auto at = f.imports.range[i].bytes;
        out.push_back(line + " @ " + text.substr(at.begin, at.end - at.begin));
    }
    return out;
}

/// What `path` imports of `modules` in one statement, `together`, is what it does with one for
/// each, `apart`: with the edges `certain`, and none to `never`.
void expect_same(Files files, const std::string& path, const std::string& together,
                 const std::string& apart, const Lines& certain, const Lines& never = {}) {
    SCOPED_TRACE(together);
    files[path] = apart;
    const auto wanted = edges(files);
    files[path] = together;
    const auto found = edges(files);
    EXPECT_EQ(found, wanted);
    for (const auto& line : certain) {
        EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
    }
    for (const auto& line : never) {
        EXPECT_EQ(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
    }
}

const Files kPython{{"a.py", "def f(): ...\ndef only_a(): ...\n"},
                    {"b.py", "def f(): ...\ndef g(): ...\n"}};

TEST(SeveralModules, OfPythonHaveTheirOwnNames) {
    const std::string use = "def use():\n    b.f()\n    b.g()\n    a.only_a()\n";
    expect_same(kPython, "u.py", "import a, b\n" + use, "import a\nimport b\n" + use,
                {"u.py -imports[resolved]-> b.py", "u.py:use -calls[resolved]-> b.py:f",
                 "u.py:use -calls[resolved]-> b.py:g", "u.py:use -calls[resolved]-> a.py:only_a"},
                {"-> a.py:f"});
    const std::string both = "def one():\n    x.f()\ndef two():\n    y.f()\n";
    expect_same(kPython, "u.py", "import a as x, b as y\n" + both,
                "import a as x\nimport b as y\n" + both,
                {"u.py:one -calls[resolved]-> a.py:f", "u.py:two -calls[resolved]-> b.py:f"},
                {"u.py:one -calls[resolved]-> b.py:f", "u.py:two -calls[resolved]-> a.py:f"});
}

TEST(SeveralModules, OfOnePythonPackageAreApart) {
    const Files package{
        {"pkg/__init__.py", "\n"}, {"pkg/a.py", "def f(): ...\n"}, {"pkg/b.py", "def f(): ...\n"}};
    const std::string both = "def one():\n    pkg.a.f()\ndef two():\n    pkg.b.f()\n";
    expect_same(
        package, "u.py", "import pkg.a, pkg.b\n" + both, "import pkg.a\nimport pkg.b\n" + both,
        {"u.py:one -calls[resolved]-> pkg/a.py:f", "u.py:two -calls[resolved]-> pkg/b.py:f"},
        {"u.py:one -calls[resolved]-> pkg/b.py:f", "u.py:two -calls[resolved]-> pkg/a.py:f"});
}

TEST(SeveralModules, InAPythonFunctionAreSeenThereAlone) {
    const std::string use = "    b.f()\ndef other():\n    b.f()\n";
    expect_same(kPython, "u.py", "def use():\n    import a, b\n" + use,
                "def use():\n    import a\n    import b\n" + use,
                {"u.py:use -calls[resolved]-> b.py:f"},
                {"u.py:use -calls[resolved]-> a.py:f", "u.py:other -calls[resolved]-> a.py:f",
                 "u.py:other -calls[resolved]-> b.py:f"});
}

// The second has no such name, and what the first one calls so is not what is called.
TEST(SeveralModules, OfPythonDoNotStandInForEachOther) {
    auto files = kPython;
    files["u.py"] = "import a, b\ndef use():\n    b.only_a()\n    a.g()\n";
    const auto found = edges(files);
    EXPECT_EQ(found.find("u.py:use -calls[resolved]"), std::string::npos) << found;
}

TEST(SeveralModules, ThatComeLaterAreFound) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.py", kPython.at("a.py")}, {"u.py", "import a, b\ndef use():\n    b.f()\n"}});
    const std::string call = "u.py:use -calls[resolved]-> ";
    const auto before = test::reference_edges(g);
    EXPECT_EQ(before.find(call), std::string::npos) << before;
    test::feed(g, "b.py", kPython.at("b.py"));
    g.settle();
    const auto after = test::reference_edges(g);
    EXPECT_NE(after.find(call + "b.py:f\n"), std::string::npos) << after;
    EXPECT_EQ(after.find("-> a.py:f\n"), std::string::npos) << after;
}

// `var a = require("./a"), b = require("./b")` opens many a file of Node's older code.
TEST(SeveralModules, OfOneScriptDeclarationHaveTheirOwnNames) {
    const std::string whole = "function one() { a.f(); a.only(); }\nfunction two() { b.f(); }\n"
                              "function three() { b.g(); }\n";
    const std::string taken = "function one() { f(); }\nfunction two() { h(); }\n"
                              "function three() { g(); }\n";

    struct Written {
        std::string together;
        std::string apart;
        std::string use;
    };

    for (const std::string ext : {".js", ".ts", ".tsx"}) {
        for (const auto& w : std::vector<Written>{
                 {"const a = require('./a'), b = require('./b');\n",
                  "const a = require('./a');\nconst b = require('./b');\n", whole},
                 {"var a = require('./a'),\n    n = 1,\n    b = require('./b');\n",
                  "var a = require('./a');\nvar n = 1;\nvar b = require('./b');\n", whole},
                 {"const { f } = require('./a'), { f: h, g } = require('./b');\n",
                  "const { f } = require('./a');\nconst { f: h, g } = require('./b');\n", taken},
                 {"const { f } = await import('./a'), { f: h, g } = await import('./b');\n",
                  "const { f } = await import('./a');\n"
                  "const { f: h, g } = await import('./b');\n",
                  taken + "export {};\n"}}) {
            SCOPED_TRACE(ext + " " + w.together);
            const auto with = [&](const std::string& head) {
                return edges({{"a" + ext, "export function f() {}\nexport function only() {}\n"},
                              {"b" + ext, "export function f() {}\nexport function g() {}\n"},
                              {"u" + ext, head + w.use}});
            };
            const auto found = with(w.together);
            EXPECT_EQ(found, with(w.apart));
            const auto calls = [&](const std::string& from, const std::string& to) {
                const auto line = "u" + ext + ":" + from + " -calls[resolved]-> " + to + "\n";
                return found.find(line) != std::string::npos;
            };
            EXPECT_TRUE(calls("one", "a" + ext + ":f")) << found;
            EXPECT_TRUE(calls("two", "b" + ext + ":f")) << found;
            EXPECT_FALSE(calls("two", "a" + ext + ":f")) << found;
            EXPECT_TRUE(calls("three", "b" + ext + ":g")) << found;
        }
    }
}

TEST(SeveralModules, OfAPhpUseHaveTheirOwnNames) {
    const Files classes{
        {"B.php", "<?php\nnamespace A;\nclass B { public static function run() {} }\n"},
        {"D.php", "<?php\nnamespace A;\nclass D { public static function run() {} }\n"}};
    const std::string head = "<?php\nnamespace U;\n";
    const std::string use = "function one() { B::run(); }\nfunction two() { D::run(); }\n";
    for (const std::string together : {"use A\\B, A\\D;\n", "use A\\{B, D};\n"}) {
        expect_same(classes, "u.php", head + together + use, head + "use A\\B;\nuse A\\D;\n" + use,
                    {"u.php:U\\one -calls[resolved]-> B.php:A\\B::run",
                     "u.php:U\\two -calls[resolved]-> D.php:A\\D::run"},
                    {"u.php:U\\two -calls[resolved]-> B.php:A\\B::run"});
    }
}

TEST(SeveralModules, OfAScalaImportHaveTheirOwnNames) {
    const std::string use =
        "class Use {\n  def one(): Int = X.run()\n  def two(): Int = Y.run()\n}\n";
    expect_same({{"X.scala", "package a\nobject X { def run(): Int = 1 }\n"},
                 {"Y.scala", "package b\nobject Y { def run(): Int = 1 }\n"}},
                "U.scala", "package c\nimport a.X, b.Y\n" + use,
                "package c\nimport a.X\nimport b.Y\n" + use,
                {"U.scala:Use.one -calls[resolved]-> X.scala:X.run",
                 "U.scala:Use.two -calls[resolved]-> Y.scala:Y.run"},
                {"U.scala:Use.two -calls[resolved]-> X.scala:X.run"});
}

TEST(SeveralModules, OfARustUseHaveTheirOwnNames) {
    const std::string head = "mod a;\nmod b;\nmod c {\n";
    const std::string use = "fn one() { a::f(); }\nfn two() { b::f(); }\n}\n";
    expect_same({{"src/a.rs", "pub fn f() {}\n"}, {"src/b.rs", "pub fn f() {}\n"}}, "src/lib.rs",
                head + "use crate::{a, b};\n" + use, head + "use crate::a;\nuse crate::b;\n" + use,
                {"src/lib.rs:c::one -calls[resolved]-> src/a.rs:f",
                 "src/lib.rs:c::two -calls[resolved]-> src/b.rs:f"},
                {"src/lib.rs:c::two -calls[resolved]-> src/a.rs:f"});
}

TEST(SeveralModules, OfAnElixirAliasHaveTheirOwnNames) {
    const std::string use = "  def one(x), do: B.run(x)\n  def two(x), do: C.run(x)\nend\n";
    expect_same({{"b.ex", "defmodule A.B do\n  def run(x), do: x\nend\n"},
                 {"c.ex", "defmodule A.C do\n  def run(x), do: x\nend\n"}},
                "u.ex", "defmodule U do\n  alias A.{B, C}\n" + use,
                "defmodule U do\n  alias A.B\n  alias A.C\n" + use,
                {"u.ex:U.one -calls[resolved]-> b.ex:A.B.run",
                 "u.ex:U.two -calls[resolved]-> c.ex:A.C.run"},
                {"u.ex:U.two -calls[resolved]-> b.ex:A.B.run"});
}

TEST(SeveralModules, OfAGoGroupHaveTheirOwnNames) {
    const std::string use = "func one() { a.F() }\nfunc two() { b.F() }\n";
    expect_same({{"go.mod", "module m\n"},
                 {"a/a.go", "package a\nfunc F() {}\n"},
                 {"b/b.go", "package b\nfunc F() {}\n"}},
                "u.go", "package m\nimport (\"m/a\"; \"m/b\")\n" + use,
                "package m\nimport \"m/a\"\nimport \"m/b\"\n" + use,
                {"u.go:one -calls[resolved]-> a/a.go:F", "u.go:two -calls[resolved]-> b/b.go:F"},
                {"u.go:two -calls[resolved]-> a/a.go:F"});
}

TEST(SeveralModules, OfAClojureRequireAreEachImported) {
    const std::string use = "(defn go [] (y/g 1))\n";
    expect_same({{"a.clj", "(ns a)\n(defn f [x] x)\n"}, {"b.clj", "(ns b)\n(defn g [x] x)\n"}},
                "u.clj", "(ns u (:require [a :as x] [b :as y]))\n" + use,
                "(ns u (:require [a :as x]) (:require [b :as y]))\n" + use,
                {"u.clj -imports[resolved]-> a.clj", "u.clj -imports[resolved]-> b.clj"});
}

TEST(SeveralModules, OfAMakeIncludeAreEachImported) {
    const std::string rule = "all:\n\techo\n";
    expect_same({{"a.mk", "A = 1\n"}, {"b.mk", "B = 1\n"}}, "Makefile",
                "include a.mk b.mk\n" + rule, "include a.mk\ninclude b.mk\n" + rule,
                {"Makefile -imports[resolved]-> a.mk", "Makefile -imports[resolved]-> b.mk"});
}

TEST(SeveralModules, AreARowEachAtTheirPartOfTheStatement) {
    EXPECT_EQ(imports("python", "import a.b, c as d\nimport e\n"),
              (Lines{"a.b a.b @ a.b", "c d @ c as d", "e e @ import e"}));
    EXPECT_EQ(imports("python", "from a import b, c as d\n"),
              Lines{"a b d @ from a import b, c as d"});
    EXPECT_EQ(imports("javascript", "const a = require('./a'), { b } = require('./b');\n"),
              (Lines{"./a a @ a = require('./a')", "./b b @ { b } = require('./b')"}));
    EXPECT_EQ(imports("julia", "using A, B\n"), (Lines{"A @ A", "B @ B"}));
    EXPECT_EQ(imports("scss", "@import 'a', 'b', 'c';\n@import 'd';\n"),
              (Lines{"a @ 'a'", "b @ 'b'", "c @ 'c'", "d @ @import 'd';"}));
    const std::string list = "local a, b = require('a'), require('b')"; // no part has a name in it
    EXPECT_EQ(imports("lua", list + "\n"), (Lines{"a a @ " + list, "b b @ " + list}));
    EXPECT_EQ(imports("lua", "local a = require('a'), require('b')\n"),
              (Lines{"a a @ local a = require('a'), require('b')", "b @ require('b')"}));
}

// Its pieces stand in one argument.
TEST(SeveralModules, AreNotThePiecesOfAString) {
    EXPECT_EQ(imports("ruby", "require \"a/#{b}/c\"\n"), Lines{"a/ @ require \"a/#{b}/c\""});
}

// The names stand in one list and the modules in another: a name has the module at its place.
TEST(SeveralModules, OfALuaListHaveTheirOwnNames) {
    const std::string use = "local function one() a.f() end\nlocal function two() b.f() end\n"
                            "local function three() b.only() end\nreturn { one, two, three }\n";
    for (const std::string ext : {".lua", ".luau"}) {
        const std::string module = "local M = {}\nfunction M.f() end\n";
        const Files modules{{"a" + ext, module + "function M.only() end\nreturn M\n"},
                            {"b" + ext, module + "return M\n"}};
        const auto u = "u" + ext;
        const std::string a = ext == ".lua" ? "require('a')" : "require('./a')";
        const std::string b = ext == ".lua" ? "require 'b'" : "require './b'";
        const auto first = u + ":one -calls[resolved]-> a" + ext + ":M.f";
        const auto second = u + ":two -calls[resolved]-> b" + ext + ":M.f";
        const Lines never{u + ":two -calls[resolved]-> a" + ext + ":M.f",
                          u + ":three -calls[resolved]-> a" + ext + ":M.only"};
        const auto apart = "local a = " + a + "\nlocal b = " + b + "\n";
        expect_same(modules, u, "local a, b = " + a + ", " + b + "\n" + use, apart + use,
                    {u + " -imports[resolved]-> b" + ext, first, second}, never);
        expect_same(modules, u,
                    "local a <const>, -- the first\n  b <const> = " + a + ", --[[ , ]] " + b +
                        "\n" + use,
                    apart + use, {first, second}, never);
        expect_same(modules, u, "local n, a, m, b = 1, " + a + ", f(1, 2), " + b + "\n" + use,
                    "local n, m = 1, f(1, 2)\n" + apart + use, {first, second}, never);
        expect_same(modules, u, "local a, b = " + a + "\n" + use, "local a = " + a + "\n" + use,
                    {first}, never);
    }
}

// More names than a query may hold matches open (kDefaultMatchLimit, twice for these), each on a
// line of its own, as a generator writes them: one long line is a minified file, which is not read
// (skip_policy.hpp). And as many as Lua allows, 200, on one line of a file that is written by hand.
TEST(SeveralModules, OfALongLuaListAreEachFoundAndCostTheFileNothing) {
    struct Written {
        std::uint32_t names;
        std::string comma;
        std::string rest; // of the file
    };

    std::string by_hand;
    for (int i = 0; i < 40; ++i) {
        by_hand += "after.go(" + std::to_string(i) + ")\n";
    }
    for (const auto& w : std::vector<Written>{{2 * parse::kDefaultMatchLimit + 1, ",\n  ", ""},
                                              {200, ", ", by_hand}}) {
        SCOPED_TRACE(w.names);
        std::string names;
        std::string modules;
        for (std::uint32_t i = 0; i < w.names; ++i) {
            const auto name = "m" + std::to_string(i);
            names += (i == 0 ? "" : w.comma) + name;
            modules += (i == 0 ? "" : w.comma) + "require '" + name + "'";
        }
        const auto f =
            test::extract("lua", "local before = require 'before'\nlocal " + names + " = " +
                                     modules + "\nlocal after = require 'after'\n" + w.rest +
                                     "function run() after.go() end\n");
        ASSERT_EQ(f.skip, extract::SkipReason::none);
        EXPECT_FALSE(f.partial);
        ASSERT_EQ(f.imports.size(), w.names + 2);
        for (std::uint32_t i = 0; i < f.imports.size(); ++i) { // `before` and `after` too
            ASSERT_EQ(f.imports.bound_count[i], 1U) << i;
            ASSERT_EQ(f.str(f.imports.bound_names[f.imports.first_bound[i]]),
                      f.str(f.imports.spec[i]));
        }
        EXPECT_EQ(f.str(f.imports.spec.front()), "before");
        EXPECT_EQ(f.str(f.imports.spec.back()), "after");
        ASSERT_EQ(f.defs.size(), 1U);
        EXPECT_EQ(f.str(f.defs.name.front()), "run");
    }
}

// The grammar of SCSS has no such list, and what it cannot read holds all but the last.
TEST(SeveralModules, OfAnScssListAreEachImported) {
    const std::string use = ".u { @include m; }\n";
    const Files sheets{{"a.scss", "@mixin m { color: red; }\n"},
                       {"b.scss", ".b { color: red; }\n"},
                       {"c.scss", ".c { color: red; }\n"}};
    const Lines each{"u.scss -imports[resolved]-> a.scss", "u.scss -imports[resolved]-> b.scss",
                     "u.scss -imports[resolved]-> c.scss"};
    const std::string apart = "@import \"a\";\n@import \"b\";\n@import \"c\";\n" + use;
    for (const std::string together :
         {"@import \"a\", \"b\", \"c\";\n",
          "@import\n  // the first\n  'a',\n  // 'd',\n  'b', /* the last */\n  'c';\n"}) {
        expect_same(sheets, "u.scss", together + use, apart, each);
    }
}

TEST(SeveralModules, OfAPowershellListAreEachImported) {
    const std::string use = "Get-G\n";
    expect_same({{"a.psm1", "function Get-F { }\n"},
                 {"b.psm1", "function Get-F { }\n"},
                 {"c.psm1", "function Get-G { }\n"}},
                "u.ps1", "Import-Module ./a.psm1, ./b.psm1, ./c.psm1 -Force\n" + use,
                "Import-Module ./a.psm1\nImport-Module ./b.psm1\nImport-Module ./c.psm1\n" + use,
                {"u.ps1 -imports[resolved]-> a.psm1", "u.ps1 -imports[resolved]-> b.psm1",
                 "u.ps1 -imports[resolved]-> c.psm1"});
}

// Taken apart from a list that is one value: which name is whose is not read, so each is a guess
// (docs/analysis/known-limits.md).
TEST(SeveralModules, OfAListThatIsTakenApartAreGuesses) {
    const Files scripts{{"a.js", "export function f() {}\n"}, {"b.js", "export function f() {}\n"}};
    for (const std::string list : {"[require('./a'), require('./b')]",
                                   "await Promise.all([import('./a'), import('./b')])"}) {
        SCOPED_TRACE(list);
        auto files = scripts;
        files["u.js"] = "const [a, b] = " + list + ";\nfunction two() { b.f(); }\n";
        const auto found = edges(files);
        EXPECT_NE(found.find("u.js -imports[resolved]-> b.js\n"), std::string::npos) << found;
        EXPECT_EQ(found.find("u.js:two -calls[resolved]"), std::string::npos) << found;
    }
    const auto zig =
        edges({{"a.zig", "pub fn f() void {}\n"},
               {"b.zig", "pub fn f() void {}\n"},
               {"u.zig", "const a, const b = .{ @import(\"a.zig\"), @import(\"b.zig\") };\n"
                         "fn two() void { b.f(); }\n"}});
    EXPECT_EQ(zig.find("u.zig:two -calls[resolved]"), std::string::npos) << zig;
}

} // namespace
