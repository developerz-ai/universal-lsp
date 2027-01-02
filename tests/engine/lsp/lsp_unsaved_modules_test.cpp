// A function of a module that is called by something else than its name, in a text that was never
// saved: on a value that holds the module, or by what the language calls the module without a word
// for it in an import. Where no import says what the function is called on, that is asked.
#include "lsp_program_fixture.hpp"

namespace ulsp::test {
namespace {

using Texts = std::map<std::string, std::string>;

const std::vector<UnsavedProgram>& programs() {
    static const Texts kScript{{"berth.ts", "export function tonnage() { return 1; }\n"}};
    static const std::pair<std::string, std::string> kFunction{"berth.ts", "function |tonnage"};
    static const Texts kCommon{
        {"berth.js", "function tonnage() { return 1; }\nmodule.exports = { tonnage };\n"}};
    static const std::pair<std::string, std::string> kCommonFunction{"berth.js",
                                                                     "function |tonnage"};
    static const Texts kPython{{"berth.py", "def tonnage(): return 1\n"}};
    static const std::pair<std::string, std::string> kDef{"berth.py", "def |tonnage"};
    static const std::vector<UnsavedProgram> kPrograms{
        {"AModuleThatIsAwaited",
         kScript,
         {{"new.ts", "const m = await import('./berth');\nm.tonnage();\nexport {};\n"}},
         kFunction,
         {"new.ts:2"}},
        {"AModuleThatIsReadInPlace",
         kScript,
         {{"new.ts", "(await import('./berth')).tonnage();\nexport {};\n"}},
         kFunction,
         {"new.ts:1"}},
        {"AModuleThatIsWaitedFor",
         kScript,
         {{"new.ts", "import('./berth').then((m) => m.tonnage());\nexport {};\n"}},
         kFunction,
         {"new.ts:1"}},
        {"AModuleThatIsHandedOn",
         kScript,
         {{"new.ts", "import * as berth from './berth';\n"
                     "function go(m: any) { return m.tonnage(); }\ngo(berth);\n"}},
         kFunction,
         {"new.ts:2"}},
        {"AModuleThatIsRequiredInPlace",
         kCommon,
         {{"new.js", "console.log(require('./berth').tonnage());\n"}},
         kCommonFunction,
         {"new.js:1"}},
        {"AModuleThatIsAssigned",
         kCommon,
         {{"new.js", "let m;\nfunction go() {\n  m = require('./berth');\n"
                     "  return m.tonnage();\n}\n"}},
         kCommonFunction,
         {"new.js:4"}},
        {"AnotherModuleThatIsAwaited",
         {{"berth.ts", "export function tonnage() { return 1; }\n"},
          {"crane.ts", "export function tonnage() { return 2; }\n"}},
         {{"new.ts", "const m = await import('./crane');\nm.tonnage();\nexport {};\n"}},
         kFunction,
         {"berth.ts:1"},
         true},
        {"AValueOfAFileThatLoadsNothing",
         kScript,
         {{"new.ts", "import './berth.css';\nfunction go(box: any) { return box.tonnage(); }\n"
                     "export { go };\n"}},
         kFunction,
         {"berth.ts:1"},
         true},
        {"WhatAScriptHandsOutItself",
         kCommon,
         {{"new.js", "module.exports.tonnage = 3;\nthis.tonnage;\n"}},
         kCommonFunction,
         {"berth.js:1", "berth.js:2"},
         true},
        {"PythonAModuleInAParameter",
         kPython,
         {{"new.py", "import berth\ndef go(m): return m.tonnage()\ngo(berth)\n"}},
         kDef,
         {"new.py:2"}},
        {"PythonAModuleByItsName",
         kPython,
         {{"new.py", "from importlib import import_module\n"
                     "import_module('berth').tonnage()\n"}},
         kDef,
         {"new.py:2"}},
        {"PythonAModuleInAClass",
         kPython,
         {{"new.py", "import berth\nclass Tug:\n    held = berth\n"
                     "    def go(self): return self.held.tonnage()\n"}},
         kDef,
         {"new.py:4"}},
        {"PythonAModuleOutOfAList",
         kPython,
         {{"new.py", "import berth\n[berth][0].tonnage()\n"}},
         kDef,
         {"new.py:2"}},
        // Whoever calls `go` may hand it the module.
        {"PythonAValueThatNothingTells",
         kPython,
         {{"new.py", "def go(m): return m.tonnage()\n"}},
         kDef,
         {"new.py:1"}},
        // A class of the workspace has one of the name: then that is the likelier.
        {"PythonAValueWhereAClassHasOne",
         {{"berth.py", "def tonnage(): return 1\n"},
          {"tug.py", "class Tug:\n    def tonnage(self): return 2\n"}},
         {{"new.py", "def go(m): return m.tonnage()\n"}},
         kDef,
         {"berth.py:1"},
         true},
        {"PythonAModuleOfALibrary",
         kPython,
         {{"new.py", "import sqlite3\nsqlite3.tonnage()\n"}},
         kDef,
         {"berth.py:1"},
         true},
        {"LuaAModuleInAParameter",
         {{"berth.lua", "local M = {}\nfunction M.tonnage() return 1 end\nreturn M\n"}},
         {{"new.lua", "local m = require('berth')\n"
                      "local function go(x) return x.tonnage() end\nprint(go(m))\n"}},
         {"berth.lua", "M.|tonnage"},
         {"new.lua:2"}},
        {"RustAPathFromTheCrate",
         {{"rust/Cargo.toml", "[package]\nname = \"quay\"\nversion = \"0.1.0\"\n"},
          {"rust/src/lib.rs", "mod berth;\nmod new;\n"},
          {"rust/src/berth.rs", "pub fn tonnage() -> i32 { 1 }\n"}},
         {{"rust/src/new.rs", "pub fn go() -> i32 {\n    crate::berth::tonnage()\n}\n"}},
         {"rust/src/berth.rs", "fn |tonnage"},
         {"rust/src/new.rs:2"}},
        {"RustANameOfTheStandardLibrary",
         {{"rust/Cargo.toml", "[package]\nname = \"quay\"\nversion = \"0.1.0\"\n"},
          {"rust/src/lib.rs", "mod berth;\nmod new;\n"},
          {"rust/src/berth.rs", "pub fn swap() -> i32 { 1 }\n"}},
         {{"rust/src/new.rs", "pub fn go(a: &mut i32, b: &mut i32) {\n"
                              "    std::mem::swap(a, b);\n}\n"}},
         {"rust/src/berth.rs", "fn |swap"},
         {"rust/src/berth.rs:1"},
         true},
        {"RustAModuleCalledAsOneOfTheStandardLibrary",
         {{"rust/Cargo.toml", "[package]\nname = \"quay\"\nversion = \"0.1.0\"\n"},
          {"rust/src/lib.rs", "pub fn go() {}\n"},
          {"rust/src/core.rs", "pub fn tonnage() -> i32 { 1 }\n"}},
         {{"rust/src/main.rs", "mod core;\nfn main() {\n    core::tonnage();\n}\n"}},
         {"rust/src/core.rs", "fn |tonnage"},
         {"rust/src/main.rs:3"}},
        {"JavaATypeByItsWholeName",
         {{"quay/Berth.java", "package quay;\nclass Berth {}\n"}},
         {{"quay/New.java", "package quay;\nclass New {\n  quay.Berth b = null;\n}\n"}},
         {"quay/Berth.java", "class |Berth"},
         {"quay/New.java:3"}},
        {"JavaATypeOfALibrary",
         {{"quay/Berth.java", "package quay;\nclass Berth {}\n"}},
         {{"app/New.java", "package app;\nimport com.other.Berth;\nclass New { Berth b; }\n"}},
         {"quay/Berth.java", "class |Berth"},
         {"quay/Berth.java:2"},
         true},
        {"KotlinAFunctionByItsWholeName",
         {{"quay/berth.kt", "package quay\nfun tonnage() = 1\n"}},
         {{"app/new.kt", "package app\nval n = quay.tonnage()\n"}},
         {"quay/berth.kt", "fun |tonnage"},
         {"app/new.kt:2"}},
        {"GoAFunctionOfAPackage",
         {{"port/go.mod", "module port\n"},
          {"port/berth/berth.go", "package berth\n\nfunc Tonnage() int { return 1 }\n"}},
         {{"port/new.go", "package main\n\nimport \"port/berth\"\n\n"
                          "func main() { println(berth.Tonnage()) }\n"}},
         {"port/berth/berth.go", "func |Tonnage"},
         {"port/new.go:5"}},
        {"CppAFunctionOfNoNamespace",
         {{"berth.hpp", "int tonnage(int a);\n"}},
         {{"new.cpp", "#include \"berth.hpp\"\nint n = ::tonnage(1);\n"}},
         {"berth.hpp", "int |tonnage"},
         {"new.cpp:2"}},
        {"OcamlAModuleThatIsAFile",
         {{"berth.ml", "let tonnage () = 1\n"}},
         {{"new.ml", "let n = Berth.tonnage ()\n"}},
         {"berth.ml", "let |tonnage"},
         {"new.ml:1"}},
        {"OcamlAModuleThatIsMadeOfAFile",
         {{"berth.ml", "let tonnage () = 1\n"}},
         {{"new.ml", "module B = Berth\nlet n = B.tonnage ()\n"}},
         {"berth.ml", "let |tonnage"},
         {"new.ml:2"}},
        {"OcamlAModuleOfTheFileItself",
         {{"berth.ml", "let tonnage () = 1\n"}},
         {{"new.ml", "module B = struct\n  let tonnage () = 2\nend\nlet n = B.tonnage ()\n"}},
         {"berth.ml", "let |tonnage"},
         {"berth.ml:1"},
         true},
        {"DartANamedImport",
         {{"berth.dart", "int tonnage() => 1;\n"}},
         {{"new.dart", "import 'berth.dart' as quay;\nint n = quay.tonnage();\n"}},
         {"berth.dart", "int |tonnage"},
         {"new.dart:2"}},
        {"GdscriptAScriptIsAnObject",
         {{"berth.gd", "extends Node\nfunc tonnage():\n\treturn 1\n"}},
         {{"new.gd", "extends Node\nfunc go(m):\n\treturn m.tonnage()\n"}},
         {"berth.gd", "func |tonnage"},
         {"new.gd:3"}},
    };
    return kPrograms;
}

class LspUnsavedModules : public LspUnsavedPrograms {};

TEST_P(LspUnsavedModules, WritesOrNamesEachPlace) {
    writes_or_names_each_place();
}

INSTANTIATE_TEST_SUITE_P(Programs, LspUnsavedModules, testing::ValuesIn(programs()), program_name);

} // namespace
} // namespace ulsp::test
