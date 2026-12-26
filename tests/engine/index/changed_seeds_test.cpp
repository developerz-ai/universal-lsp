// Which lines a diff changes, in every shape git writes one, and which
// definitions those lines are.
#include "engine/index/affected.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/trace.hpp"
#include "index/innermost_rows.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <set>
#include <vector>

namespace ulsp::test {
namespace {

using indexer::LineRanges;
using indexer::parse_unified_diff;

TEST(UnifiedDiff, NamesTheChangedLinesNotTheHunk) {
    EXPECT_EQ(parse_unified_diff("diff --git a/x.py b/x.py\nindex 1..2 100644\n"
                                 "--- a/x.py\n+++ b/x.py\n@@ -4,7 +4,8 @@ def f():\n"
                                 " a\n b\n c\n-old\n+new\n+more\n d\n e\n f\n"
                                 "@@ -30,3 +31,2 @@\n x\n-gone\n y\n"),
              (LineRanges{{"x.py", {{7, 8}, {31, 32}}}}));
}

TEST(UnifiedDiff, AHunkHeaderWithoutItsLinesIsAllItCovers) {
    EXPECT_EQ(parse_unified_diff("--- a/x.py\n+++ b/x.py\n@@ -1,2 +3,4 @@\n"),
              (LineRanges{{"x.py", {{3, 6}}}}));
}

TEST(UnifiedDiff, AChangedLineMayReadLikeAHeader) {
    EXPECT_EQ(parse_unified_diff("--- a/q.sql\n+++ b/q.sql\n@@ -1,3 +1,3 @@\n a\n--- old note\n"
                                 "+-- new note\n b\n"),
              (LineRanges{{"q.sql", {{2, 2}}}}));
}

TEST(UnifiedDiff, AFileWithNoHunksChangedWhole) {
    const std::vector<std::pair<std::uint32_t, std::uint32_t>> whole{{0, 0}};
    EXPECT_EQ(parse_unified_diff("diff --git a/logo.png b/logo.png\nindex 1..2 100644\n"
                                 "Binary files a/logo.png and b/logo.png differ\n"
                                 "diff --git a/run.sh b/run.sh\nold mode 100644\n"
                                 "new mode 100755\n"
                                 "diff --git a/old.py b/new.py\nsimilarity index 100%\n"
                                 "rename from old.py\nrename to new.py\n"
                                 "diff --git a/dead.py b/dead.py\ndeleted file mode 100644\n"
                                 "--- a/dead.py\n+++ /dev/null\n@@ -1,1 +0,0 @@\n-x = 1\n"),
              (LineRanges{
                  {"dead.py", whole}, {"logo.png", whole}, {"new.py", whole}, {"run.sh", whole}}));
}

TEST(UnifiedDiff, ReadsEveryPrefixAndQuotingGitWrites) {
    const auto paths = [](std::string_view diff) {
        std::vector<std::string> out;
        for (const auto& entry : parse_unified_diff(diff)) {
            out.push_back(entry.first);
        }
        return out;
    };
    using Paths = std::vector<std::string>;
    EXPECT_EQ(paths("--- i/src/a.py\n+++ w/src/a.py\n@@ -1 +1 @@\n-a\n+b\n"), Paths{"src/a.py"});
    EXPECT_EQ(paths("--- src/a.py\n+++ src/a.py\n@@ -1 +1 @@\n-a\n+b\n"), Paths{"src/a.py"});
    EXPECT_EQ(paths("--- a/a.py\n+++ a/a.py\n@@ -1 +1 @@\n-a\n+b\n"), Paths{"a/a.py"})
        << "noprefix, in a directory named a";
    EXPECT_EQ(paths("--- /dev/null\n+++ b/new.py\n@@ -0,0 +1 @@\n+b\n"), Paths{"new.py"});
    EXPECT_EQ(paths("--- \"a/na\\303\\257ve \\\"x\\\".py\"\n+++ \"b/na\\303\\257ve \\\"x\\\".py\"\n"
                    "@@ -1 +1 @@\n-a\n+b\n"),
              Paths{"na\303\257ve \"x\".py"});
    EXPECT_EQ(paths("--- a/x y.py\t\n+++ b/x y.py\t\n@@ -1 +1 @@\n-a\n+b\n"), Paths{"x y.py"});
    EXPECT_EQ(paths("--- a/x.py\r\n+++ b/x.py\r\n@@ -1 +1 @@\r\n-a\r\n+b\r\n"), Paths{"x.py"});
}

TEST(UnifiedDiff, WhatIsNoDiffHoldsNoFile) {
    EXPECT_TRUE(parse_unified_diff("").empty());
    EXPECT_TRUE(parse_unified_diff("src/a.py\nsrc/b.py\n").empty());
    EXPECT_TRUE(parse_unified_diff("fatal: bad revision 'main..HEAD'\n").empty());
}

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

TEST_F(ChangedSeeds, APathTheIndexDoesNotHoldIsNamed) {
    std::vector<std::string> unknown;
    EXPECT_TRUE(indexer::seeds_for_changes(*snap_, {{"app/gone.py", {{1, 2}}}}, unknown).empty());
    EXPECT_EQ(unknown, Names{"app/gone.py"});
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
