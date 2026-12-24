// Rust's `use`: where a path leads, what it binds, and where that is in view.
// What cannot be proven is a candidate or nothing, never a certain edge.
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

// ---- where a `use` is in view

TEST(RustUseBlocks, AnInnerUseEndsWithItsBlock) {
    const auto found = edges({{"src/lib.rs", "mod a;\nmod b;\nuse crate::a::f;\n"
                                             "fn run() { { use crate::b::f; f(); } }\n"
                                             "fn after() { { use crate::b::f; } f(); }\n"
                                             "fn before() { f(); { use crate::b::f; } }\n"
                                             "fn late() { f(); use crate::b::f; }\n"},
                              {"src/a.rs", kF},
                              {"src/b.rs", kF}});
    expect(found, "src/lib.rs:run -calls[resolved]-> src/b.rs:f");
    expect_no(found, "run -calls[resolved]-> src/a.rs");
    for (const std::string outside : {"after", "before"}) {
        expect(found, "src/lib.rs:" + outside + " -calls[resolved]-> src/a.rs:f");
        expect_no(found, outside + " -calls[resolved]-> src/b.rs");
    }
    // A `use` holds in its whole block, above it too.
    expect(found, "src/lib.rs:late -calls[resolved]-> src/b.rs:f");
}

TEST(RustUseBlocks, AWildcardEndsWithItsBlock) {
    const auto found = edges({{"src/lib.rs", "mod a;\nfn run() { use crate::a::*; f(); }\n"
                                             "fn other() { f(); }\n"},
                              {"src/a.rs", kF}});
    expect(found, "src/lib.rs:run -calls[resolved]-> src/a.rs:f");
    expect_no(found, "src/lib.rs:other -");
}

TEST(RustUseBlocks, AModuleSeesItsOwnUsesAlone) {
    const auto found = edges({{"src/lib.rs", "mod a;\nmod b;\nuse crate::a::f;\nfn g() {}\n"
                                             "mod own { use crate::b::f; use crate::b::g;\n"
                                             "  fn run() { f(); g(); } }\n"
                                             "mod bare { fn run() { f(); g(); } }\n"
                                             "mod tests { use super::*; fn run() { f(); g(); } }\n"
                                             "mod named { use super::{f, g};\n"
                                             "  fn run() { f(); g(); } }\n"},
                              {"src/a.rs", kF},
                              {"src/b.rs", kF + "pub fn g() {}\n"}});
    expect(found, "src/lib.rs:own::run -calls[resolved]-> src/b.rs:f");
    expect(found, "src/lib.rs:own::run -calls[resolved]-> src/b.rs:g");
    expect_no(found, "src/lib.rs:bare::run -");
    for (const std::string from : {"tests", "named"}) {
        expect(found, "src/lib.rs:" + from + "::run -calls[resolved]-> src/a.rs:f");
        expect(found, "src/lib.rs:" + from + "::run -calls[resolved]-> src/lib.rs:g");
    }
}

TEST(RustUseBlocks, TwoUsesOfOneNameInOnePlaceAreCandidates) {
    const auto found = edges({{"src/lib.rs", "mod a;\nmod b;\n#[cfg(unix)]\nuse crate::a::f;\n"
                                             "#[cfg(windows)]\nuse crate::b::f;\n"
                                             "fn run() { f(); }\n"
                                             "#[cfg(unix)]\nuse crate::a::g;\n"
                                             "#[cfg(windows)]\nuse winapi::g;\n"
                                             "fn one() { g(); }\n"},
                              {"src/a.rs", kF + "pub fn g() {}\n"},
                              {"src/b.rs", kF}});
    expect_no(found, "calls[resolved]");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/a.rs:f");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/b.rs:f");
    expect(found, "src/lib.rs:one -calls_candidate[heuristic of 1]-> src/a.rs:g");
}

// ---- which module a path names

TEST(RustUsePaths, AModuleInsideAFileIsNotDropped) {
    const Files files{{"src/lib.rs", "mod a;\nmod user;\n"},
                      {"src/a.rs", "pub struct Thing;\npub fn f() {}\n"
                                   "pub mod inner { pub struct Thing; pub fn f() {} }\n"}};
    for (const std::string use :
         {"use crate::{a::inner::Thing, a::inner::f};", "use crate::a::inner::{Thing, f};",
          "use crate::a::inner::Thing;\nuse crate::a::inner::f;", "use crate::a::inner::*;"}) {
        SCOPED_TRACE(use);
        auto all = files;
        all["src/user.rs"] = use + "\nfn run(t: Thing) { f(); }\n";
        const auto found = edges(all);
        expect(found, "src/user.rs:run -references[resolved]-> src/a.rs:inner::Thing");
        expect(found, "src/user.rs:run -calls[resolved]-> src/a.rs:inner::f");
        expect_no(found, "-> src/a.rs:f\n");
        expect_no(found, "-> src/a.rs:Thing\n");
    }
    // A module nobody has names nothing, whatever else is called that.
    auto all = files;
    all["src/user.rs"] = "use crate::a::gone::{Thing, f};\nfn run(t: Thing) { f(); }\n";
    expect_no(edges(all), "src/user.rs:run -");
}

TEST(RustUsePaths, SpacesAndLinesArePartOfNoSegment) {
    for (const std::string use :
         {"use crate::{a :: X};", "use crate :: a :: X;", "use crate::a::{ X as X };",
          "use crate :: { a\n  :: /* here */ { X } };", "use crate::a::{X\tas\tX};"}) {
        SCOPED_TRACE(use);
        const auto found = edges({{"src/lib.rs", "pub mod a;\nmod user;\npub struct X;\n"},
                                  {"src/a.rs", "pub struct X;\n"},
                                  {"src/user.rs", use + "\nfn run(x: X) {}\n"}});
        expect(found, "src/user.rs:run -references[resolved]-> src/a.rs:X");
        expect_no(found, "-> src/lib.rs:X");
    }
}

// The edition says where `args::f` starts, and no source file says the edition: in
// this module (2018), or at the crate's root (2015).
TEST(RustUsePaths, AnUnprefixedPathWithTwoReadingsIsACandidate) {
    const std::string use = "pub mod args;\nuse args::f;\nfn run() { f(); }\n";
    const std::string child = "src/outer.rs:run -calls[resolved]-> src/outer/args.rs:f";
    const Files files{{"src/lib.rs", "pub mod args;\npub mod outer;\n"},
                      {"src/args.rs", kF},
                      {"src/outer.rs", use},
                      {"src/outer/args.rs", kF}};
    const auto both = edges(files);
    expect_no(both, "calls[resolved]");
    expect(both, "src/outer.rs:run -calls_candidate[heuristic of 2]-> src/args.rs:f");
    expect(both, "src/outer.rs:run -calls_candidate[heuristic of 2]-> src/outer/args.rs:f");
    auto one = files;
    one["src/args.rs"] = "pub fn other() {}\n"; // one reading has an `f`
    expect(edges(one), child);
    one["src/lib.rs"] = "pub mod outer;\n";
    one.erase("src/args.rs");
    expect(edges(one), child);
}

TEST(RustUsePaths, ACrateIsNoModuleOfItsName) {
    // `log` may be crates.io's, whatever file is called that: only `mod log;` beside
    // the `use` says it is not.
    const auto root = edges({{"src/lib.rs", "mod log;\nmod outer;\n"},
                             {"src/log.rs", "pub fn info() {}\n"},
                             {"src/outer.rs", "use log::info;\nfn run() { info(); }\n"}});
    expect_no(root, "outer.rs:run -calls[resolved]");
    expect(root, "src/outer.rs:run -calls_candidate[heuristic of 1]-> src/log.rs:info");
    const Files stray{{"src/lib.rs", "use log::info;\nfn run() { info(); log::info(); }\n"},
                      {"src/log.rs", "pub fn info() {}\n"}};
    expect_no(edges(stray), "lib.rs:run -calls[resolved]");
    auto declared = stray;
    declared["src/lib.rs"] = "mod log;\n" + stray.at("src/lib.rs");
    expect(edges(declared), "src/lib.rs:run -calls[resolved]-> src/log.rs:info");
}

TEST(RustUsePaths, SuperLeavesAModuleInsideTheFileFirst) {
    const auto found =
        edges({{"src/lib.rs", "pub fn f() {}\npub mod outer;\n"},
               {"src/outer.rs", "pub fn f() {}\n"
                                "mod a { pub fn f() {}\n"
                                "  mod tests { use super::f; fn run() { f(); super::f(); }\n"
                                "    fn up() { super::super::f(); super::super::super::f(); } }\n"
                                "}\n"}});
    expect(found, "src/outer.rs:a::tests::run -calls[resolved]-> src/outer.rs:a::f");
    expect_no(found, "run -calls[resolved]-> src/outer.rs:f\n");
    expect_no(found, "run -calls[resolved]-> src/lib.rs");
    expect(found, "src/outer.rs:a::tests::up -calls[resolved]-> src/outer.rs:f");
    expect(found, "src/outer.rs:a::tests::up -calls[resolved]-> src/lib.rs:f");
}

TEST(RustUsePaths, EachRootIsItsOwnCrate) {
    const auto found = edges({{"src/lib.rs", "pub fn f() {}\n"},
                              {"src/main.rs", "fn f() {}\nmod own { use crate::f;\n"
                                              "  fn run() { f(); } }\n"},
                              {"src/bin/tool.rs", "fn f() {}\nmod own { use crate::f;\n"
                                                  "  fn run() { f(); } }\n"}});
    expect(found, "src/main.rs:own::run -calls[resolved]-> src/main.rs:f");
    expect(found, "src/bin/tool.rs:own::run -calls[resolved]-> src/bin/tool.rs:f");
    expect_no(found, "-> src/lib.rs:f");
}

// ---- paths in expressions and types

TEST(RustPaths, KeepEverySegment) {
    const auto found =
        edges({{"src/lib.rs", "mod a;\nuse crate::a::Thing;\n"
                              "fn run() { a::inner::f(); a::Thing::new(); Thing::new(); }\n"
                              "fn none() { a::gone::f(); a::Other::new(); }\n"},
               {"src/a.rs", "pub fn f() {}\npub fn new() {}\npub struct Other;\n"
                            "pub mod inner { pub fn f() {} }\n"
                            "pub struct Thing;\nimpl Thing { pub fn new() {} }\n"}});
    expect(found, "src/lib.rs:run -calls[resolved]-> src/a.rs:inner::f");
    expect(found, "src/lib.rs:run -calls[resolved]-> src/a.rs:Thing::new");
    expect_no(found, "-> src/a.rs:f\n");
    expect_no(found, "-> src/a.rs:new\n");
    expect_no(found, "src/lib.rs:none -calls[resolved]");
}

TEST(RustPaths, AValueIsNoModuleOfItsName) {
    const auto found = edges({{"src/lib.rs", "mod config;\nuse crate::config;\n"
                                             "fn run(config: Config) { config.load(); }\n"
                                             "fn path() { config::load(); }\n"},
                              {"src/config.rs", "pub fn load() {}\n"}});
    expect_no(found, "src/lib.rs:run -calls[resolved]");
    expect(found, "src/lib.rs:path -calls[resolved]-> src/config.rs:load");
}

TEST(RustPaths, AnImplOfANamesakeLendsNoMember) {
    const Files files{{"src/lib.rs", "mod a;\nmod b;\nmod c;\nuse crate::a::Mode;\n"
                                     "fn run() { Mode::pick(); Mode::more(); }\n"},
                      {"src/a.rs", "pub struct Mode;\n"},
                      {"src/b.rs", "pub struct Mode;\n"},
                      {"src/c.rs", "use crate::b::Mode;\nimpl Mode { pub fn pick() {} }\n"
                                   "mod other { use crate::a::Mode;\n"
                                   "  impl Mode { pub fn more() {} } }\n"}};
    const auto found = edges(files);
    expect_no(found, "calls[resolved]-> src/c.rs:Mode::pick");
}

// `impl Mode` in b.rs is the type's as much as the one beside it: which `pick` a call
// means turns on which of them is a trait's.
TEST(RustPaths, EveryImplOfATypeHasItsMembers) {
    const auto found =
        edges({{"src/lib.rs", "mod a;\nmod b;\nuse crate::a::Mode;\nfn run() { Mode::pick(); }\n"},
               {"src/a.rs", "pub struct Mode;\npub trait Pick { fn pick(); }\n"
                            "impl Pick for Mode { fn pick() {} }\n"},
               {"src/b.rs", "use super::a::Mode;\npub trait Also { fn pick(); }\n"
                            "impl Also for Mode { fn pick() {} }\n"
                            "impl Mode {\n  fn go() { Self::pick(); Mode::more(); }\n"
                            "  fn more() {}\n}\n"}});
    expect_no(found, "calls[resolved]-> src/a.rs:Mode::pick");
    for (const std::string from : {"src/lib.rs:run", "src/b.rs:Mode::go"}) {
        expect(found, from + " -calls_candidate[heuristic of 2]-> src/a.rs:Mode::pick");
        expect(found, from + " -calls_candidate[heuristic of 2]-> src/b.rs:Mode::pick");
    }
    expect(found, "src/b.rs:Mode::go -calls[resolved]-> src/b.rs:Mode::more");
}

// Rust takes the type's own before any trait's, in whichever file each of them stands.
TEST(RustPaths, ItsOwnImplComesBeforeATraitsInAnotherFile) {
    const auto found =
        edges({{"src/lib.rs", "mod a;\nmod b;\nuse crate::a::Mode;\nfn run() { Mode::pick(); }\n"},
               {"src/a.rs", "pub struct Mode;\npub trait Pick { fn pick(); }\n"
                            "impl Pick for Mode { fn pick() {} }\n"},
               {"src/b.rs", "use super::a::Mode;\nimpl Mode { pub fn pick() {}\n"
                            "  fn go() { Self::pick(); }\n}\n"}});
    for (const std::string from : {"src/lib.rs:run", "src/b.rs:Mode::go"}) {
        expect(found, from + " -calls[resolved]-> src/b.rs:Mode::pick");
    }
    expect_no(found, "-> src/a.rs:Mode::pick");
}

TEST(RustPaths, AnImplNamesItsTraitWhereItStands) {
    const auto found = edges({{"src/lib.rs", "mod a;\nuse crate::a::Area;\n"
                                             "mod shapes { pub struct Shape; pub trait Area {} }\n"
                                             "impl Area for shapes::Shape {}\n"},
                              {"src/a.rs", "pub trait Area {}\n"}});
    expect(found, "src/lib.rs:shapes::Shape -extends[resolved]-> src/a.rs:Area");
    expect_no(found, "-> src/lib.rs:shapes::Area");
}

// ---- re-exports

TEST(RustReexports, ANewNameLeadsToTheOldOne) {
    for (const std::string use : {"pub use crate::a::{f as run};", "pub use crate::a::f as run;",
                                  "pub use crate::b::{go as run};",
                                  "pub use crate::a::{f as step};\n"
                                  "pub use crate::face::step as run;"}) {
        SCOPED_TRACE(use);
        const auto found =
            edges({{"src/lib.rs", "mod a;\nmod b;\nmod face;\nuse crate::face::run;\n"
                                  "fn bare() { run(); }\nfn pathed() { crate::face::run(); }\n"},
                   {"src/a.rs", "pub fn f() {}\npub fn run() {}\n"},
                   {"src/b.rs", "pub use crate::a::f as go;\npub fn run() {}\n"},
                   {"src/face.rs", use + "\n"}});
        // Each spelling its own caller: one edge cannot stand for the other.
        expect(found, "src/lib.rs:bare -calls[resolved]-> src/a.rs:f");
        expect(found, "src/lib.rs:pathed -calls[resolved]-> src/a.rs:f");
        expect_no(found, "-> src/a.rs:run");
        expect_no(found, "-> src/b.rs:run");
    }
}

// `mod register; pub use register::register;`: the module is one name, the function,
// constant or macro in it another, and neither puts the other in doubt.
TEST(RustReexports, AModuleAndAnItemOfItsNameAreTwoNames) {
    for (const std::string item : {"pub fn one() {}", "pub const one: u8 = 1;",
                                   "#[macro_export]\nmacro_rules! one { () => {} }"}) {
        for (const std::string use :
             {"pub use one::one;\n", "pub(super) use one::one;\n", "use one::one;\n"}) {
            const auto found =
                edges({{"src/lib.rs", "mod web;\n"},
                       {"src/web/mod.rs", "mod one;\nmod two;\n" + use},
                       {"src/web/one.rs", item + "\npub fn help() {}\n"},
                       {"src/web/two.rs", "use super::one::help;\n"
                                          "fn run() { help(); super::one::help(); }\n"}});
            SCOPED_TRACE(item + use);
            expect(found, "src/web/two.rs:run -calls[resolved]-> src/web/one.rs:help");
            expect_no(found, "calls_candidate");
        }
    }
    // The other way round: a function beside an imported module of its name.
    const auto found = edges({{"src/lib.rs", "mod a;\nuse a::one;\nfn one() {}\n"
                                             "fn run() { one(); one::help(); }\n"},
                              {"src/a.rs", "pub mod one { pub fn help() {} }\n"}});
    expect(found, "src/lib.rs:run -calls[resolved]-> src/lib.rs:one");
    expect(found, "src/lib.rs:run -calls[resolved]-> src/a.rs:one::help");
    // One of a crate that is not here may be the module.
    const auto outside =
        edges({{"src/lib.rs", "mod one;\nuse other::one;\nfn run() { one::help(); }\n"},
               {"src/one.rs", "pub fn help() {}\n"}});
    expect(outside, "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/one.rs:help");
}

TEST(RustReexports, ACycleOfThemEnds) {
    const auto found = edges({{"src/lib.rs", "mod a;\nmod b;\nuse crate::a::{f, gone};\n"
                                             "fn run() { f(); gone(); }\n"},
                              {"src/a.rs", "pub use crate::b::g as f;\npub use crate::b::gone;\n"
                                           "pub use crate::b::*;\n"},
                              {"src/b.rs", "pub use crate::a::f as h;\npub use crate::a::gone;\n"
                                           "pub use crate::a::*;\npub fn g() {}\n"}});
    expect(found, "src/lib.rs:run -calls[resolved]-> src/b.rs:g");
}

TEST(RustReexports, ANewTargetReachesTheReaders) {
    const Files files{{"src/lib.rs", "mod a;\nmod face;\nmod user;\n"},
                      {"src/a.rs", "pub fn f() {}\npub fn g() {}\n"},
                      {"src/face.rs", "pub use crate::a::{f as run};\n"},
                      {"src/user.rs", "use crate::face::run;\nfn go() { run(); }\n"}};
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    expect(test::reference_edges(g), "src/user.rs:go -calls[resolved]-> src/a.rs:f");
    test::feed(g, "src/face.rs", "pub use crate::a::{g as run};\n");
    g.settle();
    expect(test::reference_edges(g), "src/user.rs:go -calls[resolved]-> src/a.rs:g");
    expect_no(test::reference_edges(g), "src/user.rs:go -calls[resolved]-> src/a.rs:f");
}

// ---- work

std::uint64_t work(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return g.resolver().stats().candidates_examined;
}

TEST(RustUseWork, AGroupIsReadOnce) {
    const auto braced = [](int names) {
        std::string group;
        std::string calls;
        std::string defs;
        for (int i = 0; i < names; ++i) {
            const auto name = "f" + std::to_string(i);
            group += name + ",\n";
            calls += name + "();\n";
            defs += "pub fn " + name + "() {}\n";
        }
        return Files{{"src/lib.rs", "mod a;\nmod face;\nuse crate::face::{" + group +
                                        "};\nfn run() { " + calls + "}\n"},
                     {"src/face.rs", "pub use crate::a::{" + group + "};\n"},
                     {"src/a.rs", defs}};
    };
    const auto few = work(braced(40));
    EXPECT_GT(few, 40U) << "the calls are not looked up";
    EXPECT_LT(work(braced(400)), 12 * few);
}

} // namespace
