// What a Rust answer may hide: an attribute a comment stands in, an `#[cfg]` on a
// `use` or a `mod`, the module that owns a file, a save that only moved the text.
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

// ---- attributes and visibility, read from the syntax: a comment is no part of them

TEST(RustDoubtSyntax, ACommentInAnAttributeHidesNoCfg) {
    for (const std::string attribute :
         {"#[/* reason */ cfg(windows)]", "#[ // why\n cfg(windows)]", "#[cfg /* x */ (windows)]",
          "#[/* a */ cfg_attr(unix, cfg(any()))]"}) {
        SCOPED_TRACE(attribute);
        const auto found =
            edges({{"src/lib.rs", "fn f() {}\nfn run() { " + attribute + " fn f() {} f(); }\n"}});
        expect_no(found, "src/lib.rs:run -calls[resolved]");
        expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/lib.rs:f");
    }
}

// A restricted re-export is seen in the module its restriction names, and in every
// module inside that one; `pub(self)` is no re-export at all.
TEST(RustDoubtSyntax, ACommentInAVisibilityHidesNoRestriction) {
    const auto source = [](const std::string& vis) {
        return "pub fn f() {}\nmod outer { pub mod a { " + vis +
               "use crate::f as g;\n}\nfn near() { a::g(); }\n}\n"
               "fn far() { outer::a::g(); }\n";
    };
    for (const std::string vis : {"pub(/* parent only */ super) ", "pub(super /* x */) ",
                                  "pub(in /* a */ crate::outer) ", "pub(in super) "}) {
        SCOPED_TRACE(vis);
        const auto found = edges({{"src/lib.rs", source(vis)}});
        expect(found, "src/lib.rs:outer::near -calls[resolved]-> src/lib.rs:f");
        expect_no(found, "src/lib.rs:far -calls[resolved]");
    }
    for (const std::string vis : {"pub(// why\n self) ", "pub(in self) "}) {
        SCOPED_TRACE(vis);
        const auto found = edges({{"src/lib.rs", source(vis)}});
        expect_no(found, "src/lib.rs:outer::near -calls[resolved]");
        expect_no(found, "src/lib.rs:far -calls[resolved]");
    }
    for (const std::string vis :
         {"pub(/* all */ crate) ", "pub /* x */ ", "pub(/* a */ in crate) "}) {
        SCOPED_TRACE(vis);
        const auto found = edges({{"src/lib.rs", source(vis)}});
        expect(found, "src/lib.rs:outer::near -calls[resolved]-> src/lib.rs:f");
        expect(found, "src/lib.rs:far -calls[resolved]-> src/lib.rs:f");
    }
}

// The module a restriction names is found across files as within one.
TEST(RustDoubtSyntax, ARestrictedReExportIsSeenAcrossFilesInItsModule) {
    for (const std::string vis : {"pub(super) ", "pub(in crate::outer) "}) {
        SCOPED_TRACE(vis);
        const auto found = edges({{"src/lib.rs", "pub fn f() {}\nmod outer;\n"
                                                 "fn far() { outer::a::g(); }\n"},
                                  {"src/outer.rs", "pub mod a;\nfn near() { a::g(); }\n"},
                                  {"src/outer/a.rs", vis + "use crate::f as g;\n"}});
        expect(found, "src/outer.rs:near -calls[resolved]-> src/lib.rs:f");
        expect_no(found, "src/lib.rs:far -calls[resolved]");
    }
}

// A module is its crate root and its path below it: inline modules of a file no
// crate root is known for are still placed against each other.
TEST(RustDoubtSyntax, ARestrictedReExportIsSeenInItsModuleOfAFileOfNoKnownCrate) {
    const auto found = edges({{"tool.rs", "mod outer { pub fn f() {}\n"
                                          "  pub mod a { pub(super) use super::f as g; }\n"
                                          "  fn near() { self::a::g(); } }\n"
                                          "fn far() { outer::a::g(); }\n"}});
    expect(found, "tool.rs:outer::near -calls[resolved]-> tool.rs:outer::f");
    expect_no(found, "tool.rs:far -calls[resolved]");
}

// Across files of no known crate, which module holds which is not known: the
// re-export may be seen, so a candidate, never dropped.
TEST(RustDoubtSyntax, ARestrictedReExportOfNoKnownCrateIsACandidateAcrossFiles) {
    const auto found = edges({{"tool.rs", "pub fn f() {}\nmod a;\nfn near() { a::g(); }\n"},
                              {"tool/a.rs", "pub(super) use super::f as g;\n"}});
    expect_no(found, "tool.rs:near -calls[resolved]");
    expect(found, "tool.rs:near -calls_candidate[heuristic of 1]-> tool.rs:f");
}

// src/lib.rs and src/main.rs are two crates in one directory: a module only lib.rs
// declares shows main.rs nothing it restricts.
TEST(RustDoubtSyntax, ARestrictedReExportIsSeenInItsOwnCrateAlone) {
    const auto found =
        edges({{"src/lib.rs", "mod a;\nfn near() { crate::a::g(); }\n"},
               {"src/main.rs", "fn far() { crate::a::g(); }\nfn main() {}\n"},
               {"src/a.rs", "mod own { pub fn f() {} }\npub(super) use self::own::f as g;\n"}});
    expect(found, "src/lib.rs:near -calls[resolved]-> src/a.rs:own::f");
    expect_no(found, "src/main.rs:far -calls[resolved]");
}

// `pub(in super::super::b)` names the module the whole path leads to.
TEST(RustDoubtSyntax, ARestrictionPathIsFollowedToTheModuleItNames) {
    const auto found = edges({{"src/lib.rs", "pub fn f() {}\n"
                                             "mod a { pub mod b { pub mod c {\n"
                                             "  pub(in super::super::b) use crate::f as g; }\n"
                                             "  fn near() { c::g(); } }\n"
                                             "  fn far() { b::c::g(); } }\n"}});
    expect(found, "src/lib.rs:a::b::near -calls[resolved]-> src/lib.rs:f");
    expect_no(found, "src/lib.rs:a::far -calls[resolved]");
}

// ---- `#[cfg]` on a `use`, and on what hides one

// A local item an `#[cfg]` may leave out hides no glob of its block.
TEST(RustDoubtCfg, AConditionalLocalItemHidesNoGlobBesideIt) {
    const auto found = edges(
        {{"src/lib.rs", "mod a;\nfn run() { use crate::a::*; #[cfg(windows)] fn f() {} f(); }\n"
                        "fn kept() { use crate::a::*; fn f() {} f(); }\n"},
         {"src/a.rs", kF}});
    expect_no(found, "src/lib.rs:run -calls[resolved]");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/a.rs:f");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/lib.rs:run::f");
    expect(found, "src/lib.rs:kept -calls[resolved]-> src/lib.rs:kept::f");
}

// An explicit `use` an `#[cfg]` may leave out hides no glob: both are answers.
TEST(RustDoubtCfg, AConditionalUseHidesNoGlob) {
    const auto found =
        edges({{"src/lib.rs", "mod a;\nmod b;\n"
                              "mod facade { #[cfg(unix)] pub use crate::a::f;\n"
                              "  pub use crate::b::*; }\n"
                              "fn run() { crate::facade::f(); }\n"
                              "fn local() { #[cfg(unix)] use crate::a::f;\n"
                              "  use crate::b::*; f(); }\n"
                              "mod plain { pub use crate::a::f; pub use crate::b::*; }\n"
                              "fn go() { crate::plain::f(); }\n"},
               {"src/a.rs", kF},
               {"src/b.rs", kF}});
    for (const std::string from : {"run", "local"}) {
        SCOPED_TRACE(from);
        expect_no(found, "src/lib.rs:" + from + " -calls[resolved]");
        expect(found, "src/lib.rs:" + from + " -calls_candidate[heuristic of 2]-> src/a.rs:f");
        expect(found, "src/lib.rs:" + from + " -calls_candidate[heuristic of 2]-> src/b.rs:f");
    }
    expect(found, "src/lib.rs:go -calls[resolved]-> src/a.rs:f");
}

// An `#[cfg]` `use` of a crate not indexed is an answer, and hides no glob beside it:
// the build that leaves it out calls the glob's.
TEST(RustDoubtCfg, AConditionalExternalUseHidesNoGlob) {
    const auto found =
        edges({{"src/lib.rs", "mod a;\n#[cfg(windows)] use dep::f;\nuse crate::a::*;\n"
                              "fn run() { f(); }\n"
                              "fn local() { #[cfg(windows)] use dep::f; use crate::a::*; f(); }\n"
                              "mod facade { #[cfg(windows)] pub use dep::f;\n"
                              "  pub use crate::a::*; }\n"
                              "fn via() { crate::facade::f(); }\n"},
               {"src/a.rs", kF}});
    for (const std::string from : {"run", "local", "via"}) {
        SCOPED_TRACE(from);
        expect_no(found, "src/lib.rs:" + from + " -calls[resolved]");
        expect(found, "src/lib.rs:" + from + " -calls_candidate[heuristic of 1]-> src/a.rs:f");
    }
}

// A `use` an `#[cfg]` may leave out is all that `f` can mean, where nothing unseen may be `f`.
TEST(RustDoubtCfg, AConditionalUseAloneIsCertain) {
    const std::string lib = "mod a;\n#[cfg(unix)] use crate::a::f;\nfn run() { f(); }\n";
    expect(edges({{"src/lib.rs", lib}, {"src/a.rs", kF}}),
           "src/lib.rs:run -calls[resolved]-> src/a.rs:f");
    expect(edges({{"src/lib.rs", lib + "use dep::*;\n"}, {"src/a.rs", kF}}),
           "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/a.rs:f");
}

// What a glob of a block finds under an `#[cfg]` is not there in every build: the module's is meant
// in the others.
TEST(RustDoubtCfg, AGlobOfAConditionalItemHidesNoneFurtherOut) {
    const std::string lib = "mod a;\nmod b;\nuse crate::b::f;\n"
                            "fn run() { use crate::a::*; f(); }\n";
    const auto found =
        edges({{"src/lib.rs", lib}, {"src/a.rs", "#[cfg(unix)]\n" + kF}, {"src/b.rs", kF}});
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/a.rs:f");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 2]-> src/b.rs:f");
    expect(edges({{"src/lib.rs", lib}, {"src/a.rs", kF}, {"src/b.rs", kF}}),
           "src/lib.rs:run -calls[resolved]-> src/a.rs:f");
}

// Where a build has no `a`, `use crate::a::*;` is an error: whoever has the glob has what is in it.
// In tokio each module stands in a macro that puts it under an `#[cfg]`.
TEST(RustDoubtCfg, AGlobOfAConditionalModuleHidesWhatIsFurtherOut) {
    for (const std::string a :
         {"#[cfg(unix)]\nmod a;\n",
          "macro_rules! on_unix { ($($i:item)*) => { $(#[cfg(unix)] $i)* } }\n"
          "on_unix! { mod a; }\n"}) {
        SCOPED_TRACE(a);
        const auto found = edges({{"src/lib.rs", a + "mod b;\nuse crate::b::f;\n"
                                                     "fn run() { use crate::a::*; f(); }\n"},
                                  {"src/a.rs", kF},
                                  {"src/b.rs", kF}});
        expect(found, "src/lib.rs:run -calls[resolved]-> src/a.rs:f");
        expect_no(found, "-> src/b.rs:f");
    }
}

// `use a::f;` below `use crate::b as a;` starts at that one, and no longer at the module's `a`.
TEST(RustDoubtCfg, AUseThatStartsAtOneOfItsBlockIsNotOfTheModule) {
    for (const std::string attribute : {"", "#[cfg(unix)] "}) {
        SCOPED_TRACE(attribute);
        const auto found = edges({{"src/lib.rs", "mod a;\nmod b;\nfn run() { " + attribute +
                                                     "use crate::b as a; use a::f; f(); }\n"
                                                     "fn other() { use a::f; f(); }\n"},
                                  {"src/a.rs", kF},
                                  {"src/b.rs", kF}});
        expect_no(found, "src/lib.rs:run -calls[resolved]");
        expect(found, "src/lib.rs:other -calls[resolved]-> src/a.rs:f");
    }
}

// What another file's answer read changes with an `#[cfg]` added to a function or
// a `use` there: that file resolves again, as a fresh index would.
TEST(RustDoubtCfg, AddingACfgReachesTheReaders) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"src/lib.rs", "mod a;\nmod b;\nmod user;\n"},
                   {"src/a.rs", "pub use dep::*;\n" + kF},
                   {"src/b.rs", "pub use dep::*;\npub use crate::a::f;\n"},
                   {"src/user.rs", "fn go() { crate::a::f(); }\nfn via() { crate::b::f(); }\n"}});
    auto found = test::reference_edges(g);
    expect(found, "src/user.rs:go -calls[resolved]-> src/a.rs:f");
    expect(found, "src/user.rs:via -calls[resolved]-> src/a.rs:f");
    test::feed(g, "src/b.rs", "pub use dep::*;\n#[cfg(unix)] pub use crate::a::f;\n");
    g.settle();
    found = test::reference_edges(g);
    expect(found, "src/user.rs:go -calls[resolved]-> src/a.rs:f");
    expect(found, "src/user.rs:via -calls_candidate[heuristic of 1]-> src/a.rs:f");
    test::feed(g, "src/a.rs", "pub use dep::*;\n#[cfg(unix)] pub fn f() {}\n");
    g.settle();
    found = test::reference_edges(g);
    expect(found, "src/user.rs:go -calls_candidate[heuristic of 1]-> src/a.rs:f");
}

// ---- which module owns a file

// `#[cfg]` keeps an inline `mod lib {}` and a `mod lib;`: the file is the module
// on the branch that declares it, whichever row comes first.
TEST(RustDoubtModules, EveryRowOfAModuleIsAskedWhetherItOwnsTheFile) {
    const auto found =
        edges({{"src/lib.rs", "pub fn f() {}\n"
                              "mod tools { #[cfg(unix)] mod lib {} #[cfg(windows)] mod lib; }\n"},
               {"src/tools/lib.rs", "fn f() {}\nfn run() { crate::f(); }\n"}});
    expect(found, "src/tools/lib.rs:run -calls[resolved]-> src/lib.rs:f");
    expect_no(found, "-> src/tools/lib.rs:f");
}

// `super` of src/a/b.rs is the module that declares `mod b;`: an inline `mod a`,
// not a stray src/a.rs.
TEST(RustDoubtModules, SuperIsTheModuleThatDeclaresTheFile) {
    const auto found = edges({{"src/lib.rs", "mod a { fn f() {} mod b; }\n"},
                              {"src/a.rs", "pub fn f() {}\n"},
                              {"src/a/b.rs", "use super::f;\nfn run() { f(); super::f(); }\n"}});
    expect(found, "src/a/b.rs:run -calls[resolved]-> src/lib.rs:a::f");
    expect_no(found, "-> src/a.rs:f");
    // A file module's `mod b;` is that file's: `mod a;` above it is no second parent.
    const auto file = edges({{"src/lib.rs", "mod a;\n"},
                             {"src/a/mod.rs", "pub fn f() {}\nmod b;\n"},
                             {"src/a/b.rs", "fn run() { super::f(); }\n"}});
    expect(file, "src/a/b.rs:run -calls[resolved]-> src/a/mod.rs:f");
}

// Which of the two `mod x` it is in is the build's to say; the module above both is one.
TEST(RustDoubtModules, TheModuleAboveTwoFormsOfOneIsCertain) {
    const auto found =
        edges({{"src/lib.rs", "#[cfg(unix)]\nmod x { mod y; fn one() {} }\n"
                              "#[cfg(windows)]\nmod x;\nfn g() {}\n"},
               {"src/x.rs", "mod y;\nfn one() {}\n"},
               {"src/x/y.rs", "fn run() { super::super::g(); }\nfn near() { super::one(); }\n"}});
    expect(found, "src/x/y.rs:run -calls[resolved]-> src/lib.rs:g");
    expect(found, "src/x/y.rs:near -calls_candidate[heuristic of 2]-> src/lib.rs:x::one");
    expect(found, "src/x/y.rs:near -calls_candidate[heuristic of 2]-> src/x.rs:one");
}

// A module is the crate roots that declare it and its path below them: a file only
// lib.rs declares is no module of main.rs's crate, though both are in src/.
TEST(RustDoubtModules, AModuleOnlyLibDeclaresIsNoneOfMains) {
    const auto found = edges({{"src/lib.rs", "mod a;\nfn near() { crate::a::g(); }\n"},
                              {"src/main.rs", "fn main() { crate::a::f(); crate::a::g(); }\n"},
                              {"src/a.rs", "pub fn g() {}\nfn f() {}\n"}});
    expect(found, "src/lib.rs:near -calls[resolved]-> src/a.rs:g");
    expect_no(found, "src/main.rs:main -calls[resolved]");
}

// A file no `mod` declares (src/a/x.rs, and a.rs has no `mod x;`) has no known
// crate: the module above it is a guess, and what it reaches there a candidate.
TEST(RustDoubtModules, AFileNoModDeclaresReachesCandidatesAlone) {
    const auto found =
        edges({{"src/lib.rs", "mod a;\n"},
               {"src/a.rs", "fn f() {}\n"},
               {"src/a/x.rs", "use super::*;\nfn run() { super::f(); }\nfn bare() { f(); }\n"
                              "fn root() { crate::a::f(); }\n"}});
    for (const std::string from : {"run", "bare", "root"}) {
        SCOPED_TRACE(from);
        expect_no(found, "src/a/x.rs:" + from + " -calls[resolved]");
        expect(found, "src/a/x.rs:" + from + " -calls_candidate[heuristic of 1]-> src/a.rs:f");
    }
}

// 2018: a one-segment `use` names an item of its own module first.
TEST(RustDoubtModules, AOneSegmentUseNamesItsOwnModulesItem) {
    const auto found = edges({{"src/lib.rs", "mod outer { mod inner { pub fn f() {} }\n"
                                             "  use inner as alias;\n"
                                             "  fn run() { alias::f(); } }\n"}});
    expect(found, "src/lib.rs:outer::run -calls[resolved]-> src/lib.rs:outer::inner::f");
}

// ---- a save that only moves the text

// Blank lines above a block that calls a macro move its span: a later answer reads
// where the block is now, not where it was.
TEST(RustDoubtSaves, AShiftedMacroBlockIsReadWhereItIsNow) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    const std::string body = "macro_rules! def { () => { fn h() {} } }\n"
                             "fn run() { def!(); g(); }\n";
    const std::string head = "mod a;\nuse crate::a::g;\n";
    test::load(g, {{"src/lib.rs", head + body}, {"src/a.rs", "pub fn g() {}\n"}});
    expect(test::reference_edges(g),
           "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/a.rs:g");
    test::feed(g, "src/lib.rs", head + std::string(200, '\n') + body);
    g.settle();
    test::feed(g, "src/a.rs", "pub(crate) fn g() {}\n"); // lib.rs resolves again
    g.settle();
    const auto found = test::reference_edges(g);
    expect_no(found, "src/lib.rs:run -calls[resolved]-> src/a.rs:g");
    expect(found, "src/lib.rs:run -calls_candidate[heuristic of 1]-> src/a.rs:g");
}

} // namespace
