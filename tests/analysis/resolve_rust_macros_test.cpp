// Rust: which `macro_rules!` a `name!` is, by textual scope, by path and across
// crates, what a macro's own body names, and the items a call passes through.
#include "analysis/index/symbol_table.hpp"
#include "analysis/search/symbol_search.hpp"
#include "project.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

void shows(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

const std::string kApp = "[package]\nname = \"app\"\nedition = \"2021\"\n";
const std::string kRule = "macro_rules! twice { ($e:expr) => { $e + $e }; }\n";

struct Case {
    Files files;
    std::string want; // a line of the edges; `!` first: no part of them
};

void check(std::vector<Case> cases) {
    for (auto& c : cases) {
        c.files.emplace("Cargo.toml", kApp);
        SCOPED_TRACE(c.want + "\n" + c.files.at("src/lib.rs"));
        const auto found = edges(c.files);
        if (c.want.starts_with("!")) {
            EXPECT_EQ(found.find(c.want.substr(1)), std::string::npos) << found;
        } else {
            EXPECT_NE(found.find(c.want + "\n"), std::string::npos) << found;
        }
    }
}

TEST(RustMacros, OneInScopeIsFoundByItsNameAlone) {
    const std::string call = "src/lib.rs:run -calls[resolved]-> src/lib.rs:twice";
    const std::string file = "src/a.rs:run -calls[resolved]-> src/lib.rs:twice";
    check({
        {{{"src/lib.rs", kRule + "fn run() { twice!(1); }\n"}}, call},
        {{{"src/lib.rs", kRule + "fn run() { twice![1]; twice!{1} }\n"}}, call},
        {{{"src/lib.rs", "fn run() { " + kRule + "twice!(1); }\n"}},
         "src/lib.rs:run -calls[resolved]-> src/lib.rs:run::twice"},
        // A macro is not a function, nor the other way around.
        {{{"src/lib.rs", "fn twice() {}\nfn run() { twice!(1); }\n"}}, "!lib.rs:run -calls"},
        {{{"src/lib.rs", kRule + "fn run() { twice(1); }\n"}}, "!lib.rs:run -calls"},
        // Written before the module that uses it.
        {{{"src/lib.rs", kRule + "mod a;\n"}, {"src/a.rs", "fn run() { twice!(1); }\n"}}, file},
        {{{"src/lib.rs", "#[macro_use]\nmod m;\nmod a;\n"},
          {"src/m.rs", kRule},
          {"src/a.rs", "fn run() { twice!(1); }\n"}},
         "src/a.rs:run -calls[resolved]-> src/m.rs:twice"},
        {{{"src/lib.rs", "mod m;\nmod a;\n"},
          {"src/m.rs", kRule},
          {"src/a.rs", "fn run() { twice!(1); }\n"}},
         "!src/a.rs:run -calls[resolved]"},
        // By a path, where the crate exports it or a `use` shows it.
        {{{"src/lib.rs", "mod m;\nmod a;\n"},
          {"src/m.rs", "#[macro_export]\n" + kRule},
          {"src/a.rs", "fn run() { crate::twice!(1); }\n"}},
         "src/a.rs:run -calls[resolved]-> src/m.rs:twice"},
        {{{"src/lib.rs", "mod m;\nmod a;\n"},
          {"src/m.rs", kRule + "pub(crate) use twice;\n"},
          {"src/a.rs", "use crate::m::twice;\nfn run() { twice!(1); }\n"}},
         "src/a.rs:run -calls[resolved]-> src/m.rs:twice"},
    });
}

TEST(RustMacros, AnExportedOneIsAtTheRootOfItsCrate) {
    const std::string call = "tests/t.rs:run -calls[resolved]-> src/m.rs:twice";
    const std::string shown = "#[macro_export]\n" + kRule;
    const auto files = [](const std::string& macro, const std::string& use) {
        return Files{{"src/lib.rs", "mod m;\n"}, {"src/m.rs", macro}, {"tests/t.rs", use}};
    };
    check({
        {files(shown, "fn run() { app::twice!(1); }\n"), call},
        {files(shown, "use app::twice;\nfn run() { twice!(1); }\n"), call},
        {files(shown, "use app::*;\nfn run() { twice!(1); }\n"), call},
        {files(shown, "#[macro_use]\nextern crate app;\nfn run() { twice!(1); }\n"),
         "tests/t.rs:run -calls_candidate[heuristic of 1]-> src/m.rs:twice"},
        {files(kRule, "fn run() { app::twice!(1); }\n"), "!t.rs:run -calls[resolved]"},
        {files(shown, "fn run() { app::m::twice!(1); }\n"), "!t.rs:run -calls[resolved]"},
    });
}

TEST(RustMacros, WhatABodyNamesIsItsCratesOrACandidate) {
    const std::string body = "pub fn help() {}\npub const MAX: u32 = 1;\n";
    check({
        {{{"src/lib.rs", body + "macro_rules! m { () => { $crate::help() }; }\n"}},
         "src/lib.rs:m -calls[resolved]-> src/lib.rs:help"},
        {{{"src/lib.rs", body + "macro_rules! m { () => { $crate::MAX }; }\n"}},
         "src/lib.rs:m -reads[resolved]-> src/lib.rs:MAX"},
        // Spelled bare it is whatever the caller has.
        {{{"src/lib.rs", body + "macro_rules! m { () => { help() }; }\n"}},
         "src/lib.rs:m -calls_candidate[heuristic of 1]-> src/lib.rs:help"},
        {{{"src/lib.rs", body + "macro_rules! m { () => { help() }; }\n"}}, "!m -calls[resolved]"},
        // `$help` is what it was given.
        {{{"src/lib.rs", body + "macro_rules! m { ($help:expr) => { $help() }; }\n"}}, "!:m -"},
    });
}

// Token trees are read by recursion: a hostile one is left unread, and costs nothing.
// A block that calls a macro of the project keeps its answers when no rule of the macro can
// write an item, or a name of the caller's, into it, and what it is given can not either.
TEST(RustMacros, OneThatWritesNoItemLeavesTheBlockCertain) {
    struct Rules {
        std::string text;
        std::string call = "m!(1);";
        bool certain = true;
    };

    const std::vector<Rules> cases{
        {"() => {}", "m!();"},
        {"($e:expr) => { println!(\"{}\", $e) }"},
        {"($e:expr) => { std::println!(\"{}\", $e); tracing::info!(\"x\"); }"},
        {"($($t:tt)*) => {{ use std::io::Write; fn f() {} other!($($t)*); let $x = 1; }}"},
        {"($e:expr) => { if !check($e) { other!(); return; } }"},
        {"($e:expr) => { let x = $e; drop(x); }"},
        {"($e:expr) => { $( println!(\"{}\", $e); )* }"},
        {"($e:expr) => { assert_eq!($e, 1) }", "m!(f());"},
        // It writes one, or calls what may.
        {"($e:expr) => { fn f() {} }", "m!(1);", false},
        {"($n:ident) => { fn $n() {} }", "m!(f);", false},
        {"($($n:ident)*) => { $( const $n: u8 = 1; )* }", "m!(f);", false},
        {"($e:expr) => { use other::*; }", "m!(1);", false},
        {"($e:expr) => { other!($e); }", "m!(1);", false},
        {"($e:expr) => { other::println!($e); }", "m!(1);", false},
        {"($n:ident) => { let $n = 1; }", "m!(f);", false},
        {"($n:ident) => { let ($n, y) = 1; }", "m!(f);", false},
        {"($m:ident) => { $m!(); }", "m!(def);", false},
        {"() => {}; ($e:expr) => { fn f() {} }", "m!();", false},
        // It writes what it is given.
        {"($($t:tt)*) => { $($t)* }", "m!(fn f() {});", false},
        {"($($t:tt)*) => { $($t)* }", "m! { let f = 1; }", false},
        {"($($t:tt)*) => { $($t)* }", "m!(def!(););", false},
        {"($($t:tt)*) => { $($t)* }", "m!(m!(def!(););); ", false},
        {"($($t:tt)*) => { $($t)* }", "m!({ x; def! { f } });", false},
        {"($($t:tt)*) => { $($t)* }", "m!(other::println!(););", false},
        {"($($t:tt)*) => { $($t)* }", "m!(macro_rules! g { () => {} });", false},
        {"() => { macro_rules! g { () => {} } }", "m!();", false},
        {"($($t:tt)*) => { $($t)* }", "m!(println!(\"x\"); std::println!(\"y\"););"},
        {"($($t:tt)*) => { $($t)* }", "m!(x != (y) && !(z) || a! = b);"},
    };
    for (const auto& c : cases) {
        const auto source = "macro_rules! m { " + c.text + " }\nfn f() -> u8 { 1 }\nfn run() { " +
                            c.call + " f(); }\n";
        SCOPED_TRACE(source);
        shows(edges({{"src/lib.rs", source}}),
              std::string("src/lib.rs:run -calls") +
                  (c.certain ? "[resolved]" : "_candidate[heuristic of 1]") + "-> src/lib.rs:f");
    }
    // Every macro of the name, whichever is nearest; and one that is in sight at all.
    const std::string body = "fn f() {}\nfn run() { m!(1); f(); }\n";
    const std::string quiet = "macro_rules! m { ($e:expr) => { $e } }\n";
    const std::string certain = "src/lib.rs:run -calls[resolved]-> src/lib.rs:f";
    shows(edges({{"src/lib.rs", "#[macro_use]\nmod a;\n" + body}, {"src/a.rs", quiet}}), certain);
    for (const Files& files : {Files{{"src/lib.rs", "mod a;\n" + body}, {"src/a.rs", quiet}},
                               Files{{"src/lib.rs", quiet + "mod a;\n" + body},
                                     {"src/a.rs", "macro_rules! m { () => { fn f() {} } }\n"}}}) {
        const auto found = edges(files);
        EXPECT_EQ(found.find(certain), std::string::npos) << found;
    }
}

TEST(RustMacros, ItemsPassedThroughAreDefinitionsAndACallResolvesToThem) {
    const std::string source =
        "macro_rules! cfg_net { ($($item:item)*) => { $( #[cfg(feature = \"net\")] $item )* } }\n"
        "cfg_net! {\n"
        "    /// Opens a socket.\n"
        "    pub fn connect(addr: &str) -> u32 { addr.len() as u32 }\n"
        "    pub struct Socket { pub fd: u32 }\n"
        "}\n"
        "pub fn dial() -> u32 { connect(\"a\") }\n";
    const auto facts = test::extract("rust", source);
    EXPECT_NE(test::find_def(facts, "connect"), extract::kNone);
    EXPECT_NE(test::find_def(facts, "Socket"), extract::kNone);
    index::SymbolTable table;
    table.add_file("src/lib.rs", facts, source);
    search::SymbolSearch search(table);
    for (const auto name : {"connect", "Socket"}) {
        const auto hits = search.search(name);
        ASSERT_FALSE(hits.empty());
        EXPECT_EQ(table.name(hits.front().row), name);
    }
    check({{{{"src/lib.rs", source}},
            "src/lib.rs:dial -calls_candidate[heuristic of 1]-> src/lib.rs:connect"}});
}

TEST(RustMacros, PassedItemsInsideABlockResolve) {
    const std::string source = "macro_rules! cfg_net { ($($item:item)*) => { $($item)* } }\n"
                               "fn run() { cfg_net! { fn inner() {} } inner(); }\n";
    check({{{{"src/lib.rs", source}}, "src/lib.rs:run -calls[resolved]-> src/lib.rs:run::inner"}});
}

TEST(RustMacros, ItemShapedTextInAnUnknownMacroYieldsCandidates) {
    const std::string source = "unknown! {\n"
                               "    pub fn hidden() -> u32 { 1 }\n"
                               "    pub struct Kind { pub fd: u32 }\n"
                               "}\n"
                               "pub fn dial() -> u32 { hidden() }\n";
    const auto facts = test::extract("rust", source);
    EXPECT_NE(test::find_def(facts, "hidden"), extract::kNone);
    EXPECT_NE(test::find_def(facts, "Kind"), extract::kNone);
    check({{{{"src/lib.rs", source}},
            "src/lib.rs:dial -calls_candidate[heuristic of 1]-> src/lib.rs:hidden"}});
}

TEST(RustMacros, DeepAndLongArgumentsAreReadInTime) {
    const std::string head = "fn f() {}\nfn run() { f(); ";
    const int many = 100'000;
    std::string deep = "m!(";
    std::string turbofish = "m!(";
    for (int i = 0; i < many; ++i) {
        deep += "(\n"; // a long line is a minified file's, left unread
        turbofish += "a::<\n";
    }
    deep.append(many, ')');
    for (const auto& body : {deep + ");", turbofish + ");"}) {
        const auto found = edges({{"src/lib.rs", head + "}\nfn g() { " + body + " }\n"}});
        EXPECT_NE(found.find("src/lib.rs:run -calls[resolved]-> src/lib.rs:f\n"),
                  std::string::npos);
    }
}

TEST(RustMacros, PassThroughUsesTheBindingAtTheCall) {
    const std::string pass = "macro_rules! m { ($i:item) => { $i } }\n";
    const std::string discard = "macro_rules! m { ($i:item) => {} }\n";
    const std::string call = "m! { fn f() {} }\nfn run() { f(); }\n";
    check({
        {{{"src/lib.rs", discard + pass + call}}, "src/lib.rs:run -calls[resolved]-> src/lib.rs:f"},
        {{{"src/lib.rs", pass + "mod a;\n"}, {"src/a.rs", call}},
         "src/a.rs:run -calls[resolved]-> src/a.rs:f"},
        {{{"src/lib.rs", "mod a;\n" + pass}, {"src/a.rs", call}},
         "src/a.rs:run -calls_candidate[heuristic of 1]-> src/a.rs:f"},
        {{{"src/lib.rs", pass + "mod a;\nfn run() { a::f(); }\n"},
          {"src/a.rs", "m! { pub fn f() {} }\n"}},
         "src/lib.rs:run -calls[resolved]-> src/a.rs:f"},
    });
}

TEST(RustMacros, NestedMacroArgumentsAreNotDirectlyEmittedItems) {
    const std::string source = "macro_rules! discard { ($i:item) => {} }\n"
                               "macro_rules! wrapper { ($i:item) => { discard!($i); } }\n"
                               "wrapper! { fn f() {} }\nfn run() { f(); }\n";
    EXPECT_EQ(edges({{"src/lib.rs", source}}).find("run -calls[resolved]-> src/lib.rs:f"),
              std::string::npos);
}

TEST(RustMacros, KnownCallsHaveNoUncertainRangesToScan) {
    std::string source = "macro_rules! m { ($i:item) => { $i } }\n";
    for (int i = 0; i < 1000; ++i) {
        source += "m! { fn f" + std::to_string(i) + "() {} }\n";
    }
    const auto facts = test::extract("rust", source);
    EXPECT_EQ(facts.defs.size(), 1001U);
    EXPECT_TRUE(facts.macro_items.empty());
    EXPECT_TRUE(facts.macro_item_names.empty());
}

TEST(RustMacros, ParentMacroEditsInvalidatePassedItemLookups) {
    graph::CodeGraph graph{parse::LanguageRegistry::builtin()};
    test::load(graph, {{"src/lib.rs", "macro_rules! m { ($i:item) => { $i } }\nmod a;\n"},
                       {"src/a.rs", "m! { fn f() {} }\nfn run() { f(); }\n"}});
    const std::string resolved = "src/a.rs:run -calls[resolved]-> src/a.rs:f";
    shows(test::reference_edges(graph), resolved);
    test::feed(graph, "src/lib.rs", "macro_rules! m { ($i:item) => {} }\nmod a;\n");
    graph.settle();
    EXPECT_EQ(test::reference_edges(graph).find(resolved), std::string::npos);
    test::feed(graph, "src/lib.rs", "macro_rules! m { ($i:item) => { $i } }\nmod a;\n");
    graph.settle();
    shows(test::reference_edges(graph), resolved);
}

TEST(RustMacros, UnknownItemPayloadsHaveNoDelimiterDependency) {
    for (const auto& call : {"m!(fn f() {});", "m![fn f() {}];", "m!{fn f() {}}"}) {
        check({{{{"src/lib.rs", std::string(call) + "\nfn run() { f(); }\n"}},
                "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:f"}});
    }
}

TEST(RustMacros, CalledDefinitionsWithDeepTokenGroupsDoNotUseTheNativeStack) {
    constexpr int depth = 20000;
    std::string left;
    std::string right;
    for (int i = 0; i < depth; ++i) {
        left += "(\n";
        right += ")\n";
    }
    const auto facts =
        test::extract("rust", "macro_rules! m { (" + left + "\n$i:item\n" + right + ") => { " +
                                  left + "\n$i\n" + right + " }; }\nm! { fn f() {} }\n");
    EXPECT_NE(test::find_def(facts, "m"), extract::kNone);
}

TEST(RustMacros, PayloadsKeepTheirHostBlock) {
    const std::string pass = "macro_rules! m { ($i:item) => { $i } }\n";
    const auto facts = test::extract("rust", pass + "fn run() { { m! { fn f() {} } } f(); }");
    const auto f = test::find_def(facts, "run::f");
    ASSERT_NE(f, extract::kNone);
    EXPECT_FALSE(facts.defs.block[f].empty());
    EXPECT_LT(facts.defs.block[f].end,
              (pass + "fn run() { { m! { fn f() {} } } f(); }").find("f();"));
    check({{{{"src/lib.rs", pass + "fn run() { { m! { fn f() {} } } f(); }"}},
            "!run -calls[resolved]-> src/lib.rs:run::f"},
           {{{"src/lib.rs", pass + "fn run() { { m! { fn f() {} } f(); } }"}},
            "src/lib.rs:run -calls[resolved]-> src/lib.rs:run::f"},
           {{{"src/lib.rs", pass + "fn run() { { unknown! { m! { fn f() {} } } } f(); }"}},
            "!run -calls[resolved]-> src/lib.rs:run::f"}});
}

TEST(RustMacros, EveryMatchingArmMustForwardAllItems) {
    for (const auto* rules :
         {"($i:item) => {}; ($i:item $j:item) => { $i $j }", "($i:item $j:item) => { $i }"}) {
        check({{{{"src/lib.rs", std::string("macro_rules! m { ") + rules +
                                    " }\nm! { fn f() {} } fn run() { f(); }"}},
                "!run -calls[resolved]-> src/lib.rs:f"}});
    }
}

TEST(RustMacros, QualifiedAndImportedForwardersProvePayloads) {
    const std::string pass = "#[macro_export] macro_rules! m { ($i:item) => { $i } }\n";
    check({{{{"src/lib.rs", pass + "crate::m! { fn f() {} } fn run() { f(); }"}},
            "src/lib.rs:run -calls[resolved]-> src/lib.rs:f"},
           {{{"src/lib.rs", pass + "mod a;"},
             {"src/a.rs", "use crate::m as imported; imported! { fn f() {} } fn run() { f(); }"}},
            "src/a.rs:run -calls[resolved]-> src/a.rs:f"},
           {{{"src/lib.rs", pass + "mod a;"},
             {"src/a.rs", "fn run() { use crate::*; m! { fn f() {} } f(); }"}},
            "src/a.rs:run -calls[resolved]-> src/a.rs:run::f"}});
}

TEST(RustMacros, UnknownPayloadCannotProveAnotherPayload) {
    check({{{{"src/lib.rs", "unknown! { fn marker() {} macro_rules! m { ($i:item) => { $i } } }"
                            "m! { fn f() {} } fn run() { f(); }"}},
            "!run -calls[resolved]-> src/lib.rs:f"}});
    const auto facts = test::extract("rust", "unknown! { macro_rules! inner { () => {} } }");
    EXPECT_NE(test::find_def(facts, "inner"), extract::kNone);
}

TEST(RustMacros, SiblingPayloadLookupsOnlyVisitEnclosingSpans) {
    const auto examined = [](int count) {
        std::string source;
        std::string calls = "fn run() { ";
        for (int i = 0; i < count; ++i) {
            const auto name = "f" + std::to_string(i);
            source += "unknown! { fn " + name + "() {} }\n";
            calls += name + "(); ";
        }
        graph::CodeGraph graph{parse::LanguageRegistry::builtin()};
        test::load(graph, {{"Cargo.toml", kApp}, {"src/lib.rs", source + calls + "}"}});
        return graph.resolver().stats().candidates_examined;
    };
    EXPECT_LT(examined(160) - examined(80), 80U * 20U);
}

TEST(RustMacros, RedefinitionsUseOnlyTheVisiblePredecessor) {
    std::string source;
    for (int i = 0; i < 500; ++i) {
        source += "macro_rules! m { ($i:item) => { $i } }\n";
        source += "m! { fn f" + std::to_string(i) + "() {} }\n";
        source += "macro_rules! m { ($i:item) => {} }\n";
        source += "m! { fn absent" + std::to_string(i) + "() {} }\n";
    }
    const auto facts = test::extract("rust", source);
    EXPECT_EQ(facts.defs.size(), 1500U);
    EXPECT_TRUE(facts.macro_items.empty());
    EXPECT_NE(test::find_def(facts, "f499"), extract::kNone);
    EXPECT_EQ(test::find_def(facts, "absent499"), extract::kNone);
}

TEST(RustMacros, InvocationGuardsSurviveNestedPayloads) {
    const std::string pass = "macro_rules! m { ($i:item) => { $i } }\n";
    for (const auto* call :
         {"#[cfg(any())] m! { fn f() {} }", "#[cfg_attr(unix, cfg(any()))] m! { fn f() {} }",
          "#[cfg(any())] m! { m! { fn f() {} } }"}) {
        check({{{{"src/lib.rs", pass + call + "\nfn run() { f(); }"}},
                "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:f"}});
    }
}

TEST(RustMacros, PayloadLookupUsesInvocationSyntaxAndScope) {
    const std::string pass = "#[macro_export] macro_rules! m { ($i:item) => { $i } }\n";
    check({{{{"src/lib.rs", pass + "crate /* path */ :: m! { fn f() {} } fn run() { f(); }"}},
            "src/lib.rs:run -calls[resolved]-> src/lib.rs:f"},
           {{{"src/lib.rs", "#[macro_export] macro_rules! println { ($i:item) => { $i } }\n"
                            "crate::println! { fn f() {} } fn run() { f(); }"}},
            "src/lib.rs:run -calls[resolved]-> src/lib.rs:f"},
           {{{"src/lib.rs", "macro_rules! m { ($i:item) => { $i } } pub(crate) use m;\n"
                            "self::m!{mod child { pub fn f() {} }} fn run() { child::f(); }"}},
            "src/lib.rs:run -calls[resolved]-> src/lib.rs:child::f"}});
}

TEST(RustMacros, AGuardedLocalKnownNameDoesNotHideItsPayload) {
    check({{{{"src/lib.rs", "macro_rules! println { ($i:item) => { #[cfg(any())] $i } }\n"
                            "println! { fn f() {} } fn run() { f(); }"}},
            "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:f"}});
}

TEST(RustMacros, QualifiedTranscriberGuardsKeepPayloadsUncertain) {
    check({{{{"src/lib.rs", "#[macro_export] macro_rules! m { ($i:item) => { #[cfg(any())] $i } }\n"
                            "crate::m! { fn f() {} } fn run() { f(); }"}},
            "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:f"}});
}

TEST(RustMacros, OutOfLinePayloadModulesStayCandidates) {
    check({{{{"src/lib.rs", "unknown! { mod a; } fn run() { a::f(); }"},
             {"src/a.rs", "pub fn f() {}"}},
            "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/a.rs:f"}});
}

TEST(RustMacros, ColdPayloadProofDepthIsBoundedAcrossQueries) {
    // Ask for the last payload before resolving any predecessor invocation.
    std::string source = "fn run() { f(); }\n"
                         "#[macro_export] macro_rules! m0 { ($i:item) => { $i } }\n";
    for (int i = 1; i <= 100; ++i) {
        source += "crate::m" + std::to_string(i - 1) + "! { #[macro_export] macro_rules! m" +
                  std::to_string(i) + " { ($i:item) => { $i } } }\n";
    }
    source += "crate::m100! { fn f() {} }";
    check({{{{"src/lib.rs", source}},
            "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/lib.rs:f"}});
}

} // namespace
