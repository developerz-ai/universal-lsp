// Rust: what a macro is given is tokens to the grammar, and expressions in `assert_eq!`. A name
// among them is the variable around the macro, unless the tokens declare one of their own, or
// are code for another place (`quote!`).
#include "../project.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

struct Given {
    std::string name;
    std::string text;
    bool certain;
};

void PrintTo(const Given& g, std::ostream* out) {
    *out << g.name;
}

class MacroTokens : public ::testing::TestWithParam<Given> {};

TEST_P(MacroTokens, HaveTheTypeOfTheVariableAround) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/row.rs", "pub struct Row { pub total: u32 }\n"
                                  "impl Row {\n"
                                  "    pub fn grade(&self) -> u32 { self.total }\n"
                                  "    pub fn near(&self) -> Row { todo!() }\n"
                                  "    pub fn own(&self) { assert!(self.grade() > 1); }\n"
                                  "}\n"
                                  "pub struct Other;\n"
                                  "impl Other { pub fn grade(&self) -> u32 { 1 } }\n"},
                   {"src/main.rs", "mod row;\nuse row::Row;\n" + GetParam().text}});
    const auto found = test::reference_edges(g);
    const bool certain =
        found.find("src/main.rs:caller -calls[resolved]-> src/row.rs:Row::grade\n") !=
        std::string::npos;
    EXPECT_EQ(certain, GetParam().certain) << GetParam().text << found;
    EXPECT_NE(found.find("src/row.rs:Row::own -calls[resolved]-> src/row.rs:Row::grade\n"),
              std::string::npos)
        << found;
}

INSTANTIATE_TEST_SUITE_P(
    Rust, MacroTokens,
    ::testing::Values(
        Given{"Assert", "fn caller(r: &Row) { assert_eq!(r.grade(), 1); }\n", true},
        Given{"Print", "fn caller(r: &Row) { println!(\"{}\", r.grade()); }\n", true},
        Given{"Local",
              "fn caller(o: Option<Row>) { let r = o.unwrap(); assert!(r.grade() > 1); }\n", true},
        Given{"Chain", "fn caller(r: &Row) { assert_eq!(r.near().near().grade(), 1); }\n", true},
        Given{"Taken",
              "fn caller(o: Option<Row>) { assert_eq!(o.as_ref().unwrap().grade(), 1); }\n", true},
        Given{"Index", "fn caller(v: Vec<Row>) { assert_eq!(v[0].grade(), 1); }\n", true},
        Given{"Nested", "fn caller(r: &Row) { assert_eq!(1, (r.grade() + 1)); }\n", true},
        Given{"InAMacro", "fn caller(r: &Row) { println!(\"{}\", format!(\"{}\", r.grade())); }\n",
              true},
        Given{"Negated", "fn caller(r: &Row) { assert!(!(r.grade() > 1)); }\n", true},
        Given{"NegatedSecond", "fn caller(r: &Row) { assert!(a && !(r.grade() > 1)); }\n", true},
        Given{"NegatedBehindAWord",
              "fn caller(r: &Row) { println!(\"{}\", if !(r.grade() > 1) { 1 } else { 2 }); }\n",
              true},
        // Its own `r`, and what is none.
        Given{"AClosures", "fn caller(r: &Row) { assert!(all().any(|r| r.grade() > 1)); }\n",
              false},
        Given{"AClosuresPair",
              "fn caller(r: &Row) { assert!(all().any(|(_, r)| r.grade() > 1)); }\n", false},
        Given{
            "AMatchs",
            "fn caller(r: &Row) { println!(\"{}\", match x { Some(r) => r.grade(), _ => 1 }); }\n",
            false},
        Given{"AGuards", "fn caller(r: &Row) { assert!(matches!(x, Some(r) if r.grade() > 1)); }\n",
              false},
        Given{"AMatchesItself",
              "fn caller(r: &Row) { let _ = matches!(x, Some(r) if r.grade() > 1); }\n", false},
        Given{"AFieldOfTheUnknown", "fn caller(r: &Row) { assert_eq!(x.r.grade(), 1); }\n", false},
        Given{"ALets", "fn caller(r: &Row) { println!(\"{}\", { let r = x; r.grade() }); }\n",
              false},
        Given{"AnIfLets",
              "fn caller(r: &Row) { println!(\"{}\", if let Some(r) = x { r.grade() } else { 1 }); "
              "}\n",
              false},
        Given{"ALoops",
              "fn caller(r: &Row) { println!(\"{:?}\", { for r in x { r.grade(); } }); }\n", false},
        Given{"AFunctions",
              "fn caller(r: &Row) { println!(\"{:?}\", { fn f(r: X) { r.grade(); } }); }\n", false},
        Given{"CodeForElsewhere", "fn caller(r: &Row) { quote!(r.grade()); }\n", false},
        Given{"AMacroNoListHas", "fn caller(r: &Row) { check!(r.grade()); }\n", false},
        Given{"AMacroNoListHasInOneOfThem",
              "fn caller(r: &Row) { assert!(a && !my::check!(r.grade())); }\n", false},
        Given{"AFieldOfTheName", "fn caller(r: &Row, o: X) { assert_eq!(o.r.grade(), 1); }\n",
              false},
        Given{"APath", "fn caller(r: &Row) { assert_eq!(x::r.grade(), 1); }\n", false}),
    [](const auto& tested) { return tested.param.name; });

} // namespace
