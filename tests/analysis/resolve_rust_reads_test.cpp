// Rust: every way to use a constant, a static, a variant, a function as a value, a
// field or a macro is an edge to it, certain where the path or the type proves it; a
// local variable of its name is never one.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

/// The edges of `run` in src/lib.rs, those to its own file with no path.
std::string of_run(const std::string& all) {
    const std::string from = "src/lib.rs:run -";
    const std::string own = "src/lib.rs:";
    std::string out;
    for (std::size_t at = 0; at < all.size();) {
        const auto end = all.find('\n', at);
        auto line = all.substr(at, end - at);
        at = end + 1;
        if (line.starts_with(from)) {
            line = line.substr(from.size());
            if (const auto to = line.find("-> ") + 3; line.substr(to).starts_with(own)) {
                line.erase(to, own.size());
            }
            out += line + "\n";
        }
    }
    return out;
}

/// `source` and the edges its `run` has, all of them, a line each, sorted.
struct Case {
    std::string source;
    std::string want;
};

void check(const std::vector<Case>& cases) {
    for (const auto& c : cases) {
        SCOPED_TRACE(c.source);
        EXPECT_EQ(of_run(edges({{"Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n"},
                                {"src/lib.rs", c.source}})),
                  c.want);
    }
}

TEST(RustReads, AConstantIsReadWhereverAValueStands) {
    const std::string head = "const MAX: usize = 4;\nstruct Buf<const N: usize>;\n";
    const std::string read = "reads[resolved]-> MAX\n";
    std::vector<Case> cases;
    for (const std::string body : {"let n = MAX;",
                                   "f(MAX);",
                                   "x.set(MAX);",
                                   "MAX + 1;",
                                   "-MAX;",
                                   "&MAX;",
                                   "return MAX;",
                                   "MAX",
                                   "if MAX > 1 {}",
                                   "while i < MAX {}",
                                   "for i in 0..MAX {}",
                                   "for i in 0..=MAX {}",
                                   "[0; MAX];",
                                   "[MAX, 1];",
                                   "(MAX, 1);",
                                   "x[MAX];",
                                   "MAX as u8;",
                                   "MAX.pow(2);",
                                   "MAX?;",
                                   "|i| i + MAX;",
                                   "Some(MAX);",
                                   "match MAX { _ => 1 };",
                                   "match n { MAX => 1, _ => 2 };",
                                   "match n { 0..=MAX => 1, _ => 2 };",
                                   "match n { 1 | MAX => 1, _ => 2 };",
                                   "match n { (MAX, _) => 1, _ => 2 };",
                                   "match n { [MAX, ..] => 1, _ => 2 };",
                                   "match n { &MAX => 1, _ => 2 };",
                                   "match n { P { x: MAX } => 1, _ => 2 };",
                                   "match n { Some(MAX) => 1, _ => 2 };",
                                   "match n { x if x < MAX => 1, _ => 2 };",
                                   "if let MAX = n {}",
                                   "let b: [u8; MAX];",
                                   "let b: [u8; MAX * 2];",
                                   "{ { MAX } }",
                                   "loop { break MAX; }",
                                   "async { MAX };",
                                   "unsafe { MAX };",
                                   "x = MAX;",
                                   "x += MAX;",
                                   "let Some(MAX) = n else { return };",
                                   "const TWICE: usize = 1; MAX;"}) {
        cases.push_back({head + "fn run() { " + body + " }\n", read});
    }
    // Where a type stands: a generic argument.
    cases.push_back({head + "fn run() { let b: Buf<MAX>; }\n",
                     "reads[resolved]-> MAX\nreferences[resolved]-> Buf\n"});
    cases.push_back({head + "fn run(b: Buf<{ MAX }>) {}\n",
                     "reads[resolved]-> MAX\nreferences[resolved]-> Buf\n"});
    check(cases);
}

TEST(RustReads, AConstantIsReadWhereAMacroTakesAnExpression) {
    const std::string head = "const MAX: usize = 4;\nfn size() -> usize { 1 }\n";
    const std::string read = "reads[resolved]-> MAX\n";
    std::vector<Case> cases;
    for (const std::string body :
         {"assert_eq!(n, MAX);", "assert!(n < MAX, \"no {}\", n);", "println!(\"{}\", MAX);",
          "format!(\"{n}\", n = MAX);", "vec![0; MAX];", "vec![MAX];", "dbg!(MAX);",
          "matches!(n, MAX | 2);", "assert!(matches!(n, Some(MAX)));", "panic!(\"{}\", MAX + 1);",
          "std::assert_eq!(n, MAX);", "info!(limit = MAX, \"x\");", "vec![(1, MAX)];",
          "json!({ \"a\": MAX });", "tracing::warn!(MAX);"}) {
        cases.push_back({head + "fn run() { " + body + " }\n", read});
    }
    // Any other macro decides what becomes of it.
    const std::string maybe = "reads_candidate[heuristic of 1]-> MAX\n";
    for (const std::string body :
         {"select! { x = MAX => {} }", "custom!({ \"a\": MAX });", "assert!(custom!(MAX));"}) {
        cases.push_back({head + "fn run() { " + body + " }\n", maybe});
    }
    cases.push_back({head + "fn run() { assert_eq!(size(), 1); }\n", "calls[resolved]-> size\n"});
    cases.push_back({head + "fn run() { select! { x = size() => {} } }\n",
                     "calls_candidate[heuristic of 1]-> size\n"});
    // What the tokens bind is a variable: of a closure, a `let`, an arm.
    for (const std::string body :
         {"assert!(v.iter().any(|size| size > 1));", "select! { size = f() => size }",
          "x!({ let size = 1; size(2) });", "x!(match n { Some(size) => size, });",
          "x!(for size in v { size });"}) {
        cases.push_back({head + "fn run() { " + body + " }\n", ""});
    }
    check(cases);
}

TEST(RustReads, AStaticIsReadAndWritten) {
    const std::string head = "static mut COUNT: u32 = 0;\nstatic NAME: &str = \"\";\n";
    check({
        {head + "fn run() { unsafe { COUNT = 1; } }\n", "writes[resolved]-> COUNT\n"},
        {head + "fn run() { unsafe { COUNT += 1; } }\n", "writes[resolved]-> COUNT\n"},
        {head + "fn run() { unsafe { crate::COUNT = 1; } }\n", "writes[resolved]-> COUNT\n"},
        {head + "fn run() { NAME.len(); }\n", "reads[resolved]-> NAME\n"},
    });
}

TEST(RustReads, AVariantIsReadHoweverItIsSpelled) {
    const std::string head = "enum Shape { Unit, Circle(u32), Square { side: u32 } }\n";
    const std::string shape = "references[resolved]-> Shape\n";
    const auto read = [&](const std::string& variant) {
        return "reads[resolved]-> Shape::" + variant + "\n";
    };
    const std::string shown = head + "use Shape::*;\n";
    check({
        {head + "fn run() { f(Shape::Unit); }\n", read("Unit") + shape},
        {head + "fn run() { f(crate::Shape::Unit); }\n", read("Unit") + shape},
        {head + "fn run() { f(Shape::Circle(1)); }\n", read("Circle") + shape},
        {head + "fn run() { v.map(Shape::Circle); }\n", read("Circle") + shape},
        {head + "fn run() { f(Shape::Square { side: 1 }); }\n",
         read("Square") + shape + "writes[resolved]-> Shape::Square::side\n"},
        {head + "fn run() { match s { Shape::Unit => 1, _ => 2 }; }\n", read("Unit") + shape},
        {head + "fn run() { match s { Shape::Circle(r) => r, _ => 2 }; }\n",
         read("Circle") + shape},
        {head + "fn run() { match s { Shape::Square { side } => side, _ => 2 }; }\n",
         "reads[resolved]-> Shape::Square\nreads[resolved]-> Shape::Square::side\n" + shape},
        {head + "fn run() { if let Shape::Circle(_) = s {} }\n", read("Circle") + shape},
        {head + "fn run() { assert!(matches!(s, Shape::Unit)); }\n", read("Unit") + shape},
        {head + "fn run() { assert_eq!(s, Shape::Circle(1)); }\n", read("Circle") + shape},
        {shown + "fn run() { f(Unit); }\n", read("Unit")},
        {shown + "fn run() { match s { Unit => 1, Circle(r) => r }; }\n",
         read("Circle") + read("Unit")},
        {head + "use Shape::Circle as Round;\nfn run() { Round(1); }\n", read("Circle")},
        // The prelude's, and one this file does not show, are no variant here.
        {head + "fn run() { f(None); Some(1); Ok(Unit); }\n", ""},
        {"enum Mode { None, Some }\nfn run() { f(None); }\n", ""},
        {"enum Mode { None, Some }\nuse Mode::*;\nfn run() { f(None); }\n",
         "reads[resolved]-> Mode::None\n"},
    });
}

TEST(RustReads, WhatAnImplHasIsReadThroughItsType) {
    const std::string head = "struct Conf { limit: u32 }\nimpl Conf {\n  const MAX: u32 = 1;\n"
                             "  fn parse(s: &str) -> u32 { 1 }\n  fn limit(&self) -> u32 { 1 }\n";
    const std::string conf = "references[resolved]-> Conf\n";
    check({
        {head + "}\nfn run() { f(Conf::MAX); }\n", "reads[resolved]-> Conf::MAX\n" + conf},
        {head + "}\nfn run() { v.map(Conf::parse); }\n", "reads[resolved]-> Conf::parse\n" + conf},
        {head + "}\nfn run() { v.map(Conf::limit); }\n", "reads[resolved]-> Conf::limit\n" + conf},
        {head + "}\nfn run() { v.map(<Conf>::parse(\"\")); }\n",
         "calls[resolved]-> Conf::parse\n" + conf},
    });
    const auto found = edges({{"src/lib.rs", head + "  fn go(&self) { f(Self::MAX); "
                                                    "v.map(Self::parse); } }\n"}});
    EXPECT_NE(found.find("Conf::go -reads[resolved]-> src/lib.rs:Conf::MAX\n"), std::string::npos)
        << found;
    EXPECT_NE(found.find("Conf::go -reads[resolved]-> src/lib.rs:Conf::parse\n"), std::string::npos)
        << found;
    // `Self` is the type in all an `impl` has, a constant's value and type too.
    const auto constant =
        edges({{"src/lib.rs", "enum Code { A, B }\nimpl Code {\n"
                              "  const ALL: [Self; 2] = [Self::A, Self::B];\n}\n"}});
    for (const std::string variant : {"A", "B"}) {
        EXPECT_NE(constant.find("Code::ALL -reads[resolved]-> src/lib.rs:Code::" + variant + "\n"),
                  std::string::npos)
            << constant;
    }
}

TEST(RustReads, AFunctionIsReadWhereItIsAValue) {
    const std::string head = "fn parse(s: &str) -> u32 { 1 }\nmod m { pub fn parse() {} }\n";
    const std::string read = "reads[resolved]-> parse\n";
    check({
        {head + "fn run() { v.map(parse); }\n", read},
        {head + "fn run() { let f = parse; }\n", read},
        {head + "fn run() { let f: fn(&str) -> u32 = parse; }\n", read},
        {head + "fn run() { Table { run: parse }; }\n", read},
        {head + "fn run() { [parse, parse]; }\n", read},
        {head + "fn run() { &parse; }\n", read},
        {head + "fn run() { v.map(m::parse); }\n", "reads[resolved]-> m::parse\n"},
        {head + "fn run() { v.map(parse::<u8>); }\n", read},
    });
}

TEST(RustReads, AFieldIsReadSetAndTakenApart) {
    const std::string head = "struct Conf { limit: u32, name: u32 }\n"
                             "struct Other { limit: u32 }\n";
    const std::string conf = "references[resolved]-> Conf\n";
    const std::string made = "instantiates[resolved]-> Conf\n";
    check({
        {head + "fn run(c: &Conf) { c.limit; }\n", "reads[resolved]-> Conf::limit\n" + conf},
        {head + "fn run(c: &mut Conf) { c.limit = 1; }\n",
         conf + "writes[resolved]-> Conf::limit\n"},
        {head + "fn run(c: &mut Conf) { c.limit += 1; }\n",
         conf + "writes[resolved]-> Conf::limit\n"},
        {head + "fn run() { Conf { limit: 1, name: 2 }; }\n",
         made + "writes[resolved]-> Conf::limit\nwrites[resolved]-> Conf::name\n"},
        {head + "fn run() { crate::Conf { limit: 1, ..d }; }\n",
         made + "writes[resolved]-> Conf::limit\n"},
        {head + "fn run(limit: u32) { Conf { limit }; }\n",
         made + "writes[resolved]-> Conf::limit\n"},
        {head + "fn run(c: u8) { let Conf { limit, .. } = c; limit; }\n",
         "reads[resolved]-> Conf::limit\n" + conf},
        {head + "fn run(c: u8) { let Conf { limit: l, .. } = c; l; }\n",
         "reads[resolved]-> Conf::limit\n" + conf},
        {head + "fn run(c: &Conf) { assert_eq!(c.limit, 1); }\n",
         "reads[heuristic]-> Conf::limit\n" + conf},
        {head + "fn run() { vec![Conf { limit: 1 }]; }\n",
         made + "writes[resolved]-> Conf::limit\n"},
        // Of a value nobody types, each field this module sees may be meant.
        {head + "fn run() { f().limit; }\n", "reads_candidate[heuristic of 2]-> Conf::limit\n"
                                             "reads_candidate[heuristic of 2]-> Other::limit\n"},
        {"mod a { pub struct A { limit: u32 } }\nmod b { pub struct B { pub limit: u32 } }\n"
         "fn run() { f().limit; }\n",
         "reads_candidate[heuristic of 1]-> b::B::limit\n"},
        // One a macro may hide is a candidate, and so are its fields.
        {head + "fn run() { other::m!(); Conf { limit: 1 }; }\n",
         "instantiates_candidate[heuristic of 1]-> Conf\n"
         "writes_candidate[heuristic of 1]-> Conf::limit\n"},
        {"enum E { V { limit: u32 } }\nfn run() { other::m!(); E::V { limit: 1 }; }\n",
         "reads_candidate[heuristic of 1]-> E::V\n"
         "references_candidate[heuristic of 1]-> E\n"
         "writes_candidate[heuristic of 1]-> E::V::limit\n"},
        // A type that is not here has none of these.
        {head + "fn run() { Elsewhere { limit: 1 }; }\n", ""},
        {head + "fn run() { let Elsewhere { limit, .. } = c; }\n", ""},
    });
}

TEST(RustReads, AFieldAndAMethodOfOneNameAreTwoThings) {
    const std::string head = "struct Conf { limit: u32 }\n"
                             "impl Conf { fn limit(&self) -> u32 { 1 } }\n";
    const std::string conf = "references[resolved]-> Conf\n";
    check({
        {head + "fn run(c: &Conf) { c.limit; }\n", "reads[resolved]-> Conf::limit\n" + conf},
        {head + "fn run(c: &Conf) { c.limit(); }\n", "calls[resolved]-> Conf::limit\n" + conf},
        {head + "fn run() { f().limit(); }\n", "calls_candidate[heuristic of 1]-> Conf::limit\n"},
    });
}

TEST(RustReads, AStructIsAValueOfItsOwn) {
    check({
        {"struct Marker;\nfn run() { f(Marker); }\n", "references[resolved]-> Marker\n"},
        {"struct Point(u32);\nfn run() { v.map(Point); }\n", "references[resolved]-> Point\n"},
        {"struct Point(u32);\nfn run() { let Point(x) = p; }\n", "references[resolved]-> Point\n"},
        {"struct Point(u32);\nfn run() { Point(1); }\n", "calls[resolved]-> Point\n"},
    });
}

// `name: A::new()` sets a field: it looks like `name: A`, and gives no variable of that
// name a type. What the variable is is not known here, so its method may be either's.
TEST(RustReads, ASettingOfAFieldTypesNoVariableOfItsName) {
    const std::string types = "pub struct A;\nimpl A { pub const ZERO: A = A;\n"
                              "    pub fn new() -> A { A }\n    pub fn go(&self) {}\n}\n"
                              "pub struct B;\nimpl B { pub fn go(&self) {} }\n"
                              "pub enum Kind { One, Two(u8), Three { n: u8 } }\n"
                              "impl Kind { pub fn go(&self) {} }\n"
                              "pub struct Both { name: A, kind: Kind }\n";

    struct Set {
        std::string field;
        std::string before; // in front of the variable's use
        std::string wrong;
    };

    for (const auto& c :
         {Set{"name", "let b = Both { name: A::new(), kind };", "A::go"},
          Set{"name", "let b = Both { name: A::ZERO, kind };", "A::go"},
          Set{"name", "let b = Both { name: crate::A::new(), kind };", "A::go"},
          Set{"name", "f(Both { kind, name: A::new() });", "A::go"},
          Set{"name", "vec![Both { name: A::new(), kind }];", "A::go"},
          Set{"name", "x.name = A::new();", "A::go"},
          Set{"kind", "let b = Both { kind: Kind::One, ..b };", "Kind::go"},
          Set{"kind", "let b = Both { kind: Kind::Two(1), ..b };", "Kind::go"},
          Set{"kind", "let b = Both { kind: Kind::Three { n: 1 }, ..b };", "Kind::go"},
          Set{"kind", "if let Both { kind: Kind::One, .. } = b {}", "Kind::go"},
          Set{"kind", "match b { Both { kind: Kind::Two(n), .. } => n };", "Kind::go"}}) {
        for (const std::string binds : {"let @ = pick();", "for @ in all() { @.go(); }", "",
                                        "let (@, _) = pick();", "let go = |@| @.go();"}) {
            auto text = binds;
            for (auto at = text.find('@'); at != std::string::npos; at = text.find('@')) {
                text.replace(at, 1, c.field);
            }
            const auto source =
                types + "fn run() { " + c.before + " " + text + " " + c.field + ".go(); }\n";
            SCOPED_TRACE(source);
            const auto found = of_run(edges({{"src/lib.rs", source}}));
            for (const std::string certain : {"calls[resolved]", "calls[heuristic]"}) {
                EXPECT_EQ(found.find(certain + "-> " + c.wrong + "\n"), std::string::npos) << found;
            }
        }
        // What the variable itself says holds, before and after.
        const auto typed =
            of_run(edges({{"src/lib.rs", types + "fn run(" + c.field + ": B) { " + c.before + " " +
                                             c.field + ".go(); }\n"}}));
        EXPECT_NE(typed.find("calls[resolved]-> B::go\n"), std::string::npos) << c.before << typed;
        EXPECT_EQ(typed.find("]-> " + c.wrong + "\n"), std::string::npos) << c.before << typed;
    }
}

} // namespace
