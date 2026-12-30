// A member that no declaration types holds what any file gives it: `self.api = Second()` in
// the class, `box.api = First()` in a test. `self.api.run()` is a `Second`'s for certain only
// while no other file, and no class that shares an object with this one, writes `api`
// (resolve/member_writes.hpp).
#include "../project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;

const std::string kPython = "class First:\n    def run(self):\n        return 1\n\n\n"
                            "class Second:\n    def run(self):\n        return 2\n\n\n";
const std::string kPythonBox = kPython + "class Box:\n    def __init__(self):\n"
                                         "        self.api = Second()\n\n"
                                         "    def use(self):\n        self.api.run()\n";
const std::string kPythonField = kPython + "class Box:\n    api = Second()\n\n"
                                           "    def use(self):\n        self.api.run()\n";
const std::string kScript = "export class First { run() { return 1; } }\n"
                            "export class Second { run() { return 2; } }\n";
const std::string kScriptBox = kScript + "export class Box {\n"
                                         "  constructor() { this.api = new Second(); }\n"
                                         "  use() { this.api.run(); }\n}\n";
const std::string kRuby =
    "class First\n  def run; 1; end\nend\nclass Second\n  def run; 2; end\nend\n"
    "class Box\n  def initialize; @api = Second.new; end\n"
    "  def use; @api.run; end\nend\n";
const std::string kLua = "local First = {}\nFirst.__index = First\n"
                         "function First.new() return setmetatable({}, First) end\n"
                         "function First:run() end\nlocal Second = {}\nSecond.__index = Second\n"
                         "function Second.new() return setmetatable({}, Second) end\n"
                         "function Second:run() end\n";

const std::string kLuaBox = kLua + "local Box = {}\nBox.api = Second.new()\n"
                                   "function use() Box.api:run() end\nreturn Box\n";

/// `edge`, the call of `Second`'s `run`, is certain in `home` alone; `other` is one more file.
struct Case {
    std::string name;
    std::string home;
    std::string text;
    std::string edge;
    std::string other;
    std::string writes;
};

void PrintTo(const Case& c, std::ostream* out) {
    *out << c.name;
}

const std::string kPythonEdge = "a.py:Box.use -calls[resolved]-> a.py:Second.run";
const std::string kScriptEdge = "a.js:Box.use -calls[resolved]-> a.js:Second.run";
const std::string kRubyEdge = "a.rb:Box::use -calls[resolved]-> a.rb:Second::run";

const std::string kPythonVariable = kPython + "api = Second()\n\n\ndef use():\n    api.run()\n";
const std::string kPythonVariableEdge = "shop/a.py:use -calls[resolved]-> shop/a.py:Second.run";

bool certain(const graph::CodeGraph& g, const std::string& edge) {
    return test::reference_edges(g).find(edge) != std::string::npos;
}

class Written : public testing::TestWithParam<Case> {};

// Whatever comes first: the answer is that of the files as they are.
TEST_P(Written, ElsewhereTheMemberIsNotProven) {
    const auto& c = GetParam();
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{c.home, c.text}});
    EXPECT_TRUE(certain(g, c.edge)) << test::reference_edges(g);
    test::feed(g, c.other, c.writes);
    g.settle();
    EXPECT_FALSE(certain(g, c.edge)) << test::reference_edges(g);

    graph::CodeGraph fresh{parse::LanguageRegistry::builtin()};
    test::load(fresh, {{c.home, c.text}, {c.other, c.writes}});
    EXPECT_EQ(test::reference_edges(fresh), test::reference_edges(g));

    g.remove(c.other);
    g.settle();
    EXPECT_TRUE(certain(g, c.edge)) << test::reference_edges(g);
}

INSTANTIATE_TEST_SUITE_P(
    Cases, Written,
    testing::Values(
        Case{"PythonField", "a.py", kPythonBox, kPythonEdge, "b.py",
             "from a import Box, First\n\nbox = Box()\nbox.api = First()\nbox.use()\n"},
        // What the body of a class has, a framework may make something else of in each object.
        Case{"PythonObjectNothingTypes", "a.py", kPythonField, kPythonEdge, "b.py",
             "def put(box, other):\n    box.api = other\n"},
        Case{"PythonTupleTarget", "a.py", kPythonField, kPythonEdge, "b.py",
             "def put(box, pair):\n    box.api, n = pair\n"},
        Case{"PythonReturnedField", "a.py",
             kPythonField + "\n    def give(self):\n        return self.api\n\n\n"
                            "def use(box: Box):\n    box.give().run()\n",
             "a.py:use -calls[resolved]-> a.py:Second.run", "b.py",
             "def put(box, other):\n    box.api = other\n"},
        Case{"PythonClassHandedOn", "a.py", kPythonBox, kPythonEdge, "b.py",
             "def shop(cls):\n    cls.api = make()\n    return cls\n"},
        Case{"PythonSubclass", "a.py", kPythonBox, kPythonEdge, "b.py",
             "from a import Box, First\n\n\nclass Low(Box):\n    def put(self):\n"
             "        self.api = First()\n"},
        Case{"PythonSubclassByAnotherName", "a.py", kPythonBox, kPythonEdge, "b.py",
             "from a import Box as Base, First\n\n\nclass Low(Base):\n    def put(self):\n"
             "        self.api = First()\n"},
        Case{"PythonSubclassesOwnValue", "a.py", kPythonField, kPythonEdge, "b.py",
             "from a import Box, First\n\n\nclass Low(Box):\n    api = First()\n"},
        // `Both` is a `Box`, and its `api` is what `Side` puts there.
        Case{"PythonMixin", "a.py", kPythonBox, kPythonEdge, "b.py",
             "from a import Box, First\n\n\nclass Side:\n    def put(self):\n"
             "        self.api = First()\n\n\nclass Both(Side, Box):\n    pass\n"},
        Case{"PythonModule", "a.py", kPythonVariable, "a.py:use -calls[resolved]-> a.py:Second.run",
             "b.py", "import a\n\na.api = a.First()\n"},
        Case{"PythonModuleOfAPackage", "shop/a.py", kPythonVariable, kPythonVariableEdge, "b.py",
             "from shop import a\n\na.api = a.First()\n"},
        Case{"PythonModuleByItsPath", "shop/a.py", kPythonVariable, kPythonVariableEdge, "b.py",
             "import shop.a\n\n\ndef put(other):\n    shop.a.api = other\n"},
        Case{"PythonModuleImportedInAFunction", "shop/a.py", kPythonVariable, kPythonVariableEdge,
             "b.py", "def put(other):\n    from shop import a as till\n\n    till.api = other\n"},
        Case{"PythonModuleLoaded", "shop/a.py", kPythonVariable, kPythonVariableEdge, "b.py",
             "import importlib\n\n\ndef put(other):\n"
             "    importlib.import_module('shop.a').api = other\n"},
        Case{"PythonModuleLoadedIntoAVariable", "shop/a.py", kPythonVariable, kPythonVariableEdge,
             "b.py",
             "from importlib import import_module\n\n\ndef put(other):\n"
             "    till = import_module('shop.a')\n    till.api = other\n"},
        Case{"PythonModuleOfTheTable", "shop/a.py", kPythonVariable, kPythonVariableEdge, "b.py",
             "import sys\n\n\ndef put(other):\n    sys.modules['shop.a'].api = other\n"},
        Case{"PythonPackage", "shop/__init__.py", kPythonVariable,
             "shop/__init__.py:use -calls[resolved]-> shop/__init__.py:Second.run", "b.py",
             "import shop.far\n\nshop.api = shop.First()\n"},
        Case{"PythonFieldOfAnImportedObject", "a.py", kPythonBox + "\n\nbox = Box()\n", kPythonEdge,
             "b.py", "from a import box\n\n\ndef put(other):\n    box.api = other\n"},
        Case{"PythonModuleHeldInAVariable", "shop/a.py", kPythonVariable, kPythonVariableEdge,
             "b.py", "import shop\n\n\ndef put(other):\n    till = shop.a\n    till.api = other\n"},
        Case{"JavaScriptField", "a.js", kScriptBox, kScriptEdge, "b.js",
             "import { Box, First } from './a.js';\nconst box = new Box();\n"
             "box.api = new First();\n"},
        Case{"JavaScriptSubclass", "a.js", kScriptBox, kScriptEdge, "b.js",
             "import { Box, First } from './a.js';\n"
             "export class Low extends Box { put() { this.api = new First(); } }\n"},
        Case{"JavaScriptFieldFromTypeScript", "a.js", kScriptBox, kScriptEdge, "b.ts",
             "export function put(box: any, other: any) { box.api = other; }\n"},
        Case{"JavaScriptObject", "a.js",
             kScript + "export const box = { api: new Second() };\n"
                       "export function use() { box.api.run(); }\n",
             "a.js:use -calls[resolved]-> a.js:Second.run", "b.js",
             "import { box, First } from './a.js';\nbox.api = new First();\n"},
        Case{"RubyClassOpenedAgain", "a.rb", kRuby, kRubyEdge, "b.rb",
             "class Box\n  def put; @api = First.new; end\nend\n"},
        Case{"RubySubclass", "a.rb", kRuby, kRubyEdge, "b.rb",
             "class Low < Box\n  def put; @api = First.new; end\nend\n"},
        Case{"LuaGlobal", "a.lua", kLua + "api = Second.new()\nfunction use() api:run() end\n",
             "a.lua:use -calls[resolved]-> a.lua:Second.run", "b.lua", "api = make()\n"},
        Case{"LuaGlobalByItsTable", "a.lua",
             kLua + "api = Second.new()\nfunction use() api:run() end\n",
             "a.lua:use -calls[resolved]-> a.lua:Second.run", "b.lua", "_G.api = make()\n"},
        Case{"LuaField", "a.lua", kLuaBox, "a.lua:use -calls[resolved]-> a.lua:Second.run", "b.lua",
             "local box = require('a')\nbox.api = make()\n"},
        Case{"LuaFieldMadeAFunction", "a.lua", kLuaBox,
             "a.lua:use -calls[resolved]-> a.lua:Second.run", "b.lua",
             "local box = require('a')\nfunction box.api() end\n"}),
    [](const auto& test) { return test.param.name; });

class NotWritten : public testing::TestWithParam<Case> {};

// Counter-examples: another member, another class, a name no other file can write.
TEST_P(NotWritten, ElsewhereTheEdgeStaysCertain) {
    const auto& c = GetParam();
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{c.home, c.text}, {c.other, c.writes}});
    EXPECT_TRUE(certain(g, c.edge)) << test::reference_edges(g);
}

INSTANTIATE_TEST_SUITE_P(
    Cases, NotWritten,
    testing::Values(
        Case{"PythonAnotherMember", "a.py", kPythonBox, kPythonEdge, "b.py",
             "def put(box, other):\n    box.far = other\n    api = other\n    return api\n"},
        Case{"PythonAnotherClass", "a.py", kPythonBox, kPythonEdge, "b.py",
             "from a import First\n\n\nclass Shop:\n    def __init__(self):\n"
             "        self.api = First()\n"},
        Case{"PythonObjectOfAnotherClass", "a.py", kPythonBox, kPythonEdge, "b.py",
             "class Shop:\n    pass\n\n\ndef put(other):\n    shop = Shop()\n"
             "    shop.api = other\n"},
        // What a method gives `self` is what the object has: nobody says that `box` is a Box.
        Case{"PythonGivenByAMethod", "a.py", kPythonBox, kPythonEdge, "b.py",
             "def put(box, pair, other):\n    box.api = other\n    box.api, n = pair\n"},
        // What a base gives, `Box` gives anew.
        Case{"PythonValueOfABase", "a.py",
             "from b import Base\n\n\n" + kPython +
                 "class Box(Base):\n    def __init__(self):\n"
                 "        self.api = Second()\n\n"
                 "    def use(self):\n        self.api.run()\n",
             kPythonEdge, "b.py", "class Base:\n    api = None\n"},
        // `api` is a variable of the module, and none of these is a module.
        Case{"PythonVariableAndAnAttributeOfAParameter", "shop/a.py", kPythonVariable,
             kPythonVariableEdge, "b.py", "def put(box, other):\n    box.api = other\n"},
        Case{"PythonVariableAndAnAttributeOfSelf", "shop/a.py", kPythonVariable,
             kPythonVariableEdge, "b.py",
             "class Shop:\n    def __init__(self, other):\n        self.api = other\n"},
        Case{"PythonVariableAndAnAttributeOfAnElement", "shop/a.py", kPythonVariable,
             kPythonVariableEdge, "b.py",
             "class Shop:\n    def put(self, other):\n        self.all[0].api = self\n"
             "        for each in self.all:\n            each.api = other\n"},
        Case{"PythonVariableAndAnAttributeOfAResult", "shop/a.py", kPythonVariable,
             kPythonVariableEdge, "b.py",
             "from shop.make import make\n\n\ndef put(other):\n    box = make()\n"
             "    box.api = other\n    make().api = other\n"},
        Case{"PythonVariableAndAnAttributeOfAnImportedObject", "shop/a.py", kPythonVariable,
             kPythonVariableEdge, "b.py",
             "import shop.tills\nfrom shop.tills import till\n\n\ndef put(other):\n"
             "    till.api = other\n    shop.tills.api = other\n"},
        Case{"PythonVariableAndAnObjectOfItsFile", "shop/a.py",
             kPythonVariable + "\n\ndef put(box, other):\n    box.api = other\n"
                               "    box.all[0].api = other\n",
             kPythonVariableEdge, "b.py", "import shop.a\n"},
        // The parameter hides the module.
        Case{"PythonVariableAndAParameterCalledLikeTheModule", "shop/a.py", kPythonVariable,
             kPythonVariableEdge, "b.py",
             "from shop import a\n\n\ndef put(a, other):\n    a.api = other\n\n\n"
             "def use():\n    a.use()\n"},
        Case{"PythonMangledName", "a.py",
             kPython + "class Box:\n    def __init__(self):\n        self.__api = Second()\n\n"
                       "    def use(self):\n        self.__api.run()\n",
             kPythonEdge, "b.py", "def put(box, other):\n    box.__api = other\n"},
        Case{"PythonDeclaredField", "a.py",
             kPython +
                 "class Box:\n    api: Second\n\n    def __init__(self):\n"
                 "        self.api = Second()\n\n    def use(self):\n        self.api.run()\n",
             kPythonEdge, "b.py", "def put(box, other):\n    box.api = other\n"},
        Case{"JavaScriptPrivateName", "a.js",
             kScript +
                 "export class Box {\n  #api = new Second();\n  use() { this.#api.run(); }\n}\n",
             kScriptEdge, "b.js", "export function put(box, other) { box.api = other; }\n"},
        Case{"RubyAnotherClass", "a.rb", kRuby, kRubyEdge, "b.rb",
             "class Shop\n  def put; @api = First.new; end\nend\n"},
        Case{"RubyAnotherClassesMethod", "a.rb",
             kRuby + "class Shop\n  def self.unit = Second.new\nend\n"
                     "class Till\n  def use; Shop.unit.run; end\nend\n",
             "a.rb:Till::use -calls[resolved]-> a.rb:Second::run", "b.rb",
             "class Other\n  def self.unit; 1; end\nend\ndef unit; 2; end\n"},
        // Every Lua class has a `new`.
        Case{"LuaAnotherClassesMethod", "a.lua",
             kLua + "function use()\n  local api = Second.new()\n  api:run()\nend\n",
             "a.lua:use -calls[resolved]-> a.lua:Second.run", "b.lua",
             "local Third = {}\nThird.__index = Third\n"
             "function Third.new() return setmetatable({}, Third) end\n"},
        Case{"LuaLocalCalledLikeTheGlobal", "a.lua",
             kLua + "api = Second.new()\nfunction use() api:run() end\n",
             "a.lua:use -calls[resolved]-> a.lua:Second.run", "b.lua",
             "local api = {}\nreturn api\n"},
        // The languages share no object.
        Case{"PythonBesideJavaScript", "a.py", kPythonBox, kPythonEdge, "b.js",
             "export function put(box, other) { box.api = other; }\n"}),
    [](const auto& test) { return test.param.name; });

// A module that imports itself, or takes itself out of the table of modules.
TEST(OpenMembers, AModuleWritesItsOwnVariableByItsName) {
    for (const std::string put : {"from shop import a\n\n\ndef put(other):\n    a.api = other\n",
                                  "import sys\n\n\ndef put(other):\n"
                                  "    sys.modules[__name__].api = other\n"}) {
        graph::CodeGraph g{parse::LanguageRegistry::builtin()};
        test::load(g, {{"shop/a.py", kPythonVariable + "\n\n" + put}});
        EXPECT_FALSE(certain(g, kPythonVariableEdge)) << test::reference_edges(g);
    }
}

// A member read in a third file rests on the same writes.
TEST(OpenMembers, AThirdFileThatReadsTheMemberResolvesAgain) {
    const std::string edge = "c.py:use -calls[resolved]-> a.py:Second.run";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.py", kPythonField},
                   {"b.py", "def put(box, other):\n    box.far = other\n"},
                   {"c.py", "from a import Box\n\n\ndef use(box: Box):\n    box.api.run()\n"}});
    EXPECT_TRUE(certain(g, edge)) << test::reference_edges(g);
    test::feed(g, "b.py", "def put(box, other):\n    box.api = other\n");
    g.settle();
    EXPECT_FALSE(certain(g, edge)) << test::reference_edges(g);
}

// `Low` comes between: that `Side` is a `Box` too is what a fourth file says.
TEST(OpenMembers, AClassThatJoinsTwoIsHeard) {
    const std::string side = "class Side:\n    def put(self, other):\n        self.api = other\n";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"a.py", kPythonBox}, {"b.py", side}});
    EXPECT_TRUE(certain(g, kPythonEdge)) << test::reference_edges(g);
    test::feed(g, "c.py",
               "from a import Box\nfrom b import Side\n\n\nclass Both(Side, Box):\n    pass\n");
    g.settle();
    EXPECT_FALSE(certain(g, kPythonEdge)) << test::reference_edges(g);
}

} // namespace
