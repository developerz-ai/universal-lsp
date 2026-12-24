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

// Known bad (docs/analysis/known-limits.md): the name may hold anything by the time of the
// call, and the edge says that it is a `Second`.
TEST(StillCertain, WhatAMatchAnImportOrAListGives) {
    for (const std::string body :
         {"def use(x):\n    api = Second()\n    match x:\n        case api:\n            pass\n"
          "    api.run()\n",
          "def use():\n    api = Second()\n    from lib import api\n    api.run()\n",
          "def use(api):\n    xs = [Second()]\n    xs.append(api)\n    xs[0].run()\n"}) {
        const auto found = edges({"", "a.py", body});
        EXPECT_NE(found.find("a.py:use -calls[resolved]-> a.py:Second.run"), std::string::npos)
            << body << found;
    }
}

TEST(StillCertain, AFieldThatAnotherFileWrites) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.py", classes("a.py") + "class Box:\n    def __init__(self):\n"
                                              "        self.api = Second()\n\n"
                                              "    def use(self):\n        self.api.run()\n"},
                   {"b.py", "from a import Box, First\n\nbox = Box()\nbox.api = First()\n"
                            "box.use()\n"}});
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("a.py:Box.use -calls[resolved]-> a.py:Second.run"), std::string::npos)
        << found;
}

} // namespace
