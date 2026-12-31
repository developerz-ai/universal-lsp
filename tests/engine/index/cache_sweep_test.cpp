// Cache hygiene (docs/engine/cache.md, "Hygiene"): which cache directories a
// sweep deletes and which it must never touch. Every test runs on a scratch
// XDG cache home with an explicit `now`, so nothing waits and nothing real
// is swept.
#include "engine/cache/location.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/cache/usage.hpp"
#include "engine/core/error.hpp"
#include "engine/session/cache_writer.hpp"
#include "index_fixture.hpp"

#include <chrono>
#include <string>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace ulsp::test {
namespace {

using namespace std::chrono_literals;
using cache::CacheState;
using cache::WallTime;

constexpr std::chrono::seconds week = std::chrono::days{7};

class CacheSweepTest : public testing::Test {
protected:
    // Whole seconds: a stamp's mtime round-trips exactly.
    WallTime now_ =
        std::chrono::time_point_cast<std::chrono::seconds>(std::chrono::system_clock::now());

    cache::CacheEnv env() const {
        return {(scratch_.path() / "xdg").string(), (scratch_.path() / "home").string(),
                std::nullopt};
    }

    fs::path base() const { return cache::cache_base(env()); }

    fs::path root(const std::string& name) const { return scratch_.path() / "roots" / name; }

    /// A workspace `name` whose cache was last used at `last`.
    fs::path make_cache(const std::string& name, WallTime last) const {
        const fs::path r = root(name);
        fs::create_directories(r);
        const fs::path dir = cache::cache_dir_for(r, env());
        cache::ensure_private_dir(dir);
        spit(dir / cache::index_file, std::string(1000, 'x'));
        cache::write_usage(dir, fs::canonical(r), *cache::root_identity(r), last);
        return dir;
    }

    /// The cache another engine version keeps for the workspace of `dir`.
    fs::path other_version(const fs::path& dir, const std::string& suffix, WallTime last) const {
        const auto name = cache::parse_cache_name(dir.filename().string());
        const fs::path other = dir.parent_path() / (name.value().root + suffix);
        cache::ensure_private_dir(other);
        spit(other / cache::index_file, "an index this version cannot read\n");
        const auto usage = cache::read_usage(dir).usage.value();
        cache::write_usage(other, usage.root, usage.identity, last);
        return other;
    }

    cache::SweepPolicy policy(bool dry_run = false) const {
        cache::SweepPolicy p;
        p.ttl = week;
        p.now = now_;
        p.dry_run = dry_run;
        return p;
    }

    static const cache::CacheEntry& entry(const cache::SweepReport& report, const fs::path& dir) {
        for (const auto& e : report.entries) {
            if (e.dir == dir) {
                return e;
            }
        }
        throw std::logic_error("no entry for " + dir.string());
    }

    TempDir scratch_;
};

TEST_F(CacheSweepTest, AStaleCacheIsDeleted) {
    const fs::path dir = make_cache("old", now_ - week - 1h);
    const auto report = cache::sweep(base(), policy());
    EXPECT_FALSE(fs::exists(dir));
    EXPECT_EQ(entry(report, dir).state, CacheState::stale);
    EXPECT_TRUE(entry(report, dir).removed);
    EXPECT_EQ(report.removed, 1U);
    EXPECT_GE(report.freed, 1000U);
    EXPECT_TRUE(fs::exists(root("old"))) << "a sweep deletes caches, never workspaces";
}

TEST_F(CacheSweepTest, AFreshCacheIsKept) {
    const fs::path dir = make_cache("recent", now_ - week + 1h);
    const auto report = cache::sweep(base(), policy());
    EXPECT_TRUE(fs::exists(dir / cache::index_file));
    EXPECT_EQ(entry(report, dir).state, CacheState::fresh);
    EXPECT_EQ(entry(report, dir).root, fs::canonical(root("recent")).string());
    EXPECT_EQ(report.removed, 0U);
}

TEST_F(CacheSweepTest, ALockedCacheIsKeptEvenWhenStale) {
    const fs::path dir = make_cache("busy", now_ - 30 * 24h);
    session::CacheWriterLock writer(dir);
    ASSERT_TRUE(writer.try_acquire());
    const auto report = cache::sweep(base(), policy());
    EXPECT_TRUE(fs::exists(dir / cache::index_file));
    EXPECT_EQ(entry(report, dir).state, CacheState::in_use);
    writer.release();
    cache::sweep(base(), policy());
    EXPECT_FALSE(fs::exists(dir)) << "released, it is stale again";
}

TEST_F(CacheSweepTest, ACacheWhoseRootIsGoneIsDeleted) {
    const fs::path dir = make_cache("gone", now_ - 1h);
    fs::remove_all(root("gone"));
    const auto report = cache::sweep(base(), policy());
    EXPECT_FALSE(fs::exists(dir));
    EXPECT_EQ(entry(report, dir).state, CacheState::orphaned);
}

TEST_F(CacheSweepTest, ACacheWhoseRootWasReplacedIsDeleted) {
    const fs::path dir = make_cache("reborn", now_ - 1h);
    // Keep the old tree alive while the new one is made: the new root cannot
    // reuse its inode, so the test never depends on the allocator.
    fs::rename(root("reborn"), root("reborn-old"));
    fs::create_directories(root("reborn"));
    const auto report = cache::sweep(base(), policy());
    EXPECT_FALSE(fs::exists(dir));
    EXPECT_EQ(entry(report, dir).state, CacheState::replaced);
}

TEST_F(CacheSweepTest, ACacheWhoseRootIsOnADeviceWithAnotherNumberIsKept) {
    const fs::path dir = make_cache("remounted", now_ - 1h);
    auto usage = cache::read_usage(dir).usage.value();
    usage.identity.device += 7;
    cache::write_usage(dir, usage.root, usage.identity, now_ - 1h);
    const auto report = cache::sweep(base(), policy());
    EXPECT_TRUE(fs::exists(dir));
    EXPECT_EQ(entry(report, dir).state, CacheState::fresh);
}

TEST_F(CacheSweepTest, TheRateLimitedSweepRunsAtMostOncePerInterval) {
    const fs::path first = make_cache("first", now_ - week - 1h);
    ASSERT_TRUE(cache::sweep_if_due(base(), policy()).has_value());
    EXPECT_FALSE(fs::exists(first));
    const fs::path second = make_cache("second", now_ - week - 1h);
    auto later = policy();
    later.now = now_ + 23h;
    EXPECT_FALSE(cache::sweep_if_due(base(), later).has_value());
    EXPECT_TRUE(fs::exists(second));
    later.now = now_ + 25h;
    EXPECT_TRUE(cache::sweep_if_due(base(), later).has_value());
    EXPECT_FALSE(fs::exists(second));
}

TEST_F(CacheSweepTest, AClockThatWasAheadPutsNoSweepOffForAsLong) {
    auto ahead = policy();
    ahead.now = now_ + 24h * 365;
    cache::ensure_private_dir(base());
    ASSERT_TRUE(cache::sweep_if_due(base(), ahead).has_value());
    const fs::path stale = make_cache("stale", now_ - week - 1h);
    const fs::path stamped = make_cache("stamped", ahead.now);
    ASSERT_TRUE(cache::sweep_if_due(base(), policy()).has_value());
    EXPECT_FALSE(fs::exists(stale));
    EXPECT_TRUE(fs::exists(stamped)) << "how old it is nobody knows";
    auto later = policy();
    later.now = now_ + week + 1h;
    ASSERT_TRUE(cache::sweep_if_due(base(), later).has_value());
    EXPECT_FALSE(fs::exists(stamped)) << "but it was not used since the clock is right";
}

TEST_F(CacheSweepTest, ASweepGateHeldElsewhereIsNotDue) {
    cache::ensure_private_dir(base());
    const auto held = cache::SweepGate::claim(base(), now_);
    ASSERT_TRUE(held.has_value());
    EXPECT_FALSE(cache::SweepGate::claim(base(), now_ + 48h).has_value())
        << "another process is sweeping";
}

TEST_F(CacheSweepTest, NoBaseDirectoryIsNothingToSweep) {
    EXPECT_FALSE(cache::sweep_if_due(base(), policy()).has_value());
    EXPECT_TRUE(cache::sweep(base(), policy()).entries.empty());
    EXPECT_FALSE(fs::exists(base())) << "a sweep never creates the cache home";
}

TEST_F(CacheSweepTest, ATtlOfZeroNeverExpiresByAgeButAGoneRootStillGoes) {
    const fs::path old = make_cache("ancient", now_ - 365 * 24h);
    const fs::path gone = make_cache("gone", now_ - 365 * 24h);
    fs::remove_all(root("gone"));
    auto p = policy();
    p.ttl = 0s;
    const auto report = cache::sweep(base(), p);
    EXPECT_TRUE(fs::exists(old));
    EXPECT_EQ(entry(report, old).state, CacheState::fresh);
    EXPECT_FALSE(fs::exists(gone));
    EXPECT_FALSE(cache::sweep_if_due(base(), p).has_value()) << "ttl 0: no automatic sweep";
}

// Beside each other, two versions each keep a warm cache; after an upgrade the
// old one's goes within a day of its last use, not a week later.
TEST_F(CacheSweepTest, VersionsUsedBesideEachOtherBothKeepTheirCache) {
    const fs::path own = make_cache("shared", now_ - 1h);
    const fs::path older = other_version(own, "-0.9.0-f12", now_ - 23h);
    const fs::path oldest = other_version(own, "", now_ - 5h); // a 0.x engine's
    const auto report = cache::sweep(base(), policy());
    EXPECT_EQ(report.entries.size(), 3U);
    for (const fs::path& dir : {own, older, oldest}) {
        EXPECT_TRUE(fs::exists(dir / cache::index_file)) << dir;
        EXPECT_EQ(entry(report, dir).state, CacheState::fresh) << dir;
    }
    EXPECT_EQ(entry(report, older).name.engine_version, "0.9.0");
    EXPECT_EQ(entry(report, oldest).name.engine_version, "");
}

TEST_F(CacheSweepTest, WhatAnUpgradeLeftBehindGoesADayAfterItsLastUse) {
    const fs::path own = make_cache("upgraded", now_ - 1h);
    const fs::path older = other_version(own, "-0.9.0-f12", now_ - 25h);
    const fs::path oldest = other_version(own, "", now_ - 26h);
    const fs::path elsewhere = make_cache("elsewhere", now_ - 48h); // the only one of its root
    const auto report = cache::sweep(base(), policy());
    EXPECT_FALSE(fs::exists(older));
    EXPECT_FALSE(fs::exists(oldest));
    EXPECT_EQ(entry(report, older).state, CacheState::superseded);
    EXPECT_NE(entry(report, older).reason.find(own.filename().string()), std::string::npos)
        << entry(report, older).reason;
    EXPECT_EQ(report.removed, 2U);
    EXPECT_TRUE(fs::exists(own / cache::index_file));
    EXPECT_TRUE(fs::exists(elsewhere / cache::index_file)) << "no other version took it over";
}

// A rollback: the cache in use is the older version's, and the newer one's goes.
TEST_F(CacheSweepTest, ItIsTheUnusedCacheThatGoesNotTheOlderVersions) {
    const fs::path own = make_cache("rolled-back", now_ - 30h);
    const fs::path older = other_version(own, "-0.9.0-f12", now_ - 1h);
    cache::sweep(base(), policy());
    EXPECT_FALSE(fs::exists(own));
    EXPECT_TRUE(fs::exists(older / cache::index_file));
}

// The stamp of a clock that was ahead is later than any use since, and no sign of one. The cache in
// use went for it a day after its last use, and the one nobody uses any more stayed.
TEST_F(CacheSweepTest, AClockThatWasAheadMakesNoOtherVersionsCacheLookLeftBehind) {
    const fs::path own = make_cache("ahead", now_ - 48h);
    const fs::path older = other_version(own, "-0.9.0-f12", now_ + 365 * 24h);
    auto at = policy();
    for (const auto after : {0h, 25h}) {
        at.now = now_ + after;
        EXPECT_EQ(cache::sweep(base(), at).removed, 0U) << after.count() << " hours later";
        EXPECT_TRUE(fs::exists(own / cache::index_file));
        EXPECT_TRUE(fs::exists(older / cache::index_file));
    }
    cache::touch_usage(own, at.now);
    EXPECT_EQ(entry(cache::sweep(base(), at), older).state, CacheState::superseded)
        << "now one of them was used since";
    EXPECT_TRUE(fs::exists(own / cache::index_file));
}

TEST_F(CacheSweepTest, NorDoesAClockThatWasHalfADayAhead) {
    const fs::path own = make_cache("half-a-day", now_ - 48h);
    const fs::path older = other_version(own, "-0.9.0-f12", now_ + 12h);
    EXPECT_EQ(cache::sweep(base(), policy()).removed, 0U);
    EXPECT_TRUE(fs::exists(own / cache::index_file));
    EXPECT_TRUE(fs::exists(older / cache::index_file));
}

TEST_F(CacheSweepTest, ACacheLeftBehindStaysWhileItsDaemonHoldsItOrAgeNeverCounts) {
    const fs::path own = make_cache("held", now_ - 1h);
    const fs::path older = other_version(own, "-0.9.0-f12", now_ - 48h);
    auto never = policy();
    never.ttl = 0s;
    EXPECT_EQ(entry(cache::sweep(base(), never), older).state, CacheState::fresh);
    session::CacheWriterLock old_daemon(older);
    ASSERT_TRUE(old_daemon.try_acquire());
    EXPECT_EQ(entry(cache::sweep(base(), policy()), older).state, CacheState::in_use);
    EXPECT_TRUE(fs::exists(older / cache::index_file));
}

TEST_F(CacheSweepTest, DryRunReportsWhatWouldGoAndDeletesNothing) {
    const fs::path stale = make_cache("old", now_ - week - 1h);
    const fs::path fresh = make_cache("new", now_);
    const auto report = cache::sweep(base(), policy(true));
    EXPECT_TRUE(fs::exists(stale / cache::index_file));
    EXPECT_FALSE(fs::exists(stale / session::writer_lock_file)) << "a dry run creates nothing";
    EXPECT_EQ(entry(report, stale).state, CacheState::stale);
    EXPECT_FALSE(entry(report, stale).removed);
    EXPECT_EQ(entry(report, fresh).state, CacheState::fresh);
    EXPECT_EQ(report.removed, 1U) << "counted as it would be";
    EXPECT_GE(report.freed, 1000U);
}

TEST_F(CacheSweepTest, ACacheWithoutAStampAgesByItsDirectory) {
    const fs::path r = root("legacy");
    fs::create_directories(r);
    const fs::path dir = cache::cache_dir_for(r, env());
    cache::ensure_private_dir(dir);
    spit(dir / "ulsp.log", "made before last-used stamps existed\n");
    cache::set_modified_time(dir / "ulsp.log", now_ - week - 1h);
    cache::set_modified_time(dir, now_ - week - 1h);
    const auto report = cache::sweep(base(), policy());
    EXPECT_EQ(entry(report, dir).state, CacheState::stale);
    EXPECT_FALSE(fs::exists(dir));
}

TEST_F(CacheSweepTest, OnlyCacheShapedNamesAreLookedAt) {
    cache::ensure_private_dir(base());
    spit(base() / "daemon.log", "log\n");
    fs::create_directories(base() / "notes");
    fs::create_directories(base() / "0123456789abcde");        // 15 hex digits
    fs::create_directories(base() / "0123456789ABCDEF");       // upper case
    fs::create_directories(base() / "0123456789abcdef-1.0.0"); // no format
    cache::set_modified_time(base() / "notes", now_ - 365 * 24h);
    const auto report = cache::sweep(base(), policy());
    EXPECT_TRUE(report.entries.empty());
    EXPECT_TRUE(report.warnings.empty());
    EXPECT_TRUE(fs::exists(base() / "daemon.log"));
    EXPECT_TRUE(fs::exists(base() / "notes"));
    EXPECT_TRUE(fs::exists(base() / "0123456789abcde"));
    EXPECT_TRUE(fs::exists(base() / "0123456789ABCDEF"));
    EXPECT_TRUE(fs::exists(base() / "0123456789abcdef-1.0.0"));
}

#if !defined(_WIN32)

TEST_F(CacheSweepTest, ACacheOwnedBySomeoneElseIsSkippedWithAWarning) {
    const fs::path dir = make_cache("theirs", now_ - week - 1h);
    auto p = policy();
    p.owner = static_cast<std::uint32_t>(::geteuid()) + 1; // as seen by another user
    const auto report = cache::sweep(base(), p);
    EXPECT_TRUE(fs::exists(dir / cache::index_file));
    EXPECT_EQ(entry(report, dir).state, CacheState::skipped);
    ASSERT_EQ(report.warnings.size(), 1U);
    EXPECT_NE(report.warnings[0].find(dir.string()), std::string::npos) << report.warnings[0];
    EXPECT_NE(report.warnings[0].find("owned by uid"), std::string::npos) << report.warnings[0];
}

TEST_F(CacheSweepTest, ASymlinkIsSkippedWithAWarningAndItsTargetKept) {
    const fs::path target = scratch_.path() / "elsewhere";
    fs::create_directories(target);
    spit(target / "precious", "not ours\n");
    cache::ensure_private_dir(base());
    const fs::path link = base() / "00000000deadbeef";
    fs::create_directory_symlink(target, link);
    cache::set_modified_time(target, now_ - 365 * 24h);
    const auto report = cache::sweep(base(), policy());
    EXPECT_TRUE(fs::exists(target / "precious"));
    EXPECT_TRUE(fs::is_symlink(link));
    EXPECT_EQ(entry(report, link).state, CacheState::skipped);
    ASSERT_EQ(report.warnings.size(), 1U);
    EXPECT_NE(report.warnings[0].find("symlink"), std::string::npos) << report.warnings[0];
}

TEST_F(CacheSweepTest, ASymlinkedCacheHomeIsNotSwept) {
    const fs::path real = scratch_.path() / "real-ulsp";
    fs::create_directories(scratch_.path() / "xdg");
    const fs::path stale = make_cache("old", now_ - week - 1h);
    fs::rename(base(), real);
    fs::create_directory_symlink(real, base());
    const auto report = cache::sweep(base(), policy());
    EXPECT_TRUE(report.entries.empty());
    ASSERT_EQ(report.warnings.size(), 1U);
    EXPECT_NE(report.warnings[0].find("symlink"), std::string::npos) << report.warnings[0];
    EXPECT_TRUE(fs::exists(real / stale.filename() / cache::index_file));
}

#endif

TEST(EngineCacheTtl, ParsesADurationWithAUnit) {
    using std::chrono::seconds;
    EXPECT_EQ(cache::cache_ttl_from_env(nullptr), cache::default_cache_ttl);
    EXPECT_EQ(cache::default_cache_ttl, seconds{7 * 24 * 3600});
    EXPECT_EQ(cache::cache_ttl_from_env("0"), seconds{0});
    EXPECT_EQ(cache::cache_ttl_from_env("45s"), seconds{45});
    EXPECT_EQ(cache::cache_ttl_from_env("30m"), seconds{30 * 60});
    EXPECT_EQ(cache::cache_ttl_from_env("12h"), seconds{12 * 3600});
    EXPECT_EQ(cache::cache_ttl_from_env("7d"), seconds{7 * 24 * 3600});
    EXPECT_EQ(cache::cache_ttl_from_env("2w"), seconds{14 * 24 * 3600});
}

TEST(EngineCacheTtl, GarbageIsAConfigErrorNamingTheVariable) {
    for (const char* bad : {"", "7", "d", "-1d", "+1d", "1.5d", "7x", "7 d", " 7d", "7dd", "0d",
                            "99999999999999999999d", "9999999999999999w"}) {
        try {
            (void)cache::cache_ttl_from_env(bad);
            ADD_FAILURE() << "accepted '" << bad << "'";
        } catch (const core::ConfigError& e) {
            EXPECT_NE(std::string(e.what()).find("ULSP_CACHE_TTL"), std::string::npos) << e.what();
        }
    }
}

} // namespace
} // namespace ulsp::test
