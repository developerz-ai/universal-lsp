// Rust names across crates: from every target of a package to its library, between
// the members of a workspace, through re-exports and renames, and never to what
// another crate keeps to itself (ADR 0026).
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

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

void expect_no(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

std::string package(const std::string& name, const std::string& rest = {}) {
    return "[package]\nname = \"" + name + "\"\nedition = \"2021\"\n" + rest;
}

/// A workspace of an app and a library, `core`, which the app names `my_core`.
Files workspace(const std::string& library, const std::string& use) {
    return {{"Cargo.toml", "[workspace]\nmembers = [\"app\", \"core\"]\n"
                           "[workspace.dependencies]\nmy-core = { path = \"core\" }\n"},
            {"core/Cargo.toml", package("my-core")},
            {"core/src/lib.rs", library},
            {"app/Cargo.toml", package("app", "[dependencies]\nmy-core.workspace = true\n")},
            {"app/src/lib.rs", use}};
}

TEST(RustCrates, EveryTargetReachesItsPackagesLibrary) {
    const std::string use = "use my_app::run;\nfn check() { run(); my_app::model::load(); }\n";
    Files files{{"Cargo.toml", package("my-app")},
                {"src/lib.rs", "pub mod model;\npub fn run() {}\n"},
                {"src/model.rs", "pub fn load() {}\n"}};
    const std::vector<std::string> targets{
        "src/main.rs",       "src/bin/tool.rs",  "src/bin/x/main.rs", "tests/it.rs",
        "tests/big/main.rs", "examples/demo.rs", "benches/speed.rs"};
    for (const auto& target : targets) {
        files[target] = use;
    }
    files["build.rs"] = use;
    const auto found = edges(files);
    for (const auto& target : targets) {
        expect(found, target + ":check -calls[resolved]-> src/lib.rs:run");
        expect(found, target + ":check -calls[resolved]-> src/model.rs:load");
        expect(found, target + " -imports[resolved]-> src/lib.rs");
    }
    expect_no(found, "build.rs:check"); // built before the library is
}

TEST(RustCrates, AModuleOfSeveralTestsReachesTheLibrary) {
    const auto found =
        edges({{"Cargo.toml", package("app")},
               {"src/lib.rs", "pub fn run() {}\n"},
               {"tests/a.rs", "mod common;\nfn t() { common::setup(); }\n"},
               {"tests/b.rs", "mod common;\nfn t() { common::setup(); }\n"},
               {"tests/common/mod.rs", "pub mod deep;\npub fn setup() { app::run(); }\n"},
               {"tests/common/deep.rs", "fn d() { super::setup(); app::run(); }\n"}});
    expect(found, "tests/a.rs:t -calls[resolved]-> tests/common/mod.rs:setup");
    expect(found, "tests/b.rs:t -calls[resolved]-> tests/common/mod.rs:setup");
    expect(found, "tests/common/mod.rs:setup -calls[resolved]-> src/lib.rs:run");
    expect(found, "tests/common/deep.rs:d -calls[resolved]-> src/lib.rs:run");
}

TEST(RustCrates, APathLeadsWhereTheLibraryShowsIt) {
    struct Case {
        std::string library;
        std::string use;
        std::string want; // after `app/src/lib.rs:run -`; empty: no edge at all
    };

    const std::string call = "calls[resolved]-> core/src/lib.rs:";
    const std::vector<Case> cases{
        {"pub fn f() {}\n", "fn run() { my_core::f(); }\n", call + "f"},
        {"pub fn f() {}\n", "fn run() { ::my_core::f(); }\n", call + "f"},
        {"pub fn f() {}\n", "use my_core::f as g;\nfn run() { g(); }\n", call + "f"},
        {"pub fn f() {}\n", "use my_core::*;\nfn run() { f(); }\n", call + "f"},
        {"pub fn f() {}\n", "use my_core as c;\nfn run() { c::f(); }\n", call + "f"},
        {"pub fn f() {}\n", "extern crate my_core;\nfn run() { my_core::f(); }\n", call + "f"},
        {"pub fn f() {}\n", "extern crate my_core as c;\nmod m { fn run() { c::f(); } }\n",
         "::" + call + "f"},
        {"pub fn f() {}\n",
         "extern crate self as me;\npub use my_core::f;\nmod m { fn run() { me::f(); } }\n",
         "::" + call + "f"},
        {"pub mod a { pub fn f() {} }\n", "fn run() { my_core::a::f(); }\n", call + "a::f"},
        // Through what the library re-exports of modules it does not show.
        {"mod a { pub fn f() {} }\npub use a::f;\n", "fn run() { my_core::f(); }\n", call + "a::f"},
        {"mod a { pub fn f() {} }\npub use a::f as g;\n", "use my_core::g;\nfn run() { g(); }\n",
         call + "a::f"},
        {"mod a { pub fn f() {} }\npub use a::*;\n", "use my_core::f;\nfn run() { f(); }\n",
         call + "a::f"},
        {"mod a { pub fn f() {} }\npub mod prelude { pub use crate::a::f; }\n",
         "use my_core::prelude::*;\nfn run() { f(); }\n", call + "a::f"},
        // Types and what they have.
        {"pub struct S;\nimpl S { pub fn new() -> S { S } }\n",
         "use my_core::S;\nfn run() { S::new(); }\n", call + "S::new"},
        {"pub struct S;\nimpl S { pub fn go(&self) {} }\n",
         "use my_core::S;\nfn run(s: &S) { s.go(); }\n", call + "S::go"},
        {"pub trait T { fn go(&self); }\n",
         "struct A;\nimpl my_core::T for A { fn go(&self) {} }\n"
         "fn run() { my_core::T::go(&A); }\n",
         call + "T::go"},
        // What it keeps to itself is no answer, whatever is called that.
        {"fn f() {}\n", "fn run() { my_core::f(); }\n", ""},
        {"pub(crate) fn f() {}\n", "fn run() { my_core::f(); }\n", ""},
        {"pub(super) fn f() {}\n", "use my_core::*;\nfn run() { f(); }\n", ""},
        {"mod a { pub fn f() {} }\n", "fn run() { my_core::a::f(); }\n", ""},
        {"mod a { pub fn f() {} }\nuse a::f;\n", "fn run() { my_core::f(); }\n", ""},
        {"mod a { pub fn f() {} }\npub(crate) use a::f;\n", "fn run() { my_core::f(); }\n", ""},
        {"mod a { pub fn f() {} }\npub(crate) use a::*;\n", "use my_core::*;\nfn run() { f(); }\n",
         ""},
        // What the build decides is a candidate.
        {"#[cfg(feature = \"x\")]\npub fn f() {}\n#[cfg(not(feature = \"x\"))]\npub fn f() {}\n",
         "fn run() { my_core::f(); }\n", "calls_candidate[heuristic of 2]-> core/src/lib.rs:f"},
        {"mod a { pub fn f() {} }\npub use dep::*;\n#[cfg(unix)]\npub use a::f;\n",
         "fn run() { my_core::f(); }\n", "calls_candidate[heuristic of 1]-> core/src/lib.rs:a::f"},
        {"mod a { pub fn f() {} }\n#[cfg(unix)]\npub use a::f;\n", "fn run() { my_core::f(); }\n",
         call + "a::f"},
        // A module of the crate's name hides it; `::` names the crate all the same.
        {"pub fn f() {}\n", "mod my_core { pub fn f() {} }\nfn run() { my_core::f(); }\n",
         "calls[resolved]-> app/src/lib.rs:my_core::f"},
        {"pub fn f() {}\n", "mod my_core { pub fn f() {} }\nfn run() { ::my_core::f(); }\n",
         call + "f"},
        // `crate`, `self`, `super` are this one's.
        {"pub fn f() {}\n", "pub fn f() {}\nmod m { fn run() { crate::f(); super::f(); } }\n",
         "::calls[resolved]-> app/src/lib.rs:f"},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.library + "---\n" + c.use);
        const auto found = edges(workspace(c.library, c.use));
        // `::`: from `m::run`.
        const bool inner = c.want.starts_with("::");
        const std::string from = inner ? "app/src/lib.rs:m::run -" : "app/src/lib.rs:run -";
        if (c.want.empty()) {
            expect_no(found, from);
        } else {
            expect(found, from + c.want.substr(inner ? 2 : 0));
        }
    }
}

// A function used by its bare name after `use other_crate::advance`, from every place a
// workspace has code in: another member, its tests, and the crate's own tests.
TEST(RustCrates, AnImportedFunctionIsCalledFromEveryCrateThatNamesIt) {
    const std::string calls = "use my_core::advance;\nfn step() { advance(); }\n"
                              "#[test]\nfn steps() { assert_eq!(advance(), 1); }\n";
    auto files = workspace("pub fn advance() -> u8 { 1 }\n", calls);
    files["app/tests/it.rs"] = calls;
    files["app/src/bin/tool.rs"] = calls;
    files["core/tests/it.rs"] = calls;
    files["core/benches/speed.rs"] = calls;
    files["core/examples/demo.rs"] = calls;
    const auto found = edges(files);
    for (const std::string from :
         {"app/src/lib.rs", "app/tests/it.rs", "app/src/bin/tool.rs", "core/tests/it.rs",
          "core/benches/speed.rs", "core/examples/demo.rs"}) {
        expect(found, from + ":step -calls[resolved]-> core/src/lib.rs:advance");
        expect(found, from + ":steps -calls[resolved]-> core/src/lib.rs:advance");
    }
}

// The unit tests of a file reach the crate by each of the paths they are written with,
// beside a glob of a crate that is not here (`proptest::prelude::*`) too.
TEST(RustCrates, ATestModuleReachesTheCodeAroundIt) {
    const std::string target = "src/tick.rs:tests::checks -calls[resolved]-> ";

    struct Case {
        std::string use;
        std::string call;
        std::string to;
    };

    for (const auto& c : {Case{"use crate::seq::f;", "f()", "src/seq.rs:f"},
                          Case{"use crate::seq::{f, g as h};", "h()", "src/seq.rs:g"},
                          Case{"use crate::seq;", "seq::f()", "src/seq.rs:f"},
                          Case{"use crate::seq::*;", "f()", "src/seq.rs:f"},
                          Case{"use super::*;", "own()", "src/tick.rs:own"},
                          Case{"use super::own;", "own()", "src/tick.rs:own"},
                          Case{"use super::*;", "g()", "src/seq.rs:g"}, // tick.rs imports it
                          Case{"", "super::own()", "src/tick.rs:own"},
                          Case{"", "crate::seq::f()", "src/seq.rs:f"}}) {
        for (const std::string beside : {"", "use proptest::prelude::*;"}) {
            for (const auto& body : {c.call + ";", "assert_eq!(" + c.call + ", 1);"}) {
                const auto source = "use crate::seq::g;\nfn own() -> u8 { g() }\n#[cfg(test)]\n"
                                    "mod tests {\n" +
                                    c.use + beside + "\n#[test]\nfn checks() { " + body + " }\n}\n";
                SCOPED_TRACE(source);
                expect(edges({{"Cargo.toml", package("app")},
                              {"src/lib.rs", "mod seq;\nmod tick;\n"},
                              {"src/seq.rs", "pub fn f() -> u8 { 1 }\npub fn g() -> u8 { 1 }\n"},
                              {"src/tick.rs", source}}),
                       target + c.to);
            }
        }
    }
}

// A variant of another crate's enum, built, matched and handed over: by its whole path,
// and after a `use` of the enum, of the variant or of all of them.
TEST(RustCrates, AVariantOfAnotherCratesEnumIsReadHoweverItIsNamed) {
    const std::string library =
        "pub mod model { pub enum Kind { Bare, Tuple(u8), Named { n: u8 } } }\n"
        "pub use model::Kind;\n";
    const std::string variant =
        "app/src/lib.rs:run -reads[resolved]-> core/src/lib.rs:model::Kind::";

    struct Case {
        std::string use;
        std::string path; // in front of the variant's name
    };

    for (const auto& c :
         {Case{"", "my_core::Kind::"}, Case{"", "::my_core::model::Kind::"},
          Case{"use my_core::Kind;", "Kind::"}, Case{"use my_core::Kind as K;", "K::"},
          Case{"use my_core::model::Kind;", "Kind::"}, Case{"use my_core::*;", "Kind::"},
          Case{"use my_core::Kind::{Bare, Tuple, Named};", ""},
          Case{"use my_core::Kind::*;", ""}}) {
        for (const std::string body : {"f(@Bare); f(@Tuple(1)); f(@Named { n: 1 });",
                                       "match k { @Bare => 1, @Tuple(x) => x, @Named { n } => n };",
                                       "v.map(@Tuple); vec![@Bare, @Named { n: 1 }];"}) {
            auto text = body;
            for (auto at = text.find('@'); at != std::string::npos; at = text.find('@')) {
                text.replace(at, 1, c.path);
            }
            const auto source = c.use + "\nfn run() { " + text + " }\n";
            SCOPED_TRACE(source);
            const auto found = edges(workspace(library, source));
            for (const std::string name : {"Bare", "Tuple", "Named"}) {
                expect(found, variant + name);
            }
        }
    }
}

// `grep`: a library that is nothing but the crates it shows. A private `extern crate`
// shows nothing.
TEST(RustCrates, AFacadeShowsTheCratesItReexports) {
    const auto world = [](const std::string& facade) {
        return Files{
            {"core/Cargo.toml", package("my-core")},
            {"core/src/lib.rs", "pub mod model { pub struct S; impl S { pub fn new() {} } }\n"},
            {"all/Cargo.toml",
             package("all", "[dependencies]\nmy-core = { path = \"../core\" }\n")},
            {"all/src/lib.rs", facade},
            {"app/Cargo.toml", package("app", "[dependencies]\nall = { path = \"../all\" }\n")},
            {"app/src/lib.rs", "use all::core::model;\n"
                               "fn run() { all::core::model::S::new(); }\n"
                               "fn used() { model::S::new(); }\n"}};
    };
    const std::string call = " -calls[resolved]-> core/src/lib.rs:model::S::new";
    for (const std::string facade :
         {"pub extern crate my_core as core;\n", "pub use my_core as core;\n",
          "pub mod core { pub use my_core::*; }\n"}) {
        SCOPED_TRACE(facade);
        const auto found = edges(world(facade));
        expect(found, "app/src/lib.rs:run" + call);
        expect(found, "app/src/lib.rs:used" + call);
    }
    expect_no(edges(world("extern crate my_core as core;\n")), "S::new");
}

TEST(RustCrates, ACrateIsWhatTheManifestSaysNotAFileOfItsName) {
    // `use log::info` with a stray src/log.rs: the dependency, here a path one.
    Files files{{"Cargo.toml", package("app", "[dependencies]\nlog = { path = \"log\" }\n")},
                {"src/lib.rs", "use log::info;\nfn run() { info(); log::info(); }\n"},
                {"src/log.rs", "pub fn info() {}\n"},
                {"log/Cargo.toml", package("log")},
                {"log/src/lib.rs", "pub fn info() {}\n"}};
    expect(edges(files), "src/lib.rs:run -calls[resolved]-> log/src/lib.rs:info");
    files["Cargo.toml"] = package("app", "[dependencies]\nlog = \"0.4\"\n");
    expect_no(edges(files), "src/lib.rs:run -calls");
}

TEST(RustCrates, TheEditionSaysWhereAUseStarts) {
    // `use args::f` in a module that has an `args` of its own: 2015 reads the root's.
    Files files{{"src/lib.rs", "pub mod args;\npub mod outer;\n"},
                {"src/args.rs", "pub fn f() {}\n"},
                {"src/outer.rs", "pub mod args;\nuse args::f;\nfn run() { f(); }\n"},
                {"src/outer/args.rs", "pub fn f() {}\n"}};
    files["Cargo.toml"] = package("app");
    expect(edges(files), "src/outer.rs:run -calls[resolved]-> src/outer/args.rs:f");
    files["Cargo.toml"] = "[package]\nname = \"app\"\n";
    expect(edges(files), "src/outer.rs:run -calls[resolved]-> src/args.rs:f");
}

TEST(RustCrates, TwoCratesWithTheSameNamesStayApart) {
    const std::string lib = "pub mod config;\npub fn load() -> config::Config { "
                            "config::Config::new() }\n";
    const std::string config = "pub struct Config { pub limit: u32 }\n"
                               "impl Config { pub fn new() -> Self { Self { limit: 1 } }\n"
                               "  pub fn twice(&self) -> u32 { self.limit + self.base() }\n"
                               "  fn base(&self) -> u32 { 0 } }\n";
    const auto found = edges({{"Cargo.toml", "[workspace]\nmembers = [\"a\", \"b\"]\n"},
                              {"a/Cargo.toml", package("a")},
                              {"a/src/lib.rs", lib},
                              {"a/src/config.rs", config},
                              {"b/Cargo.toml", package("b", "[dependencies]\na = { path = "
                                                            "\"../a\" }\n")},
                              {"b/src/lib.rs", lib},
                              {"b/src/config.rs", config},
                              {"b/tests/t.rs", "use a::config::Config;\nfn t(c: &Config) { "
                                               "c.twice(); b::load(); }\n"}});
    for (const std::string crate : {"a", "b"}) {
        const auto file = crate + "/src/config.rs:";
        expect(found, crate + "/src/lib.rs:load -calls[resolved]-> " + file + "Config::new");
        expect(found, file + "Config::twice -calls[resolved]-> " + file + "Config::base");
        expect(found, file + "Config::twice -reads[resolved]-> " + file + "Config::limit");
        expect(found, file + "Config::new -writes[resolved]-> " + file + "Config::limit");
    }
    expect(found, "b/tests/t.rs:t -calls[resolved]-> a/src/config.rs:Config::twice");
    expect(found, "b/tests/t.rs:t -calls[resolved]-> b/src/lib.rs:load");
    expect_no(found, "a/src/config.rs:Config::twice -calls[resolved]-> b/");
}

TEST(RustCrates, AManifestThatChangesResolvesEveryFileAgain) {
    auto files = workspace("pub fn f() {}\n", "fn run() { my_core::f(); }\n");
    const auto app = files.at("app/Cargo.toml");
    files["app/Cargo.toml"] = package("app");
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const std::string edge = "app/src/lib.rs:run -calls[resolved]-> core/src/lib.rs:f";
    expect_no(test::reference_edges(g), edge);
    test::feed(g, "app/Cargo.toml", app);
    g.settle();
    expect(test::reference_edges(g), edge);
    // A release's new version changes no name.
    const auto before = g.resolver().files_resolved();
    test::feed(g, "app/Cargo.toml", app + "\n[features]\nx = []\n");
    g.settle();
    EXPECT_EQ(g.resolver().files_resolved(), before);
    // It stops reading: nothing across crates is certain, nothing in one is lost.
    ASSERT_FALSE(g.set_config("app/Cargo.toml", "[package\n"));
    g.settle();
    expect_no(test::reference_edges(g), edge);
}

TEST(RustCrates, ALibraryThatComesLaterIsFound) {
    auto files = workspace("pub fn f() {}\n", "fn run() { my_core::f(); }\n");
    files["core/Cargo.toml"] = package("my-core", "[lib]\npath = \"src/made.rs\"\n");
    files.erase("core/src/lib.rs");
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    expect_no(test::reference_edges(g), "app/src/lib.rs:run -");
    test::feed(g, "core/src/made.rs", "pub fn f() {}\n");
    g.settle();
    expect(test::reference_edges(g), "app/src/lib.rs:run -calls[resolved]-> core/src/made.rs:f");
    g.remove("core/src/made.rs");
    g.settle();
    expect_no(test::reference_edges(g), "app/src/lib.rs:run -");
}

TEST(RustCrates, ACrateUnderAnotherNameIsNoType) {
    // tokio's `use tokio_stream::{self as stream}`: a crate's root has no row of its own,
    // and is asked for as the type of a value, of what a call gives, and as a receiver.
    const std::string library = "pub struct Iter {}\nimpl Iter { pub fn next(&self) {} }\n"
                                "pub fn iter() -> Iter { Iter {} }\n";
    const std::string alias = "use my_core::{self as stream};\n";
    const std::string iter = "app/src/lib.rs:run -calls[resolved]-> core/src/lib.rs:iter";
    expect(
        edges(workspace(library, alias + "fn run() { let one = stream::iter(); one.next(); }\n")),
        iter);
    expect(edges(workspace(library,
                           alias + "fn run() { let stream = stream::iter(); stream.next(); }\n")),
           iter);
    for (const std::string use :
         {"fn run() { let stream = make(); stream.next(); }\nfn make() {}\n",
          "fn run(s: stream) { s.next(); }\n", "fn run() { stream { n: 1 }; }\n"}) {
        expect_no(edges(workspace(library, alias + use)), "run -calls[resolved]-> core");
    }
}

} // namespace
