// A type's own method comes before a trait's of the same name, as rustc has it: where both
// take the value the same way, and the caller may name it. Else either may be meant.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges_of(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

/// Whose `Store::load` `run` calls: the type's own, in src/lib.rs, or the trait's, in src/io.rs.
std::string answer(const std::string& own, const std::string& traits, const std::string& call) {
    const auto edges =
        edges_of({{"src/lib.rs", "pub mod io;\nuse io::Load;\npub struct Store;\nimpl Store { " +
                                     own + " }\npub fn run(x: Store) { " + call + "; }\n"},
                  {"src/io.rs", "use crate::Store;\npub trait Load { fn load" + traits +
                                    "; }\nimpl Load for Store { fn load" + traits + " {} }\n"}});
    const std::string head = "src/lib.rs:run -calls";
    const std::string mine = "-> src/lib.rs:Store::load\n";
    const std::string its = "-> src/io.rs:Store::load\n";
    const auto has = [&](const std::string& line) { return edges.find(line) != std::string::npos; };
    const bool sure = has(head + "[resolved]" + mine);
    if (sure != has(head + "[resolved]" + its)) {
        return sure ? "own" : "trait";
    }
    const std::string maybe = head + "_candidate[heuristic of 2]";
    return has(maybe + mine) && has(maybe + its) ? "either" : edges;
}

TEST(RustInherent, TheTypesOwnIsTheOneCalled) {
    EXPECT_EQ(answer("pub fn load(&self) {}", "(&self)", "x.load()"), "own");
    EXPECT_EQ(answer("pub fn load(&mut self) {}", "(&mut self)", "x.load()"), "own");
    EXPECT_EQ(answer("pub fn load(self) {}", "(self)", "x.load()"), "own");
}

TEST(RustInherent, APathNamesTheTypesOwnWhateverItTakes) {
    EXPECT_EQ(answer("pub fn load(&self) {}", "(&self)", "Store::load(&x)"), "own");
    EXPECT_EQ(answer("pub fn load(&self) {}", "(self)", "Store::load(&x)"), "own");
    EXPECT_EQ(answer("pub fn load(n: u8) {}", "(&self)", "Store::load(1)"), "own");
}

// `<Store as Load>::load(x)` is what `Load::load(x)` is, whatever `load` the type has itself.
TEST(RustInherent, APathThroughATraitNamesTheTraits) {
    const auto called = [](const std::string& trait, const std::string& body) {
        const auto edges = edges_of({{"src/lib.rs", "pub mod io;\nuse io::Load;\n"
                                                    "pub struct Store<T>(T);\nimpl<T> Store<T> {\n"
                                                    "  pub fn load(&self) { " +
                                                        body + "; }\n}\n"},
                                     {"src/io.rs", trait}});
        const auto has = [&](const std::string& line) {
            return edges.find("src/lib.rs:Store::load -calls" + line) != std::string::npos;
        };
        const bool own = has("[resolved]-> src/lib.rs:Store::load\n");
        const bool its = has("[resolved]-> src/io.rs:Load::load\n");
        return own == its ? edges : own ? std::string("own") : std::string("trait");
    };
    const std::string plain = "pub trait Load { fn load(&self) {} }\n";
    EXPECT_EQ(called(plain, "Load::load(self)"), "trait");
    EXPECT_EQ(called(plain, "<Self as Load>::load(self)"), "trait");
    EXPECT_EQ(called(plain, "<Store<T> as Load>::load(self)"), "trait");
    EXPECT_EQ(called(plain, "<Self as crate::io::Load>::load(self)"), "trait");
    EXPECT_EQ(called(plain, "<T as Load>::load(&self.0)"), "trait");
    EXPECT_EQ(called("pub trait Load<U> { fn load(&self) {} }\n", "<Self as Load<u8>>::load(self)"),
              "trait");
    EXPECT_EQ(called(plain, "Self::load(self)"), "own");
    EXPECT_EQ(called(plain, "<Self>::load(self)"), "own");
}

TEST(RustInherent, APathThroughALibrarysTraitNamesNoneHere) {
    const auto edges = edges_of({{"src/lib.rs", "use std::fmt;\npub struct Store;\nimpl Store {\n"
                                                "  pub fn default() -> Store { <Self as "
                                                "Default>::default() }\n"
                                                "  pub fn fmt(&self, f: &mut fmt::Formatter) { "
                                                "<Self as fmt::Display>::fmt(self, f); }\n}\n"}});
    EXPECT_EQ(edges.find("-calls"), std::string::npos) << edges;
}

// `x.load()` tries what takes `x` before what takes `&x`.
TEST(RustInherent, ATraitsThatTakesTheValueOtherwiseMayComeFirst) {
    EXPECT_EQ(answer("pub fn load(&self) {}", "(self)", "x.load()"), "either");
    EXPECT_EQ(answer("pub fn load(self) {}", "(&self)", "x.load()"), "either");
    EXPECT_EQ(answer("pub fn load(self: Box<Self>) {}", "(&self)", "x.load()"), "either");
}

TEST(RustInherent, OneForSomeBuildsOrValuesMayNotBeThere) {
    EXPECT_EQ(answer("#[cfg(unix)] pub fn load(&self) {}", "(&self)", "x.load()"), "either");
    const auto edges =
        edges_of({{"src/lib.rs", "pub struct Store<T>(T);\npub trait Load { fn load(&self); }\n"
                                 "impl Store<u8> { pub fn load(&self) {} }\n"
                                 "impl<T> Load for Store<T> { fn load(&self) {} }\n"
                                 "pub fn run(x: Store<u16>) { x.load(); }\n"}});
    EXPECT_EQ(edges.find("run -calls[resolved]"), std::string::npos) << edges;
}

// A private one is passed over where it cannot be named.
TEST(RustInherent, APrivateOneIsItsModulesAlone) {
    EXPECT_EQ(answer("fn load(&self) {}", "(&self)", "x.load()"), "own");
    const auto from = [](const std::string& visibility) {
        return edges_of({{"src/lib.rs", "pub mod store;\npub mod user;\n"},
                         {"src/store.rs", "pub struct Store;\npub trait Load { fn load(&self); }\n"
                                          "impl Store { " +
                                              visibility +
                                              "fn load(&self) {} }\n"
                                              "impl Load for Store { fn load(&self) {} }\n"},
                         {"src/user.rs", "use crate::store::{Load, Store};\n"
                                         "pub fn run(x: Store) { x.load(); }\n"}});
    };
    const std::string own = "src/user.rs:run -calls[resolved]-> src/store.rs:Store::load\n";
    EXPECT_EQ(from("").find("run -calls[resolved]"), std::string::npos) << from("");
    EXPECT_NE(from("pub ").find(own), std::string::npos) << from("pub ");
    EXPECT_NE(from("pub(crate) ").find(own), std::string::npos) << from("pub(crate) ");
}

// The `impl` of the trait can be in a file of its own; a save there reaches the caller.
TEST(RustInherent, ASaveOfTheTraitsReachesTheCaller) {
    Files files{{"src/lib.rs", "pub mod io;\npub struct Store;\n"
                               "impl Store { pub fn load(&self) {} }\n"
                               "pub fn run(x: Store) { x.load(); }\n"},
                {"src/io.rs", "use crate::Store;\npub trait Load { fn load(&self); }\n"
                              "impl Load for Store { fn load(&self) {} }\n"}};
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    files["src/io.rs"] = "use crate::Store;\npub trait Load { fn load(self); }\n"
                         "impl Load for Store { fn load(self) {} }\n";
    const std::string certain = "src/lib.rs:run -calls[resolved]-> src/lib.rs:Store::load\n";
    EXPECT_NE(test::reference_edges(g).find(certain), std::string::npos)
        << test::reference_edges(g);
    test::feed(g, "src/io.rs", files["src/io.rs"]);
    g.settle();
    EXPECT_EQ(test::reference_edges(g), edges_of(files));
    EXPECT_EQ(test::reference_edges(g).find(certain), std::string::npos)
        << test::reference_edges(g);
}

} // namespace
