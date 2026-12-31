// Which definitions the changed lines of a file are.
#include "engine/index/affected.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/trace.hpp"
#include "engine/render/gone.hpp"
#include "engine/rpc/json.hpp"
#include "index/affected_walk.hpp"
#include "index/innermost_rows.hpp"
#include "index/program_starts.hpp"
#include "index/test_files.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <set>
#include <vector>

namespace ulsp::test {
namespace {

class ChangedSeeds : public IndexFixture {
protected:
    void SetUp() override {
        fs::remove_all(repo());
        spit(repo() / "app/pool.py", "LIMIT = 4\n" // 1
                                     "\n"
                                     "\n"
                                     "class Pool:\n" // 4
                                     "    size = 1\n"
                                     "\n"
                                     "    def grow(self):\n" // 7
                                     "        return 1\n"
                                     "\n"
                                     "    def shrink(self):\n" // 10
                                     "        return 2\n"
                                     "\n"
                                     "\n"
                                     "print(LIMIT)\n"); // 14
        spit(repo() / "tests/test_pool.py",
             "import app.pool\n\n\ndef test_limit(plugin):\n    assert plugin.LIMIT\n");
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::vector<std::string> names(const std::vector<std::uint32_t>& nodes) const {
        std::vector<std::string> out;
        for (const auto node : nodes) {
            const auto v = indexer::view(*snap_, node);
            out.push_back(v.name.empty() ? v.path : v.name);
        }
        std::ranges::sort(out);
        return out;
    }

    std::vector<std::string> changed(std::uint32_t first, std::uint32_t last) const {
        std::vector<std::string> unknown;
        return names(
            indexer::seeds_for_changes(*snap_, {{"app/pool.py", {{first, last}}}}, unknown));
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

using Names = std::vector<std::string>;

TEST_F(ChangedSeeds, ALineIsTheInnermostDefinitionAroundIt) {
    EXPECT_EQ(changed(1, 1), Names{"LIMIT"});
    EXPECT_EQ(changed(8, 8), Names{"Pool.grow"});
    EXPECT_EQ(changed(4, 4), Names{"Pool"});
    EXPECT_EQ(changed(14, 14), Names{"app/pool.py"}) << "code in no definition";
    EXPECT_EQ(changed(8, 11), (Names{"Pool", "Pool.grow", "Pool.shrink"})) << "line 9 is Pool's";
    EXPECT_EQ(changed(11, 14), (Names{"Pool.shrink", "app/pool.py"}));
}

// A class is what all its files make it. A module that each file of a library opens is around what
// changed, and who names it depends on none of that.
TEST_F(ChangedSeeds, AnotherPlaceOfAClassIsChangedWithItAndOfAModuleNot) {
    spit(repo() / "Gemfile", "source 'https://rubygems.org'\n");
    spit(repo() / "lib/till.rb", "module Shop\n  class Till\n    def open; end\n  end\nend\n");
    spit(repo() / "lib/till/cash.rb",
         "module Shop\n  class Till\n    def count; end\n  end\nend\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    std::vector<std::string> unknown;
    const auto seeds = [&](std::uint32_t line) {
        return indexer::with_every_place(
            *snap_, indexer::seeds_for_changes(*snap_, {{"lib/till.rb", {{line, line}}}}, unknown));
    };
    EXPECT_EQ(names(seeds(2)), (Names{"Shop::Till", "Shop::Till"}));
    EXPECT_EQ(names(seeds(1)), Names{"Shop"});
    EXPECT_EQ(names(seeds(3)), Names{"Shop::Till::open"});
}

TEST_F(ChangedSeeds, AChangeNoEdgeLeadsToIsTestedByWhoImportsOrNamesIt) {
    std::vector<std::string> unknown;
    const auto seeds = indexer::seeds_for_changes(*snap_, {{"app/pool.py", {{1, 1}}}}, unknown);
    const auto tests = indexer::affected_tests(*snap_, seeds, repo());
    EXPECT_EQ(tests.files, Names{"tests/test_pool.py"});
}

// "Nothing indexed uses the changed file" was said when the time was over before anybody looked.
TEST_F(ChangedSeeds, ThatNothingUsesAFileIsNotSaidOfALookThatWasCut) {
    const auto file = *snap_->file_index("app/pool.py");
    const auto root = repo();
    const indexer::TestFiles tests(*snap_);
    indexer::ProgramStarts starts(*snap_);
    for (const bool late : {false, true}) {
        indexer::AffectedAsk ask;
        ask.expired = [late] { return late; };
        indexer::AffectedWalk walk(*snap_, root, tests, starts, ask);
        for (const auto row : indexer::resolve_symbol(*snap_, "Pool.grow")) {
            walk.start(snap_->row_node(row));
        }
        walk.follow();
        ASSERT_FALSE(walk.reached().empty());
        EXPECT_EQ(walk.leaves(file) == false, !late) << "nobody grows one here";
    }
}

TEST_F(ChangedSeeds, APathTheIndexDoesNotHoldIsNamed) {
    std::vector<std::string> unknown;
    EXPECT_TRUE(indexer::seeds_for_changes(*snap_, {{"app/gone.py", {{1, 2}}}}, unknown).empty());
    EXPECT_EQ(unknown, Names{"app/gone.py"});
}

// The time ended while the uses were looked for, and the answer was that no file of the diff had
// been read, beside what was found in one.
TEST_F(ChangedSeeds, WhatADiffTakesAwayAndWhoWritesItAreTwoSearches) {
    const std::string diff = "--- a/app/pool.py\n+++ b/app/pool.py\n@@ -1,5 +1,3 @@\n LIMIT = 4\n"
                             "-def lost():\n-    return 1\n \n \n";
    for (const int looks : {0, 1}) {
        SCOPED_TRACE(looks);
        int asked = 0;
        const auto gone = indexer::seeds_for_diff(*snap_, repo(), diff, {.expired = [&] {
                              return asked++ >= looks;
                          }}).gone;
        EXPECT_TRUE(gone.cut);
        EXPECT_FALSE(gone.whole());
        EXPECT_EQ(gone.unread, looks == 0 ? 1U : 0U);
        EXPECT_EQ(gone.definitions.size(), looks == 0 ? 0U : 1U);
        const auto told = render::gone_unread(gone);
        EXPECT_EQ(told.find("takes out of 1 file") != std::string::npos, looks == 0) << told;
        EXPECT_NE(told.find("who still writes"), std::string::npos) << told;
        // A script reads the fields, and `gone_unread` 0 alone would say that all was looked at.
        rpc::MutDoc doc;
        const auto data = doc.object();
        render::add_gone(*snap_, gone, {doc, data});
        const auto json = doc.write(data);
        EXPECT_NE(json.find(looks == 0 ? R"("gone_unread":1,"gone_cut":true)"
                                       : R"("gone_unread":0,"gone_cut":true)"),
                  std::string::npos)
            << json;
    }
}

/// Over the polyglot fixture: every byte of every file is in what enclosing_definition() says.
TEST_F(IndexFixture, InnermostRowsAreTheEnclosingDefinitions) {
    spit(repo() / "nested.py", "TOP = 1\n\n\nclass Till:\n    class Slot:\n        def put(self):\n"
                               "            def one():\n                return 1\n"
                               "            return one()\n\n    def shut(self):\n"
                               "        return 1\n\n\nEND = 2\n");
    const auto index = open();
    const auto snap = index->settle().snapshot;
    std::set<std::uint32_t> innermost;
    for (std::uint32_t file = 0; file < snap->files().size(); ++file) {
        const indexer::InnermostRows rows(*snap, file);
        const auto size = fs::file_size(repo() / snap->files()[file]->path);
        for (std::uint32_t byte = 0; byte <= size; ++byte) {
            const auto row = rows.at(byte);
            ASSERT_EQ(row, indexer::enclosing_definition(*snap, file, 0, byte))
                << snap->files()[file]->path << " at byte " << byte;
            if (row && snap->files()[file]->path == "nested.py") {
                innermost.insert(*row);
            }
        }
    }
    EXPECT_EQ(innermost.size(), 7U) << "TOP, Till, Slot, put, one, shut, END";
}

} // namespace
} // namespace ulsp::test
