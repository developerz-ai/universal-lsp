// An import inside a function, a block or a class binds its name there alone,
// in every language that allows one; which of several binds it, or none, is
// never guessed.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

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

const std::string kPy = "def f(): ...\nclass T:\n    def go(self): ...\n";

TEST(PythonImports, AreTheFunctionsThatHasThem) {
    const auto found = edges({{"a.py", kPy},
                              {"b.py", kPy},
                              {"u.py", "from a import f\n"
                                       "def inner():\n    if 1:\n        from b import f\n"
                                       "    def deep():\n        f()\n    f()\n"
                                       "def outer():\n    f()\n"
                                       "def alone():\n    import b\n    b.f()\n"
                                       "def other():\n    b.f()\n"}});
    expect(found, "u.py:inner -calls[resolved]-> b.py:f");
    expect(found, "u.py:inner.deep -calls[resolved]-> b.py:f");
    expect(found, "u.py:outer -calls[resolved]-> a.py:f");
    expect_no(found, "u.py:outer -calls[resolved]-> b.py:f");
    expect(found, "u.py:alone -calls[resolved]-> b.py:f");
    expect_no(found, "u.py:other -calls[resolved]");
}

TEST(PythonImports, OfAClassAreNotItsMethods) {
    const auto found = edges({{"a.py", kPy},
                              {"b.py", kPy},
                              {"u.py", "from a import f\nclass C:\n    from b import f\n"
                                       "    x = f()\n    def m(self):\n        f()\n"}});
    expect(found, "u.py:C.m -calls[resolved]-> a.py:f");
    expect_no(found, "u.py:C.m -calls[resolved]-> b.py:f");
}

// A class body is no scope of what is nested in it: a nested class skips it as a
// method does.
TEST(PythonImports, OfAClassAreNotItsNestedClasses) {
    const auto found = edges({{"a.py", kPy},
                              {"b.py", kPy},
                              {"u.py", "from a import f\nclass Outer:\n    from b import f\n"
                                       "    class Inner:\n        x = f()\n"
                                       "        def m(self):\n            f()\n"}});
    expect_no(found, "-> b.py:f");
    expect(found, "u.py:Outer.Inner.m -calls[resolved]-> a.py:f");
    expect(found, "u.py:Outer.Inner.x -calls[resolved]-> a.py:f");
}

// So is a class it declares: only its own body sees the name bare.
TEST(PythonNames, OfAClassBodyAreNotSeenInWhatItHolds) {
    const auto found = edges({{"u.py", "class Helper:\n    pass\n"
                                       "class Outer:\n    class Helper:\n        pass\n"
                                       "    made = Helper()\n"
                                       "    class Inner:\n        x = Helper()\n"
                                       "    def m(self):\n        Helper()\n"}});
    expect(found, "u.py:Outer.made -calls[resolved]-> u.py:Outer.Helper");
    expect(found, "u.py:Outer.Inner.x -calls[resolved]-> u.py:Helper");
    expect(found, "u.py:Outer.m -calls[resolved]-> u.py:Helper");
    expect_no(found, "Inner.x -calls[resolved]-> u.py:Outer.Helper");
    expect_no(found, "Outer.m -calls[resolved]-> u.py:Outer.Helper");
}

// `from pkg import mod` is the package's `mod` when it has one; the submodule when it has none,
// and once anything has imported that: a test runner, `import_module`, a file of another project.
TEST(PythonImports, APackagesOwnNameWinsOverItsSubmoduleUntilThatIsImported) {
    const Files files{{"pkg/__init__.py", "class mod:\n    @staticmethod\n    def f(): ...\n"},
                      {"pkg/mod.py", "def f(): ...\n"},
                      {"u.py", "from pkg import mod\ndef go():\n    mod.f()\n"}};
    const auto found = edges(files);
    expect(found, "u.py:go -calls_candidate[heuristic of 2]-> pkg/__init__.py:mod.f");
    expect(found, "u.py:go -calls_candidate[heuristic of 2]-> pkg/mod.py:f");
    auto first = files; // the package itself runs it, and then has its own
    first["pkg/__init__.py"] = "from . import mod\n\n\n" + files.at("pkg/__init__.py");
    expect(edges(first), "u.py:go -calls[resolved]-> pkg/__init__.py:mod.f");
    expect_no(edges(first), "-> pkg/mod.py:f");
    auto plain = files;
    plain["pkg/__init__.py"] = "\n";
    expect(edges(plain), "u.py:go -calls[resolved]-> pkg/mod.py:f");
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, plain);
    test::feed(g, "pkg/__init__.py", files.at("pkg/__init__.py"));
    g.settle();
    expect(test::reference_edges(g),
           "u.py:go -calls_candidate[heuristic of 2]-> pkg/__init__.py:mod.f");
}

TEST(PythonImports, TwoOfOneNameInOnePlaceAreCandidates) {
    const auto found = edges(
        {{"a.py", kPy},
         {"b.py", kPy},
         {"u.py", "try:\n    from a import f\nexcept ImportError:\n    from b import f\n"
                  "def go():\n    f()\n"},
         {"v.py", "try:\n    from fastlib import f\nexcept ImportError:\n    from a import f\n"
                  "def go():\n    f()\n"}});
    expect(found, "u.py:go -calls_candidate[heuristic of 2]-> a.py:f");
    expect(found, "u.py:go -calls_candidate[heuristic of 2]-> b.py:f");
    expect(found, "v.py:go -calls_candidate[heuristic of 1]-> a.py:f");
    expect_no(found, "go -calls[resolved]");
}

TEST(PythonImports, ATypeNamedInAFunctionIsThatFunctions) {
    const auto found = edges({{"a.py", kPy},
                              {"b.py", kPy},
                              {"u.py", "from a import T\n"
                                       "def one():\n    from b import T\n    t = T()\n    t.go()\n"
                                       "def two():\n    t = T()\n    t.go()\n"}});
    expect(found, "u.py:one -calls[resolved]-> b.py:T.go");
    expect(found, "u.py:two -calls[resolved]-> a.py:T.go");
    expect_no(found, "u.py:two -calls[resolved]-> b.py:T.go");
}

TEST(PythonImports, MovedIntoAFunctionTheyReachNoOtherFile) {
    const std::string lib = "def make() -> T: ...\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.py", kPy},
                   {"lib.py", "from a import T\n" + lib},
                   {"u.py", "from lib import make\ndef go():\n    make().go()\n"}});
    expect(test::reference_edges(g), "u.py:go -calls[resolved]-> a.py:T.go");
    test::feed(g, "lib.py", lib + "def own():\n    from a import T\n");
    g.settle();
    expect_no(test::reference_edges(g), "u.py:go -calls[resolved]-> a.py:T.go");
}

TEST(ScriptImports, ARequireIsItsBlocks) {
    const std::string lib = "export function f() {}\n";
    for (const std::string ext : {".js", ".ts"}) {
        SCOPED_TRACE(ext);
        const auto found =
            edges({{"a" + ext, lib},
                   {"b" + ext, lib},
                   {"u" + ext, "const x = require('./a');\n"
                               "function inner() { const x = require('./b'); x.f(); }\n"
                               "function named() { const { f } = require('./b'); f(); }\n"
                               "function outer() { x.f(); }\n"
                               "function other() { f(); }\n"}});
        const auto call = [&ext](const std::string& from, const std::string& to) {
            std::string line = "u";
            line.append(ext).append(":").append(from).append(" -calls[resolved]");
            return to.empty() ? line : line.append("-> ").append(to).append(ext).append(":f");
        };
        expect(found, call("inner", "b"));
        expect(found, call("named", "b"));
        expect(found, call("outer", "a"));
        expect_no(found, call("outer", "b"));
        expect_no(found, call("other", ""));
    }
}

// A TypeScript namespace is a function underneath: its `var` is its own.
TEST(ScriptImports, AVarIsItsNamespaces) {
    const std::string lib = "export function f() {}\n";
    const auto found =
        edges({{"a.ts", lib},
               {"b.ts", lib},
               {"u.ts", "const x = require('./a');\n"
                        "namespace N { var x = require('./b'); export function in_() { x.f(); } }\n"
                        "function out() { x.f(); }\n"}});
    expect(found, "u.ts:out -calls[resolved]-> a.ts:f");
    expect_no(found, "u.ts:out -calls[resolved]-> b.ts:f");
    expect_no(found, "u.ts:out -calls_candidate");
    expect(found, "u.ts:N.in_ -calls[resolved]-> b.ts:f");
}

// `var` belongs to its function, or the script: the block it is written in ends
// before its name does. `let` and `const` end with their block.
TEST(ScriptImports, AVarIsItsFunctions) {
    const std::string lib = "export function f() {}\n";
    for (const std::string ext : {".js", ".ts"}) {
        SCOPED_TRACE(ext);
        const auto found =
            edges({{"a" + ext, lib},
                   {"b" + ext, lib},
                   {"u" + ext, "const x = require('./a');\n"
                               "function run() { if (true) { var x = require('./b'); } x.f(); }\n"
                               "function block() { if (true) { let x = require('./b'); } x.f(); }\n"
                               "function other() { x.f(); }\n"
                               "if (true) { var y = require('./b'); }\n"
                               "function top() { y.f(); }\n"}});
        const auto call = [&ext](const std::string& from, const std::string& to) {
            return "u" + ext + ":" + from + " -calls[resolved]-> " + to + ext + ":f";
        };
        expect(found, call("run", "b"));
        expect_no(found, call("run", "a"));
        expect(found, call("block", "a"));
        expect(found, call("other", "a"));
        expect(found, call("top", "b"));
    }
}

TEST(LuaImports, ALocalIsItsBlocks) {
    const std::string lib = "local M = {}\nfunction M.f() end\nreturn M\n";
    const auto found = edges({{"a.lua", lib},
                              {"b.lua", lib},
                              {"u.lua", "local x = require(\"a\")\n"
                                        "function inner()\n  local x = require(\"b\")\n"
                                        "  x.f()\nend\nfunction outer()\n  x.f()\nend\n"}});
    expect(found, "u.lua:inner -calls[resolved]-> b.lua:M.f");
    expect(found, "u.lua:outer -calls[resolved]-> a.lua:M.f");
    expect_no(found, "u.lua:outer -calls[resolved]-> b.lua:M.f");
}

TEST(ZigImports, AConstIsItsBlocks) {
    const std::string lib = "pub fn f() void {}\n";
    const auto found = edges({{"a.zig", lib},
                              {"b.zig", lib},
                              {"u.zig", "const x = @import(\"a.zig\");\n"
                                        "fn inner() void { const y = @import(\"b.zig\"); y.f(); }\n"
                                        "fn outer() void { x.f(); }\n"
                                        "fn other() void { y.f(); }\n"}});
    expect(found, "u.zig:inner -calls[resolved]-> b.zig:f");
    expect(found, "u.zig:outer -calls[resolved]-> a.zig:f");
    expect_no(found, "u.zig:other -calls[resolved]");
}

// ---- an imported name that gets another one

TEST(RenamedImports, LeadToTheNameTheyRename) {
    const auto python = edges({{"a.py", "def f(): ...\ndef run(): ...\n"},
                               {"u.py", "from a import f as run\ndef go():\n    run()\n"}});
    expect(python, "u.py:go -calls[resolved]-> a.py:f");
    expect_no(python, "a.py:run");

    const std::string lib = "export function f() {}\nexport function run() {}\n";
    const auto script =
        edges({{"a.ts", lib},
               {"face.ts", "export { f as run } from './a';\n"},
               {"u.ts", "import { f as run } from './a';\nfunction go() { run(); }\n"},
               {"v.ts", "import { run } from './face';\nfunction go() { run(); }\n"},
               {"w.js", "const { f: run } = require('./a');\nfunction go() { run(); }\n"}});
    for (const std::string from : {"u.ts", "v.ts", "w.js"}) {
        expect(script, from + ":go -calls[resolved]-> a.ts:f");
    }
    expect_no(script, "a.ts:run");
}

// `export { f as run };`, with no source: a name for others alone, of what the module
// defines or imports.
TEST(RenamedExports, LeadToTheNameTheyRename) {
    for (const std::string ext : {".ts", ".tsx", ".js"}) {
        SCOPED_TRACE(ext);
        const auto found = edges({
            {"x" + ext, "function f() {}\nfunction run() {}\nfunction kept() {}\n"
                        "export { f as run, kept };\nfunction own() { run(); }\n"},
            {"y" + ext, "import { run, kept as held } from './x';\nexport { run as far, held };\n"},
            {"u" + ext, "import { run, kept } from './x';\nfunction go() { run(); kept(); }\n"},
            {"v" + ext, "import { far, held } from './y';\nfunction go() { far(); held(); }\n"},
        });
        for (const std::string from : {"u", "v"}) {
            expect(found, from + ext + ":go -calls[resolved]-> x" + ext + ":f");
            expect(found, from + ext + ":go -calls[resolved]-> x" + ext + ":kept");
        }
        expect(found, "x" + ext + ":own -calls[resolved]-> x" + ext + ":run");
        // The clause itself reads them.
        expect(found, "x" + ext + " -reads[resolved]-> x" + ext + ":f");
        expect(found, "x" + ext + " -reads[resolved]-> x" + ext + ":kept");
        expect_no(found, ":go -calls[resolved]-> x" + ext + ":run");
    }
    // What a module takes whole, or by default, has no name there.
    expect_no(edges({{"x.ts", "export function f() {}\nexport default function ns() {}\n"},
                     {"y.ts", "import * as ns from './x';\nexport { ns };\n"},
                     {"u.ts", "import { ns } from './y';\nfunction go() { ns(); }\n"}}),
              "u.ts:go -calls[resolved]");
    // A cycle ends.
    expect_no(edges({{"x.ts", "import { b } from './y';\nexport { b as a };\n"},
                     {"y.ts", "import { a } from './x';\nexport { a as b };\n"},
                     {"u.ts", "import { a } from './x';\nfunction go() { a(); }\n"}}),
              "u.ts:go -calls");
}

// ---- work

std::uint64_t work(const std::string& path, const std::string& text) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{path, text}});
    return g.resolver().stats().candidates_examined;
}

// PSR-4 autoloads classes: a function is found by its name, wherever it is declared.
TEST(PhpUseFunction, IsNotAClassImport) {
    const std::string shapes = "<?php\nnamespace App;\nfunction area() {}\nfunction edge() {}\n"
                               "class format {}\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"composer.json", R"({"autoload": {"psr-4": {"App\\": "src/"}}})"},
                {"lib/text.php", "<?php\nnamespace App;\nfunction format() {}\n"},
                {"src/format.php", shapes},
                {"src/LIMIT.php", "<?php\nnamespace App;\nconst LIMIT = 1;\n"},
                {"index.php", "<?php\nnamespace Web;\nuse function App\\format as fmt, App\\area;\n"
                              "use function App\\{edge as side, missing};\nuse const App\\LIMIT;\n"
                              "use App\\format;\n"
                              "function go(format $f) { fmt(); area(); side(); missing(); }\n"}});
    EXPECT_EQ(test::reference_edges(g),
              "index.php -imports[resolved]-> lib/text.php\n"
              "index.php -imports[resolved]-> src/LIMIT.php\n" // the constant's, by its name
              "index.php -imports[resolved]-> src/format.php\n"
              "index.php:Web\\go -calls[resolved]-> lib/text.php:App\\format\n"
              "index.php:Web\\go -calls[resolved]-> src/format.php:App\\area\n"
              "index.php:Web\\go -calls[resolved]-> src/format.php:App\\edge\n"
              "index.php:Web\\go -references[resolved]-> src/format.php:App\\format\n");
}

// A group mixes classes and functions: `use A\{B, function f as g}`.
TEST(PhpUseFunction, InAMixedGroupIsAFunctionImport) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"lib.php", "<?php\nnamespace Shop;\nfunction open() {}\nclass Item {}\n"},
                   {"index.php", "<?php\nuse Shop\\{Item, function open as load};\n"
                                 "function go(Item $i) { load(); }\n"}});
    const auto found = test::reference_edges(g);
    expect(found, "index.php:go -calls[resolved]-> lib.php:Shop\\open");
}

// PHP's function and namespace names are one whatever their case: through an alias,
// through the imported name as spelled, and through it in another case.
TEST(PhpUseFunction, NamesAFunctionInAnyCase) {
    const std::string lib = "<?php\nnamespace App;\nfunction format() {}\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"lib.php", lib},
                   {"index.php", "<?php\nuse function APP\\FORMAT as fmt;\n"
                                 "use function app\\Format;\n"
                                 "function alias() { fmt(); }\nfunction spelled() { Format(); }\n"
                                 "function other() { format(); }\n"}});
    const auto callers = {"alias", "spelled", "other"};
    auto found = test::reference_edges(g);
    for (const std::string from : callers) {
        expect(found, "index.php:" + from + " -calls[resolved]-> lib.php:App\\format");
    }
    expect_no(found, "external");
    // A declaration that comes later in another case is found too.
    test::feed(g, "lib.php", "<?php\nnamespace App;\n");
    g.settle();
    expect_no(test::reference_edges(g), "-> lib.php");
    test::feed(g, "lib.php", "<?php\nnamespace App;\nfunction FoRmAt() {}\n");
    g.settle();
    found = test::reference_edges(g);
    for (const std::string from : callers) {
        expect(found, "index.php:" + from + " -calls[resolved]-> lib.php:App\\FoRmAt");
    }
}

// A namespace of several parts is `Shop\Data::open`, and a bare call is the function
// always: a method of the name needs `$this->`.
TEST(PhpUseFunction, OfANestedNamespaceIsNotHiddenByAMethod) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(
        g, {{"lib.php", "<?php\nnamespace Shop\\Data;\nfunction open() {}\n"},
            {"index.php", "<?php\nnamespace Shop\\Reports;\n"
                          "use function Shop\\Data\\open;\nuse function SHOP\\data\\Open as o;\n"
                          "class Report {\n  public function open(bool $warm) {}\n"
                          "  public function plain() { open(); }\n"
                          "  public function renamed() { o(); }\n}\n"}});
    const auto found = test::reference_edges(g);
    for (const std::string from : {"plain", "renamed"}) {
        expect(found, "index.php:Shop\\Reports\\Report::" + from +
                          " -calls[resolved]-> lib.php:Shop\\Data\\open");
    }
    expect_no(found, "-> index.php:Shop\\Reports\\Report::open");
}

// Two files declare it (a polyfill, say): which one is loaded is not known.
TEST(PhpUseFunction, DeclaredTwiceIsACandidate) {
    const std::string text = "<?php\nnamespace App;\nfunction format() {}\n";
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"a.php", text},
                {"b.php", text},
                {"index.php", "<?php\nuse function App\\format;\nfunction go() { format(); }\n"}});
    EXPECT_EQ(test::reference_edges(g),
              "index.php -imports[resolved]-> a.php\n"
              "index.php -imports[resolved]-> b.php\n"
              "index.php:go -calls_candidate[heuristic of 2]-> a.php:App\\format\n"
              "index.php:go -calls_candidate[heuristic of 2]-> b.php:App\\format\n");
}

// Every function has a `repo` of its own, and an import of `f`.
TEST(ImportWork, AFunctionReadsNoOtherFunctionsNames) {
    const auto file = [](int n) {
        std::string out = "class Repo:\n    def find(self): ...\n";
        for (int i = 0; i < n; ++i) {
            out += "def go" + std::to_string(i) + "():\n    from b import f\n    repo = Repo()\n" +
                   "    f()\n    repo.gone()\n";
        }
        return out;
    };
    const auto few = work("a.py", file(40));
    EXPECT_GT(few, 40U) << "nothing is looked up";
    EXPECT_LT(work("a.py", file(400)), 12 * few);
}

TEST(ImportWork, ElixirReadsDefinitionsAndImportsOnce) {
    const auto file = [](int n) {
        std::string defs;
        std::string imports;
        for (int i = 0; i < n; ++i) {
            defs += "  def f" + std::to_string(i) + "(), do: 1\n";
            imports += "  import Shop.M" + std::to_string(i) + "\n";
        }
        return "defmodule Shop.Orders do\n" + defs + imports + "end\n";
    };
    EXPECT_LT(work("a.ex", file(400)), 12 * work("a.ex", file(40)) + 1);
}

} // namespace
