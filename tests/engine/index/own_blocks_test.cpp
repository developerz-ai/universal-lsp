// `impl Till {}`, `extension Till {}`: a block that adds to a type writes its name, where a rename
// has to write it too, and is no user of it. A type that has nothing else is not used.
#include "engine/index/architecture.hpp"
#include "engine/index/reference_sites.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using Names = std::vector<std::string>;

struct Blocks {
    std::string test;
    std::map<std::string, std::string> files;
    /// The references of `Till`, `path:line`.
    Names heads;
};

std::ostream& operator<<(std::ostream& out, const Blocks& c) {
    return out << c.test;
}

class OwnBlocksFixture : public IndexFixture {
protected:
    /// `files`, of which the Rust ones are modules of a crate: what stands in its src/lib.rs itself
    /// is on no list of what is unused, as another crate may have it (`entrypoints.files`).
    void load(const std::map<std::string, std::string>& files) {
        fs::remove_all(repo());
        spit(repo() / "src/lib.rs", "mod desk;\nmod far;\n");
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        index_ = open();
        snap_ = index_->settle().snapshot;
        const auto rows = indexer::resolve_symbol(*snap_, "Till");
        ASSERT_EQ(rows.size(), 1U);
        till_ = snap_->row_node(rows.front());
    }

    Names references() const {
        Names out;
        for (const auto& site : indexer::reference_sites(*snap_, till_)) {
            if (site.certain && !site.import) {
                out.push_back(snap_->files()[site.file]->path + ":" +
                              std::to_string(site.line + 1));
            }
        }
        return out;
    }

    bool unreferenced() const {
        const auto rows = indexer::unreferenced(*snap_, snap_->languages(), {true, {}});
        return std::ranges::any_of(rows,
                                   [&](indexer::Row row) { return snap_->row_node(row) == till_; });
    }

    Names dependents() const {
        Names out;
        for (const auto& item : indexer::impact(*snap_, {till_}, 5, false).items) {
            const auto v = indexer::view(*snap_, item.node);
            out.push_back(v.name.empty() ? v.path : v.name);
        }
        std::ranges::sort(out);
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
    std::uint32_t till_ = 0;
};

class OwnBlocks : public OwnBlocksFixture, public testing::WithParamInterface<Blocks> {};

TEST_P(OwnBlocks, AreReferencesAndNoUsers) {
    load(GetParam().files);
    EXPECT_EQ(references(), GetParam().heads);
    EXPECT_TRUE(unreferenced());
    EXPECT_EQ(dependents(), Names{});
}

INSTANTIATE_TEST_SUITE_P(
    Each, OwnBlocks,
    testing::Values(
        Blocks{"Rust",
               {{"src/desk.rs", "struct Till;\nimpl Till {\n    fn open(&self) {}\n}\n"
                                "impl Drop for Till {\n    fn drop(&mut self) {}\n}\n"}},
               {"src/desk.rs:2", "src/desk.rs:5"}},
        Blocks{"RustGeneric",
               {{"src/desk.rs", "struct Till<T>(T);\nimpl<T> Till<T> {\n    fn open(&self) {}\n}\n"
                                "impl<'a, T> IntoIterator for &'a Till<T> {}\n"}},
               {"src/desk.rs:2", "src/desk.rs:5"}},
        Blocks{"RustBehindTwoReferences",
               {{"src/desk.rs", "struct Till;\nimpl Shop for &&Till {}\n"
                                "impl<'a> Shop for &'a &'a mut Till {}\n"}},
               {"src/desk.rs:2", "src/desk.rs:3"}},
        Blocks{"RustInAModule",
               {{"src/desk.rs", "mod low {\n    struct Till;\n    impl Till {}\n}\n"}},
               {"src/desk.rs:3"}},
        Blocks{"Swift",
               {{"Till.swift", "class Till {}\nprotocol Shop {}\nextension Till {\n"
                               "  func open() {}\n}\nextension Till: Shop {}\n"}},
               {"Till.swift:3", "Till.swift:6"}}),
    [](const auto& made) { return made.param.test; });

// A module of Elixir is on no list of what is unused, whatever it has.
TEST_F(OwnBlocksFixture, AreThoseOfElixirToo) {
    load({{"till.ex", "defmodule Till do\n  defstruct [:sum]\nend\n\n"
                      "defimpl Shop, for: Till do\n  def open(x), do: x\nend\n"}});
    EXPECT_EQ(references(), Names{"till.ex:5"});
    EXPECT_EQ(dependents(), Names{});
}

// The head of one block says nothing of what else stands beside it.
TEST_F(OwnBlocksFixture, AUserBesideThemIsOne) {
    load({{"src/desk.rs", "struct Till;\nimpl Till {}\nimpl From<Till> for u8 {}\n"}});
    EXPECT_EQ(references(), (Names{"src/desk.rs:2", "src/desk.rs:3"}));
    EXPECT_FALSE(unreferenced());
    EXPECT_EQ(dependents(), Names{"src/desk.rs"});
    load({{"src/desk.rs", "struct Till;\nimpl Till {}\nuse crate::desk::Till as Low;\nimpl "
                          "From<Low> for u8 {}\n"}});
    EXPECT_FALSE(unreferenced()) << "by another name";
}

// In another file the block breaks with the type: that file is told, and still nothing uses it.
TEST_F(OwnBlocksFixture, OneInAnotherFileChangesWithTheType) {
    load({{"src/desk.rs", "pub struct Till;\n"},
          {"src/far.rs", "use crate::desk::Till;\nimpl Till {\n    fn open(&self) {}\n}\n"}});
    EXPECT_EQ(references(), Names{"src/far.rs:2"});
    EXPECT_TRUE(unreferenced());
    EXPECT_EQ(dependents(), Names{"src/far.rs"});
}

// Who takes something else from the file of a type does not use the type.
TEST_F(OwnBlocksFixture, LeadToNothingThatIsBesideTheType) {
    load({{"src/lib.rs",
           "pub mod desk;\npub struct Till;\nimpl Till {\n    pub fn open(&self) {}\n}\n"
           "impl Default for Till {}\npub fn size() -> u32 {\n    1\n}\n"},
          {"src/desk.rs", "use crate::size;\npub fn twice() -> u32 {\n    size() * 2\n}\n"}});
    EXPECT_EQ(references(), (Names{"src/lib.rs:3", "src/lib.rs:6"}));
    EXPECT_EQ(dependents(), Names{});
}

} // namespace
} // namespace ulsp::test
