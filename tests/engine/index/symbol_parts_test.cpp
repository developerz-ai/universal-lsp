// The definitions one symbol is written in (indexer::other_parts): proven where one scope of a
// file has them, told where another file may add to it, and no others of the name.
#include "engine/index/symbol_parts.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <ostream>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

struct Parts {
    std::string test;
    std::string symbol; // the first definition it names is asked about
    Files files;
    std::set<std::string> proven; // "path:line"
    std::set<std::string> likely;
};

std::ostream& operator<<(std::ostream& out, const Parts& c) {
    return out << c.test;
}

const std::vector<Parts>& cases() {
    static const std::vector<Parts> kCases{
        {"CsharpPartialClass",
         "till/a.cs:Till",
         {{"till/a.cs", "namespace Shop;\n"
                        "public partial class Till {\n"
                        "  int a;\n"
                        "}\n"},
          {"till/b.cs", "namespace Shop;\n"
                        "public partial class Till {\n"
                        "  int b;\n"
                        "}\n"},
          {"till/c.cs", "namespace Shop;\n"
                        "public class Till<T> {\n"
                        "}\n"}},
         {},
         {"till/b.cs:2"}},
        {"CsharpInOneFile",
         "till/a.cs:ITill",
         {{"till/a.cs", "namespace Shop;\n"
                        "partial interface ITill {\n"
                        "}\n"
                        "partial interface ITill {\n"
                        "}\n"
                        "interface ITill<T> {\n"
                        "}\n"}},
         {"till/a.cs:4"},
         {}},
        {"CsharpNamespace",
         "till/a.cs:Shop",
         {{"till/a.cs", "namespace Shop {\n"
                        "  class A { }\n"
                        "}\n"},
          {"till/b.cs", "namespace Shop {\n"
                        "  class B { }\n"
                        "}\n"}},
         {},
         {"till/b.cs:1"}},
        {"RubyClassOpenedAgain",
         "lib/a.rb:Till",
         {{"lib/a.rb", "class Till\n"
                       "  def a; end\n"
                       "end\n"
                       "class Till\n"
                       "  def b; end\n"
                       "end\n"},
          {"lib/b.rb", "class Till\n"
                       "  def c; end\n"
                       "end\n"},
          {"lib/c.rb", "module Shop\n"
                       "  class Till\n"
                       "  end\n"
                       "end\n"}},
         {"lib/a.rb:4"},
         {"lib/b.rb:1"}},
        {"RubyModuleAndACompactPath",
         "lib/a.rb:Till",
         {{"lib/a.rb", "module Shop\n"
                       "  class Till\n"
                       "  end\n"
                       "end\n"},
          {"lib/b.rb", "class Shop::Till\n"
                       "end\n"}},
         {},
         {"lib/b.rb:1"}},
        {"RubyClassInTwoBlocks",
         "Till",
         {{"spec/a_spec.rb", "describe 'a' do\n"
                             "  class Till\n"
                             "  end\n"
                             "end\n"
                             "describe 'b' do\n"
                             "  class Till\n"
                             "  end\n"
                             "end\n"}},
         {},
         {"spec/a_spec.rb:6"}},
        {"RubyMethodBesideOneOfTheClass",
         "Till#open",
         {{"lib/a.rb", "class Till\n"
                       "  def open; end\n"
                       "  def self.open; end\n"
                       "  def open; end\n"
                       "end\n"},
          {"lib/b.rb", "def open; end\n"}},
         {"lib/a.rb:4"},
         {}},
        {"CppNamespace",
         "src/a.hpp:shop",
         {{"src/a.hpp", "namespace shop {\n"
                        "int a();\n"
                        "}\n"
                        "namespace shop {\n"
                        "int b();\n"
                        "}\n"},
          {"src/b.hpp", "namespace shop {\n"
                        "int c();\n"
                        "}\n"}},
         {"src/a.hpp:4"},
         {"src/b.hpp:1"}},
        {"CppDeclaredAhead",
         "src/till.hpp:Till",
         {{"src/till.hpp", "namespace shop {\n"
                           "class Till {\n"
                           "  int n;\n"
                           "};\n"
                           "}\n"},
          {"src/ahead.hpp", "namespace shop {\n"
                            "class Till;\n"
                            "}\n"},
          {"tool/main.cpp", "namespace shop {\n"
                            "class Till {\n"
                            "  int m;\n"
                            "};\n"
                            "}\n"}},
         {},
         {"src/ahead.hpp:2"}},
        {"CppOverloads",
         "Till::open",
         {{"src/a.cpp", "struct Till {\n"
                        "  void open(int n) {}\n"
                        "  void open(char c) {}\n"
                        "};\n"}},
         {},
         {}},
        {"CMacroUnderEachCondition",
         "src/a.c:LIMIT",
         {{"src/a.c", "#ifdef BIG\n"
                      "#define LIMIT 10\n"
                      "#else\n"
                      "#define LIMIT 3\n"
                      "#endif\n"},
          {"src/b.c", "#define LIMIT 4\n"}},
         {"src/a.c:4"},
         {}},
        {"TypeScriptInterface",
         "src/a.ts:Till",
         {{"src/a.ts", "export interface Till {\n"
                       "  a: number;\n"
                       "}\n"
                       "export interface Till {\n"
                       "  b: number;\n"
                       "}\n"},
          {"src/b.ts", "export interface Till {\n"
                       "  c: number;\n"
                       "}\n"}},
         {"src/a.ts:4"},
         {}},
        {"TypeScriptClassAndInterface",
         "Till",
         {{"src/a.ts", "export class Till {\n"
                       "  a = 1;\n"
                       "}\n"
                       "export interface Till {\n"
                       "  b: number;\n"
                       "}\n"}},
         {"src/a.ts:4"},
         {}},
        {"TypeScriptFunctionAndNamespace",
         "till",
         {{"src/a.ts", "export function till() {}\n"
                       "export namespace till {\n"
                       "  export const a = 1;\n"
                       "}\n"}},
         {"src/a.ts:2"},
         {}},
        {"TypeScriptTypeAndValue",
         "Till",
         {{"src/a.ts", "export type Till = { a: number };\n"
                       "export const Till = { make: () => 1 };\n"}},
         {"src/a.ts:2"},
         {}},
        {"TypeScriptOverloads",
         "open",
         {{"src/a.ts", "export function open(n: number): number;\n"
                       "export function open(s: string): string;\n"
                       "export function open(v: any) {\n"
                       "  return v;\n"
                       "}\n"}},
         {"src/a.ts:2", "src/a.ts:3"},
         {}},
        {"TypeScriptAccessorsBesideAStatic",
         "Till.total",
         {{"src/a.ts", "export class Till {\n"
                       "  get total() { return 1; }\n"
                       "  set total(n: number) {}\n"
                       "  static total() {}\n"
                       "}\n"}},
         {"src/a.ts:3"},
         {}},
        {"TypeScriptInTwoCallbacks",
         "Till",
         {{"src/a.test.ts", "describe('a', () => {\n"
                            "  class Till {}\n"
                            "  new Till();\n"
                            "});\n"
                            "describe('b', () => {\n"
                            "  class Till {}\n"
                            "  new Till();\n"
                            "});\n"}},
         {},
         {}},
        {"JavaScriptMethodsOfTwoObjects",
         "tills.open",
         {{"src/a.js", "export const tills = {\n"
                       "  one: { open() {} },\n"
                       "  two: { open() {} },\n"
                       "};\n"}},
         {},
         {}},
        {"PythonAccessorsAndAnotherModule",
         "app/a.py:Till.total",
         {{"app/a.py", "class Till:\n"
                       "    @property\n"
                       "    def total(self):\n"
                       "        return 1\n"
                       "\n"
                       "    @total.setter\n"
                       "    def total(self, n):\n"
                       "        self.n = n\n"},
          {"app/b.py", "class Till:\n"
                       "    def total(self):\n"
                       "        return 2\n"}},
         {"app/a.py:7"},
         {}},
        {"PythonUnderEachCondition",
         "app/a.py:Till",
         {{"app/a.py", "import sys\n"
                       "\n"
                       "if sys.platform == 'win32':\n"
                       "    class Till:\n"
                       "        a = 1\n"
                       "else:\n"
                       "    class Till:\n"
                       "        b = 1\n"},
          {"app/b.py", "class Till:\n"
                       "    c = 1\n"}},
         {"app/a.py:7"},
         {}},
        {"DartAccessors",
         "Till.total",
         {{"lib/a.dart", "class Till {\n"
                         "  int get total => 1;\n"
                         "  set total(int n) {}\n"
                         "}\n"}},
         {"lib/a.dart:3"},
         {}},
        {"JavaOverloadsAndAnotherPackage",
         "src/a/Till.java:Till.open",
         {{"src/a/Till.java", "package a;\n"
                              "class Till {\n"
                              "  void open(int n) {}\n"
                              "  void open(String s) {}\n"
                              "}\n"},
          {"src/b/Till.java", "package b;\n"
                              "class Till {\n"
                              "}\n"}},
         {},
         {}},
        {"JavaClassOfEachFlavour",
         "free/a/Till.java:Till",
         {{"free/a/Till.java", "package a;\n"
                               "class Till {\n"
                               "}\n"},
          {"paid/a/Till.java", "package a;\n"
                               "class Till {\n"
                               "}\n"},
          {"src/b/Till.java", "package b;\n"
                              "class Till {\n"
                              "}\n"}},
         {},
         {"paid/a/Till.java:2"}},
        {"KotlinExpectAndActual",
         "common/Till.kt:open",
         {{"common/Till.kt", "package shop\n"
                             "expect fun open(): Int\n"
                             "fun open(n: Int): Int = n\n"},
          {"jvm/Till.kt", "package shop\n"
                          "actual fun open(): Int = 1\n"},
          {"other/Till.kt", "package other\n"
                            "actual fun open(): Int = 1\n"}},
         {},
         {"jvm/Till.kt:2"}},
        {"GoFileOfEachPlatform",
         "till/a_linux.go:Drawer.Shut",
         {{"till/a_linux.go", "package till\n"
                              "\n"
                              "type Drawer struct{ a int }\n"
                              "\n"
                              "func (d *Drawer) Shut() {}\n"},
          {"till/a_windows.go", "package till\n"
                                "\n"
                                "type Drawer struct{ b int }\n"
                                "\n"
                                "func (d *Drawer) Shut() {}\n"},
          {"shop/a.go", "package shop\n"
                        "\n"
                        "type Drawer struct{ c int }\n"
                        "\n"
                        "func (d *Drawer) Shut() {}\n"}},
         {},
         {"till/a_windows.go:5"}},
        {"RustTypeUnderEachCondition",
         "Till",
         {{"src/lib.rs", "#[cfg(unix)]\n"
                         "pub struct Till;\n"
                         "#[cfg(windows)]\n"
                         "pub struct Till;\n"}},
         {"src/lib.rs:4"},
         {}},
        {"RustFunctionUnderEachCondition",
         "open",
         {{"src/lib.rs", "#[cfg(unix)]\n"
                         "pub fn open() {}\n"
                         "#[cfg(windows)]\n"
                         "pub fn open() {}\n"}},
         {},
         {"src/lib.rs:4"}},
        {"RustFunctionGivenToEachMacro",
         "open",
         {{"src/lib.rs", "cfg_unix! {\n"
                         "    pub fn open() {}\n"
                         "}\n"
                         "cfg_windows! {\n"
                         "    pub fn open() {}\n"
                         "}\n"}},
         {},
         {"src/lib.rs:5"}},
        {"RustMethodOfTwoTraits",
         "Till::open",
         {{"src/lib.rs", "pub trait A { fn open(&self); }\n"
                         "pub trait B { fn open(&self); }\n"
                         "pub struct Till;\n"
                         "impl A for Till { fn open(&self) {} }\n"
                         "impl B for Till { fn open(&self) {} }\n"}},
         {},
         {}},
        {"ElixirClauses",
         "Till.open",
         {{"lib/a.ex", "defmodule Till do\n"
                       "  def open(0), do: 1\n"
                       "  def open(n), do: n\n"
                       "end\n"}},
         {},
         {"lib/a.ex:3"}},
        {"ScalaCompanion",
         "Till",
         {{"src/a.scala", "package shop\n"
                          "class Till(val n: Int)\n"
                          "object Till { val n = 1 }\n"}},
         {"src/a.scala:3"},
         {}},
        {"CssClass",
         "web/a.css:till",
         {{"web/a.css", ".till { color: red; }\n"
                        ".till:hover { color: blue; }\n"},
          {"web/b.css", ".till { margin: 0; }\n"}},
         {"web/a.css:2"},
         {"web/b.css:1"}},
        {"MarkdownExamples",
         "Till",
         {{"doc.md", "```python\n"
                     "class Till:\n"
                     "    pass\n"
                     "```\n"
                     "\n"
                     "```python\n"
                     "class Till:\n"
                     "    pass\n"
                     "```\n"}},
         {},
         {}}};
    return kCases;
}

class SymbolPartsOf : public NameUses, public testing::WithParamInterface<Parts> {
protected:
    analysis::index::Row first(const std::string& spec) const {
        const auto rows = indexer::resolve_symbol(*snap_, spec);
        EXPECT_FALSE(rows.empty()) << spec;
        return rows.empty() ? 0 : *std::ranges::min_element(rows);
    }
};

TEST_P(SymbolPartsOf, AreItsOtherDefinitions) {
    load(GetParam().files);
    std::set<std::string> proven;
    std::set<std::string> likely;
    for (const auto& part :
         indexer::other_parts(*snap_, first(GetParam().symbol), {.root = repo()})) {
        (part.proven ? proven : likely)
            .insert(at(snap_->row_file(part.row), snap_->symbols().start_line[part.row]));
    }
    EXPECT_EQ(proven, GetParam().proven);
    EXPECT_EQ(likely, GetParam().likely);
}

// `affected` asks for all definitions of a file at once, and those of one symbol share what
// is known of it. That says of each what asking for it alone says; only what goes along is
// told once, with the first of them.
TEST_P(SymbolPartsOf, AskedForTogetherAreWhatEachIsAlone) {
    load(GetParam().files);
    const auto name = std::string(snap_->symbols().name(first(GetParam().symbol)));
    std::vector<std::uint32_t> nodes;
    for (std::uint32_t file = 0; file < snap_->files().size(); ++file) {
        for (const auto row : snap_->rows_of_file(file)) {
            if (snap_->symbols().name(row) == name) {
                nodes.push_back(snap_->row_node(row));
            }
        }
    }
    const indexer::NameScan scan{.root = repo(), .again = true};
    for (const bool backwards : {false, true}) {
        SCOPED_TRACE(backwards);
        std::ranges::reverse(nodes);
        const auto together = indexer::unexplained_uses(*snap_, nodes, scan);
        std::set<std::string> along;
        std::set<std::string> along_alone;
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto alone = indexer::unexplained_uses(*snap_, nodes[i], scan);
            EXPECT_EQ(together[i].unexplained, alone.unexplained) << i;
            EXPECT_EQ(together[i].again, alone.again) << i;
            EXPECT_EQ(together[i].aliases, alone.aliases) << i;
            EXPECT_EQ(together[i].quoted, alone.quoted) << i;
            EXPECT_EQ(together[i].complete, alone.complete) << i;
            const auto row = snap_->graph().ref(nodes[i]).row;
            const auto own = at(snap_->row_file(row), snap_->symbols().start_line[row]);
            along.insert(own); // asked about: whoever joins the lists has it
            along_alone.insert(own);
            for (const auto& use : together[i].along) {
                along.insert(at(use.file, use.line));
            }
            for (const auto& use : alone.along) {
                along_alone.insert(at(use.file, use.line));
            }
        }
        EXPECT_EQ(along, along_alone);
    }
}

INSTANTIATE_TEST_SUITE_P(Languages, SymbolPartsOf, testing::ValuesIn(cases()),
                         [](const auto& test) { return test.param.test; });

// What uses another part by its edge is a use of the symbol, for sure or maybe, and a zero
// says nothing of it: no edge has to explain it.
TEST_F(NameUses, WhatUsesAnotherPartIsToldWithIt) {
    const auto lines = [&](const std::vector<indexer::NameUse>& uses) {
        std::set<std::string> out;
        for (const auto& use : uses) {
            out.insert(at(use.file, use.line));
        }
        return out;
    };
    load({{"lib/a.rb", "class Till\n  def a; end\nend\n"},
          {"lib/b.rb", "class Till\n  def b\n    Till.new\n  end\nend\n"}});
    const auto ruby = scan("lib/a.rb:Till");
    EXPECT_EQ(lines(ruby.again), (std::set<std::string>{"lib/b.rb:1", "lib/b.rb:3"}));
    EXPECT_TRUE(ruby.unexplained.empty());
    EXPECT_EQ(scan("lib/a.rb:Till", 1).again.size(), 2U) << "half of them is no rename";
    const auto unasked = indexer::unexplained_uses(*snap_, node("lib/a.rb:Till"), {.root = repo()});
    EXPECT_TRUE(unasked.again.empty());
    EXPECT_TRUE(unasked.unexplained.empty());
    EXPECT_TRUE(unasked.complete);

    load({{"till/a.cs", "namespace Shop;\npartial class Till {\n  public Till() {}\n}\n"},
          {"till/b.cs", "namespace Shop;\npartial class Till {\n  public Till(int n) {}\n}\n"}});
    const auto csharp = scan("till/a.cs:Shop.Till");
    EXPECT_EQ(lines(csharp.along), (std::set<std::string>{"till/a.cs:3"}));
    EXPECT_EQ(lines(csharp.again), (std::set<std::string>{"till/b.cs:2", "till/b.cs:3"}));

    load({{"src/a.ts", "export interface Till {\n  a: number;\n}\nexport interface Till {\n"
                       "  b: number;\n}\nexport const open = (till: Till) => till.a;\n"}});
    const auto script = scan("src/a.ts:Till");
    EXPECT_EQ(script.along.size(), 1U);
    EXPECT_TRUE(script.again.empty());
    EXPECT_TRUE(script.unexplained.empty());
    const auto sites = indexer::settled_sites(*snap_, node("src/a.ts:Till"), {.root = repo()});
    ASSERT_EQ(sites.size(), 1U);
    EXPECT_TRUE(sites.front().certain) << "either interface is the one it means";
}

} // namespace
} // namespace ulsp::test
