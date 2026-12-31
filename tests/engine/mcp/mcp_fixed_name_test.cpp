// A name that the language gives its meaning is not renamed: a constructor's, what starts a
// program, what runs when a file is loaded or an object goes. By another name nothing runs it, and
// no use of the name says so. What merely is called so is an ordinary name, and one that a
// library's contract gives is asked about.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using Strings = std::vector<std::string>;

struct FixedNames {
    std::string test;
    std::vector<std::pair<std::string, std::string>> files;
    Strings constructors; // of a type called Till
    Strings of_no_name;   // constructors of what the index has no type for
    Strings unnamed;      // run by the language
    Strings ordinary;     // renamed as any other
    std::vector<std::pair<std::string, std::string>> of_a_contract; // and who declares it
};

std::ostream& operator<<(std::ostream& out, const FixedNames& c) {
    return out << c.test;
}

const std::vector<FixedNames>& fixed_names() {
    static const std::vector<FixedNames> kCases{
        {.test = "TypeScript",
         .files = {{"till/till.ts",
                    "export class Till {\n  constructor(public n: number) {}\n"
                    "}\nexport const t = new Till(1);\nexport function main() { return t.n; }\n"},
                   {"till/desk.ts",
                    "export class Desk {\n  static constructor() { return 1; }\n}\n"},
                   {"till/low.ts", "export interface Low {\n  constructor(): number;\n}\n"}},
         .constructors = {"till/till.ts:Till.constructor"},
         .of_no_name = {},
         .unnamed = {},
         .ordinary = {"till/desk.ts:Desk.constructor", "till/low.ts:Low.constructor",
                      "till/till.ts:main"},
         .of_a_contract = {}},
        {.test = "JavaScript",
         .files = {{"till/till.js", "export class Till {\n  constructor(n) { this.n = n; }\n}\n"
                                    "export const t = new Till(1);\n"},
                   {"till/desk.js",
                    "export default class {\n  constructor(n) { this.n = n; }\n}\n"}},
         .constructors = {"till/till.js:Till.constructor"},
         .of_no_name = {"till/desk.js:constructor"},
         .unnamed = {},
         .ordinary = {},
         .of_a_contract = {}},
        {.test = "Python",
         .files = {{"till/till.py",
                    "class Till:\n    def __init__(self, n):\n        self.n = n\n\n"
                    "    def init(self):\n        return self.n\n\n\nTill(1)\n"}},
         .constructors = {"till/till.py:Till.__init__"},
         .of_no_name = {},
         .unnamed = {},
         .ordinary = {"till/till.py:Till.init"},
         .of_a_contract = {}},
        {.test = "Ruby",
         .files = {{"till/till.rb", "class Till\n  def initialize(n)\n    @n = n\n  end\n\n"
                                    "  def main\n    @n\n  end\nend\nTill.new(1)\n"},
                   {"till/desk.rb", "class Desk\n  def self.initialize\n    1\n  end\nend\n"},
                   {"till/drawers.rb", "module Drawers\n  def initialize\n  end\nend\n"}},
         .constructors = {"till/till.rb:initialize"},
         .of_no_name = {"till/drawers.rb:initialize"},
         .unnamed = {},
         .ordinary = {"till/till.rb:main", "till/desk.rb:initialize"},
         .of_a_contract = {}},
        {.test = "Php",
         .files = {{"till/Till.php", "<?php\nclass Till {\n  function __construct($n) {}\n"
                                     "  function main() {}\n}\n$t = new Till(1);\n"}},
         .constructors = {"till/Till.php:Till::__construct"},
         .of_no_name = {},
         .unnamed = {},
         .ordinary = {"till/Till.php:Till::main"},
         .of_a_contract = {}},
        {.test = "Kotlin",
         .files = {{"till/Till.kt", "class Till {\n  constructor(n: Int)\n  fun main() {}\n}\n"},
                   {"till/App.kt", "fun main() {\n  Till(1)\n}\n"}},
         .constructors = {"till/Till.kt:Till.constructor"},
         .of_no_name = {},
         .unnamed = {"till/App.kt:main"},
         .ordinary = {"till/Till.kt:Till.main"},
         .of_a_contract = {}},
        {.test = "Swift",
         .files = {{"till/Till.swift", "class Till {\n  init(n: Int) {}\n}\n"
                                       "let t = Till(n: 1)\n"},
                   {"till/More.swift",
                    "extension Till {\n  convenience init() { self.init(n: 1) }\n}\n"
                    "extension String {\n  init(of: Till) { self.init() }\n}\n"},
                   {"till/App.swift", "@main\nstruct App {\n  static func main() {}\n}\n"
                                      "struct Desk {\n  static func main() {}\n}\n"}},
         .constructors = {"till/Till.swift:Till.init", "till/More.swift:Till.init"},
         .of_no_name = {"till/More.swift:String.init"},
         .unnamed = {"till/App.swift:App.main"},
         .ordinary = {"till/App.swift:Desk.main"},
         .of_a_contract = {}},
        {.test = "GDScript",
         .files = {{"till/till.gd", "class_name Till\n\nfunc _init():\n\tpass\n\n"
                                    "func open():\n\tpass\n"}},
         .constructors = {},
         .of_no_name = {"till/till.gd:_init"},
         .unnamed = {},
         .ordinary = {"till/till.gd:open"},
         .of_a_contract = {}},
        {.test = "Go",
         .files = {{"till/go.mod", "module till\n"},
                   {"till/main.go", "package main\n\nfunc init() {}\n\nfunc main() {}\n"},
                   {"till/shop/shop.go",
                    "package shop\n\ntype Till struct{}\n\nfunc (t Till) init() {}\n\n"
                    "func (t Till) String() string { return \"\" }\n\n"
                    "func (t Till) Len() int { return 1 }\n\ntype Desk []int\n\n"
                    "func (d Desk) Len() int { return 1 }\n\n"
                    "func (d Desk) Less(i, j int) bool { return i < j }\n\n"
                    "func (d Desk) Swap(i, j int) {}\n\n"
                    "func (d Desk) String(n int) string { return \"\" }\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/main.go:init", "till/main.go:main"},
         .ordinary = {"till/shop/shop.go:Till.init", "till/shop/shop.go:Till.Len",
                      "till/shop/shop.go:Desk.String"},
         .of_a_contract = {{"till/shop/shop.go:Till.String", "fmt.Stringer"},
                           {"till/shop/shop.go:Desk.Len", "sort.Interface"},
                           {"till/shop/shop.go:Desk.Swap", "sort.Interface"}}},
        {.test = "Rust",
         .files = {{"till/Cargo.toml", "[package]\nname = \"till\"\nversion = \"0.1.0\"\n"},
                   {"till/src/main.rs", "mod shop;\n\nfn main() {}\n"},
                   {"till/src/shop.rs",
                    "pub struct Till;\n\nimpl Till {\n    pub fn main(&self) {}\n"
                    "}\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/src/main.rs:main"},
         .ordinary = {"till/src/shop.rs:Till::main"},
         .of_a_contract = {}},
        {.test = "Java",
         .files = {{"till/Till.java",
                    "class Till {\n  public static void main(String[] args) {}\n"
                    "  public String toString() { return \"\"; }\n"
                    "  public boolean equals(Object other) { return true; }\n}\n"},
                   {"till/Desk.java", "class Desk {\n  static void main(int n) {}\n"
                                      "  String toString(int width) { return \"\"; }\n}\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/Till.java:Till.main"},
         .ordinary = {"till/Desk.java:Desk.main", "till/Desk.java:Desk.toString"},
         .of_a_contract = {{"till/Till.java:Till.toString", "Object"},
                           {"till/Till.java:Till.equals", "Object"}}},
        {.test = "CSharp",
         .files = {{"till/Till.cs", "class Till {\n  static void Main(string[] args) { }\n}\n"
                                    "class Desk {\n  void Main() { }\n}\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/Till.cs:Till.Main"},
         .ordinary = {"till/Till.cs:Desk.Main"},
         .of_a_contract = {}},
        {.test = "Scala",
         .files = {{"till/Till.scala",
                    "object Till {\n  def main(args: Array[String]): Unit = {}\n}\n"
                    "class Desk {\n  def main(n: Int): Int = n\n}\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/Till.scala:Till.main"},
         .ordinary = {"till/Till.scala:Desk.main"},
         .of_a_contract = {}},
        {.test = "Dart",
         .files = {{"till/till.dart",
                    "class Till {\n  String toString() => '';\n  void main() {}\n}\n"},
                   {"till/app.dart", "void main() {}\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/app.dart:main"},
         .ordinary = {"till/till.dart:Till.main"},
         .of_a_contract = {{"till/till.dart:Till.toString", "Object"}}},
        {.test = "C",
         .files = {{"till/till.c", "int start(void) { return 0; }\n"
                                   "int main(void) { return start(); }\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/till.c:main"},
         .ordinary = {"till/till.c:start"},
         .of_a_contract = {}},
        {.test = "Cpp",
         .files = {{"till/till.cpp", "struct Till {\n  int main() { return 1; }\n};\n"},
                   {"till/app.cpp", "int main() { return 0; }\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/app.cpp:main"},
         .ordinary = {"till/till.cpp:Till::main"},
         .of_a_contract = {}},
        {.test = "ObjectiveC",
         .files = {{"till/Till.m", "@implementation Till\n- (void)dealloc { }\n+ (void)load { }\n"
                                   "- (void)open { }\n@end\nint main(void) { return 0; }\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/Till.m:Till.dealloc", "till/Till.m:Till.load", "till/Till.m:main"},
         .ordinary = {"till/Till.m:Till.open"},
         .of_a_contract = {}},
        {.test = "Zig",
         .files = {{"till/till.zig", "pub fn main() void {}\n\nfn open() void {}\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/till.zig:main"},
         .ordinary = {"till/till.zig:open"},
         .of_a_contract = {}},
        {.test = "Haskell",
         .files = {{"till/Main.hs", "module Main where\n\nmain = return ()\n\nopen x = x\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/Main.hs:main"},
         .ordinary = {"till/Main.hs:open"},
         .of_a_contract = {}},
        {.test = "Elm",
         .files = {{"till/App.elm", "module App exposing (main)\n\nmain = open 1\n\nopen x = x\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/App.elm:main"},
         .ordinary = {"till/App.elm:open"},
         .of_a_contract = {}},
        {.test = "Elixir",
         .files = {{"till/till.ex", "defmodule Till do\n  defmacro __using__(opts), do: opts\n\n"
                                    "  def open(x), do: x\nend\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/till.ex:Till.__using__"},
         .ordinary = {"till/till.ex:Till.open"},
         .of_a_contract = {}},
        {.test = "Julia",
         .files = {{"till/till.jl", "module Till\nfunction __init__()\n  1\nend\n"
                                    "function open(x)\n  x\nend\nend\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/till.jl:Till.__init__"},
         .ordinary = {"till/till.jl:Till.open"},
         .of_a_contract = {}},
        {.test = "Perl",
         .files = {{"till/Till.pm",
                    "package Till;\nsub import { }\nsub DESTROY { }\nsub open_it { }\n"
                    "1;\n"}},
         .constructors = {},
         .of_no_name = {},
         .unnamed = {"till/Till.pm:import", "till/Till.pm:DESTROY"},
         .ordinary = {"till/Till.pm:open_it"},
         .of_a_contract = {}},
    };
    return kCases;
}

class EngineMcpFixedName : public ulsp::test::McpFixture,
                           public ::testing::WithParamInterface<FixedNames> {
protected:
    void SetUp() override {
        for (const auto& [path, text] : GetParam().files) {
            spit(repo() / path, text);
        }
        start();
    }

    std::string rename(const std::string& handle, const std::string& more = "") {
        return call("rename", R"({"handle":")" + handle + R"(","new_name":"zork")" + more + "}")
            .text;
    }

    void nothing_written() {
        for (const auto& [path, text] : GetParam().files) {
            EXPECT_EQ(slurp(repo() / path), text) << path;
        }
    }
};

TEST_P(EngineMcpFixedName, IsNotRenamedWhereTheLanguageGivesIt) {
    for (const auto& handle : GetParam().constructors) {
        const auto r = rename(handle, R"(,"apply":true,"allow_heuristic":true)");
        EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
        EXPECT_NE(r.find("is the language's name for the constructor of Till"), std::string::npos)
            << r;
        EXPECT_NE(r.find("\nfix: to rename the type: class Till ("), std::string::npos) << r;
    }
    for (const auto& handle : GetParam().of_no_name) {
        const auto r = rename(handle, R"(,"apply":true,"allow_heuristic":true)");
        EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
        EXPECT_NE(r.find("is the language's name for a constructor"), std::string::npos) << r;
    }
    for (const auto& handle : GetParam().unnamed) {
        const auto r = rename(handle, R"(,"apply":true,"allow_heuristic":true)");
        EXPECT_TRUE(r.starts_with("status: refused\n")) << r;
        EXPECT_NE(r.find("is run by code that does not write its name"), std::string::npos) << r;
    }
    nothing_written();
}

TEST_P(EngineMcpFixedName, IsRenamedWhereItIsAnyOther) {
    for (const auto& handle : GetParam().ordinary) {
        const auto r = rename(handle);
        EXPECT_TRUE(r.starts_with("status: preview\n")) << handle << "\n" << r;
    }
}

TEST_P(EngineMcpFixedName, IsAskedAboutWhereALibraryCallsIt) {
    for (const auto& [handle, contract] : GetParam().of_a_contract) {
        const auto r = rename(handle, R"(,"apply":true)");
        EXPECT_TRUE(r.starts_with("status: refused\n")) << handle << "\n" << r;
        EXPECT_NE(r.find("`" + contract + "`"), std::string::npos) << r;
        const auto told = rename(handle, R"(,"allow_heuristic":true)");
        EXPECT_TRUE(told.starts_with("status: preview\n")) << handle << "\n" << told;
    }
    nothing_written();
}

TEST_P(EngineMcpFixedName, IsNotCalledUnusedWhenItIsDeleted) {
    for (const auto& handle : GetParam().constructors) {
        const auto r = call("edit_symbol", R"({"handle":")" + handle + R"(","op":"delete"})").text;
        EXPECT_NE(r.find("is the language's name for the constructor of Till"), std::string::npos)
            << r;
    }
    for (const auto& handle : GetParam().unnamed) {
        const auto r = call("edit_symbol", R"({"handle":")" + handle + R"(","op":"delete"})").text;
        EXPECT_NE(r.find("is run by code that does not write its name"), std::string::npos) << r;
    }
    for (const auto& handle : GetParam().ordinary) {
        const auto r = call("edit_symbol", R"({"handle":")" + handle + R"(","op":"delete"})").text;
        EXPECT_EQ(r.find("is run by code that does not write its name"), std::string::npos) << r;
    }
}

INSTANTIATE_TEST_SUITE_P(Languages, EngineMcpFixedName, ::testing::ValuesIn(fixed_names()),
                         [](const auto& row) { return row.param.test; });

} // namespace
