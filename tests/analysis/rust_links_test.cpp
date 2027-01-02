// What RustLinks says of one name in a statement, of a name given anew, and to who asks after
// others did.
#include "rust_files.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::Given;
using test::kEdition2021;
using test::Sources;

TEST(RustTakenAtAPlace, IsOfThatNameAlone) {
    const std::string tree =
        "{crate::a::T as First, crate::low::T as Other, crate::a::Own as T, crate::low::T as T}";
    Given given({{"Cargo.toml", kEdition2021},
                 {"src/lib.rs", "pub mod a;\npub mod low;\npub mod user;\n"},
                 {"src/a.rs", "pub struct T;\npub struct Own {}\n"},
                 {"src/low.rs", "pub fn T() {}\n"},
                 {"src/user.rs", "use " + tree + ";\n"}});
    const auto at = [&](std::string_view before) {
        const auto place = static_cast<std::uint32_t>(tree.find(before) + before.size());
        return given.said(
            resolve::RustLinks(given).taken(*given.file("src/user.rs"), 0, "T", place));
    };
    EXPECT_EQ(at("crate::a::"), "src/a.rs:T");
    EXPECT_EQ(at("crate::low::"), "src/low.rs:T");
    // `T` is a type by the one `as`, and a function by the other.
    EXPECT_EQ(at("Own as "), "src/a.rs:Own");
    EXPECT_EQ(at("Own as T, crate::low::T as "), "src/low.rs:T");
}

// `#[path = "far"] mod a { mod b; }` is in far/b.rs, and a/b.rs was taken for it. Each layout here
// was built with rustc.
TEST(RustTakenOfAFolder, IsOfTheOneThatAPathNames) {
    const std::string moved = "#[path = \"far\"]\npub mod a {\n    pub mod b;\n}\n";
    const std::string t = "pub struct T;\n";
    const auto said = [&](Sources files, const std::string& path) {
        files.insert({{"Cargo.toml", kEdition2021}, {"src/user.rs", "use " + path + "::T;\n"}});
        files["src/lib.rs"] += "pub mod user;\n";
        Given given(files);
        return given.said(resolve::RustLinks(given).taken(*given.file("src/user.rs"), 0, "T"));
    };
    EXPECT_EQ(said({{"src/lib.rs", moved}, {"src/far/b.rs", t}, {"src/a/b.rs", t}}, "crate::a::b"),
              "src/far/b.rs:T");
    EXPECT_EQ(said({{"src/lib.rs", "pub mod low;\n"}, {"src/low.rs", moved}, {"src/far/b.rs", t}},
                   "crate::low::a::b"),
              "src/far/b.rs:T");
    EXPECT_EQ(said({{"src/lib.rs", "pub mod low;\n"},
                    {"src/low.rs", "pub mod m {\n" + moved + "}\n"},
                    {"src/low/m/far/b.rs", t}},
                   "crate::low::m::a::b"),
              "src/low/m/far/b.rs:T");
}

// The modules of a file that a `#[path]` names lie beside it, as those of a mod.rs do; a plain
// `mod` that names it too has them in its folder. Built with rustc, each.
TEST(RustTakenOfAFolder, IsThatOfTheFileThatAPathNames) {
    const auto said = [](Sources files, const std::string& path) {
        files.insert({{"Cargo.toml", kEdition2021}, {"src/user.rs", "use " + path + "::T;\n"}});
        files["src/lib.rs"] += "pub mod user;\n";
        Given given(files);
        return given.said(resolve::RustLinks(given).taken(*given.file("src/user.rs"), 0, "T"));
    };
    const std::string t = "pub struct T;\n";
    const std::string child = "pub mod child;\n";
    EXPECT_EQ(said({{"src/lib.rs", "#[path = \"actual.rs\"]\npub mod x;\n"},
                    {"src/actual.rs", child},
                    {"src/child.rs", t}},
                   "crate::x::child"),
              "src/child.rs:T");
    EXPECT_EQ(said({{"src/lib.rs", "#[path = \"low/actual.rs\"]\npub mod x;\n"},
                    {"src/low/actual.rs", child},
                    {"src/low/child.rs", t}},
                   "crate::x::child"),
              "src/low/child.rs:T");
    EXPECT_EQ(said({{"src/lib.rs", "#[path = \"actual.rs\"]\npub mod x;\npub mod actual;\n"},
                    {"src/actual.rs", child},
                    {"src/actual/child.rs", t},
                    {"src/child.rs", t}},
                   "crate::x::child"),
              "src/actual/child.rs:T src/child.rs:T");
    // Of a file that no `#[path]` names they lie in its folder alone.
    EXPECT_EQ(said({{"src/lib.rs", "pub mod actual;\n"},
                    {"src/actual.rs", child},
                    {"src/actual/child.rs", t},
                    {"src/child.rs", t}},
                   "crate::actual::child"),
              "src/actual/child.rs:T");
}

// `mod r#type;` is type.rs, and what lies in `mod r#in { }` is in the folder in.
TEST(RustTakenOfAFolder, IsCalledAsTheModuleWithoutItsEscape) {
    const auto said = [](const std::string& lib, const std::string& file, const std::string& path) {
        Given given({{"Cargo.toml", kEdition2021},
                     {"src/lib.rs", lib + "pub mod user;\n"},
                     {file, "pub struct T;\n"},
                     {"src/user.rs", "use " + path + "::T;\n"}});
        return given.said(resolve::RustLinks(given).taken(*given.file("src/user.rs"), 0, "T"));
    };
    EXPECT_EQ(said("pub mod r#type;\n", "src/type.rs", "crate::r#type"), "src/type.rs:T");
    EXPECT_EQ(said("pub mod r#type;\n", "src/type/mod.rs", "crate::r#type"), "src/type/mod.rs:T");
    EXPECT_EQ(
        said("pub mod r#in {\n    pub mod r#move;\n}\n", "src/in/move.rs", "crate::r#in::r#move"),
        "src/in/move.rs:T");
}

// The file that a `#[path]` in `mod a { }` names is a module of that: its `super` is `a`.
TEST(RustTakenOfAFolder, IsWhatIsAroundTheModuleThatNamesTheFile) {
    Given given({{"Cargo.toml", kEdition2021},
                 {"src/lib.rs", "pub mod a {\n    pub struct T;\n    #[path = \"chosen.rs\"]\n"
                                "    pub mod b;\n}\npub struct T;\n"},
                 {"src/a/chosen.rs", "use super::T;\n"}});
    EXPECT_EQ(given.said(resolve::RustLinks(given).taken(*given.file("src/a/chosen.rs"), 0, "T")),
              "src/lib.rs:a::T");
}

// In 2015 the path of a `use` starts at the root of the crate, wherever it is written.
TEST(RustTakenOf2015, StartsAtTheRoot) {
    Given given({{"Cargo.toml", "[package]\nname = \"k\"\nversion = \"0.1.0\"\n"},
                 {"src/lib.rs", "pub mod a;\npub mod user;\n"},
                 {"src/a.rs", "pub struct T;\n"},
                 {"src/user.rs", "use a::T;\npub mod a {\n    pub struct T;\n}\n"}});
    EXPECT_EQ(given.said(resolve::RustLinks(given).taken(*given.file("src/user.rs"), 0, "T")),
              "src/a.rs:T");
}

// `pub use a::T as Low;` and `pub use low::Low as T;`: that is `T` again, and no longer the name
// that the type has. By another way it may have it still.
TEST(RustTakenByAnotherName, IsToldWhateverALaterOneCallsIt) {
    Given given({{"Cargo.toml", kEdition2021},
                 {"src/lib.rs", "pub mod a;\npub mod low;\npub mod hub;\npub mod two;\n"
                                "pub mod user;\n"},
                 {"src/a.rs", "pub struct T;\n"},
                 {"src/low.rs", "pub use crate::a::T as Low;\n"},
                 {"src/hub.rs", "pub use crate::low::Low as T;\n"},
                 {"src/two.rs", "pub use crate::hub::*;\npub use crate::a::*;\n"},
                 {"src/user.rs", "use crate::a::T;\nuse crate::hub::T;\nuse crate::two::T;\n"
                                 "use crate::low::Low as T;\nuse crate::a::T as Low;\n"
                                 "pub fn one() {\n    crate::hub::T;\n    crate::a::T;\n}\n"}});
    resolve::RustLinks links(given);
    const auto user = *given.file("src/user.rs");
    const auto renamed = [&](std::uint32_t row) {
        const auto taken = links.taken(user, row, "T");
        EXPECT_EQ(given.said(taken), "src/a.rs:T") << row;
        return given.said(taken.renamed);
    };
    EXPECT_EQ(renamed(0), "");
    EXPECT_EQ(renamed(1), "src/a.rs:T");
    EXPECT_EQ(renamed(2), "");
    EXPECT_EQ(renamed(3), "src/a.rs:T");
    EXPECT_EQ(renamed(4), "") << "the name on the way is the type's";
    const auto in_code = [&](std::string_view path) {
        const auto at = static_cast<std::uint32_t>(given.facts(user)->defs.range[0].bytes.begin);
        const auto reached = links.reached(user, extract::kNone, at + 20, path);
        EXPECT_EQ(given.said(reached), "src/a.rs:T") << path;
        return given.said(reached.renamed);
    };
    EXPECT_EQ(in_code("crate::hub::T"), "src/a.rs:T");
    EXPECT_EQ(in_code("crate::a::T"), "");
}

// Files that hand on each other: whoever is asked first is asked in the middle of a circle, and
// what came of that was kept for the next.
TEST(RustLinks, SayTheSameWhoeverAskedBefore) {
    const std::vector<std::string> modules{"a", "b", "c", "d"};
    Sources files{{"Cargo.toml", kEdition2021}, {"src/lib.rs", "pub mod user;\n"}};
    std::string user;
    for (std::size_t i = 0; i < modules.size(); ++i) {
        files["src/lib.rs"] += "pub mod " + modules[i] + ";\n";
        files["src/" + modules[i] + ".rs"] =
            "pub use crate::" + modules[(i + 1) % modules.size()] +
            "::*;\npub use crate::" + modules[(i + 2) % modules.size()] + "::*;\npub struct T" +
            modules[i] + ";\n";
        for (const auto& of : modules) {
            user += "use crate::" + modules[i] + "::T" + of + ";\n";
        }
    }
    files["src/user.rs"] = user;
    Given given(files);
    const auto file = *given.file("src/user.rs");
    const auto rows = static_cast<std::uint32_t>(modules.size() * modules.size());
    const auto ask = [&](resolve::RustLinks& links, std::uint32_t row) {
        return given.said(links.taken(file, row, "T" + modules[row % modules.size()]));
    };
    resolve::RustLinks forward(given);
    resolve::RustLinks backward(given);
    for (std::uint32_t row = 0; row < rows; ++row) {
        const auto& of = modules[row % modules.size()];
        EXPECT_EQ(ask(forward, row), "src/" + of + ".rs:T" + of) << row;
        const auto last = rows - 1 - row;
        const auto& other = modules[last % modules.size()];
        EXPECT_EQ(ask(backward, last), "src/" + other + ".rs:T" + other) << last;
    }
    const auto kept = forward.kept();
    (void)ask(forward, 0);
    EXPECT_EQ(forward.kept(), kept) << "asked again, it was looked for again";
}

// Which was taken for one that has no such dependency, and the crate for one of a registry.
TEST(RustLinks, KnowNoCrateByAManifestThatDoesNotRead) {
    const std::string broken = "[package\nname = \"kit\"\n";
    const Sources files{{"Cargo.toml", kEdition2021 + "[dependencies]\nkit = { path = \"kit\" }\n"},
                        {"src/lib.rs", "use kit::T;\n"},
                        {"kit/Cargo.toml", "[package]\nname = \"kit\"\nversion = \"0.1.0\"\n"},
                        {"kit/src/lib.rs", "pub struct T;\n"}};
    const auto said = [](const Sources& those) {
        Given given(those);
        return given.said(resolve::RustLinks(given).taken(*given.file("src/lib.rs"), 0, "T"));
    };
    EXPECT_EQ(said(files), "kit/src/lib.rs:T");
    for (const std::string manifest : {"Cargo.toml", "kit/Cargo.toml"}) {
        auto those = files;
        those[manifest] = broken;
        EXPECT_EQ(said(those), " untold") << manifest;
        those.erase(manifest);
        EXPECT_EQ(said(those), " untold") << manifest << " is not there";
    }
}

} // namespace
