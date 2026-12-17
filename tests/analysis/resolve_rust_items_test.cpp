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
    graph::CodeGraph g;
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

// The facts hold no item's block: where the module has the name too, a use away
// from the item may be after its block ended, and is a candidate of both.
TEST(RustItemBlocks, AnItemAwayFromItsBlockIsInDoubt) {
    const auto found = edges({{"src/lib.rs", "fn f() {}\n"
                                             "fn run() { { fn f() {} } f(); }\n"
                                             "fn inner() { { fn f() {} f(); } }\n"
                                             "fn alone() { { fn g() {} } g(); }\n"
                                             "fn deep() { fn f() { f(); } }\n"}});
    for (const std::string from : {"run", "inner"}) {
        expect_no(found, "src/lib.rs:" + from + " -calls[resolved]");
        expect(found, "src/lib.rs:" + from + " -calls_candidate[heuristic of 2]-> src/lib.rs:f");
        expect(found, "src/lib.rs:" + from +
                          " -calls_candidate[heuristic of 2]-> src/lib.rs:" + from + "::f");
    }
    expect(found, "src/lib.rs:alone -calls[resolved]-> src/lib.rs:alone::g");
    expect(found, "src/lib.rs:deep::f -calls[resolved]-> src/lib.rs:deep::f");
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
    graph::CodeGraph g;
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
