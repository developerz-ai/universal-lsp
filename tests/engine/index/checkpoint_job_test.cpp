// The checkpoint of a long-lived process (docs/engine/cache.md, "Checkpoints"): when
// one begins, that no commit waits for it, and that a commit which comes while it
// reads the committer calls it off rather than tear it.
#include "../core/hold.hpp"
#include "../workspace/fake_watcher.hpp"
#include "engine/cache/checkpoint.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <thread>

namespace ulsp::test {
namespace {

using namespace std::chrono_literals;

class CheckpointTest : public IndexFixture {
protected:
    /// What the cadence does now: whether it began a checkpoint, which has ended then.
    static bool checkpoints(indexer::WorkspaceIndex& index) {
        index.tend_checkpoint();
        const bool began = index.checkpointing();
        if (began) {
            EXPECT_TRUE(index.checkpoint().has_value());
        }
        return began;
    }

    /// Takes in the checkpoint under way: whether it was written, not called off.
    static bool written(indexer::WorkspaceIndex& index) {
        while (index.checkpointing()) {
            if (index.tend_checkpoint()) {
                return true;
            }
            std::this_thread::yield();
        }
        return false;
    }

    void edit(const std::string& path, const std::string& text) {
        spit(repo() / path, text);
        kernel_.path(path);
    }

    indexer::IndexOptions fake_time() {
        auto o = options();
        o.clock = &time_;
        o.watcher = [this](const fs::path&) { return fake_watcher(kernel_); };
        return o;
    }

    /// The answers of an index made from the source alone.
    std::string from_source() {
        auto o = options(scratch_.path() / "fresh-cache");
        o.load_cache = false;
        o.write_cache = false;
        const auto snap = open(std::move(o))->settle().snapshot;
        return symbols(*snap) + edges(*snap);
    }

    core::FakeClock time_;
    FakeKernel kernel_;
};

// An agent rewriting files streams edits; each integrated one used to write a
// full checkpoint (compacted read model, rebuilt search, new pack), and that
// churn grew a long-lived process's RSS by MiBs a minute (`bin/qa soak`).
// The cadence is docs/engine/cache.md's: the first complete index at once, then
// at most every `checkpoint_interval` while dirty.
TEST_F(CheckpointTest, AnEditStormCheckpointsAtTheIntervalNotPerEdit) {
    core::FakeClock clock;
    FakeKernel kernel;
    auto o = options();
    o.clock = &clock;
    o.watcher = [&kernel](const fs::path&) { return fake_watcher(kernel); };
    auto index = open(std::move(o));
    index->settle();
    ASSERT_TRUE(checkpoints(*index)) << "the first complete index: at once";
    const auto sequence = index->checkpoint_sequence();
    const std::string log = slurp(repo() / "src/log.ts");
    for (int i = 0; i < 10; ++i) {
        spit(repo() / "src/log.ts", log + "\n// edit " + std::to_string(i) + "\n");
        kernel.path("src/log.ts");
        ASSERT_EQ(index->settle().changed, 1U);
        EXPECT_FALSE(checkpoints(*index)) << "edit " << i;
    }
    EXPECT_EQ(index->checkpoint_sequence(), sequence);
    EXPECT_TRUE(index->dirty());
    clock.advance(indexer::WorkspaceIndex::checkpoint_interval);
    EXPECT_TRUE(checkpoints(*index));
    EXPECT_FALSE(index->dirty());
}

TEST_F(CheckpointTest, TheFirstCompleteIndexCheckpointsAtOnceEvenInsideTheInterval) {
    core::FakeClock clock;
    auto o = options();
    o.clock = &clock;
    auto index = open(std::move(o));
    index->reconcile();
    index->integrate_first({"src/log.ts"});
    ASSERT_FALSE(index->complete());
    ASSERT_TRUE(index->checkpoint().has_value()) << "a partial index, checkpointed";
    const auto sequence = index->checkpoint_sequence();
    index->settle();
    ASSERT_TRUE(index->complete());
    // The clock stands still: the interval has not passed since that checkpoint.
    EXPECT_TRUE(checkpoints(*index))
        << "readers and reloads start from the first complete checkpoint";
    EXPECT_GT(index->checkpoint_sequence(), sequence);
}

TEST_F(CheckpointTest, AWarmStartFromACompleteCheckpointWaitsForTheInterval) {
    core::FakeClock clock;
    auto o = options();
    o.clock = &clock;
    {
        auto cold = open(o);
        cold->settle();
        ASSERT_TRUE(cold->checkpoint().has_value());
    }
    // Loaded warm, the cache is as fresh as a checkpoint just written.
    spit(repo() / "src/log.ts", slurp(repo() / "src/log.ts") + "\n// edit\n");
    auto warm = open(o);
    ASSERT_EQ(warm->settle().changed, 1U);
    EXPECT_TRUE(warm->dirty());
    EXPECT_FALSE(checkpoints(*warm));
    clock.advance(indexer::WorkspaceIndex::checkpoint_interval);
    EXPECT_TRUE(checkpoints(*warm));
}

TEST_F(CheckpointTest, ACommitDoesNotWaitForOneThatIsBeingWritten) {
    Hold writing;
    auto o = fake_time();
    o.checkpoint_fault = [&writing](std::string_view step) {
        if (step == "write") {
            writing.pass();
        }
    };
    auto index = open(std::move(o));
    index->settle();
    writing.close();
    index->tend_checkpoint();
    ASSERT_TRUE(index->checkpointing());
    ASSERT_TRUE(writing.holds());
    edit("src/log.ts", slurp(repo() / "src/log.ts") + "\nexport function heldBack() {}\n");
    const auto saved = index->settle();
    EXPECT_EQ(saved.changed, 1U);
    EXPECT_EQ(indexer::resolve_symbol(*saved.snapshot, "heldBack").size(), 1U);
    EXPECT_TRUE(index->checkpointing()) << "the commit went past it";
    EXPECT_TRUE(index->dirty()) << "it is of the index before the commit";
    writing.open();
    EXPECT_TRUE(written(*index));
    EXPECT_TRUE(index->dirty());
    EXPECT_TRUE(index->checkpoint().has_value());
    EXPECT_FALSE(index->dirty());
    index.reset();
    auto warm = open();
    EXPECT_EQ(warm->settle().changed, 0U);
    warm->load_answers();
    const auto snap = warm->snapshot();
    EXPECT_EQ(symbols(*snap) + edges(*snap), from_source());
}

// A commit may come at any point of a checkpoint: before it read the committer, in
// the middle, after. What it leaves on disk is one index, never half of each.
TEST_F(CheckpointTest, ACommitAtAnyPointLeavesTheCacheOfOneIndex) {
    for (int i = 0; i < 200; ++i) { // several slices of resolutions
        spit(repo() / ("many/m" + std::to_string(i) + ".ts"),
             "import { helper } from './m" + std::to_string((i + 1) % 200) +
                 "';\nexport function helper(): void { helper(); }\n");
    }
    auto index = open(fake_time());
    index->settle();
    ASSERT_TRUE(checkpoints(*index));
    index->prepare_live().wait();
    for (int round = 0; round < 6; ++round) {
        SCOPED_TRACE(round);
        const std::string path = "many/m" + std::to_string(round * 7) + ".ts";
        edit(path, "export function first" + std::to_string(round) + "(): void {}\n");
        ASSERT_EQ(index->settle().changed, 1U);
        time_.advance(indexer::WorkspaceIndex::checkpoint_interval);
        index->tend_checkpoint();
        ASSERT_TRUE(index->checkpointing());
        for (int spin = 0; spin < round; ++spin) {
            std::this_thread::yield();
        }
        edit(path, "export function helper(): void {}\n");
        ASSERT_EQ(index->settle().changed, 1U);
        const bool kept = written(*index);
        EXPECT_TRUE(index->dirty()) << (kept ? "of the index before the commit" : "called off");
        auto o = options();
        o.write_cache = false;
        const auto snap = open(std::move(o))->settle().snapshot;
        EXPECT_EQ(symbols(*snap), symbols(*index->snapshot()));
        EXPECT_EQ(edges(*snap), edges(*index->snapshot()));
    }
}

TEST_F(CheckpointTest, OneThatFailedIsTriedAgainAfterAPause) {
    bool full = true;
    auto o = fake_time();
    o.checkpoint_fault = [&full](std::string_view step) {
        if (full && step == "write") {
            throw core::IoError("test::disk", "no space left on device", "free some");
        }
    };
    auto index = open(std::move(o));
    index->settle();
    index->tend_checkpoint();
    ASSERT_TRUE(index->checkpointing());
    EXPECT_THROW(written(*index), core::IoError);
    EXPECT_TRUE(index->dirty());
    full = false;
    index->tend_checkpoint();
    EXPECT_FALSE(index->checkpointing()) << "not at every tick";
    time_.advance(indexer::WorkspaceIndex::checkpoint_retry);
    EXPECT_TRUE(checkpoints(*index));
    EXPECT_FALSE(index->dirty());
}

// A disk may stay full for days, and a daemon that nobody asks anything goes on trying.
TEST_F(CheckpointTest, OneThatFailsAgainWaitsLongerEachTime) {
    using Index = indexer::WorkspaceIndex;
    bool full = true;
    auto o = fake_time();
    o.checkpoint_fault = [&full](std::string_view step) {
        if (full && step == "write") {
            throw core::IoError("test::disk", "no space left on device", "free some");
        }
    };
    auto index = open(std::move(o));
    index->settle();
    const auto fails = [&] {
        index->tend_checkpoint();
        if (!index->checkpointing()) {
            return false;
        }
        EXPECT_THROW(written(*index), core::IoError);
        return true;
    };
    ASSERT_TRUE(fails());
    std::chrono::nanoseconds pause = Index::checkpoint_retry;
    for (int i = 0; i < 8; ++i) {
        SCOPED_TRACE(i);
        time_.advance(pause - 1ns);
        EXPECT_FALSE(fails());
        time_.advance(1ns);
        EXPECT_TRUE(fails());
        pause = std::min<std::chrono::nanoseconds>(pause * 2, Index::checkpoint_interval);
    }
    full = false;
    time_.advance(Index::checkpoint_interval);
    EXPECT_TRUE(checkpoints(*index));
    // The next trouble is another one.
    full = true;
    edit("src/log.ts", slurp(repo() / "src/log.ts") + "\n// edit\n");
    index->settle();
    time_.advance(Index::checkpoint_interval);
    ASSERT_TRUE(fails());
    time_.advance(Index::checkpoint_retry);
    EXPECT_TRUE(fails());
}

// Tombstones go with a checkpoint, in the process that writes it too: no save has to
// pay for a compaction, and the search saved for the compacted rows is at hand.
TEST_F(CheckpointTest, OneLeavesTheIndexWithoutTombstones) {
    auto index = open(fake_time());
    index->settle();
    const std::string log = slurp(repo() / "src/log.ts");
    for (int i = 0;
         index->snapshot()->model().garbage() <= indexer::WorkspaceIndex::compact_on_save; ++i) {
        ASSERT_LT(i, 200);
        edit("src/log.ts", log + "\nexport function extra" + std::to_string(i) + "() {}\n");
        ASSERT_EQ(index->settle().changed, 1U);
    }
    const auto before = index->snapshot();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto after = index->snapshot();
    EXPECT_EQ(after->model().garbage(), 0.0);
    EXPECT_FALSE(after->model().saved_search.empty());
    EXPECT_EQ(after->status().epoch, before->status().epoch);
    EXPECT_EQ(symbols(*after), symbols(*before));
    EXPECT_EQ(edges(*after), edges(*before));
    EXPECT_FALSE(after->search().search("extra0").empty());
    edit("src/log.ts", log);
    index->settle();
    const auto next = index->snapshot();
    EXPECT_EQ(symbols(*next) + edges(*next), from_source());
}

// The search is the largest thing a checkpoint could write. One of a few saves later
// keeps the one it has: whoever loads it indexes the few rows after it.
TEST_F(CheckpointTest, OneAfterASmallEditKeepsTheSearchThatIsStored) {
    std::string big;
    for (int i = 0; i < 400; ++i) { // so that one edit is no 5% of the rows
        big += "export function filler" + std::to_string(i) + "(): void {}\n";
    }
    spit(repo() / "src/filler.ts", big);
    static constexpr std::uint32_t search_section = 10;
    const auto stored = [](const indexer::WorkspaceIndex& index) {
        const auto& sections = index.last_written().packs.sections;
        const auto at = std::ranges::find(sections, search_section, &cache::PackedSection::id);
        return at == sections.end() ? std::uint32_t{0} : at->chunks.at(0).pack;
    };
    auto index = open(fake_time());
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto cold = stored(*index);
    edit("src/log.ts", slurp(repo() / "src/log.ts") + "\nexport function lateOne() {}\n");
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    EXPECT_EQ(stored(*index), cold);
    index.reset();
    auto warm = open();
    warm->load_answers();
    const auto snap = warm->snapshot();
    EXPECT_EQ(snap->exact("lateOne").size(), 1U);
    const auto hits = snap->search().search("lateOne");
    ASSERT_FALSE(hits.empty());
    EXPECT_EQ(snap->symbols().name(hits.front().row), "lateOne");
    EXPECT_LT(snap->search().added_rows(), 40U) << "not every row again";
}

} // namespace
} // namespace ulsp::test
