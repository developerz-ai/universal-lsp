// What an import binds, and where: a loop's own binding, a Python `global`, an
// explicit `default`, a `require` some local shadows. A binding the file does not
// prove is a candidate or nothing, never a certain edge.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g;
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

// Which module's default export is not known: the name it is imported under is a
// guess at it.
TEST(ScriptImports, AnExplicitDefaultIsNoNameOfTheModule) {
    const auto found =
        edges({{"a.ts", "export default function f() {}\nexport function run() {}\n"},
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
    graph::CodeGraph g;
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

} // namespace
