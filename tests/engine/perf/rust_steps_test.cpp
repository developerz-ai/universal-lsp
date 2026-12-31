// What a `use` of Rust leads to is read once for all who import it, counted in steps (steps.hpp).
// Each file that asked went through the root of the crate, or a hub, again: 2,500 modules that
// import a type of lib.rs took a rename 8 s, and 600 importers of a hub of 600 globs all of its
// time.
#include "../../analysis/held_clock.hpp"
#include "../index/index_fixture.hpp"
#include "engine/index/name_uses.hpp"
#include "index/file_refs.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class RustSteps : public IndexFixture {
protected:
    /// Steps are counted, and counting is slow: a file must not run out of time for that.
    analysis::test::HeldClock held_;

    /// A crate with this in its root, and another type called `Till`.
    void begin(const std::string& root) {
        fs::remove_all(repo());
        spit(repo() / "Cargo.toml",
             "[package]\nname = \"k\"\nversion = \"0.1.0\"\nedition = \"2021\"\n");
        spit(repo() / "src/lib.rs", "pub mod other;\n" + root);
        spit(repo() / "src/other.rs", "pub struct Till;\n");
    }

    /// The steps of what a rename asks of the `Till` of `path`: `importers` files take it, one
    /// statement and one use in each.
    std::uint64_t steps_of_a_rename(const std::string& path, int importers) {
        clock_.pass(std::chrono::hours{1});
        const auto index = open(options(scratch_.path() / ("cache" + std::to_string(importers))));
        const auto snap = index->settle().snapshot;
        const auto rows = indexer::resolve_symbol(*snap, path + ":Till");
        EXPECT_EQ(rows.size(), 1U);
        if (rows.empty()) {
            return 0;
        }
        const auto node = snap->row_node(rows.front());
        const indexer::NameScan scan{.root = repo()};
        std::vector<indexer::ReferenceSite> sites;
        indexer::NameUses uses;
        const auto taken = steps_of([&] {
            sites = indexer::settled_sites(*snap, node, scan);
            uses = indexer::unexplained_uses(*snap, node, scan);
        });
        EXPECT_TRUE(uses.complete);
        EXPECT_TRUE(uses.unexplained.empty());
        EXPECT_TRUE(std::ranges::all_of(sites, &indexer::ReferenceSite::certain));
        const auto told = sites.size() + uses.taken.size();
        EXPECT_GE(told, static_cast<std::size_t>(importers) * 2);
        return taken;
    }
};

const std::string kImporter = "pub fn one(till: Till) {}\n";

TEST_F(RustSteps, TheRootOfACrateIsReadOnceForAllOfItsModules) {
    const auto cost = [&](int modules) {
        std::string root = "pub struct Till;\n";
        for (int i = 0; i < modules; ++i) {
            root += "pub mod m" + std::to_string(i) + ";\n";
        }
        begin(root);
        for (int i = 0; i < modules; ++i) {
            spit(repo() / "src" / ("m" + std::to_string(i) + ".rs"),
                 "use crate::Till;\n" + kImporter);
        }
        return steps_of_a_rename("src/lib.rs", modules);
    };
    EXPECT_LE(growth(cost, 100), linear);
}

TEST_F(RustSteps, AHubOfGlobsIsReadOnceForAllWhoImportFromIt) {
    const auto cost = [&](int modules) {
        std::string root = "pub mod hub;\n";
        std::string hub;
        for (int i = 0; i < modules; ++i) {
            const auto n = std::to_string(i);
            root += "pub mod m" + n + ";\npub mod u" + n + ";\n";
            hub += "pub use crate::m" + n + "::*;\n";
        }
        begin(root);
        spit(repo() / "src/hub.rs", hub);
        for (int i = 0; i < modules; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / "src" / ("m" + n + ".rs"),
                 i + 1 == modules ? "pub struct Till;\n" : "pub fn f" + n + "() {}\n");
            spit(repo() / "src" / ("u" + n + ".rs"), "use crate::hub::Till;\n" + kImporter);
        }
        return steps_of_a_rename("src/m" + std::to_string(modules - 1) + ".rs", modules);
    };
    EXPECT_LE(growth(cost, 25), linear);
}

// `impact` asks one function of a file how it names a type, and only the names of that function
// matter: those of the others are each looked for in every module that the file takes whole.
TEST_F(RustSteps, OneFunctionIsAskedWithoutTheNamesOfTheOthers) {
    const auto cost = [&](int modules) {
        std::string root = "pub struct Till;\npub fn user(till: Till) {}\n";
        for (int i = 0; i < modules; ++i) {
            const auto n = std::to_string(i);
            root += "pub mod m" + n + ";\npub use m" + n + "::*;\n";
            root += "fn f" + n + "() { name" + n + "(); }\n";
        }
        begin(root);
        for (int i = 0; i < modules; ++i) {
            const auto n = std::to_string(i);
            spit(repo() / ("src/m" + n + ".rs"), "pub fn name" + n + "() {}\n");
        }
        clock_.pass(std::chrono::hours{1});
        const auto index = open(options(scratch_.path() / ("cache" + std::to_string(modules))));
        const auto snap = index->settle().snapshot;
        const auto type = indexer::resolve_symbol(*snap, "src/lib.rs:Till");
        const auto user = indexer::resolve_symbol(*snap, "src/lib.rs:user");
        EXPECT_EQ(type.size() + user.size(), 2U);
        if (type.empty() || user.empty()) {
            return std::uint64_t{0};
        }
        const auto ask = [&] {
            indexer::FileRefs read(*snap);
            return read.of_symbol(snap->row_file(type.front()), snap->row_def(user.front()),
                                  type.front());
        };
        (void)ask(); // the facts that are packed are opened
        std::vector<std::uint32_t> uses;
        const auto taken = steps_of([&] { uses = ask(); });
        EXPECT_EQ(uses.size(), 1U);
        return taken;
    };
    EXPECT_LE(growth(cost, 60), linear);
}

} // namespace
} // namespace ulsp::test
