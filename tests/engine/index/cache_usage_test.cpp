// The last-use stamp (docs/engine/cache.md, "Hygiene"): what opening a cache
// records, how rarely it writes, and that a cache whose workspace root was
// replaced is never reused — while a living root's edits still go through
// the ordinary reconcile, however long the cache sat unused.
#include "engine/cache/usage.hpp"
#include "index_fixture.hpp"

#include <chrono>

namespace ulsp::test {
namespace {

using namespace std::chrono_literals;
using cache::WallTime;
using indexer::LoadReport;

WallTime whole_seconds(WallTime t) {
    return std::chrono::time_point_cast<std::chrono::seconds>(t);
}

class CacheUsageTest : public IndexFixture {
protected:
    WallTime now_ = whole_seconds(std::chrono::system_clock::now());

    cache::Usage usage() const {
        const auto read = cache::read_usage(cache());
        EXPECT_TRUE(read.problem.empty()) << read.problem;
        if (!read.usage) {
            throw std::logic_error("no last-used stamp in " + cache().string());
        }
        return *read.usage;
    }

    void first_checkpoint() {
        auto index = open();
        index->settle();
        ASSERT_TRUE(index->checkpoint().has_value());
    }
};

TEST_F(CacheUsageTest, OpeningRecordsTheRootItsIdentityAndTheLastUse) {
    const cache::UsageStamp stamp(cache(), fs::canonical(repo()), now_);
    EXPECT_TRUE(stamp.replaced().empty());
    const auto u = usage();
    EXPECT_EQ(u.root, fs::canonical(repo()).string());
    EXPECT_EQ(u.identity, *cache::root_identity(repo()));
    EXPECT_EQ(u.last_used, now_);
}

TEST_F(CacheUsageTest, AUseWithinTheHourWritesNothing) {
    cache::UsageStamp stamp(cache(), fs::canonical(repo()), now_);
    stamp.note_use(now_ + 59min);
    EXPECT_EQ(usage().last_used, now_);
    stamp.note_use(now_ + 61min);
    EXPECT_EQ(usage().last_used, now_ + 61min);
    const cache::UsageStamp reopened(cache(), fs::canonical(repo()), now_ + 90min);
    EXPECT_EQ(usage().last_used, now_ + 61min) << "the stamp is under an hour old";
    const cache::UsageStamp days_later(cache(), fs::canonical(repo()), now_ + 72h);
    EXPECT_EQ(usage().last_used, now_ + 72h);
}

TEST_F(CacheUsageTest, AnUnreadableStampIsRewritten) {
    spit(cache() / cache::last_used_file, "not a stamp\n");
    EXPECT_FALSE(cache::read_usage(cache()).problem.empty());
    const cache::UsageStamp stamp(cache(), fs::canonical(repo()), now_);
    EXPECT_TRUE(stamp.replaced().empty());
    EXPECT_EQ(usage().root, fs::canonical(repo()).string());
}

TEST_F(CacheUsageTest, AReplacedRootIsDiscardedOnOpenAndNeverReused) {
    first_checkpoint();
    // Another tree at the same path: the cache's identity no longer matches.
    // The old tree stays alive, so the new one cannot reuse its inode.
    fs::rename(repo(), scratch_.path() / "repo-old");
    copy_tree(ULSP_POLYGLOT_FIXTURE, repo());
    spit(repo() / "pkg/only_new.py", "def only_new():\n    return 1\n");
    {
        auto index = open();
        EXPECT_EQ(index->load_report().source, LoadReport::Source::none);
        EXPECT_NE(index->load_report().discarded.find("replaced"), std::string::npos)
            << index->load_report().discarded;
        const auto report = index->settle();
        EXPECT_EQ(indexer::resolve_symbol(*report.snapshot, "only_new").size(), 1U);
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    EXPECT_EQ(usage().identity, *cache::root_identity(repo())) << "the checkpoint re-stamps";
    auto again = open();
    EXPECT_EQ(again->load_report().source, LoadReport::Source::own);
    EXPECT_TRUE(again->load_report().discarded.empty()) << again->load_report().discarded;
}

TEST_F(CacheUsageTest, AReplacedRootStaysDiscardedUntilACheckpointRestamps) {
    first_checkpoint();
    fs::rename(repo(), scratch_.path() / "repo-old");
    copy_tree(ULSP_POLYGLOT_FIXTURE, repo());
    auto o = options();
    o.write_cache = false; // a reader, or a read-only verb: writes no checkpoint
    { const auto reader = open(std::move(o)); }
    EXPECT_EQ(open()->load_report().source, LoadReport::Source::none);
}

TEST_F(CacheUsageTest, ACacheReopenedAfterDaysReconcilesWhatChangedMeanwhile) {
    first_checkpoint();
    spit(repo() / "pkg/store.py", "def changed_while_closed():\n    return 3\n");
    cache::set_modified_time(cache() / cache::last_used_file, now_ - 10 * 24h);
    auto warm = open();
    EXPECT_EQ(warm->load_report().source, LoadReport::Source::own);
    warm->reconcile();
    EXPECT_EQ(warm->snapshot()->status().pending, 1U);
    EXPECT_TRUE(warm->pending().contains("pkg/store.py"));
    EXPECT_GE(usage().last_used, now_ - 1min) << "the open counted as a use";
    const auto report = warm->settle();
    EXPECT_EQ(indexer::resolve_symbol(*report.snapshot, "changed_while_closed").size(), 1U);
}

} // namespace
} // namespace ulsp::test
