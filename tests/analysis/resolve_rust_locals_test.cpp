// Rust: what a local variable, a parameter or a pattern binds is no use of the item
// of its name, for as long as it is in scope and no longer.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

/// The edges of the function `of` to `limit`, `LIMIT` and `f`, in order; `function`: the
/// text that declares it.
std::string uses(const std::string& function, const std::string& of = "run") {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/lib.rs", "static limit: u32 = 1;\nconst LIMIT: u32 = 2;\n"
                                  "fn f() -> u32 { 1 }\n" +
                                      function}});
    const auto all = test::reference_edges(g);
    const std::string from = "src/lib.rs:" + of + " -";
    std::string out;
    for (std::size_t at = 0; at < all.size();) {
        const auto end = all.find('\n', at);
        const auto line = all.substr(at, end - at);
        at = end + 1;
        if (line.starts_with(from)) {
            out += line.substr(from.size(), line.find('[') - from.size()) + " " +
                   line.substr(line.rfind(':') + 1) + "; ";
        }
    }
    return out;
}

struct Case {
    std::string function;
    std::string want;
};

void check(const std::vector<Case>& cases) {
    for (const auto& c : cases) {
        SCOPED_TRACE(c.function);
        EXPECT_EQ(uses(c.function), c.want);
    }
}

TEST(RustLocals, ALetHidesTheItemFromItsEndToTheBlocks) {
    const std::string item = "reads limit; ";
    check({
        {"fn run() { let limit = 3; limit; }", ""},
        {"fn run() { let limit = LIMIT; limit; }", "reads LIMIT; "},
        {"fn run() { let limit = limit + 1; }", item}, // the outer one
        {"fn run() { limit; let limit = 3; }", item},
        {"fn run() { { let limit = 3; } limit; }", item},
        {"fn run() { let limit: u32; limit = 3; limit += 1; }", ""},
        {"fn run() { limit = 3; }", "writes limit; "},
        {"fn run() { let mut limit = 3; limit = 4; }", ""},
        {"fn run() { let (limit, _) = p; limit; }", ""},
        {"fn run() { let (_, (limit, _)) = p; limit; }", ""},
        {"fn run() { let [limit, ..] = p; limit; }", ""},
        {"fn run() { let &limit = p; limit; }", ""},
        {"fn run() { let ref limit = p; limit; }", ""},
        {"fn run() { let Some(limit) = p else { return }; limit; }", ""},
        {"fn run() { let Some(limit) = p else { f(limit); return }; }", "calls f; " + item},
        {"fn run() { let LIMIT = 3; LIMIT; }", ""},
        {"fn run() { let f = |x| x; f(1); }", ""},
        {"fn run() { f(); let f = 1; }", "calls f; "},
    });
}

TEST(RustLocals, AParameterHidesTheItemInItsBody) {
    check({
        {"fn run(limit: u32) { limit; }", ""},
        {"fn run(mut limit: u32) { limit += 1; }", ""},
        {"fn run((limit, _): (u32, u32)) { limit; }", ""},
        {"fn run(LIMIT: u32) { LIMIT; }", ""},
        {"fn run(f: fn() -> u32) { f(); }", ""},
        {"fn run() { |limit| limit; }", ""},
        {"fn run() { |limit: u32| { limit }; }", ""},
        {"fn run() { |(limit, _)| limit; }", ""},
        {"fn run() { |limit| limit; limit; }", "reads limit; "},
        {"fn run() { |x| limit; }", "reads limit; "},
        {"fn run<const LIMIT: usize>() { [0; LIMIT]; }", ""},
        {"fn run<const N: usize>() { [0; LIMIT]; }", "reads LIMIT; "},
    });
}

// `rustc`: can't capture dynamic environment in a fn item. A closure can.
TEST(RustLocals, AFunctionInAFunctionSeesNoneOfItsLocals) {
    const std::string item = "reads limit; ";
    EXPECT_EQ(uses("fn run(limit: u32) { fn inner() -> u32 { limit } inner(); }", "run::inner"),
              item);
    EXPECT_EQ(uses("fn run() { let limit = 1; fn inner() -> u32 { limit } }", "run::inner"), item);
    EXPECT_EQ(uses("fn run() { fn inner(limit: u32) -> u32 { limit } }", "run::inner"), "");
    EXPECT_EQ(uses("fn run(limit: u32) { let inner = || limit; }"), "");
}

TEST(RustLocals, APatternHidesTheItemInWhatItGuards) {
    const std::string item = "reads limit; ";
    check({
        {"fn run() { if let Some(limit) = p { limit; } }", ""},
        {"fn run() { if let Some(limit) = p { 1 } else { limit }; }", item},
        {"fn run() { if let Some(limit) = p { 1 }; limit; }", item},
        {"fn run() { if let Some(limit) = limit { 1 }; }", item},
        {"fn run() { if let Some(limit) = p && limit > 1 { limit; } }", ""},
        {"fn run() { while let Some(limit) = p { limit; } }", ""},
        {"fn run() { while let Some(limit) = p {} limit; }", item},
        {"fn run() { for limit in p { limit; } }", ""},
        {"fn run() { for limit in limit { 1; } }", item},
        {"fn run() { for (i, limit) in p { limit; } limit; }", item},
        {"fn run() { match p { Some(limit) => limit, None => 1 }; }", ""},
        {"fn run() { match p { Some(x) => x, None => limit }; }", item},
        {"fn run() { match p { limit if limit > 1 => 1, _ => 2 }; }", ""},
        {"fn run() { match p { limit @ 1..=9 => limit, _ => 2 }; }", ""},
        {"fn run() { match p { A { limit, .. } => limit, _ => 2 }; }", ""},
        {"fn run() { match p { A { x: limit } => limit, _ => 2 }; }", ""},
        {"fn run() { match p { &limit | (limit, _) => limit }; }", ""},
    });
}

TEST(RustLocals, AMacrosArgumentsSeeTheLocalsAroundThem) {
    check({
        {"fn run(limit: u32) { assert_eq!(limit, 1); }", ""},
        {"fn run() { assert_eq!(limit, 1); }", "reads limit; "},
        {"fn run() { let f = |x| x; println!(\"{}\", f(1)); }", ""},
        {"fn run() { println!(\"{}\", f()); }", "calls f; "},
        {"fn run(limit: u32) { println!(\"{}\", Conf { limit }); }", ""},
    });
}

} // namespace
