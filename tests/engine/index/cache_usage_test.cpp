// The last-use stamp (docs/engine/cache.md, "Hygiene"): what opening a cache
// records, how rarely it writes, and that a cache whose workspace root was
// replaced is never reused — while a living root's edits still go through
// the ordinary reconcile, however long the cache sat unused.
#include "cache/posix_birth_time.hpp"
#include "engine/cache/usage.hpp"
#include "index_fixture.hpp"

#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>

#if !defined(_WIN32)
#include <unistd.h>
#endif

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
    EXPECT_TRUE(cache::same_tree(u.identity, *cache::root_identity(repo())));
    EXPECT_EQ(u.identity.device, cache::root_identity(repo())->device);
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

// A disk that was full when the cache was opened, a cleaner of old files: a stamp that is not
// there is written with the next use that would touch it, and with every checkpoint.
TEST_F(CacheUsageTest, AStampThatIsNotThereIsWrittenOnceItCanBe) {
    const auto root = fs::canonical(repo());
    const auto dir = scratch_.path() / "not-yet";
    cache::UsageStamp stamp(dir, root, now_);
    EXPECT_NE(stamp.problem(), "");
    stamp.note_written(now_ + 1min);
    EXPECT_NE(stamp.problem(), "") << "still not";
    fs::create_directory(dir);
    stamp.note_written(now_ + 2min);
    EXPECT_EQ(stamp.problem(), "");
    const auto written = cache::read_usage(dir).usage;
    ASSERT_TRUE(written.has_value());
    EXPECT_EQ(written->root, root.string());
    EXPECT_EQ(written->last_used, now_ + 2min);

    fs::remove(dir / cache::last_used_file);
    stamp.note_use(now_ + 3min);
    EXPECT_FALSE(cache::read_usage(dir).usage.has_value()) << "once an hour";
    stamp.note_use(now_ + 63min);
    EXPECT_EQ(stamp.problem(), "");
    const auto again = cache::read_usage(dir).usage;
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(again->last_used, now_ + 63min);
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
    EXPECT_TRUE(cache::same_tree(usage().identity, *cache::root_identity(repo())))
        << "the checkpoint re-stamps";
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

// The number of a device is handed out as it is mounted: btrfs, NFS, a disk image, a second
// machine that shares the home. The same directory has another one after a reboot.
TEST_F(CacheUsageTest, TheSameTreeOnADeviceWithAnotherNumberKeepsItsIndex) {
    first_checkpoint();
    auto moved = usage();
    ASSERT_NE(moved.identity.birth_ns, 0) << "this file system knows no birth: see SameTree";
    moved.identity.device += 7;
    cache::write_usage(cache(), moved.root, moved.identity, now_);
    const auto index = open();
    EXPECT_EQ(index->load_report().source, LoadReport::Source::own);
    EXPECT_EQ(index->load_report().discarded, "");
    EXPECT_EQ(usage().identity.device, cache::root_identity(repo())->device)
        << "a version before 1.4 sweeps by it";
}

TEST(CacheUsage, SameTreeIsByInodeAndBirth) {
    const cache::RootIdentity tree{.device = 1, .inode = 5, .birth_ns = 100};
    EXPECT_TRUE(cache::same_tree(tree, tree));
    EXPECT_TRUE(cache::same_tree(tree, {.device = 2, .inode = 5, .birth_ns = 100}))
        << "mounted again";
    EXPECT_FALSE(cache::same_tree(tree, {.device = 1, .inode = 5, .birth_ns = 101}))
        << "inode recycled";
    EXPECT_FALSE(cache::same_tree(tree, {.device = 1, .inode = 6, .birth_ns = 100}))
        << "copied beside";
    // A file system, or a kernel, that knows no birth.
    EXPECT_TRUE(cache::same_tree(tree, {.device = 1, .inode = 5, .birth_ns = 0}));
    EXPECT_TRUE(cache::same_tree({.device = 1, .inode = 5}, {.device = 2, .inode = 5}));
    EXPECT_FALSE(cache::same_tree({.device = 1, .inode = 5}, {.device = 1, .inode = 6}));
}

using cache::detail::posix_birth_ns;

TEST(CacheRootBirthTime, PreservesTheLowestRepresentableSecond) {
    constexpr auto min = std::numeric_limits<std::int64_t>::min();
    EXPECT_EQ(posix_birth_ns(-9'223'372'037, 145'224'192), min);
    EXPECT_EQ(posix_birth_ns(-9'223'372'037, 145'224'193), min + 1);
}

TEST(CacheRootBirthTime, PreservesTheHighestRepresentableSecond) {
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    EXPECT_EQ(posix_birth_ns(9'223'372'036, 854'775'807), max);
    EXPECT_EQ(posix_birth_ns(9'223'372'036, 854'775'806), max - 1);
}

TEST(CacheRootBirthTime, UsesUnknownForUnrepresentableTimestamps) {
    EXPECT_EQ(posix_birth_ns(-9'223'372'037, 145'224'191), 0);
    EXPECT_EQ(posix_birth_ns(9'223'372'036, 854'775'808), 0);
    EXPECT_EQ(posix_birth_ns(-9'223'372'038, 999'999'999), 0);
    EXPECT_EQ(posix_birth_ns(9'223'372'037, 0), 0);
}

TEST(CacheRootBirthTime, HandlesNormalizedFractionsOnEitherSideOfTheEpoch) {
    EXPECT_EQ(posix_birth_ns(-1, 750'000'000), -250'000'000);
    EXPECT_EQ(posix_birth_ns(1, 250'000'000), 1'250'000'000);
    EXPECT_EQ(posix_birth_ns(0, 0), 0);
    EXPECT_EQ(posix_birth_ns(0, -1), 0);
    EXPECT_EQ(posix_birth_ns(0, 1'000'000'000), 0);
}

#if !defined(_WIN32)
// An image or a CI step with the cache of an earlier one, mounted read-only.
TEST_F(CacheUsageTest, AStampThatCannotBeWrittenCostsNoIndex) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes everywhere";
    }
    first_checkpoint();
    fs::remove(cache() / cache::last_used_file);
    fs::permissions(cache(), fs::perms::owner_read | fs::perms::owner_exec);
    auto o = options();
    o.write_cache = false;
    std::unique_ptr<indexer::WorkspaceIndex> index;
    EXPECT_NO_THROW(index = open(std::move(o)));
    fs::permissions(cache(), fs::perms::owner_all);
    ASSERT_NE(index, nullptr);
    EXPECT_EQ(index->load_report().source, LoadReport::Source::own);
}
#endif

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
