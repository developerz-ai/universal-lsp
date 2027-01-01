// A method that an object is given from outside runs where the one of its type would: `t.open = ()
// => 5`, Ruby's `def t.open` and `Till.class_eval { def open }`. No edge ties the two, so whoever
// renames the one of the type is asked about it, and not about one that another object is given.
#include "name_uses_fixture.hpp"

#include <ostream>
#include <set>
#include <string>

namespace ulsp::test {
namespace {

struct Given {
    std::string what;
    Files files;
    std::string of;               // the method that is asked about
    std::set<std::string> asked;  // the places that are a question
    std::set<std::string> silent; // and those that are another's

    friend void PrintTo(const Given& c, std::ostream* out) { *out << c.what; }
};

class GivenFromOutside : public NameUses, public testing::WithParamInterface<Given> {};

TEST_P(GivenFromOutside, IsAQuestionWhereItMayBeThisOne) {
    const auto& row = GetParam();
    load(row.files);
    const auto asked = unexplained(row.of);
    for (const auto& place : row.asked) {
        EXPECT_TRUE(asked.contains(place)) << place;
    }
    for (const auto& place : row.silent) {
        EXPECT_FALSE(asked.contains(place)) << place;
    }
}

const std::string kTill = "export class Till {\n  open() { return 1; }\n  static make() {}\n}\n"
                          "export class Door {\n  open() { return 2; }\n}\n";

INSTANTIATE_TEST_SUITE_P(
    Scripts, GivenFromOutside,
    testing::Values(
        Given{"to an object that is made here",
              {{"a.ts", kTill},
               {"b.ts", "import { Till, Door } from './a';\nconst t = new Till();\n"
                        "t.open = () => 5;\nconst d = new Door();\nd.open = () => 6;\n"}},
              "Till.open",
              {"b.ts:3"},
              {"b.ts:5"}},
        Given{"to one whose type is written",
              {{"a.ts", kTill},
               {"b.ts", "import { Till, Door } from './a';\n"
                        "export function one(t: Till, d: Door) {\n  t.open = () => 5;\n"
                        "  d.open = () => 6;\n}\n"}},
              "Till.open",
              {"b.ts:3"},
              {"b.ts:4"}},
        Given{"to one that nobody says the type of",
              {{"a.js", kTill}, {"b.js", "export function mock(t) {\n  t.open = () => 5;\n}\n"}},
              "Till.open",
              {"b.js:2"},
              {}},
        Given{"to a parameter that is called like another class",
              {{"a.js", kTill},
               {"b.js", "import { Till } from './a';\n"
                        "function mock(Door) {\n  Door.open = () => 5;\n}\nmock(new Till());\n"},
               {"c.js", "import { Door } from './a';\nDoor.open = () => 5;\n"}},
              "Till.open",
              {"b.js:3"},
              {"c.js:2"}},
        Given{"to a plain object, which is none of the type",
              {{"a.js", kTill},
               {"b.js", "const kit = {};\nkit.open = () => 5;\nfunction api() {}\n"
                        "api.open = () => 6;\nexport { kit, api };\n"}},
              "Till.open",
              {},
              {"b.js:2", "b.js:4"}},
        Given{"to one that a call gives, at the top of the file",
              {{"a.js", kTill},
               {"b.js", "import { make } from './make';\nconst t = make();\n"
                        "t.open = () => 5;\n"},
               {"make.js", "import { Till } from './a';\n"
                           "export function make() { return new Till(); }\n"}},
              "Till.open",
              {"b.js:3"},
              {}},
        Given{"to all that the class makes",
              {{"a.js", kTill},
               {"b.js", "import { Till, Door } from './a';\n"
                        "Till.prototype.open = function () { return 7; };\n"
                        "Door.prototype.open = function () { return 8; };\n"}},
              "Till.open",
              {"b.js:2"},
              {"b.js:3"}},
        Given{"to the class itself, which its objects have not",
              {{"a.js", kTill},
               {"b.js", "import { Till } from './a';\nTill.open = () => 5;\n"
                        "Till.make = () => 6;\n"}},
              "Till.open",
              {},
              {"b.js:2"}},
        Given{"to the class itself, in the place of a static one",
              {{"a.js", kTill},
               {"b.js", "import { Till } from './a';\nTill.make = () => 6;\n"
                        "Till.prototype.make = function () {};\n"}},
              "Till.make",
              {"b.js:2"},
              {"b.js:3"}}));

INSTANTIATE_TEST_SUITE_P(
    Lua, GivenFromOutside,
    testing::Values(
        Given{"to a table that a call makes",
              {{"a.lua", "local Till = {}\nTill.__index = Till\n"
                         "function Till.new() return setmetatable({}, Till) end\n"
                         "function Till:open() return 1 end\nlocal t = Till.new()\n"
                         "t.open = function() return 5 end\nfunction t.open() return 6 end\n"}},
              "Till.open",
              {"a.lua:6", "a.lua:7"},
              {}},
        Given{"to a table that is another",
              {{"a.lua", "local Till = {}\nfunction Till:open() return 1 end\nlocal Door = {}\n"
                         "function Door:open() return 2 end\nDoor.open = function() end\n"}},
              "Till.open",
              {},
              {"a.lua:4", "a.lua:5"}},
        Given{"to a parameter that is called like another table",
              {{"a.lua", "local Till = {}\nfunction Till:open() return 1 end\nlocal Door = {}\n"
                         "function Door:open() return 2 end\n"
                         "function mock(Door)\n  Door.open = function() end\nend\n"}},
              "Till.open",
              {"a.lua:6"},
              {"a.lua:4"}}));

const std::string kShape = "class Shape\n  def area = 1\n  def self.make = new\nend\n"
                           "class Other\n  def area = 2\nend\n";

INSTANTIATE_TEST_SUITE_P(
    Ruby, GivenFromOutside,
    testing::Values(
        Given{"by its own def",
              {{"a.rb", kShape},
               {"b.rb", "s = Shape.new\ndef s.area = 8\no = Other.new\ndef o.area = 9\n"}},
              "Shape#area",
              {"b.rb:2"},
              {"b.rb:4"}},
        Given{"by its own def, of one that a constant has",
              {{"a.rb", kShape},
               {"b.rb", "S = Shape.new\ndef S.area = 8\nO = Other.new\ndef O.area = 9\n"
                        "L = Logger.new\ndef L.area = 9\nN = [1]\ndef N.area = 9\n"
                        "class << S\n  def area = 7\nend\n"
                        "F = [Shape.new].first\ndef F.area = 8\nM = -1\ndef M.area = 9\n"}},
              "Shape#area",
              {"b.rb:2", "b.rb:10", "b.rb:13"},
              {"b.rb:4", "b.rb:6", "b.rb:8", "b.rb:15"}},
        Given{"by its own def, of a constant of another file",
              {{"a.rb", kShape},
               {"b.rb", "S = Shape.new\n"},
               {"c.rb", "def S.area = 8\ndef Far.area = 9\n"}},
              "Shape#area",
              {"c.rb:1"},
              {"c.rb:2"}},
        Given{"in its own class",
              {{"a.rb", kShape},
               {"b.rb", "s = Shape.new\nclass << s\n  def area = 8\nend\no = Other.new\n"
                        "class << o\n  def area = 9\nend\n"}},
              "Shape#area",
              {"b.rb:3"},
              {"b.rb:7"}},
        Given{"in a class that is built on it",
              {{"a.rb", kShape},
               {"b.rb", "Low = Class.new(Shape) do\n  def area = 6\nend\n"
                        "Far = Class.new(Other) do\n  def area = 7\nend\n"
                        "Point = Struct.new(:x) do\n  def area = 8\nend\n"}},
              "Shape#area",
              {"b.rb:2"},
              {"b.rb:5", "b.rb:8"}},
        Given{"by a block that the class runs",
              {{"a.rb", kShape},
               {"b.rb", "Shape.class_eval do\n  def area = 7\nend\n"
                        "Other.class_eval do\n  def area = 8\nend\n"}},
              "Shape#area",
              {"b.rb:2"},
              {"b.rb:5"}},
        Given{"by a block that the class runs, to the class itself",
              {{"a.rb", kShape},
               {"b.rb", "Shape.class_eval do\n  def self.make = 7\nend\n"
                        "Other.class_eval do\n  def self.make = 8\nend\n"
                        "class Third\n  def self.make = 9\nend\n"
                        "module Rounded\n  refine Shape do\n    def self.make = 9\n  end\nend\n"}},
              "Shape.make",
              {"b.rb:2"},
              {"b.rb:5", "b.rb:8", "b.rb:12"}},
        Given{"by a block in another class",
              {{"a.rb", kShape},
               {"b.rb", "class Wrapper\n  Shape.class_eval do\n    def area = 7\n  end\n"
                        "  Other.class_eval do\n    def area = 8\n  end\n  def area = 9\nend\n"}},
              "Shape#area",
              {"b.rb:3"},
              {"b.rb:6", "b.rb:8"}},
        Given{"by a refinement",
              {{"a.rb", kShape},
               {"b.rb", "module Rounded\n  refine(Shape) do\n    def area = 9\n  end\n"
                        "  refine Other do\n    def area = 9\n  end\n  def area = 3\nend\n"}},
              "Shape#area",
              {"b.rb:3"},
              {"b.rb:6", "b.rb:8"}},
        Given{"by nobody, for a def is of the class around it",
              {{"a.rb", kShape},
               {"b.rb", "class Third\n  class << self\n    def area = 1\n  end\n"
                        "  def area = 2\nend\n\ndef area = 3\n"}},
              "Shape#area",
              {},
              {"b.rb:3", "b.rb:5", "b.rb:8"}}));

} // namespace
} // namespace ulsp::test
