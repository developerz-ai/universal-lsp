// A local whose type is that of the function around it: `var r = new Row(); r.grade();
// return r;`. The type a function gives was once read as a parameter called so, which hid the
// class: the call was a guess in Java, C# and Rust, and no use at all behind Rust's `Self`.
#include "../project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

struct Returned {
    std::string language;
    std::string file;
    std::string text;
    /// Definitions that call `grade` for certain.
    std::vector<std::string> callers;
    std::string grade;
};

class ReturnedValues : public ::testing::TestWithParam<Returned> {};

TEST_P(ReturnedValues, HaveTheTypeTheyAreMadeOf) {
    const auto& p = GetParam();
    const auto found = edges({{p.file, p.text}});
    for (const auto& caller : p.callers) {
        const auto line = p.file + ":" + caller + " -calls[resolved]-> " + p.file + ":" + p.grade;
        EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n" << found;
    }
}

INSTANTIATE_TEST_SUITE_P(
    Languages, ReturnedValues,
    ::testing::Values(
        Returned{"rust",
                 "r.rs",
                 "pub struct Row { n: u32 }\n"
                 "impl Row {\n"
                 "    fn grade(&self) -> u32 { self.n }\n"
                 "    fn read() -> Self { let r = Self { n: 1 }; r.grade(); r }\n"
                 "    fn named() -> Row { let r = Row { n: 1 }; r.grade(); return r; }\n"
                 "}\n"
                 "fn free() -> Row { let r = Row { n: 1 }; r.grade(); r }\n",
                 {"Row::read", "Row::named", "free"},
                 "Row::grade"},
        Returned{"java",
                 "Row.java",
                 "class Row { int grade() { return 1; }\n"
                 "  static Row a() { var r = new Row(); r.grade(); return r; } }\n"
                 "class Other { static Row b() { var r = new Row(); r.grade(); return r; } }\n",
                 {"Row.a", "Other.b"},
                 "Row.grade"},
        Returned{"csharp",
                 "Row.cs",
                 "class Row { public int grade() => 1;\n"
                 "  static Row A() { var r = new Row(); r.grade(); return r; } }\n"
                 "class Other { static Row B() { var r = new Row(); r.grade(); return r; } }\n",
                 {"Row.A", "Other.B"},
                 "Row.grade"},
        Returned{"kotlin",
                 "Row.kt",
                 "class Row { fun grade() = 1 }\n"
                 "fun a(): Row { val r = Row(); r.grade(); return r }\n",
                 {"a"},
                 "Row.grade"},
        Returned{"go",
                 "row.go",
                 "package p\ntype Row struct{}\n"
                 "func (r *Row) grade() int { return 1 }\n"
                 "func A() *Row { r := &Row{}; r.grade(); return r }\n"
                 "func B() Row { r := Row{}; r.grade(); return r }\n",
                 {"A", "B"},
                 "Row.grade"},
        Returned{"swift",
                 "Row.swift",
                 "struct Row { func grade() -> Int { 1 }\n"
                 "  static func a() -> Row { let r = Row(); r.grade(); return r }\n"
                 "  static func b() -> Self { let r = Self(); r.grade(); return r }\n"
                 "  func c(o: Self) { o.grade() } }\n",
                 {"Row.a", "Row.b", "Row.c"},
                 "Row.grade"},
        Returned{"php",
                 "Row.php",
                 "<?php\nclass Row { function grade() { return 1; }\n"
                 "  static function a(): Row { $r = new Row(); $r->grade(); return $r; }\n"
                 "  static function b(): self { $r = new self(); $r->grade(); return $r; } }\n",
                 {"Row::a", "Row::b"},
                 "Row::grade"},
        Returned{"python",
                 "row.py",
                 "class Row:\n    def grade(self):\n        return 1\n\n\n"
                 "def a() -> Row:\n    r = Row()\n    r.grade()\n    return r\n",
                 {"a"},
                 "Row.grade"},
        Returned{"typescript",
                 "row.ts",
                 "export class Row { grade() { return 1; } }\n"
                 "export function a(): Row { const r = new Row(); r.grade(); return r; }\n",
                 {"a"},
                 "Row.grade"}),
    [](const auto& param_info) { return param_info.param.language; });

} // namespace
