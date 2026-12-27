// What an `#[cfg]` may leave out, of Rust. A path to the only item of its name is certain: a
// build without the item compiles no path to it. It is a candidate where that build may mean
// something else by the name: another item, a crate, std's own, or what cannot be seen from here,
// the glob of a crate and a macro that writes items.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

const std::string kApp = "[package]\nname = \"app\"\nedition = \"2021\"\n"
                         "[dependencies]\ndep = \"1\"\n";
const std::string kNet =
    "macro_rules! cfg_net { ($($i:item)*) => { $( #[cfg(feature = \"net\")] $i )* } }\n";

std::string edges(Files files) {
    files.emplace("Cargo.toml", kApp);
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

/// What `run` of src/lib.rs calls, as the edge says it: `resolved`, `heuristic of 2`, empty.
std::string called(const Files& files) {
    const auto found = edges(files);
    const std::string from = "src/lib.rs:run -calls";
    const auto at = found.find(from);
    const auto open = found.find('[', at);
    return at == std::string::npos ? "" : found.substr(open + 1, found.find(']', open) - open - 1);
}

struct Case {
    std::string lib;
    std::string want;
    Files more;
};

void check(const std::vector<Case>& cases) {
    for (const auto& c : cases) {
        auto files = c.more;
        files["src/lib.rs"] = c.lib;
        EXPECT_EQ(called(files), c.want) << c.lib << edges(files);
    }
}

const std::string kSure = "resolved";
const std::string kMaybe = "heuristic of 1";
const std::string kF = "pub fn f() {}\n";

TEST(RustBuilt, TheOnlyItemOfANameIsCertain) {
    check({
        {"#[cfg(unix)]\nfn f() {}\nfn run() { f() }\n", kSure, {}},
        {"#[cfg(unix)]\nmod a;\nfn run() { crate::a::f() }\n", kSure, {{"src/a.rs", kF}}},
        {"#[cfg(unix)]\nmod a;\nfn run() { a::f() }\n", kSure, {{"src/a.rs", kF}}},
        {"mod a;\n#[cfg(unix)]\nuse a::f;\nfn run() { f() }\n", kSure, {{"src/a.rs", kF}}},
        {"mod a;\nfn run() { #[cfg(unix)]\nuse crate::a::f;\nf() }\n", kSure, {{"src/a.rs", kF}}},
        {"mod a;\n#[cfg(unix)]\nuse a::*;\nfn run() { f() }\n", kSure, {{"src/a.rs", kF}}},
        {"fn run() { #[cfg(unix)]\nfn f() {}\nf() }\n", kSure, {}},
        // By a macro of the project that writes what it is given under an `#[cfg]`.
        {kNet + "cfg_net! { pub mod a; }\nfn run() { crate::a::f() }\n", kSure, {{"src/a.rs", kF}}},
        {kNet + "cfg_net! { mod a; pub use a::f; }\nfn run() { f() }\n", kSure, {{"src/a.rs", kF}}},
        {kNet + "cfg_net! { mod f; pub use self::f::f; }\nfn run() { crate::f() }\n",
         kSure,
         {{"src/f.rs", kF}}},
        // A type under one, and what it has.
        {"#[cfg(unix)]\npub struct S;\n#[cfg(unix)]\nimpl S { fn f(&self) {} }\n"
         "fn run(s: &S) { s.f() }\n",
         kSure,
         {}},
    });
}

TEST(RustBuilt, OneOfTwoIsACandidate) {
    const std::string two = "heuristic of 2";
    check({
        {"#[cfg(unix)]\nfn f() {}\n#[cfg(windows)]\nfn f() {}\nfn run() { f() }\n", two, {}},
        {"#[cfg(unix)]\nfn f() {}\nmod a;\nuse a::*;\nfn run() { f() }\n", two, {{"src/a.rs", kF}}},
        {"mod a;\nmod b;\n#[cfg(unix)]\nuse a::f;\nuse b::*;\nfn run() { f() }\n",
         two,
         {{"src/a.rs", kF}, {"src/b.rs", kF}}},
        {"fn f() {}\nfn run() { #[cfg(unix)]\nfn f() {}\nf() }\n", two, {}},
        {"mod a;\nfn f() {}\nfn run() { #[cfg(unix)]\nuse crate::a::f;\nf() }\n",
         two,
         {{"src/a.rs", kF}}},
        // Two modules, and one of them has it.
        {"#[cfg(unix)]\nmod a { pub fn f() {} }\n#[cfg(windows)]\nmod a {}\n"
         "fn run() { a::f() }\n",
         kSure,
         {}},
    });
}

TEST(RustBuilt, WhatIsNotSeenMayHaveTheName) {
    check({
        // The glob of a crate, beside it or in the other module.
        {"#[cfg(unix)]\nfn f() {}\nuse dep::*;\nfn run() { f() }\n", kMaybe, {}},
        {"#[cfg(unix)]\nuse dep::f;\nmod a;\nuse a::*;\nfn run() { f() }\n",
         kMaybe,
         {{"src/a.rs", kF}}},
        {"#[cfg(unix)]\nmod a { pub fn f() {} }\n#[cfg(windows)]\nmod a { pub use dep::*; }\n"
         "fn run() { a::f() }\n",
         kMaybe,
         {}},
        // A macro among the items: of a crate, of the project, and what a build script wrote.
        {"#[cfg(unix)]\nfn f() {}\ndep::other!();\nfn run() { f() }\n", kMaybe, {}},
        {"#[cfg(unix)]\nfn f() {}\ninclude!(\"x.rs\");\nfn run() { f() }\n", kMaybe, {}},
        {"macro_rules! define { () => { fn f() {} } }\n#[cfg(unix)]\nfn f() {}\ndefine!();\n"
         "fn run() { f() }\n",
         kMaybe,
         {}},
        {"#[cfg(unix)]\nmod a;\nfn run() { a::f() }\n",
         kSure,
         {{"src/a.rs", "dep::other!();\npub fn f() {}\n"}}},
        {"#[cfg(unix)]\nmod a { pub fn f() {} }\n#[cfg(windows)]\nmod a { dep::other!(); }\n"
         "fn run() { a::f() }\n",
         kMaybe,
         {}},
        {"other! { fn g() {} }\n#[cfg(unix)]\nfn f() {}\nfn run() { f() }\n", kMaybe, {}},
        // Beside a `use` that some build leaves out, in the module or in a block.
        {"macro_rules! define { () => { fn f() {} } }\nmod a;\n#[cfg(unix)]\nuse a::f;\n"
         "define!();\nfn run() { f() }\n",
         kMaybe,
         {{"src/a.rs", kF}}},
        {"mod a;\n#[cfg(unix)]\nuse a::f;\ndep::other!();\nfn run() { crate::f() }\n",
         kMaybe,
         {{"src/a.rs", kF}}},
        {"mod a;\n#[cfg(unix)]\nuse a::*;\ndep::other!();\nfn run() { f() }\n",
         kMaybe,
         {{"src/a.rs", kF}}},
        {"mod a;\ndep::other!();\nfn run() { #[cfg(unix)]\nuse crate::a::f;\nf() }\n",
         kMaybe,
         {{"src/a.rs", kF}}},
        {"dep::other!();\nfn run() { #[cfg(unix)]\nfn f() {}\nf() }\n", kMaybe, {}},
        {"use dep::*;\nfn run() { #[cfg(unix)]\nfn f() {}\nf() }\n", kMaybe, {}},
        {"mod a;\nuse a::f;\ndep::other!();\nfn run() { f() }\n", kSure, {{"src/a.rs", kF}}},
        // The `use` is in every build that compiles, though what it names is not.
        {"mod a;\nuse a::f;\ndep::other!();\nfn run() { f() }\n",
         kSure,
         {{"src/a.rs", "#[cfg(unix)]\n" + kF}}},
        // One that writes none says nothing of the name.
        {"#[cfg(not(unix))]\ncompile_error!(\"unix\");\n#[cfg(unix)]\nfn f() {}\n"
         "fn run() { f() }\n",
         kSure,
         {}},
        {"mod m { dep::other!(); }\n#[cfg(unix)]\nfn f() {}\nfn run() { f() }\n", kSure, {}},
        // A crate, and std's own.
        {"#[cfg(unix)]\nmod dep;\nfn run() { dep::f() }\n", kMaybe, {{"src/dep.rs", kF}}},
        {"#[cfg(unix)]\nmod std;\nfn run() { std::f() }\n", kMaybe, {{"src/std.rs", kF}}},
        {"#[cfg(unix)]\nmod dep;\nfn run() { crate::dep::f() }\n", kSure, {{"src/dep.rs", kF}}},
        {"#[cfg(unix)]\nfn drop(x: u8) {}\nfn run() { drop(1) }\n", kMaybe, {}},
        {"#[cfg(unix)]\nfn drop(x: u8) {}\nfn run() { crate::drop(1) }\n", kSure, {}},
    });
}

// `#[cfg(a)] pub mod net;` and `#[cfg(not(a))] mod net;`: another crate sees the first.
TEST(RustBuilt, AModuleDeclaredTwiceIsSeenWhereEitherIs) {
    const std::string open = "#[cfg(feature = \"net\")]\npub mod net;\n";
    const std::string shut = "#[cfg(not(feature = \"net\"))]\nmod net;\n";
    for (const auto& both : {open + shut, shut + open}) {
        const auto found = edges({{"src/lib.rs", both},
                                  {"src/net.rs", "pub fn dial() {}\nfn own() {}\n"},
                                  {"tests/net.rs", "fn far() { app::net::dial() }\n"
                                                   "fn hidden() { app::net::own() }\n"}});
        EXPECT_NE(found.find("tests/net.rs:far -calls[resolved]-> src/net.rs:dial\n"),
                  std::string::npos)
            << both << found;
        EXPECT_EQ(found.find("tests/net.rs:hidden"), std::string::npos) << both << found;
    }
    const auto found = edges({{"src/lib.rs", shut},
                              {"src/net.rs", "pub fn dial() {}\n"},
                              {"tests/net.rs", "fn far() { app::net::dial() }\n"}});
    EXPECT_EQ(found.find("tests/net.rs:far"), std::string::npos) << found;
}

// Of two files, each under its own `#[cfg]`, another crate sees the one that is public.
TEST(RustBuilt, AModuleOfTwoFilesIsSeenAsTheRowOfEachSays) {
    const std::string open = "#[cfg(unix)]\n#[path = \"unix.rs\"]\npub mod net;\n";
    const std::string shut = "#[cfg(windows)]\n#[path = \"windows.rs\"]\nmod net;\n";
    const std::string plain = "#[cfg(windows)]\nmod net;\n"; // src/net.rs
    for (const auto& both : {open + shut, shut + open, open + plain, plain + open}) {
        const std::string hidden =
            both.find("windows.rs") != std::string::npos ? "src/windows.rs" : "src/net.rs";
        const auto found = edges({{"src/lib.rs", both + "fn near() { net::only() }\n"},
                                  {"src/unix.rs", "pub fn dial() {}\n"},
                                  {hidden, "pub fn dial() {}\npub fn only() {}\n"},
                                  {"tests/net.rs", "fn far() { app::net::dial() }\n"
                                                   "fn never() { app::net::only() }\n"}});
        EXPECT_NE(found.find("tests/net.rs:far -calls[resolved]-> src/unix.rs:dial\n"),
                  std::string::npos)
            << both << found;
        EXPECT_EQ(found.find("tests/net.rs:never"), std::string::npos) << both << found;
        EXPECT_NE(found.find("src/lib.rs:near -calls[resolved]-> " + hidden + ":only\n"),
                  std::string::npos)
            << both << found;
    }
}

// `#[cfg(unix)] mod dep;` beside a crate of that name: `dep::f()` is either's.
TEST(RustBuilt, AModuleSomeBuildLeavesOutIsBesideTheCrateOfItsName) {
    const std::string app = "[package]\nname = \"app\"\nedition = \"2021\"\n"
                            "[dependencies]\ndep = { path = \"dep\" }\n";
    const Files files{{"Cargo.toml", app},
                      {"dep/Cargo.toml", "[package]\nname = \"dep\"\nedition = \"2021\"\n"},
                      {"dep/src/lib.rs", "pub fn f() {}\npub fn g() {}\n"},
                      {"src/dep.rs", "pub fn f() {}\n"},
                      {"src/lib.rs", "#[cfg(unix)]\nmod dep;\n"
                                     "fn run() { dep::f() }\nfn other() { dep::g() }\n"
                                     "mod user { use crate::dep; }\n"}};
    const auto found = edges(files);
    for (const std::string edge : {"run -calls_candidate[heuristic of 2]-> src/dep.rs:f",
                                   "run -calls_candidate[heuristic of 2]-> dep/src/lib.rs:f",
                                   "other -calls_candidate[heuristic of 1]-> dep/src/lib.rs:g"}) {
        EXPECT_NE(found.find("src/lib.rs:" + edge + "\n"), std::string::npos) << edge << "\n"
                                                                              << found;
    }
    auto bound = files; // the same by way of a `use`
    bound["src/lib.rs"] = "#[cfg(unix)]\nmod dep;\nuse dep::f;\nfn run() { f() }\n";
    const auto by_use = edges(bound);
    for (const std::string to : {"src/dep.rs:f", "dep/src/lib.rs:f"}) {
        EXPECT_NE(by_use.find("src/lib.rs:run -calls_candidate[heuristic of 2]-> " + to + "\n"),
                  std::string::npos)
            << to << "\n"
            << by_use;
    }
    bound["src/lib.rs"] = "mod dep;\nfn run() { dep::f() }\n"; // in every build
    EXPECT_NE(edges(bound).find("src/lib.rs:run -calls[resolved]-> src/dep.rs:f\n"),
              std::string::npos)
        << edges(bound);
}

// `mod route;` beside a variable of the name: `route.call()` is a value's.
TEST(RustBuilt, AValueNamedLikeAModuleIsNotTheModule) {
    const auto found = edges({{"src/lib.rs", "mod route;\nuse route::Route;\n"
                                             "enum Fallback { One(Route) }\n"
                                             "fn run(f: Fallback) {\n"
                                             "  match f { Fallback::One(route) => route.call() }\n"
                                             "}\n"},
                              {"src/route.rs", "pub struct Route;\n"
                                               "impl Route { pub fn call(&self) {} }\n"}});
    EXPECT_NE(found.find("src/lib.rs:run -calls_candidate[heuristic of 1]-> "
                         "src/route.rs:Route::call\n"),
              std::string::npos)
        << found;
}

// A macro written among the items of a module is read by whoever asked it for a name.
TEST(RustBuilt, ASaveThatCallsAMacroReachesTheReaders) {
    const Files files{{"Cargo.toml", kApp},
                      {"src/lib.rs", "mod a;\nmod b;\n"},
                      {"src/a.rs", "#[cfg(unix)]\npub fn f() {}\n"},
                      {"src/b.rs", "fn run() { crate::a::f() }\n"}};
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const std::string sure = "src/b.rs:run -calls[resolved]-> src/a.rs:f\n";
    EXPECT_NE(test::reference_edges(g).find(sure), std::string::npos) << test::reference_edges(g);
    test::feed(g, "src/a.rs", files.at("src/a.rs") + "dep::other!();\n");
    g.settle();
    EXPECT_EQ(test::reference_edges(g).find(sure), std::string::npos) << test::reference_edges(g);
}

} // namespace
