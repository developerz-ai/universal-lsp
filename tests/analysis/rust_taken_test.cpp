// What a `use` takes by a name, asked of the facts of some files alone (RustLinks): by the module a
// path leads to, from wherever it starts, and through each `use` on the way.
#include "project.hpp"
#include "rust_files.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <ostream>
#include <string>
#include <utility>

namespace {

using namespace ulsp::analysis;
using test::Given;
using test::kEdition2021;
using test::Sources;

struct Asked {
    std::string what;
    Sources files; // beside those of kFiles
    std::string file;
    std::uint32_t row; // of its `use`s
    std::string expected;

    friend void PrintTo(const Asked& c, std::ostream* out) { *out << c.what; }
};

const Sources kFiles{
    {"Cargo.toml", kEdition2021},
    {"src/lib.rs", "pub mod a;\npub mod hub;\npub mod user;\nmod deep;\npub struct Top;\n"},
    {"src/a.rs", "pub struct T;\npub mod low {\n    pub struct T;\n}\npub struct Own;\n"},
    {"src/hub.rs", ""},
    {"src/user.rs", ""},
    {"src/deep/mod.rs", "mod er;\npub struct D;\n"},
    {"src/deep/er.rs", ""}};

class RustTaken : public testing::TestWithParam<Asked> {};

TEST_P(RustTaken, IsWhatThePathLeadsTo) {
    auto files = GetParam().files;
    files.insert(kFiles.begin(), kFiles.end());
    Given given(files);
    const auto file = given.file(GetParam().file);
    ASSERT_TRUE(file);
    ASSERT_LT(GetParam().row, given.facts(*file)->imports.size());
    EXPECT_EQ(given.said(resolve::RustLinks(given).taken(*file, GetParam().row, "T")),
              GetParam().expected);
}

// The resolver follows the same path by a walk of its own (RustPaths), over all of a workspace.
TEST_P(RustTaken, IsWhatTheResolverSaysOfAUse) {
    const auto& asked = GetParam();
    auto files = asked.files;
    files.insert(kFiles.begin(), kFiles.end());
    Given given(files);
    const auto file = given.file(asked.file);
    ASSERT_TRUE(file);
    const auto& imports = given.facts(*file)->imports;
    const auto taken = resolve::RustLinks(given).bound(*file, asked.row, "T");
    const auto a_type = [&](const resolve::SymRef& ref) {
        return ref.def != extract::kNone &&
               extract::names_type(given.facts(ref.file)->defs.kind[ref.def]);
    };
    if (!imports.visible[asked.row].empty() || !std::ranges::all_of(taken.defs, a_type)) {
        GTEST_SKIP() << "no function of the file can write it as a type";
    }
    files[asked.file] += "\npub fn asks(_: T) {}\n";
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    const auto edges = test::reference_edges(g);
    const auto proven = asked.file + ":asks -references[resolved]-> ";
    if (taken.defs.size() == 1 && !taken.outside && !taken.untold) {
        EXPECT_NE(edges.find(proven + given.said(taken) + "\n"), std::string::npos) << edges;
    } else {
        EXPECT_EQ(edges.find(proven), std::string::npos) << edges;
    }
}

const std::string kUser = "src/user.rs";
const std::string kT = "src/a.rs:T";

/// The first `use` of `files`, beside a crate `kit` that the manifest names, with a `T`.
Asked with_a_kit(std::string what, Sources files, std::string expected) {
    files.insert({{"Cargo.toml", kEdition2021 + "[dependencies]\nkit = { path = \"kit\" }\n"},
                  {"kit/Cargo.toml", "[package]\nname = \"kit\"\nversion = \"0.1.0\"\n"},
                  {"kit/src/lib.rs", "pub struct T;\n"}});
    return {std::move(what), std::move(files), kUser, 0, std::move(expected)};
}

INSTANTIATE_TEST_SUITE_P(
    OfAPath, RustTaken,
    testing::Values(
        Asked{"crate", {{kUser, "use crate::a::T;\n"}}, kUser, 0, kT},
        Asked{"super", {{kUser, "use super::a::T;\n"}}, kUser, 0, kT},
        Asked{"a module in a file",
              {{kUser, "use crate::a::low::T;\n"}},
              kUser,
              0,
              "src/a.rs:low::T"},
        Asked{"braces", {{kUser, "use crate::{a::{self, low, T}, hub};\n"}}, kUser, 0, kT},
        Asked{"by another name", {{kUser, "use crate::a::T as Other;\n"}}, kUser, 0, kT},
        Asked{"to that name", {{kUser, "use crate::a::Own as T;\n"}}, kUser, 0, "src/a.rs:Own"},
        Asked{"further",
              {{"src/a.rs", "pub enum T {\n    One,\n}\n"}, {kUser, "use crate::a::T::One;\n"}},
              kUser,
              0,
              kT},
        Asked{"two modules up",
              {{"src/deep/er.rs", "use super::super::a::T;\n"}},
              "src/deep/er.rs",
              0,
              kT},
        Asked{"the defining file, by `super`",
              {{"src/a.rs", "pub struct T;\nmod tests {\n    use super::T;\n}\n"}},
              "src/a.rs",
              0,
              kT},
        Asked{"the defining file, by `self`",
              {{"src/a.rs", "mod low {\n    pub struct T;\n}\npub use self::low::T;\n"}},
              "src/a.rs",
              0,
              "src/a.rs:low::T"},
        Asked{"the defining file, by a module of it",
              {{"src/a.rs", "mod low {\n    pub struct T;\n}\npub use low::T;\n"}},
              "src/a.rs",
              0,
              "src/a.rs:low::T"},
        Asked{"once more in the file",
              {{kUser, "use super::a::T;\nmod tests {\n    use super::T;\n}\n"}},
              kUser,
              1,
              kT},
        Asked{"a file that a `#[path]` names",
              {{"src/a.rs", "pub struct T;\n#[path = \"a_tests.rs\"]\nmod tests;\n"},
               {"src/a_tests.rs", "use super::T;\n"}},
              "src/a_tests.rs",
              0,
              kT},
        Asked{"a type and a function",
              {{"src/a.rs", "pub struct T {}\npub fn T() {}\n"}, {kUser, "use crate::a::T;\n"}},
              kUser,
              0,
              "src/a.rs:T src/a.rs:T"}));

INSTANTIATE_TEST_SUITE_P(
    HandedOn, RustTaken,
    testing::Values(
        Asked{"by its name",
              {{"src/hub.rs", "pub use crate::a::T;\n"}, {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              kT},
        // A module and a type of one name are an error (E0255), and a function goes beside it.
        Asked{"a function called as its module, which is private",
              {{"src/hub.rs", "mod T;\npub use T::T;\n"},
               {"src/hub/T.rs", "pub fn T() {}\n"},
               {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              "src/hub/T.rs:T"},
        Asked{"a function and its module, to who is inside",
              {{"src/hub.rs", "mod T;\npub use T::T;\nmod low {\n    use super::T;\n}\n"},
               {"src/hub/T.rs", "pub fn T() {}\n"}},
              "src/hub.rs",
              1,
              "src/hub.rs:T src/hub/T.rs:T"},
        Asked{"a function and its module, which is public",
              {{"src/hub.rs", "pub mod T;\npub use T::T;\n"},
               {"src/hub/T.rs", "pub fn T() {}\n"},
               {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              "src/hub.rs:T src/hub/T.rs:T"},
        Asked{"what is called as its crate",
              {{"Cargo.toml", kEdition2021 + "[dependencies]\nT = { path = \"kit\" }\n"},
               {"kit/Cargo.toml", "[package]\nname = \"T\"\nversion = \"0.1.0\"\n"},
               {"kit/src/lib.rs", "pub fn T() {}\n"},
               {"src/hub.rs", "pub use T::T;\n"},
               {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              "kit/src/lib.rs:T"},
        Asked{"by a glob",
              {{"src/hub.rs", "pub use crate::a::*;\n"}, {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              kT},
        Asked{"by another name",
              {{"src/hub.rs", "pub use crate::a::Own as T;\npub use crate::a::*;\n"},
               {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              "src/a.rs:Own"},
        Asked{"by two, of which an `#[cfg]` picks",
              {{"src/hub.rs", "#[cfg(unix)]\npub use crate::a::T;\n#[cfg(windows)]\n"
                              "pub use crate::a::low::T;\n"},
               {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              "src/a.rs:T src/a.rs:low::T"},
        // Tokio's `crate::os` is its own for docs.rs and std's for everybody else.
        Asked{"in a module that is one of another crate elsewhere",
              {{"src/hub.rs", "#[cfg(unix)]\npub use crate::a;\n#[cfg(not(unix))]\n"
                              "pub use std::a;\n"},
               {kUser, "use crate::hub::a::T;\n"}},
              kUser,
              0,
              "src/a.rs:T outside"},
        Asked{"by a glob of what is private there",
              {{"src/a.rs", "struct T;\n"},
               {"src/hub.rs", "pub use crate::a::*;\n"},
               {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              " untold"},
        Asked{"what is private there, by its name",
              {{"src/hub.rs", "use crate::a::T;\npub mod low {\n    pub(super) use super::T;\n}\n"},
               {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              " untold"},
        Asked{"what is shown to its crate",
              {{"src/hub.rs", "pub(crate) use crate::a::T;\n"}, {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              kT},
        Asked{"by files that hand on each other",
              {{"src/hub.rs", "pub use crate::user::T;\n"}, {kUser, "pub use crate::hub::T;\n"}},
              kUser,
              0,
              " untold"},
        with_a_kit("a crate of the workspace", {{kUser, "use kit::T;\n"}}, "kit/src/lib.rs:T"),
        Asked{"a crate beside a glob of another",
              {{"tests/it.rs", "use far::*;\nuse k::a::T;\n"}},
              "tests/it.rs",
              1,
              kT},
        Asked{"its own library, to a test",
              {{"tests/it.rs", "use k::a::T;\n"}},
              "tests/it.rs",
              0,
              kT},
        Asked{"a macro of the crate's root",
              {{"src/a.rs", "#[macro_export]\nmacro_rules! T {\n    () => {};\n}\n"},
               {kUser, "use crate::T;\n"}},
              kUser,
              0,
              kT}));

/// The `T` of src/hub.rs, to a file that takes it.
Asked of_the_hub(std::string what, std::string hub, std::string expected, Sources beside = {}) {
    beside.insert({{"src/hub.rs", std::move(hub)}, {kUser, "use crate::hub::T;\n"}});
    return {std::move(what), std::move(beside), kUser, 0, std::move(expected)};
}

// What an `#[cfg]` leaves out of a build hides nothing there: a rename wrote the one name, and
// passed over the other.
INSTANTIATE_TEST_SUITE_P(
    UnderACfg, RustTaken,
    testing::Values(
        of_the_hub("a `use`, and what a glob has",
                   "pub use crate::a::*;\n#[cfg(unix)]\npub use crate::a::low::T;\n",
                   "src/a.rs:T src/a.rs:low::T"),
        of_the_hub("an item, and what a glob has",
                   "pub use crate::a::*;\n#[cfg(unix)]\npub struct T;\n",
                   "src/a.rs:T src/hub.rs:T"),
        of_the_hub("a `use`, and what the glob of a crate may have",
                   "pub use std::a::*;\n#[cfg(unix)]\npub use crate::a::T;\n",
                   "src/a.rs:T outside"),
        of_the_hub("a `use`, and what a macro may write",
                   "include!(\"gen.rs\");\n#[cfg(unix)]\npub use crate::a::T;\n",
                   "src/a.rs:T untold"),
        of_the_hub("a glob, and what that of a crate may have",
                   "#[cfg(unix)]\npub use crate::a::*;\npub use std::a::*;\n",
                   "src/a.rs:T outside"),
        of_the_hub("a glob of a module that is a crate's in another build",
                   "pub mod low {\n    #[cfg(unix)]\n    pub use crate::a as m;\n"
                   "    #[cfg(not(unix))]\n    pub use std::a as m;\n}\npub use low::m::*;\n",
                   "src/a.rs:T outside"),
        of_the_hub("an item that a glob has, and what that of a crate may have",
                   "pub use crate::a::*;\npub use std::a::*;\n", "src/a.rs:T outside",
                   {{"src/a.rs", "#[cfg(unix)]\npub struct T;\n"}}),
        Asked{"a module on the way, and what a glob has",
              {{"src/hub.rs", "pub use crate::a::*;\n#[cfg(unix)]\npub mod low {\n"
                              "    pub struct T;\n}\n"},
               {kUser, "use crate::hub::low::T;\n"}},
              kUser,
              0,
              "src/a.rs:low::T src/hub.rs:low::T"},
        with_a_kit("a module, and the crate of its name",
                   {{kUser, "#[cfg(unix)]\nmod kit {\n    pub struct T;\n}\nuse kit::T;\n"}},
                   "kit/src/lib.rs:T src/user.rs:kit::T"),
        Asked{"a macro of the root, and one that is exported",
              {{"src/lib.rs", "mod a;\nmod hub;\nmod user;\n#[cfg(unix)]\n"
                              "pub(crate) use hub::T;\n"},
               {"src/a.rs", "#[macro_export]\nmacro_rules! T {\n    () => {};\n}\n"},
               {"src/hub.rs", "macro_rules! T {\n    () => {};\n}\npub(crate) use T;\n"},
               {kUser, "use crate::T;\n"}},
              kUser,
              0,
              "src/a.rs:T src/hub.rs:T"},
        Asked{"a `use` of the function, and the module's own",
              {{kUser, "mod a {\n    pub struct T;\n}\nfn one() {\n    #[cfg(unix)]\n"
                       "    use crate::a;\n    use a::T;\n}\n"}},
              kUser,
              1,
              "src/a.rs:T src/user.rs:a::T"}));

// A macro that is given an item may put an `#[cfg]` on it.
const std::string kGiven = "on! {\n    pub struct T;\n}\npub use std::a::*;\n";

INSTANTIATE_TEST_SUITE_P(
    GivenToAMacro, RustTaken,
    testing::Values(
        Asked{"that writes it for some builds",
              {{"src/a.rs",
                "macro_rules! on {\n    ($($i:item)*) => { $(#[cfg(unix)] $i)* };\n}\n" + kGiven},
               {kUser, "use crate::a::T;\n"}},
              kUser,
              0,
              "src/a.rs:T outside"},
        Asked{"that writes it as it is",
              {{"src/a.rs", "macro_rules! on {\n    ($($i:item)*) => { $($i)* };\n}\n" + kGiven},
               {kUser, "use crate::a::T;\n"}},
              kUser,
              0,
              kT}));

// `extern crate kit as dep;` at the root names `dep` in every module, and in a module there alone.
INSTANTIATE_TEST_SUITE_P(
    OfAnExternCrate, RustTaken,
    testing::Values(with_a_kit("by the name that the root gives it",
                               {{"src/lib.rs", "extern crate kit as dep;\npub mod user;\n"},
                                {kUser, "use dep::T;\n"}},
                               "kit/src/lib.rs:T"),
                    with_a_kit("by the name that a module gives it",
                               {{"src/lib.rs",
                                 "pub mod user;\nmod low {\n    extern crate kit as dep;\n}\n"},
                                {kUser, "use dep::T;\n"}},
                               " untold"),
                    Asked{"that is this one",
                          {{"src/lib.rs", "extern crate self as me;\npub mod a;\npub mod user;\n"},
                           {kUser, "use me::a::T;\n"}},
                          kUser,
                          0,
                          kT}));

// `#[path]` on a module in `mod a { }` starts at the folder of `a`, whatever file that is in.
const std::string kChosen = "pub mod a {\n    #[path = \"chosen.rs\"]\n    pub mod b;\n}\n";

INSTANTIATE_TEST_SUITE_P(OfAPathInAModule, RustTaken,
                         testing::Values(Asked{"of the root",
                                               {{"src/lib.rs", kChosen + "pub mod user;\n"},
                                                {"src/a/chosen.rs", "pub struct T;\n"},
                                                {"src/chosen.rs", "pub struct T;\n"},
                                                {kUser, "use crate::a::b::T;\n"}},
                                               kUser,
                                               0,
                                               "src/a/chosen.rs:T"},
                                         Asked{"of a file that is no mod.rs",
                                               {{"src/hub.rs", kChosen},
                                                {"src/hub/a/chosen.rs", "pub struct T;\n"},
                                                {"src/a/chosen.rs", "pub struct T;\n"},
                                                {kUser, "use crate::hub::a::b::T;\n"}},
                                               kUser,
                                               0,
                                               "src/hub/a/chosen.rs:T"}));

INSTANTIATE_TEST_SUITE_P(
    NotHere, RustTaken,
    testing::Values(
        Asked{"the standard library", {{kUser, "use std::a::T;\n"}}, kUser, 0, " outside"},
        Asked{"handed on from there",
              {{"src/hub.rs", "pub use std::a::T;\n"}, {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              " outside"},
        Asked{"by a glob",
              {{"src/hub.rs", "pub use std::a::*;\n"}, {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              " outside"},
        Asked{"a derive of a crate of the workspace",
              {{"Cargo.toml", kEdition2021 + "[dependencies]\nkit = { path = \"kit\" }\n"},
               {"kit/Cargo.toml", "[package]\nname = \"kit\"\nversion = \"0.1.0\"\n"
                                  "[lib]\nproc-macro = true\n"},
               {"kit/src/lib.rs", "#[proc_macro_derive(T)]\npub fn derive_t() {}\n"},
               {kUser, "use kit::T;\n"}},
              kUser,
              0,
              " outside"},
        Asked{"a crate that the manifest names",
              {{"Cargo.toml", kEdition2021 + "[dependencies]\nfar = \"1\"\n"},
               {kUser, "use far::T;\n"}},
              kUser,
              0,
              " outside"},
        Asked{"handed on from there, before what a glob has",
              {{"src/hub.rs", "pub use std::a::T;\npub use crate::a::*;\n"},
               {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              " outside"},
        Asked{"a name that is nobody's", {{kUser, "use far::T;\n"}}, kUser, 0, " untold"},
        Asked{"a crate that a workspace names which is not here",
              {{"Cargo.toml", kEdition2021 + "[dependencies]\nfar = { workspace = true }\n"},
               {kUser, "use far::T;\n"}},
              kUser,
              0,
              " untold"},
        Asked{"a module that a macro writes",
              {{kUser, "mods! { gen }\nuse gen::T;\n"}, {"src/user/gen.rs", "pub struct T;\n"}},
              kUser,
              0,
              " untold"},
        Asked{"by a glob, or by what a macro writes there",
              {{"src/hub.rs", "pub use std::a::*;\ninclude!(\"gen.rs\");\n"},
               {"src/gen.rs", "pub struct T;\n"},
               {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              " untold"},
        Asked{"by a glob, or by that of a module that is not here",
              {{"src/hub.rs", "pub use std::a::*;\nmod gen;\npub use gen::*;\n"},
               {kUser, "use crate::hub::T;\n"}},
              kUser,
              0,
              " untold"},
        Asked{"a module that nobody has", {{kUser, "use crate::gen::T;\n"}}, kUser, 0, " untold"},
        Asked{"what a module has not", {{kUser, "use crate::deep::T;\n"}}, kUser, 0, " untold"},
        Asked{"of a type in the function",
              {{kUser, "enum K { T }\nfn one() {\n    enum K { T }\n    use K::T;\n}\n"}},
              kUser,
              0,
              " untold"},
        Asked{"above a file that no `mod` declares",
              {{"src/lost.rs", "use super::a::T;\n"}},
              "src/lost.rs",
              0,
              " untold"}));

// `use crate::shop; use shop::open;` in a test: the second was taken for a crate nobody has.
INSTANTIATE_TEST_SUITE_P(
    InAFunction, RustTaken,
    testing::Values(
        Asked{"of a module that it imports",
              {{kUser, "fn one() {\n    use crate::a;\n    use a::T;\n}\n"}},
              kUser,
              1,
              kT},
        Asked{"of a type that it imports",
              {{"src/a.rs", "pub enum K {\n    T,\n}\n"},
               {kUser, "fn one() {\n    use K::T;\n    use crate::a::K;\n}\n"}},
              kUser,
              0,
              "src/a.rs:K::T"},
        Asked{"of what a block around imports",
              {{kUser,
                "fn one() {\n    use crate::a;\n    if true {\n        use a::T;\n    }\n}\n"}},
              kUser,
              1,
              kT},
        Asked{"of what a glob there has",
              {{"src/hub.rs", "pub use crate::a;\n"},
               {kUser, "fn one() {\n    use crate::hub::*;\n    use a::T;\n}\n"}},
              kUser,
              1,
              kT},
        Asked{"of its own, before the file's",
              {{kUser, "mod a {\n    pub struct T;\n}\nfn one() {\n    use crate::a;\n"
                       "    use a::T;\n}\n"}},
              kUser,
              1,
              kT},
        Asked{"of the file's, which another function has not",
              {{kUser, "mod a {\n    pub struct T;\n}\nfn two() {\n    use crate::a;\n}\n"
                       "fn one() {\n    use a::T;\n}\n"}},
              kUser,
              1,
              "src/user.rs:a::T"},
        Asked{"of a crate that it imports from",
              {{kUser, "fn one() {\n    use std::a;\n    use a::T;\n}\n"}},
              kUser,
              1,
              " outside"},
        Asked{"of a function called as the module it is in",
              {{"src/a.rs", "pub mod T;\n"},
               {"src/a/T.rs", "pub fn T() {}\n"},
               {kUser, "use crate::a::T;\nfn one() {\n    use T::T;\n}\n"}},
              kUser,
              1,
              "src/a.rs:T src/a/T.rs:T"}));

} // namespace
