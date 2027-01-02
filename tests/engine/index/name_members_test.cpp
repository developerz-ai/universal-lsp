// Members and constants used in a way that no reference of the index records: taken out of
// an object by a pattern, named by a label, read in a format string. Each was "none found",
// and a rename left it behind.
#include "name_uses_fixture.hpp"

#include <set>
#include <string>

namespace ulsp::test {
namespace {

using Lines = std::set<std::string>;

class NameMembers : public NameUses {};

TEST_F(NameMembers, APatternThatDeclaresAFilesOwnName) {
    load({{"till.js", "export class Till {\n  shut() { return 1; }\n}\n"},
          {"use.js", "import { Till } from './till.js';\nconst till = new Till();\n"
                     "export const { shut } = till;\nshut.call(till);\n"},
          {"plain.js", "export const [first, shut] = [1, 2];\n"}});
    EXPECT_TRUE(told("Till.shut").contains("use.js:3"));
    EXPECT_FALSE(told("Till.shut").contains("plain.js:1")) << "a list has no names";
}

// Behind a brace or a comma as well, and each a definition of its own: 40 classes with a
// method of the name were 40 uses to look at.
TEST_F(NameMembers, TheFirstMemberOfAnotherIsNoPattern) {
    load({{"till.ts", "export class Till {\n  shut() { return 1; }\n}\n"},
          {"door.ts", "export class Door {\n  shut() { return 1; }\n}\n"
                      "export class Gate {\n  shut = 1;\n}\n"
                      "export interface Lid {\n  shut(): number;\n}\n"
                      "export enum State { shut, open }\n"}});
    EXPECT_EQ(told("Till.shut"), Lines{});
}

/// `till.operator bool()` has no edge, but it writes the name.
TEST_F(NameMembers, AnOperatorCalledByItsName) {
    load({{"till.hpp", "struct Till {\n  operator bool() const;\n  operator std::string() const;\n"
                       "  int operator[](int i) { return i; }\n};\n"},
          {"till.cpp", "#include \"till.hpp\"\n"
                       "Till::operator std::string() const { return {}; }\n"},
          {"use.cpp", "#include \"till.hpp\"\nvoid run(Till& t) {\n  t.operator bool();\n"
                      "  t.operator[](1);\n  t.operator std::string();\n}\n"}});
    EXPECT_TRUE(unexplained("Till::operator bool").contains("use.cpp:3"));
    EXPECT_TRUE(unexplained("Till::operator[]").contains("use.cpp:4"));
    EXPECT_TRUE(unexplained("till.cpp:Till::operator std::string").contains("use.cpp:5"));
}

TEST_F(NameMembers, AFunctionGivenToAnObject) {
    load({{"till.js", "function Till() {}\nTill.prototype.shut = function () { return 1; };\n"
                      "module.exports = { Till };\n"},
          {"use.js", "const { Till } = require('./till');\nnew Till().shut();\n"
                     "function close(till) { till.shut(); }\n"},
          {"plain.js", "const shut = () => 1;\nfunction close(till) { return shut(); }\n"}});
    const auto shut = told("till.js:shut");
    EXPECT_TRUE(shut.contains("use.js:2"));
    EXPECT_TRUE(shut.contains("use.js:3"));
    EXPECT_FALSE(shut.contains("plain.js:2")) << "that file has its own";
    // A rename writes the listed places that are proven, and refuses for one that is not.
    const auto sites = indexer::settled_sites(*snap_, node("till.js:shut"), {.root = repo()});
    for (const auto& site : sites) {
        EXPECT_FALSE(site.certain) << at(site.file, site.line);
    }
    EXPECT_FALSE(sites.empty() && unexplained("till.js:shut").empty());
}

TEST_F(NameMembers, PythonLabelsOfWhatCopiesAnObject) {
    load({{"till.py", "from dataclasses import dataclass, replace\n\n\n@dataclass\nclass Till:\n"
                      "    drawer: int = 1\n\n\ndef use(till, rows):\n"
                      "    a = replace(till, drawer=2)\n"
                      "    match till:\n        case Till(drawer=1):\n            pass\n"
                      "    b = rows.filter(drawer=3)\n"
                      "    return print(drawer=4)\n"}});
    EXPECT_EQ(told("Till.drawer"), (Lines{"till.py:10", "till.py:12", "till.py:14"}));
}

// `class Till(val drawer: Int)`: the label of its constructor is the property's name, whatever
// variable has the name there too.
TEST_F(NameMembers, LabelsOfAConstructorThatDeclaresProperties) {
    load({{"Till.kt", "data class Till(val drawer: Int, val size: Int)\n"},
          {"Use.kt", "fun use(t: Till, drawer: Int) {\n    t.copy(drawer = 3)\n"
                     "    Till(drawer = 1, size = drawer)\n}\n"
                     "fun other(drawer: Int) = drawer\nfun more() = other(drawer = 3)\n"}});
    EXPECT_EQ(told("Till.drawer"), (Lines{"Use.kt:2", "Use.kt:3"}));
    load({{"Till.cs", "record Till(int Drawer, int Size);\n"},
          {"Use.cs", "class Use {\n  Till Make(int Drawer) {\n"
                     "    return new Till(Drawer: 1, Size: Drawer);\n  }\n"
                     "  void Other(int Drawer) { Other(Drawer: 3); }\n}\n"}});
    EXPECT_EQ(told("Till.Drawer"), (Lines{"Use.cs:3"}));
    load(
        {{"till.php", "<?php\nclass Till { public function __construct(public int $drawer) {} }\n"},
         {"use.php", "<?php\nfunction make($drawer) {\n  return new Till(drawer: $drawer);\n}\n"}});
    EXPECT_EQ(told("Till.drawer"), (Lines{"use.php:3"}));
}

// A block or a function whose object is another's: the name has nothing before it.
TEST_F(NameMembers, KotlinReceiversThatGoUnsaid) {
    load({{"Till.kt", "class Till {\n    var drawer = 1\n}\n"},
          {"Use.kt", "fun use(t: Till, x: Int) {\n    t.apply { drawer = 3 }\n"
                     "    with(t) { println(drawer) }\n}\n"
                     "fun Till.more() = drawer + 1\nfun other(drawer: Int) = drawer\n"}});
    EXPECT_EQ(told("Till.drawer"), (Lines{"Use.kt:2", "Use.kt:3", "Use.kt:5"}));
}

TEST_F(NameMembers, ARubyWriterBesideItsReader) {
    load({{"till.rb", "class Till\n  def drawer\n    @d\n  end\n\n"
                      "  def drawer=(value)\n    @d = value\n  end\nend\n\n"
                      "class Box\n  def drawer=(value)\n    @d = value\n  end\nend\n"}});
    EXPECT_EQ(told("Till#drawer"), (Lines{"till.rb:6"}));
}

// `from till import *` brings what `__all__` spells.
TEST_F(NameMembers, PythonNamesAFileExports) {
    load({{"till.py", "__all__ = [\"shut\"]\n\n\ndef shut():\n    return 1\n\n\n"
                      "HOOKS = [\"shut\"]\n"}});
    const auto uses = scan("till.py:shut");
    EXPECT_TRUE(uses.unexplained.empty()) << "the file has no other `shut`";
    ASSERT_EQ(uses.taken.size(), 1U);
    EXPECT_EQ(at(uses.taken[0].file, uses.taken[0].line), "till.py:1");
    ASSERT_EQ(uses.quoted.size(), 1U);
    EXPECT_EQ(at(uses.quoted[0].file, uses.quoted[0].line), "till.py:8");
}

// `Self` names no type of the index: a value of it was one of another type, and `grade` of it
// no use at all.
TEST_F(NameMembers, AMemberOfAValueOfTypeSelf) {
    load({{"src/row.rs", "pub struct Row { n: u32 }\nimpl Row {\n"
                         "    pub fn grade(&self) -> u32 { self.n }\n"
                         "    pub fn read() -> Self {\n        let r = Self { n: 1 };\n"
                         "        r.grade();\n        r\n    }\n"
                         "    pub fn with(o: Self) {\n        o.grade();\n    }\n}\n"}});
    EXPECT_EQ(told("Row::grade"), (Lines{"src/row.rs:6", "src/row.rs:10"}));
    load({{"row.py", "class Row:\n    def grade(self):\n        return 1\n\n"
                     "    def a(self, o: Self):\n        o.grade()\n"}});
    EXPECT_EQ(told("Row.grade"), (Lines{"row.py:6"}));
    load({{"Row.swift", "class Row {\n  func grade() -> Int { return 1 }\n"
                        "  func c(o: Self) {\n    o.grade()\n  }\n"
                        "  static func d() {\n    let r = Self()\n    r.grade()\n  }\n}\n"}});
    EXPECT_EQ(told("Row.grade"), (Lines{"Row.swift:4", "Row.swift:8"}));
}

TEST_F(NameMembers, RustFormatStrings) {
    load({{"Cargo.toml", "[package]\nname = \"shop\"\n"},
          {"src/lib.rs", "pub const LIMIT: usize = 3;\n"
                         "pub fn show() { println!(\"{LIMIT}\"); }\n"
                         "pub fn wide(x: u32) -> String { format!(\"{x:>LIMIT$}\") }\n"
                         "pub fn debug() { println!(\"{LIMIT:?}\"); }\n"
                         // None of these reads the constant.
                         "pub fn braces() { println!(\"{{LIMIT}} LIMIT\"); }\n"
                         "pub fn text() -> &'static str { \"{LIMIT} \" }\n"
                         "pub fn total() -> u32 { 1 }\n"
                         "pub fn local(total: u32) { println!(\"{total}\"); }\n"
                         "#[error(\"{code} of a till\")]\npub struct Shut { code: u32 }\n"}});
    EXPECT_EQ(told("LIMIT"), (Lines{"src/lib.rs:2", "src/lib.rs:3", "src/lib.rs:4"}));
    EXPECT_EQ(told("total"), Lines{});
    EXPECT_EQ(told("Shut.code"), (Lines{"src/lib.rs:9"}));
}

// Each of these calls was for certain of a `Second`, so a `First` had no caller: the zero
// was false, and a rename of either wrote half of a program.
TEST_F(NameMembers, AValueThatMayBeAnotherByThenIsAPlaceForBoth) {
    const std::string two = "class First:\n    def shut(self):\n        return 1\n\n\n"
                            "class Second:\n    def shut(self):\n        return 2\n\n\n";
    const std::vector<std::pair<Files, std::string>> programs{
        {{{"a.py", two + "def use(x):\n    api = Second()\n    match x:\n        case api:\n"
                         "            pass\n    api.shut()\n"}},
         "a.py:16"},
        {{{"a.py", two + "def use():\n    api = Second()\n    from lib import api\n"
                         "    api.shut()\n"},
          {"lib.py", "from a import First\n\napi = First()\n"}},
         "a.py:14"},
        {{{"a.py", two + "def use(api):\n    xs = [Second()]\n    xs.append(api)\n"
                         "    xs[0].shut()\n"}},
         "a.py:14"},
        {{{"a.py", two + "class Box:\n    def __init__(self):\n        self.api = Second()\n\n"
                         "    def use(self):\n        self.api.shut()\n"},
          {"b.py", "from a import Box, First\n\nbox = Box()\nbox.api = First()\nbox.use()\n"}},
         "a.py:16"},
    };
    for (const auto& [files, place] : programs) {
        SCOPED_TRACE(files.front().second);
        load(files);
        EXPECT_TRUE(told("First.shut").contains(place));
        for (const auto& site :
             indexer::settled_sites(*snap_, node("Second.shut"), {.root = repo()})) {
            EXPECT_FALSE(site.certain) << at(site.file, site.line);
        }
        EXPECT_TRUE(told("Second.shut").contains(place));
    }
}

// Counter-example: nobody else writes `api`, and the call is no use of another's `shut`.
TEST_F(NameMembers, AFieldThatNobodyElseWritesTellsWhoseCallItIs) {
    load({{"a.py", "class First:\n    def shut(self):\n        return 1\n\n\n"
                   "class Second:\n    def shut(self):\n        return 2\n\n\n"
                   "class Box:\n    def __init__(self):\n        self.api = Second()\n\n"
                   "    def use(self):\n        self.api.shut()\n"},
          {"b.py", "from a import Box\n\nBox().use()\n"}});
    EXPECT_EQ(told("First.shut"), Lines{});
    EXPECT_EQ(told("Second.shut"), Lines{"a.py:16"});
}

// Each of two packages has a `State`. What this file writes is the one that it imports, which has
// no such member, and the other may be renamed past it. So many classes have a `run` that no edge
// guesses.
TEST_F(NameMembers, AValueOfANamesakeOfTheTypeIsNoneOfIt) {
    std::string boxes;
    for (int i = 0; i < 40; ++i) {
        boxes += "class Box" + std::to_string(i) + ":\n    def run(self):\n        return 1\n\n\n";
    }
    const std::string two = "def one(s: State):\n    s.run()\n\n\n"
                            "def two(s: \"Low\"):\n    s.run()\n";
    load({{"a/state.py", "class State:\n    def run(self):\n        return 1\n"},
          {"b/state.py", "class State:\n    def shut(self):\n        return 2\n\n\n"
                         "class Low(State):\n    pass\n"},
          {"c/box.py", boxes},
          {"own.py", "from a.state import State\n\n\nclass Low(State):\n    pass\n\n\n" + two},
          {"other.py", "from b.state import Low, State\n\n\n" + two},
          {"either.py", "from b.state import State\n\n\ndef far():\n"
                        "    from a.state import State\n    return State()\n\n\n"
                        "def one(s: State):\n    s.run()\n"}});
    const auto uses = scan("a/state.py:State.run");
    std::set<std::string> asked;
    for (const auto& use : uses.unexplained) {
        asked.insert(at(use.file, use.line));
    }
    std::set<std::string> presumed;
    for (const auto& use : uses.presumed) {
        presumed.insert(at(use.file, use.line));
    }
    EXPECT_EQ(presumed, (std::set<std::string>{"other.py:5", "other.py:9"}));
    EXPECT_FALSE(asked.contains("other.py:5"));
    EXPECT_FALSE(asked.contains("other.py:9"));
    EXPECT_TRUE(asked.contains("either.py:10")) << "which of the two is not told";
    EXPECT_TRUE(listed("a/state.py:State.run").contains("own.py:9"));
}

} // namespace
} // namespace ulsp::test
