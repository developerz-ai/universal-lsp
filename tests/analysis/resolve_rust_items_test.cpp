// Whether a Rust item is the answer is more than its name: the block it is written
// in, its visibility, an `#[cfg]` beside it, and which file is its module are part
// of it. What cannot be proven is a candidate or nothing, never a certain edge.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

void expect_no(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

const std::string kF = "pub fn f() {}\n";

// ---- the block an item is written in

// An item is seen in the block it is written in, all of it, and nowhere after.
TEST(RustItemBlocks, AnItemEndsWithItsBlock) {
    const auto found = edges({{"src/lib.rs", "fn f() {}\n"
                                             "fn run() { { fn f() {} } f(); }\n"
                                             "fn inner() { { f(); fn f() {} } }\n"
                                             "fn alone() { { fn g() {} } g(); }\n"
                                             "fn deep() { fn f() { f(); } }\n"}});
    expect(found, "src/lib.rs:run -calls[resolved]-> src/lib.rs:f");
    expect_no(found, "-> src/lib.rs:run::f");
    expect(found, "src/lib.rs:inner -calls[resolved]-> src/lib.rs:inner::f");
    expect_no(found, "src/lib.rs:inner -calls[resolved]-> src/lib.rs:f\n");
    expect_no(found, "src/lib.rs:alone -calls");
    expect(found, "src/lib.rs:deep::f -calls[resolved]-> src/lib.rs:deep::f");
}

// Past its block a local item is gone: the name is the prelude's, never the item's.
TEST(RustItemBlocks, AnExpiredItemLeavesThePreludesName) {
    const auto found = edges({{"src/lib.rs", "fn run() { { fn drop(_: i32) {} } drop(1); }\n"}});
    expect_no(found, "src/lib.rs:run -calls");
}

// A save that moves a call into or out of the block moves the answer.
TEST(RustItemBlocks, ASaveThatMovesTheBlockMovesTheAnswer) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/lib.rs", "fn f() {}\nfn run() { { fn f() {} f(); } }\n"}});
    expect(test::reference_edges(g), "src/lib.rs:run -calls[resolved]-> src/lib.rs:run::f");
    test::feed(g, "src/lib.rs", "fn f() {}\nfn run() { { fn f() {} } f(); }\n");
    g.settle();
    expect(test::reference_edges(g), "src/lib.rs:run -calls[resolved]-> src/lib.rs:f");
}

// ---- which file a module is

TEST(RustModuleFiles, AnInlineModuleWinsOverAStrayFile) {
    const auto found = edges({{"src/lib.rs", "mod a { pub fn f() {} }\n"
                                             "fn run() { crate::a::f(); a::f(); }\n"},
                              {"src/a.rs", kF}});
    expect(found, "src/lib.rs:run -calls[resolved]-> src/lib.rs:a::f");
    expect_no(found, "-> src/a.rs:f");
}

TEST(RustModuleFiles, ALibRsBelowTheRootIsAModule) {
    const auto found = edges({{"src/lib.rs", "pub fn f() {}\nmod tools { mod lib; }\n"},
                              {"src/tools/lib.rs", "fn f() {}\nfn run() { crate::f(); }\n"}});
    expect(found, "src/tools/lib.rs:run -calls[resolved]-> src/lib.rs:f");
    expect_no(found, "-> src/tools/lib.rs:f");
}

// What makes a file a module or a root is in another file: a save of that one
// moves the answers.
TEST(RustModuleFiles, ASaveOfTheDeclaringFileMovesTheAnswer) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/lib.rs", "pub fn f() {}\nmod tools { mod lib; }\n"},
                   {"src/tools/lib.rs", "fn f() {}\nfn run() { crate::f(); }\n"},
                   {"src/a.rs", kF},
                   {"src/user.rs", "fn go() { crate::a::f(); }\n"}});
    expect(test::reference_edges(g), "src/tools/lib.rs:run -calls[resolved]-> src/lib.rs:f");
    test::feed(g, "src/lib.rs", "pub fn f() {}\nmod a;\nmod user;\n");
    g.settle();
    auto found = test::reference_edges(g);
    expect(found, "src/tools/lib.rs:run -calls[resolved]-> src/tools/lib.rs:f");
    expect(found, "src/user.rs:go -calls[resolved]-> src/a.rs:f");
    test::feed(g, "src/lib.rs", "pub fn f() {}\nmod a {}\nmod user;\n");
    g.settle();
    found = test::reference_edges(g);
    expect_no(found, "src/user.rs:go -calls[resolved]");
}

// `#[cfg(unix)] mod a { ... }` beside `#[cfg(windows)] mod a;`: which one is built
// is the build's to say, so both are answers.
TEST(RustModuleFiles, AnInlineAndAFileModuleOfOneNameAreCandidates) {
    const auto found = edges({{"src/lib.rs", "#[cfg(unix)] mod a { pub fn f() {} }\n"
                                             "#[cfg(windows)] mod a;\n"
                                             "fn run() { crate::a::f(); }\n"},
                              {"src/a.rs", kF}});
    expect_no(found, "calls[resolved]");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/lib.rs:a::f");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/a.rs:f");
}

// Which crate a lib.rs is in reads the modules above it by qualified name, once each.
TEST(RustModuleFiles, OwnershipReadsEachModuleOnce) {
    const auto work = [](int n) {
        std::map<std::string, std::string> files;
        std::string root = "pub fn f() {}\n";
        for (int i = 0; i < n; ++i) {
            const auto name = "n" + std::to_string(i);
            root += "mod " + name + " { mod lib; }\n";
            files["src/" + name + "/lib.rs"] = "fn run() { crate::f(); }\n";
        }
        files["src/lib.rs"] = root;
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, files);
        return g.resolver().stats().candidates_examined;
    };
    const auto few = work(40);
    EXPECT_LT(work(400), 15 * few);
}

// ---- visibility

TEST(RustUseVisibility, ARestrictedUseIsNoReexport) {
    for (const std::string vis : {"pub(self) ", "", "pub(in crate::a) "}) {
        SCOPED_TRACE(vis);
        const auto found =
            edges({{"src/lib.rs", "pub fn f() {}\nmod a { " + vis +
                                      "use crate::f as g;\n  fn inside() { g(); } }\n"
                                      "fn run() { a::g(); crate::a::g(); }\n"}});
        expect(found, "src/lib.rs:a::inside -calls[resolved]-> src/lib.rs:f");
        expect_no(found, "src/lib.rs:run -calls[resolved]");
    }
    for (const std::string vis : {"pub ", "pub(crate) "}) {
        SCOPED_TRACE(vis);
        const auto found = edges({{"src/lib.rs", "pub fn f() {}\nmod a { " + vis +
                                                     "use crate::f as g; }\n"
                                                     "fn run() { a::g(); }\n"}});
        expect(found, "src/lib.rs:run -calls[resolved]-> src/lib.rs:f");
    }
}

// ---- `#[cfg]`

// One name declared and imported in one module compiles only when an `#[cfg]` keeps
// one of them out: which one is the build's to say.
TEST(RustCfg, AnImportBesideADeclarationIsAnAlternative) {
    const auto found = edges({{"src/lib.rs", "mod win;\n#[cfg(unix)] fn f() {}\n"
                                             "#[cfg(windows)] use crate::win::f;\n"
                                             "fn run() { crate::f(); f(); }\n"
                                             "mod user { fn go() { crate::f(); } }\n"},
                              {"src/win.rs", kF}});
    expect_no(found, "calls[resolved]");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/lib.rs:f");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/win.rs:f");
    expect(found, "src/lib.rs:user::go -calls_candidate[heuristic of 2]-> src/win.rs:f");
}

// An `extern` block under one leaves out all it declares; one of two is no block's but its own.
TEST(RustCfg, WhatAnExternBlockDeclaresIsAsConditionalAsTheBlock) {
    const auto called = [](const std::string& block) {
        return edges({{"src/lib.rs", "use dep::*;\n" + block + // which may have a `tick` too
                                         "\nfn run() { unsafe { tick() } }\n"}});
    };
    const std::string sure = "src/lib.rs:run -calls[resolved]-> src/lib.rs:tick";
    const std::string maybe = "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:tick";
    expect(called("extern \"C\" { fn tick(); }"), sure);
    expect(called("#[link(name = \"m\")]\nextern \"C\" { fn tick(); }"), sure);
    expect(called("extern \"C\" { #[cfg(unix)] fn tock(); fn tick(); }"), sure);
    for (const std::string block : {"#[cfg(unix)]\nextern \"C\" { fn tick(); }",
                                    "#[cfg(unix)]\n// why\nextern \"C\" { fn tock(); fn tick(); }",
                                    "extern \"C\" { #![cfg(unix)] fn tick(); }",
                                    "extern \"C\" { #[cfg(unix)] fn tick(); }"}) {
        expect(called(block), maybe);
    }
}

// An item under `#[cfg]` may not be built: what it hides stays an answer beside it,
// in a block as in a module. Alone it is all that its name can mean.
TEST(RustCfg, AConditionalItemHidesNothingForCertain) {
    const auto found = edges(
        {{"src/lib.rs", "mod a;\nuse crate::a::*;\nfn f() {}\n"
                        "fn run() { #[cfg(windows)] fn f() {} f(); }\n"
                        "fn nested() { fn h() {} { #[cfg(windows)]\n#[inline] fn h() {} h(); } }\n"
                        "fn plain() { #[inline] fn f() {} f(); }\n"
                        "#[cfg(windows)] fn g() {}\nfn module() { g(); }\n"
                        "#[cfg(windows)] fn only() {}\nfn alone() { only(); }\n"},
         {"src/a.rs", "pub fn g() {}\n"}});
    expect_no(found, "src/lib.rs:run -calls[resolved]");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/lib.rs:f");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/lib.rs:run::f");
    expect_no(found, "src/lib.rs:nested -calls[resolved]");
    expect(found, "src/lib.rs:plain -calls[resolved]-> src/lib.rs:plain::f");
    expect(found, "src/lib.rs:module -calls_candidate[heuristic of 2]-> src/lib.rs:g");
    expect(found, "src/lib.rs:module -calls_candidate[heuristic of 2]-> src/a.rs:g");
    expect(found, "src/lib.rs:alone -calls[resolved]-> src/lib.rs:only");
}

// Whatever attribute can take an item out of the build makes it conditional: a
// `cfg` that `cfg_attr` applies, at any place in its list and at any depth, a test
// that only `cfg(test)` builds, an inner `#![cfg]`.
TEST(RustCfg, EveryAttributeThatCanRemoveAnItemMakesItConditional) {
    for (const std::string attribute :
         {"#[cfg_attr(windows, cfg(any()))]", "#[cfg_attr(unix, inline, cfg(any()))]",
          "#[cfg_attr(all(unix, test), cfg_attr(windows, cfg(any())))]", "#[test]",
          "#[tokio::test]", "#[bench]", "#[cfg_attr(windows, tokio::test)]",
          "#[cfg_attr(unix, /* reason */ cfg(any()))]", "#[cfg_attr(unix, // why\n cfg(any()))]",
          "#[cfg_attr(unix, tokio /* x */ :: /* y */ test)]",
          "#[cfg_attr(unix, inline, ::core::prelude::v1::test)]"}) {
        SCOPED_TRACE(attribute);
        const auto found =
            edges({{"src/lib.rs", "fn f() {}\nfn run() { " + attribute + " fn f() {} f(); }\n"}});
        expect_no(found, "src/lib.rs:run -calls[resolved]");
        expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/lib.rs:f");
    }
    for (const std::string attribute :
         {"#[cfg_attr(unix, inline)]", "#[cfg_attr(unix, doc = \"cfg(x)\")]", "#[inline]"}) {
        SCOPED_TRACE(attribute);
        expect(
            edges({{"src/lib.rs", "fn f() {}\nfn run() { " + attribute + " fn f() {} f(); }\n"}}),
            "src/lib.rs:run -calls[resolved]-> src/lib.rs:run::f");
    }
    const auto inner = edges({{"src/lib.rs", "mod a { #![cfg(windows)] pub fn g() {} }\n"
                                             "fn run() { a::g(); }\n"}});
    expect(inner, "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:a::g");
}

// A macro called where an item may stand can write any item into its block, as a
// glob of unknown content would: in that block no answer is certain but an item
// written in a block inside it. A block with no such call keeps its answers, and so
// does one that calls a standard macro nothing in the workspace or the file renames.
TEST(RustMacroBlocks, NothingButANestedItemIsCertainInOne) {
    const auto found =
        edges({{"src/lib.rs", "mod a;\nmacro_rules! def { () => { fn f() {} } }\nfn f() {}\n"
                              "fn run() { def!(); f(); }\n"
                              "fn braced() { def! {} f(); }\n"
                              "fn plain() { f(); }\n"
                              "fn printing() { println!(\"x\"); f(); }\n"
                              "fn outer() { { def!(); } f(); }\n"
                              "fn inside() { def!(); { fn f() {} f(); } }\n"
                              "fn same() { def!(); fn f() {} f(); }\n"
                              "fn glob() { use crate::a::*; def!(); g(); }\n"
                              "fn used() { use crate::a::g; def!(); g(); }\n"},
               {"src/a.rs", "pub fn g() {}\n"}});
    for (const std::string from : {"run", "braced"}) {
        expect_no(found, "src/lib.rs:" + from + " -calls[resolved]-> src/lib.rs:f");
        expect(found, "src/lib.rs:" + from + " -calls_candidate[heuristic of 1]-> src/lib.rs:f");
        // rustc refuses a macro a macro writes over one in scope (E0659): the one called
        // is the one above.
        expect(found, "src/lib.rs:" + from + " -calls[resolved]-> src/lib.rs:def");
    }
    for (const std::string from : {"plain", "printing", "outer"}) {
        expect(found, "src/lib.rs:" + from + " -calls[resolved]-> src/lib.rs:f");
    }
    expect(found, "src/lib.rs:inside -calls[resolved]-> src/lib.rs:inside::f");
    expect(found, "src/lib.rs:same -calls_candidate[heuristic of 1]-> src/lib.rs:same::f");
    for (const std::string from : {"glob", "used"}) {
        expect(found, "src/lib.rs:" + from + " -calls_candidate[heuristic of 1]-> src/a.rs:g");
    }
}

// A macro of a crate nearly everyone uses, by its path or by a `use` that says so,
// writes no item either; one of any other crate may.
TEST(RustMacroBlocks, AKnownCratesMacroIsKnownByItsPath) {
    const auto run = [](const std::string& head, const std::string& macro) {
        return edges({{"src/lib.rs", head + "fn f() {}\nfn run() { " + macro + "; f(); }\n"}});
    };
    const std::string certain = "src/lib.rs:run -calls[resolved]-> src/lib.rs:f";
    const std::string maybe = "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:f";
    for (const std::string macro : {"tracing::info!(\"x\")", "std::println!(\"x\")",
                                    "tokio::pin!(x)", "anyhow::bail!(\"x\")"}) {
        SCOPED_TRACE(macro);
        expect(run("", macro), certain);
    }
    expect(run("use tracing::{info, warn};\n", "info!(\"x\")"), certain);
    expect(run("use tracing::*;\n", "info!(\"x\")"), certain);
    expect(run("use tracing::info;\nuse other::*;\n", "info!(\"x\")"), certain);
    expect(run("use other::info;\n", "info!(\"x\")"), maybe);
    expect(run("use other::*;\n", "info!(\"x\")"), maybe);
    expect(run("mod a { use tracing::info; }\nuse other::*;\n", "info!(\"x\")"), maybe);
    expect(run("", "other::info!(\"x\")"), maybe);
    expect(run("", "tokio::task_local!(x)"), maybe);
    expect(run("mod log { macro_rules! info { () => { fn f() {} }; } }\n", "log::info!()"), maybe);
}

// globset and tokio have a `debug!` and a `trace!` of their own, which hand on to the crate's or do
// nothing: every name in a function that logged was a guess.
TEST(RustMacroBlocks, OneOfTheWorkspaceThatIsCalledAsAKnownOneIsReadAsAnyOther) {
    const std::string body = "fn f() {}\nfn run() { debug!(\"x\"); f(); }\n";
    const std::string certain = "src/lib.rs:run -calls[resolved]-> src/lib.rs:f";
    const std::string maybe = "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:f";
    const std::string nothing = "macro_rules! debug { ($($t:tt)*) => {} }\n";
    const std::string on = "macro_rules! debug { ($($t:tt)*) => (::log::debug!($($t)*);) }\n";
    const std::string item = "macro_rules! debug { ($($t:tt)*) => { fn f() {} } }\n";
    const std::map<std::string, std::pair<Files, std::string>> worlds{
        {"does nothing", {{{"src/lib.rs", nothing + body}}, certain}},
        {"one for each build",
         {{{"src/lib.rs", "#[cfg(feature = \"log\")]\n" + on + "#[cfg(not(feature = \"log\"))]\n" +
                              nothing + body}},
          certain}},
        {"writes an item", {{{"src/lib.rs", item + body}}, maybe}},
        {"writes one in some build",
         {{{"src/lib.rs", "#[cfg(unix)]\n" + item + "#[cfg(not(unix))]\n" + nothing + body}},
          maybe}},
        {"a crate's is meant, for ours is below",
         {{{"src/lib.rs", "#[macro_use]\nextern crate other;\n" + body + nothing}}, maybe}},
        {"ours is below, and a path finds it",
         {{{"src/lib.rs", "use crate::debug;\n" + body + "#[macro_export]\n" + nothing}}, certain}},
        {"another crate's is meant",
         {{{"src/lib.rs", "mod m;\nuse other::debug;\n" + body}, {"src/m.rs", nothing}}, maybe}}};
    for (const auto& [name, world] : worlds) {
        SCOPED_TRACE(name);
        const auto found = edges(world.first);
        expect(found, world.second);
        expect_no(found, world.second == certain ? maybe : certain);
    }
}

// `println!` writes no item only when it is the standard one: a macro of its name
// anywhere in the workspace or an import of the name may make it another. A glob never
// does: rustc refuses the use as ambiguous (E0659).
TEST(RustMacroBlocks, AStandardMacroIsProvenBeforeItIsTrusted) {
    const std::string body = "fn f() {}\nfn run() { println!(\"x\"); f(); }\n";
    const std::map<std::string, Files> worlds{
        {"defined elsewhere",
         {{"src/lib.rs", "mod m;\n" + body}, {"src/m.rs", "macro_rules! println { () => {} }\n"}}},
        {"imported",
         {{"src/lib.rs", "mod m;\nuse crate::m::show as println;\n" + body},
          {"src/m.rs", "pub fn show() {}\n"}}},
        {"brought by a crate", {{"src/lib.rs", "#[macro_use]\nextern crate other;\n" + body}}}};
    for (const auto& [name, files] : worlds) {
        SCOPED_TRACE(name);
        const auto found = edges(files);
        expect_no(found, "src/lib.rs:run -calls[resolved]-> src/lib.rs:f");
        expect(found, "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:f");
    }
    for (const std::string glob : {"use other::*;\n", "mod t { use other::*; }\nuse t::*;\n"}) {
        SCOPED_TRACE(glob);
        expect(edges({{"src/lib.rs", glob + body}}),
               "src/lib.rs:run -calls[resolved]-> src/lib.rs:f");
    }
    // `mod tests { use super::*; .. assert!(..) }`, and a block's value is no statement.
    const auto kept = edges({{"src/lib.rs", "mod m;\nuse crate::m::*;\n" + body +
                                                "macro_rules! one { () => { 1 } }\n"
                                                "fn value() -> u8 { f(); one!() }\n"},
                             {"src/m.rs", "pub fn g() {}\n"}});
    expect(kept, "src/lib.rs:run -calls[resolved]-> src/lib.rs:f");
    expect(kept, "src/lib.rs:value -calls[resolved]-> src/lib.rs:f");
}

// Which macro block holds a use is found without reading every block of the file,
// every import of it, or every block a nested one ended in.
TEST(RustMacroBlocks, FindingTheBlockReadsFewOfThem) {
    const auto work = [](const std::string& text) {
        graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
        test::load(g, {{"src/lib.rs", text}});
        return g.resolver().stats().candidates_examined;
    };
    // A macro that may write an item, and one that is asked whether it does.
    const auto head = [](const std::string& rule) {
        return "mod m;\nmacro_rules! def { () => {" + rule + "} }\nfn f() {}\n";
    };
    const auto flat = [&](int n, const std::string& rule) {
        std::string text = head(rule);
        for (int i = 0; i < n; ++i) {
            text += "use crate::m::g" + std::to_string(i) + ";\n";
            text += "fn g" + std::to_string(i) + "() { def!(); f(); }\n";
            text += "fn p" + std::to_string(i) + "() { println!(\"x\"); f(); }\n";
        }
        return work(text);
    };
    // Each block holds the next, then calls `f` after it ended.
    const auto nested = [&](int n, const std::string& rule) {
        std::string text = head(rule) + "fn run() {";
        for (int i = 0; i < n; ++i) {
            text += " def!(); {";
        }
        for (int i = 0; i < n; ++i) {
            text += " } f();\n";
        }
        return work(text + "}\n");
    };
    for (const std::string rule : {" fn h() {} ", ""}) {
        SCOPED_TRACE(rule);
        EXPECT_LT(flat(400, rule), 15 * flat(40, rule));
        EXPECT_LT(nested(400, rule), 15 * nested(40, rule));
    }
}

// A `mod` in a block is a scope of its own: a macro called around it writes no item
// into it.
TEST(RustMacroBlocks, AModuleInABlockIsNoPartOfIt) {
    const auto found =
        edges({{"src/lib.rs", "macro_rules! def { () => {} }\n"
                              "fn run() { def!(); mod m { fn f() {} fn g() { f(); } } }\n"}});
    expect(found, "src/lib.rs:run::m::g -calls[resolved]-> src/lib.rs:run::m::f");
}

// Whether a standard macro is the standard one is asked once a file: a `use` that
// renames another to its name anywhere in the file makes every call of it a macro
// that may write items, even where that `use` is not in view. Never wrong, only
// less certain, and such a `use` is rare.
TEST(RustMacroBlocks, AStandardMacroRenamedAnywhereInTheFileIsDistrustedEverywhere) {
    const auto found = edges({{"src/lib.rs", "macro_rules! emit { ($x:expr) => {} }\n"
                                             "fn f() {}\n"
                                             "fn other() { use crate::emit as println; }\n"
                                             "fn run() { println!(\"x\"); f(); }\n"}});
    expect_no(found, "src/lib.rs:run -calls[resolved]-> src/lib.rs:f");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:f");
}

// A path of any depth is read without recursion: one of 230 000 segments, a line
// each so that the file is no minified one, nearly as long as a file read may be.
TEST(RustMacroBlocks, ADeepPathIsReadWithoutRecursion) {
    std::string path;
    for (int i = 0; i < 230000; ++i) {
        path += "a::\n";
    }
    const auto found =
        edges({{"src/lib.rs", "fn f() {}\nfn run() {\n#[" + path + "test]\nfn f() {}\nf();\n}\n"}});
    expect_no(found, "src/lib.rs:run -calls[resolved]-> src/lib.rs:f");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/lib.rs:f");
}

// ---- what is half typed

TEST(RustHalfTyped, AGlobOfNoPathResolvesNothing) {
    for (const std::string text :
         {"use *;\nfn run() { f(); }\n", "fn run() { use *; f(); }\n",
          "mod a { pub use *; }\nfn run() { a::f(); }\n", "use ::*;\nfn run() { f(); }\n",
          "use {*};\nfn run() { f(); }\n", "use self::*;\nfn run() { f(); }\n"}) {
        SCOPED_TRACE(text);
        expect_no(edges({{"src/lib.rs", text}}), "calls[resolved]");
    }
}

} // namespace
