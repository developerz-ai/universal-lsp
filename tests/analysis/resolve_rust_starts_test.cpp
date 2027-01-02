// Where a Rust path starts: a `use` in a block at another one of it, or at an item of it, and the
// name of a crate at an `extern crate` of the root before the manifest's crate of that name.
#include "edge_cases.hpp"

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class RustStarts : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(RustStarts, WhereTheNameIsBound) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

std::string package(const std::string& name, const std::string& rest = {}) {
    return "[package]\nname = \"" + name + "\"\nedition = \"2021\"\n" + rest;
}

/// `body` in `run` of a module that has a module `a` of its own, in a crate with another.
EdgeCase block(const char* what, const std::string& body, const std::string& to,
               const char* expected, const std::string& manifest = package("app")) {
    std::map<std::string, std::string> files{
        {"src/lib.rs", "pub mod a;\npub mod c;\npub mod user;\n"},
        {"src/a.rs", "pub fn f() {}\npub struct Till;\nimpl Till { pub fn open() {} }\n"},
        {"src/c.rs", "pub mod a {\n    pub fn f() {}\n}\npub mod only {\n    pub fn f() {}\n}\n"},
        {"src/user.rs", "mod a {\n    pub fn f() {}\n}\npub fn run() { " + body + " }\n"}};
    if (!manifest.empty()) {
        files["Cargo.toml"] = manifest;
    }
    return {what, files, "src/user.rs:run", to, expected};
}

const std::string kCrates = "src/a.rs:f";
const std::string kModules = "src/user.rs:a::f";

INSTANTIATE_TEST_SUITE_P(
    AUseOfABlock, RustStarts,
    ::testing::Values(
        block("at another one", "use crate::a; use a::f; f();", kCrates, "certain"),
        block("and not in the module", "use crate::a; use a::f; f();", kModules, "none"),
        block("whichever comes first", "use a::f; use crate::a; f();", kCrates, "certain"),
        block("by another name", "use crate::a as z; use z::f; f();", kCrates, "certain"),
        block("a type", "use crate::a; use a::Till; Till::open();", "src/a.rs:Till::open",
              "certain"),
        block("a glob", "use crate::a; use a::*; f();", kCrates, "certain"),
        block("of the block around", "use crate::a; { use a::f; f(); }", kCrates, "certain"),
        block("of the inner block, which hides the one around",
              "use crate::a; { use crate::c::a; use a::f; f(); }", "src/c.rs:a::f", "certain"),
        block("and nothing in the module then", "use crate::a; { use crate::c::a; use a::f; f(); }",
              kModules, "none"),
        block("behind the inner block", "{ use crate::c::a; } use crate::a; use a::f; f();",
              kCrates, "certain"),
        // Known limit: it is one of the two in the blocks, and the module's is offered.
        block("of the inner block in some builds",
              "use crate::a; { #[cfg(unix)] use crate::c::a; use a::f; f(); }", kModules,
              "candidate"),
        block("one after another", "use crate::c; use c::a; use a::f; f();", "src/c.rs:a::f",
              "certain"),
        block("at a module of the block", "mod z { pub fn f() {} } use z::f; f();",
              "src/user.rs:run::z::f", "certain"),
        block("at the root, before which stands a word of the language", "return ::a::f();",
              kCrates, "certain", "[package]\nname = \"app\"\n"),
        block("and not where that word is a name",
              "mod r#dyn { pub mod a { pub fn f() {} } } r#dyn ::a::f();", kCrates, "candidate",
              "[package]\nname = \"app\"\n"),
        block("at one that some builds have", "#[cfg(unix)] use crate::a; use a::f; f();", kCrates,
              "candidate"),
        block("or at the module's then", "#[cfg(unix)] use crate::a; use a::f; f();", kModules,
              "candidate"),
        block("at the module, where the block has none", "use a::f; f();", kModules, "certain"),
        block("at a function of the block", "fn local() {} use local as z; z();",
              "src/user.rs:run::local", "certain"),
        block("at a constant of it", "const LIMIT: u8 = 1; use LIMIT as MOST; g(MOST);",
              "src/user.rs:run::LIMIT", "certain"),
        block("not at one of a block beside", "{ mod a { pub fn f() {} } } use a::f; f();",
              kModules, "certain"),
        block("round in a ring", "use a::b; use b::a; b::f();", kModules, "none"),
        block("at the root in 2015", "use c::a; use a::f; f();", kCrates, "certain",
              "[package]\nname = \"app\"\nedition = \"2015\"\n"),
        block("at either, where no manifest says", "use crate::a; use a::f; f();", kCrates,
              "candidate", "")));

const std::string kGlob = "use crate::c::*; ";
const std::string kShown = "src/c.rs:only::f";

INSTANTIATE_TEST_SUITE_P(
    AtAGlobOfTheBlock, RustStarts,
    ::testing::Values(
        block("that shows it", kGlob + "use only::f; f();", kShown, "certain"),
        block("below", "use only::f; use crate::c::*; f();", kShown, "certain"),
        block("of the block around", kGlob + "{ use only::f; f(); }", kShown, "certain"),
        block("of a block beside", "{ " + kGlob + "} use only::f; f();", kShown, "none"),
        block("all of the path", kGlob + "use only as z; z::f();", kShown, "certain"),
        block("for a glob", kGlob + "use only::*; f();", kShown, "certain"),
        block("that has no such name", "use crate::a::*; use a::f; f();", kModules, "certain"),
        block("of a crate that is not here", "use std::io::*; use a::f; f();", kModules, "certain"),
        block("that some builds have", "#[cfg(unix)] use crate::c::*; use only::f; f();", kShown,
              "certain"),
        // rustc refuses it: `a` is ambiguous (E0659), the glob's or the module's.
        block("or at the module, where both have it", kGlob + "use a::f; f();", kModules,
              "candidate"),
        block("the glob's then", kGlob + "use a::f; f();", "src/c.rs:a::f", "candidate"),
        // Known limit: what starts at one glob is not asked for the start of another.
        block("through another glob", "use crate::*; use c::*; use only::f; f();", kShown, "none"),
        block("at the root in 2015", "use c::*; use only::f; f();", kShown, "none",
              "[package]\nname = \"app\"\nedition = \"2015\"\n")));

TEST(RustGlobOfABlock, SaysWhichFileAUseBesideItNames) {
    auto asked = block("", "use crate::*; use c::only::f; f();", "src/c.rs", "certain");
    asked.from = "src/user.rs";
    EXPECT_EQ(test::edge(asked), "certain");
}

/// Of two that each some builds leave out, the inner one hides nothing.
TEST(RustGlobOfABlock, IsEitherWhereOneOfTheBlockAroundIsOfTheOtherBuilds) {
    auto asked = block("",
                       "#[cfg(not(unix))] use crate::a::*; "
                       "{ #[cfg(unix)] use crate::c::*; use only::f; f(); }",
                       kShown, "candidate");
    asked.files["src/a.rs"] += "pub mod only {\n    pub fn f() {}\n}\n";
    EXPECT_EQ(test::edge(asked), "candidate");
    asked.to = "src/a.rs:only::f";
    EXPECT_EQ(test::edge(asked), "candidate");
}

/// `body` in a module of a crate whose manifest has `kit` and `other`, both with a `far()`, and
/// whose root begins with `root`.
std::map<std::string, std::string> crates(const std::string& root, const std::string& body) {
    return {{"Cargo.toml", package("app", "[dependencies]\nkit = { path = \"kit\" }\n"
                                          "other = { path = \"other\" }\n")},
            {"kit/Cargo.toml", package("kit")},
            {"kit/src/lib.rs", "pub fn far() {}\n"},
            {"other/Cargo.toml", package("other")},
            {"other/src/lib.rs", "pub fn far() {}\n"},
            {"src/lib.rs", root + "mod user;\n"},
            {"src/user.rs", body}};
}

EdgeCase crate(const char* what, const std::string& root, const std::string& body,
               const std::string& to, const char* expected) {
    return {what, crates(root, "fn run() { " + body + " }\n"), "src/user.rs:run",
            to + "/src/lib.rs:far", expected};
}

const std::string kAsKit = "extern crate other as kit;\n";

INSTANTIATE_TEST_SUITE_P(
    ACratesName, RustStarts,
    ::testing::Values(
        crate("the root gives it", kAsKit, "kit::far();", "other", "certain"),
        crate("not the manifest", kAsKit, "kit::far();", "kit", "none"),
        crate("in a use", kAsKit, "use kit::far; far();", "other", "certain"),
        crate("behind two colons", kAsKit, "::kit::far();", "other", "certain"),
        crate("the manifest, where the root says nothing", "", "kit::far();", "kit", "certain"),
        crate("the manifest, where the root says the same", "extern crate kit;\n", "kit::far();",
              "kit", "certain"),
        crate("either, where some builds have it", "#[cfg(unix)]\n" + kAsKit, "kit::far();", "kit",
              "candidate"),
        crate("or the other then", "#[cfg(unix)]\n" + kAsKit, "kit::far();", "other", "candidate"),
        crate("either, where some builds have one that is not here",
              "#[cfg(unix)]\nextern crate remote as kit;\n", "kit::far();", "kit", "candidate"),
        crate("another crate by its own name", kAsKit + "extern crate kit as z;\n", "z::far();",
              "kit", "certain"),
        crate("the crate itself", "extern crate self as kit;\npub fn far() {}\n", "kit::far();",
              "kit", "none")));

// The library and the program of a package share a module, and each calls another crate `kit`.
TEST(RustCratesName, IsEitherWhereTwoCratesOfAPackageDiffer) {
    const auto far = [](const std::string& in_main) {
        auto files = crates("extern crate kit;\n", "fn run() { kit::far(); }\n");
        files["Cargo.toml"] += "remote = \"1\"\n";
        files["src/main.rs"] = in_main + "mod user;\nfn main() {}\n";
        return test::edge({"", files, "src/user.rs:run", "kit/src/lib.rs:far", ""});
    };
    EXPECT_EQ(far("extern crate kit;\n"), "certain");
    EXPECT_EQ(far("extern crate remote as kit;\n"), "candidate") << "one that is not here";
    EXPECT_EQ(far("extern crate unsaid as kit;\n"), "candidate") << "nor in the manifest";
    EXPECT_EQ(far(kAsKit), "candidate");
}

// A block beside the `use` has a module of the crate's name, which nothing outside of it sees.
TEST(RustCratesName, IsNotHiddenByABlockBeside) {
    auto asked = crate("", "", "{ mod kit {} } use kit::far; far();", "kit", "certain");
    EXPECT_EQ(test::edge(asked), "certain");
    asked.from = "src/user.rs";
    asked.to = "kit/src/lib.rs";
    EXPECT_EQ(test::edge(asked), "certain");
}

TEST(RustCratesName, FollowsASaveOfTheRoot) {
    const std::string body = "fn run() { kit::far(); }\n";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, crates("", body));
    for (const std::string& root : {kAsKit, std::string(), "extern crate self as kit;\n" + body}) {
        const auto files = crates(root, body);
        test::feed(g, "src/lib.rs", files.at("src/lib.rs"));
        g.settle();
        graph::CodeGraph fresh{parse::LanguageRegistry::builtin()};
        test::load(fresh, files);
        EXPECT_EQ(test::reference_edges(g), test::reference_edges(fresh)) << root;
    }
}

} // namespace
