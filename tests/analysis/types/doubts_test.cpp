// A value nothing types stays unknown (types/doubts.hpp): what is assigned to its name
// later, or at another place, is no proof of what the name held before. Each program calls
// `run` of a value that may be a `First`, a `Second` or something else; no edge from `use`
// may be certain. The counter-examples below hold a proof, and keep it.
#include "../project.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

struct Program {
    std::string name;
    std::string file;
    std::string body; // after the classes
};

void PrintTo(const Program& p, std::ostream* out) {
    *out << p.name;
}

std::string classes(const std::string& file) {
    if (file.ends_with(".py")) {
        return "class First:\n    def run(self):\n        return 1\n\n\n"
               "class Second:\n    def run(self):\n        return 2\n\n\n";
    }
    if (file.ends_with(".lua")) {
        return "local First = {}\nFirst.__index = First\n"
               "function First.new() return setmetatable({}, First) end\nfunction First:run() end\n"
               "local Second = {}\nSecond.__index = Second\n"
               "function Second.new() return setmetatable({}, Second) end\n"
               "function Second:run() end\n";
    }
    if (file.ends_with(".swift")) {
        return "class First { func run() {} }\nclass Second { func run() {} }\n";
    }
    return "class First { run() { return 1; } }\nclass Second { run() { return 2; } }\n";
}

std::string edges(const Program& p) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{p.file, classes(p.file) + p.body}});
    return test::reference_edges(g);
}

class Doubtful : public testing::TestWithParam<Program> {};

TEST_P(Doubtful, NoCertainEdgeFromTheUse) {
    const auto found = edges(GetParam());
    for (const std::string type : {"First", "Second"}) {
        for (const std::string sep : {".", "::", ":"}) {
            EXPECT_EQ(found.find("[resolved]-> " + GetParam().file + ":" + type + sep + "run"),
                      std::string::npos)
                << found;
        }
    }
}

const std::vector<Program> doubtful{
    // The reproduction: the call stands before the assignment.
    {"PythonParameter", "a.py",
     "def use(api):\n    api.run()\n    api = Second()\n    return api\n"},
    {"JavaScriptParameter", "a.js",
     "export function use(api) { api.run(); api = new Second(); return api; }\n"},
    {"TypeScriptParameter", "a.ts",
     "export function use(api) { api.run(); api = new Second(); return api; }\n"},
    {"LuaParameter", "a.lua",
     "local function use(api)\n  api:run()\n  api = Second.new()\n  return api\nend\n"},
    // Variations: where else a value nothing types meets one of a known type.
    {"PythonCallResult", "a.py",
     "def use():\n    api = make()\n    api.run()\n    api = Second()\n"},
    {"PythonBranch", "a.py",
     "def use(api, flag):\n    if flag:\n        api = Second()\n    api.run()\n"},
    {"PythonDefault", "a.py", "def use(api=Second()):\n    api.run()\n"},
    {"PythonAlias", "a.py",
     "def use(api):\n    other = api\n    other.run()\n    api = Second()\n"},
    {"PythonTwoReturns", "a.py",
     "def pick(api):\n    if api:\n        return api\n    return Second()\n\n\n"
     "def use(x):\n    pick(x).run()\n"},
    {"PythonList", "a.py", "def use(api):\n    all = [api, Second()]\n    all[0].run()\n"},
    {"PythonFieldOfTwoWrites", "a.py",
     "class Box:\n    def __init__(self, api):\n        self.api = api\n\n"
     "    def reset(self):\n        self.api = Second()\n\n"
     "    def use(self):\n        self.api.run()\n"},
    {"PythonFieldOfTwoClasses", "a.py",
     "class Box:\n    def a(self):\n        self.api = First()\n\n"
     "    def b(self):\n        self.api = Second()\n\n"
     "    def use(self):\n        self.api.run()\n"},
    {"JavaScriptFieldOfTwoClasses", "a.js",
     "class Box {\n  a() { this.api = new First(); }\n  b() { this.api = new Second(); }\n"
     "  use() { this.api.run(); }\n}\n"},
    {"JavaScriptDefault", "a.js", "export function use(api = new Second()) { api.run(); }\n"},
    {"JavaScriptClosure", "a.js",
     "export function use(api) { const go = () => api.run(); api = new Second(); go(); }\n"},
    // A name that is given something else by no assignment.
    {"PythonMatchCapture", "a.py",
     "def use(x):\n    api = Second()\n    match x:\n        case api:\n            pass\n"
     "    api.run()\n"},
    {"PythonMatchInAClassPattern", "a.py",
     "def use(x):\n    api = Second()\n    match x:\n        case First(kind=api):\n"
     "            pass\n    api.run()\n"},
    {"PythonMatchAs", "a.py",
     "def use(x):\n    api = Second()\n    match x:\n        case First() as api:\n"
     "            pass\n    api.run()\n"},
    {"PythonMatchRest", "a.py",
     "def use(x):\n    api = Second()\n    match x:\n        case [1, *api]:\n"
     "            pass\n    api.run()\n"},
    {"PythonImportInAFunction", "a.py",
     "def use():\n    api = Second()\n    from lib import api\n    api.run()\n"},
    {"PythonImportThatHidesTheFilesOwn", "a.py",
     "api = Second()\n\n\ndef use():\n    from lib import api\n    api.run()\n"},
    {"PythonImportOrElse", "a.py",
     "try:\n    from lib import api\nexcept ImportError:\n    api = Second()\n\n\n"
     "def use():\n    api.run()\n"},
    {"PythonStarImport", "a.py",
     "def use():\n    api.run()\n\n\napi = Second()\nfrom lib import *\napi.run()\n"},
    {"PythonStarImportInAFunction", "a.py", // Python 2
     "def use():\n    api = Second()\n    from lib import *\n    api.run()\n"},
    {"PythonLoopVariable", "a.py",
     "def use(xs):\n    api = Second()\n    while xs:\n        api.run()\n"
     "        for api in xs:\n            pass\n"},
    {"PythonWithTarget", "a.py",
     "def use(xs):\n    api = Second()\n    while xs:\n        api.run()\n"
     "        with xs as api:\n            pass\n"},
    {"PythonTupleOfAGlobal", "a.py",
     "api = Second()\n\n\ndef put():\n    global api\n    api, n = make(), 1\n\n\n"
     "def use():\n    api.run()\n"},
    {"PythonGlobalWrittenAbove", "a.py",
     "def put():\n    global api\n    api = make()\n\n\napi = Second()\n\n\n"
     "def use():\n    api.run()\n"},
    {"PythonCompoundAssignment", "a.py",
     "def use(x):\n    api = Second()\n    api += x\n    api.run()\n"},
    {"PythonTupleOfAField", "a.py",
     "class Box:\n    def __init__(self):\n        self.api = Second()\n\n"
     "    def put(self):\n        self.api, n = make(), 1\n\n"
     "    def use(self):\n        self.api.run()\n"},
    {"PythonFieldOfAnObjectNothingTypes", "a.py",
     "class Box:\n    def __init__(self):\n        self.api = Second()\n\n"
     "    def use(self):\n        self.api.run()\n\n\ndef put(box):\n    box.api = First()\n"},
    {"JavaScriptOrAssignment", "a.js",
     "export function use() { let api = new Second(); api ||= make(); api.run(); }\n"},
    {"JavaScriptFieldOrAssignment", "a.js",
     "class Box {\n  constructor() { this.api = new Second(); }\n"
     "  put() { this.api ?\?= make(); }\n  use() { this.api.run(); }\n}\n"},
    {"JavaScriptPrivateFieldOfAnotherObject", "a.js",
     "class Box {\n  #api = new Second();\n  put(o) { o.#api = new First(); }\n"
     "  use() { this.#api.run(); }\n}\n"},
    {"PythonPrivateFieldOfAnotherObject", "a.py",
     "class Box:\n    def __init__(self):\n        self.__api = Second()\n\n"
     "    def put(self, other):\n        other.__api = First()\n\n"
     "    def use(self):\n        self.__api.run()\n"},
    {"JavaScriptDestructuring", "a.js",
     "export function use(xs) {\n  let api = new Second();\n"
     "  while (xs) { api.run(); [api] = xs; }\n}\n"},
    {"JavaScriptLoopOverAnOuterName", "a.js",
     "export function use(xs) {\n  let api = new Second();\n"
     "  while (xs) { api.run(); for (api of xs) {} }\n}\n"},
    {"JavaScriptFunctionAboveTheName", "a.js",
     "function put() { api = make(); }\nlet api = new Second();\n"
     "export function use() { api.run(); }\n"},
    {"LuaSecondValue", "a.lua",
     "local function use()\n  local api = Second.new()\n  err, api = make()\n  api:run()\nend\n"},
    {"LuaSecondValueOfALocal", "a.lua",
     "local function use()\n  local err, api = make()\n  api:run()\n  api = Second.new()\nend\n"},
    {"PythonLoopNameAssignedInTheLoop", "a.py",
     "def use(xs: list[Second]):\n    for api in xs:\n        api = make(api)\n"
     "        api.run()\n"},
    {"PythonLoopNameOfAnotherType", "a.py",
     "def use(xs: list[First]):\n    api = Second()\n    while xs:\n        api.run()\n"
     "        for api in xs:\n            pass\n"},
    {"JavaScriptLoopNameAssignedInTheLoop", "a.js",
     "export function use() {\n  for (let api of [new Second()]) { api = make(api); api.run(); }\n"
     "}\n"},
    {"JavaScriptVarInABlock", "a.js",
     "export function use(c) {\n  var api = new Second();\n  if (c) { var api = make(); }\n"
     "  api.run();\n}\n"},
    {"JavaScriptVarPatternInABlock", "a.js",
     "export function use(c) {\n  var api = new Second();\n  if (c) { var { api } = c; }\n"
     "  api.run();\n}\n"},
    {"JavaScriptLoopOverAVar", "a.js",
     "export function use(xs) {\n  var api = new Second();\n"
     "  while (xs) { api.run(); for (var api of xs) {} }\n}\n"},
    // A list that others have holds anything.
    {"PythonListAppendedTo", "a.py",
     "def use(api):\n    xs = [Second()]\n    xs.append(api)\n    xs[0].run()\n"},
    {"PythonListAppendedToAndLoopedOver", "a.py",
     "def use(x):\n    xs = [Second()]\n    xs.append(x)\n    for api in xs:\n        api.run()\n"},
    {"PythonListHandedOn", "a.py",
     "def fill(xs):\n    xs.append(First())\n\n\ndef use():\n    xs = [Second()]\n    fill(xs)\n"
     "    xs[0].run()\n"},
    {"PythonListByAnotherName", "a.py",
     "def use(api):\n    xs = [Second()]\n    ys = xs\n    ys.append(api)\n    xs[0].run()\n"},
    {"PythonListWrittenByIndex", "a.py",
     "def use(api):\n    xs = [Second()]\n    xs[0] = api\n    xs[0].run()\n"},
    {"PythonListOfTheFile", "a.py", "xs = [Second()]\n\n\ndef use():\n    xs[0].run()\n"},
    {"PythonListOfAField", "a.py",
     "class Box:\n    def __init__(self):\n        self.all = [Second()]\n\n"
     "    def use(self):\n        self.all[0].run()\n"},
    {"JavaScriptListPushedTo", "a.js",
     "export function use(x) { const xs = [new Second()]; xs.push(x); xs[0].run(); }\n"},
    {"JavaScriptListExported", "a.js",
     "export const xs = [new Second()];\nexport function use() { xs[0].run(); }\n"},
    // Python's `x or y`: x is a First, or None where another line says so, and then it is y.
    {"PythonOrBesideNone", "a.py",
     "def use(on):\n    api = None\n    if on:\n        api = First()\n"
     "    one = api or Second()\n    one.run()\n"},
    {"PythonOrOfAField", "a.py",
     "class Box:\n    def __init__(self):\n        self.api = None\n\n"
     "    def open(self):\n        self.api = First()\n\n"
     "    def use(self):\n        one = self.api or Second()\n        one.run()\n"},
    {"PythonOrOfAFieldClosedBelow", "a.py",
     "class Box:\n    def __init__(self):\n        self.api = First()\n\n"
     "    def use(self):\n        one = self.api or Second()\n        one.run()\n\n"
     "    def close(self):\n        self.api = None\n"},
    {"PythonOrOfAFieldOpenedBelow", "a.py",
     "class Box:\n    def __init__(self):\n        self.api = None\n\n"
     "    def use(self):\n        one = self.api or Second()\n        one.run()\n\n"
     "    def open(self):\n        self.api = First()\n"},
    {"PythonEitherOfAFieldOpenedBelow", "a.py",
     "class Box:\n    def __init__(self):\n        self.api = None\n\n"
     "    def use(self):\n        one = self.api if self.api else Second()\n        one.run()\n\n"
     "    def open(self):\n        self.api = First()\n"},
    {"PythonOrOfWhatAFunctionGives", "a.py",
     "def find(on):\n    api = None\n    if on:\n        api = First()\n    return api\n\n\n"
     "def use():\n    one = find(1) or Second()\n    one.run()\n"},
    // Another `return` says nothing of a name that is given no value.
    {"JavaScriptNameWithoutAValue", "a.js",
     "export function use(n) {\n  let api;\n  if (n) return api;\n  api.run();\n"
     "  return new Second();\n}\n"},
    {"SwiftElement", "a.swift",
     "func use() {\n  var api = far[1]\n  api.run()\n  api = Second()\n}\n"},
};

INSTANTIATE_TEST_SUITE_P(Cases, Doubtful, testing::ValuesIn(doubtful),
                         [](const auto& test) { return test.param.name; });

struct Proof {
    std::string name;
    std::string file;
    std::string body;
    std::string from; // the caller of `Second`'s `run`
};

void PrintTo(const Proof& p, std::ostream* out) {
    *out << p.name;
}

class Proven : public testing::TestWithParam<Proof> {};

TEST_P(Proven, TheEdgeStaysCertain) {
    const auto& p = GetParam();
    const auto found = edges({p.name, p.file, p.body});
    EXPECT_NE(found.find(":" + p.from + " -calls[resolved]-> " + p.file + ":Second.run"),
              std::string::npos)
        << found;
}

const std::vector<Proof> proven{
    {"PythonVariable", "a.py", "def use():\n    api = Second()\n    api.run()\n", "use"},
    {"PythonVariableHandedOn", "a.py",
     "def take(x):\n    return 1\n\n\ndef use():\n    api = Second()\n    take(api)\n"
     "    api.run()\n",
     "use"},
    {"PythonAnnotatedParameter", "a.py", "def use(api: Second):\n    api.run()\n    api = make()\n",
     "use"},
    {"PythonFieldClosedWithNone", "a.py",
     "class Box:\n    def __init__(self):\n        self.api = Second()\n\n"
     "    def close(self):\n        self.api = None\n\n"
     "    def use(self):\n        self.api.run()\n",
     "Box.use"},
    {"PythonDeclaredField", "a.py",
     "class Box:\n    api: Second\n\n    def __init__(self, api):\n        self.api = api\n\n"
     "    def use(self):\n        self.api.run()\n",
     "Box.use"},
    // Not the same name, or not a name at all.
    {"PythonMatchOnAMember", "a.py",
     "def use(x):\n    api = Second()\n    match x:\n        case api.kind:\n            pass\n"
     "        case First(api=1):\n            pass\n    api.run()\n",
     "use"},
    {"PythonImportOfAnotherName", "a.py",
     "def use():\n    api = Second()\n    from lib import api as other\n    api.run()\n", "use"},
    {"PythonStarImportInAnotherFunction", "a.py",
     "def use():\n    api = Second()\n    api.run()\n\n\n"
     "def other():\n    from lib import *\n",
     "use"},
    {"PythonStarImportInAFunctionBesideTheFilesOwn", "a.py",
     "api = Second()\n\n\ndef other():\n    from lib import *\n\n\n"
     "def use():\n    api.run()\n",
     "use"},
    {"PythonComprehensionVariable", "a.py",
     "def use(xs):\n    api = Second()\n    all = [api for api in xs]\n    api.run()\n", "use"},
    {"PythonAnotherFunctionsLoop", "a.py",
     "api = Second()\n\n\ndef other(xs):\n    for api in xs:\n        pass\n\n\n"
     "def use():\n    api.run()\n",
     "use"},
    {"PythonFieldOfTheSameClassElsewhere", "a.py",
     "class Box:\n    def __init__(self):\n        self.api = Second()\n\n"
     "    def use(self):\n        self.api.run()\n\n\ndef put(box):\n    box.api = Second()\n",
     "Box.use"},
    {"PythonListOnlyRead", "a.py", "def use():\n    xs = [Second()]\n    xs[0].run()\n", "use"},
    {"PythonListOfADeclaredType", "a.py",
     "def use(xs: list[Second], x):\n    xs.append(x)\n    xs[0].run()\n", "use"},
    {"JavaScriptLoopWithItsOwnName", "a.js",
     "export function use(xs) {\n  const api = new Second();\n"
     "  while (xs) { api.run(); for (const api of xs) {} }\n}\n",
     "use"},
    {"JavaScriptAfterALoopWithItsOwnName", "a.js",
     "export function use(xs) {\n  const api = new Second();\n"
     "  for (const api of xs) {}\n  api.run();\n}\n",
     "use"},
    {"TypeScriptAfterALoopWithItsOwnName", "a.ts",
     "export function use(xs: First[]) {\n  const api = new Second();\n"
     "  for (const api of xs) {}\n  api.run();\n}\n",
     "use"},
    {"TsxAfterALoopWithItsOwnName", "a.tsx",
     "export function use(xs: First[]) {\n  const api = new Second();\n"
     "  for (const api of xs) {}\n  api.run();\n}\n",
     "use"},
    // None aside, both are of one class.
    {"PythonOrOfOneClass", "a.py",
     "def use(on):\n    api = None\n    if on:\n        api = Second()\n"
     "    one = api or Second()\n    one.run()\n",
     "use"},
    {"PythonOrOfAFieldOpenedBelowWithTheSame", "a.py",
     "class Box:\n    def __init__(self):\n        self.api = None\n\n"
     "    def use(self):\n        one = self.api or Second()\n        one.run()\n\n"
     "    def open(self):\n        self.api = Second()\n",
     "Box.use"},
    {"PythonLoopOverAList", "a.py",
     "def use():\n    xs = [Second()]\n    for api in xs:\n        api.run()\n", "use"},
    {"JavaScriptLoopOverAList", "a.js",
     "export function use() {\n  const xs = [new Second()];\n"
     "  for (const api of xs) { api.run(); }\n}\n",
     "use"},
    // A `var` is the function's, not the block's: here no `First` is meant.
    {"JavaScriptVarReadPastItsBlock", "a.js",
     "const api = new First();\nexport function use(c) {\n  if (c) { var api = new Second(); }\n"
     "  api.run();\n}\n",
     "use"},
    {"TypeScriptVarReadPastItsBlock", "a.ts",
     "const api = new First();\nexport function use(c: any) {\n"
     "  if (c) { var api = new Second(); }\n  api.run();\n}\n",
     "use"},
    {"JavaScriptListOnlyRead", "a.js",
     "export function use() { const xs = [new Second()]; xs[0].run(); }\n", "use"},
    // TypeScript gives a parameter the type of its default, and checks what is written to it.
    {"TypeScriptDefault", "a.ts", "export function use(api = new Second()) { api.run(); }\n",
     "use"},
    {"TypeScriptField", "a.ts",
     "class Box {\n  api = new Second();\n  set(x: any) { this.api = x; }\n"
     "  use() { this.api.run(); }\n}\n",
     "Box.use"},
};

INSTANTIATE_TEST_SUITE_P(Cases, Proven, testing::ValuesIn(proven),
                         [](const auto& test) { return test.param.name; });

} // namespace
