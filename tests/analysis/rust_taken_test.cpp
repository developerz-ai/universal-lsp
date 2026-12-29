// What a `use` takes by a name, asked of the facts of some files alone (rust_taken): by the module
// a path leads to, from wherever it starts, and through each `use` on the way.
#include "analysis/resolve/rust_taken.hpp"
#include "project.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Sources = std::map<std::string, std::string>;

class Given final : public resolve::RustFiles {
public:
    explicit Given(const Sources& files) {
        std::vector<resolve::RustCrates::Source> sources;
        std::vector<resolve::RustCrates::Manifest> manifests;
        for (const auto& [path, text] : files) {
            const auto file = static_cast<resolve::FileId>(paths_.size());
            paths_.push_back(path);
            const bool rust = path.ends_with(".rs");
            facts_.push_back(test::extract("rust", rust ? text : ""));
            if (rust) {
                sources.push_back({file, path});
            } else {
                manifests.push_back({path, text});
            }
        }
        crates_ = std::make_unique<resolve::RustCrates>(sources, manifests);
    }

    const extract::FileFacts* facts(resolve::FileId file) override {
        return paths_[file].ends_with(".rs") ? &facts_[file] : nullptr;
    }

    std::string_view path(resolve::FileId file) override { return paths_[file]; }

    std::optional<resolve::FileId> file(std::string_view path) override {
        const auto found = std::ranges::find(paths_, path);
        return found == paths_.end()
                   ? std::nullopt
                   : std::optional(static_cast<resolve::FileId>(found - paths_.begin()));
    }

    const resolve::RustCrates& crates() override { return *crates_; }

    std::vector<resolve::SymRef> exported_macros(std::string_view name) override {
        std::vector<resolve::SymRef> out;
        for (std::uint32_t file = 0; file < facts_.size(); ++file) {
            const auto& f = facts_[file];
            for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
                if (f.defs.kind[d] == extract::DefKind::macro && f.str(f.defs.name[d]) == name &&
                    (f.defs.modifiers[d] & extract::modifier::exported) != 0) {
                    out.push_back({file, d});
                }
            }
        }
        return out;
    }

    /// `src/a.rs:T`, one after the other: what those are.
    std::string said(const resolve::RustTaken& taken) const {
        std::string out;
        for (const auto& ref : taken.defs) {
            const auto& f = facts_[ref.file];
            out += (out.empty() ? "" : " ") + paths_[ref.file] + ":" +
                   (ref.def == extract::kNone ? "*"
                                              : std::string(f.str(f.defs.qualified_name[ref.def])));
        }
        return out + (taken.outside ? " outside" : "") + (taken.untold ? " untold" : "");
    }

private:
    std::vector<std::string> paths_;
    std::vector<extract::FileFacts> facts_;
    std::unique_ptr<resolve::RustCrates> crates_;
};

struct Asked {
    std::string what;
    Sources files; // beside those of kFiles
    std::string file;
    std::uint32_t row; // of its `use`s
    std::string expected;

    friend void PrintTo(const Asked& c, std::ostream* out) { *out << c.what; }
};

const std::string kEdition2021 =
    "[package]\nname = \"k\"\nversion = \"0.1.0\"\nedition = \"2021\"\n";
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
    EXPECT_EQ(given.said(rust_taken(given, *file, GetParam().row, "T")), GetParam().expected);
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
    const auto taken = rust_bound(given, *file, asked.row, "T");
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
        Asked{"a crate of the workspace",
              {{"Cargo.toml", kEdition2021 + "[dependencies]\nkit = { path = \"kit\" }\n"},
               {"kit/Cargo.toml", "[package]\nname = \"kit\"\nversion = \"0.1.0\"\n"},
               {"kit/src/lib.rs", "pub struct T;\n"},
               {kUser, "use kit::T;\n"}},
              kUser,
              0,
              "kit/src/lib.rs:T"},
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

TEST(RustTakenAtAPlace, IsOfThatNameAlone) {
    const std::string tree = "{crate::a::T, crate::low::T as Other, crate::a::Own as T}";
    Given given({{"Cargo.toml", kEdition2021},
                 {"src/lib.rs", "pub mod a;\npub mod low;\npub mod user;\n"},
                 {"src/a.rs", "pub struct T;\npub struct Own;\n"},
                 {"src/low.rs", "pub struct T;\n"},
                 {"src/user.rs", "use " + tree + ";\n"}});
    const auto at = [&](std::string_view before) {
        const auto place = static_cast<std::uint32_t>(tree.find(before) + before.size());
        return given.said(rust_taken(given, *given.file("src/user.rs"), 0, "T", place));
    };
    EXPECT_EQ(at("crate::a::"), "src/a.rs:T");
    EXPECT_EQ(at("crate::low::"), "src/low.rs:T");
    EXPECT_EQ(at("Own as "), "src/a.rs:Own");
}

// In 2015 the path of a `use` starts at the root of the crate, wherever it is written.
TEST(RustTakenOf2015, StartsAtTheRoot) {
    Given given({{"Cargo.toml", "[package]\nname = \"k\"\nversion = \"0.1.0\"\n"},
                 {"src/lib.rs", "pub mod a;\npub mod user;\n"},
                 {"src/a.rs", "pub struct T;\n"},
                 {"src/user.rs", "use a::T;\npub mod a {\n    pub struct T;\n}\n"}});
    EXPECT_EQ(given.said(rust_taken(given, *given.file("src/user.rs"), 0, "T")), "src/a.rs:T");
}

} // namespace
