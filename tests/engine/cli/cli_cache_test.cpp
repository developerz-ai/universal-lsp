// `ulsp cache ls|prune` and the CLI's automatic, rate-limited sweep, in
// process against a scratch XDG cache home (docs/engine/cli.md, "Cache").
#include "cli_fixture.hpp"
#include "engine/cache/marker.hpp"
#include "engine/cache/snapshot_export.hpp"
#include "engine/cache/sweep.hpp"
#include "engine/cache/usage.hpp"
#include "engine/session/cache_writer.hpp"
#include "engine/version.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <set>

namespace ulsp::test {
namespace {

using namespace std::chrono_literals;

class CliCacheTest : public CliFixture {
protected:
    /// A cache for workspace `name` (made here), last used `age` ago.
    fs::path other_cache(const std::string& name, std::chrono::seconds age) const {
        const fs::path root = scratch_.path() / name;
        fs::create_directories(root);
        const fs::path dir = cache::cache_dir_for(root, cache_env());
        cache::ensure_private_dir(dir);
        spit(dir / cache::index_file, std::string(4096, 'x'));
        cache::write_usage(dir, fs::canonical(root), *cache::root_identity(root),
                           std::chrono::system_clock::now() - age);
        return dir;
    }
};

TEST_F(CliCacheTest, SnapshotCopiesDoNotCreateLocksInTheirSource) {
    ASSERT_EQ(run({"init"}).exit, cli::Exit::ok);
    const auto source = scratch_.path() / "snapshot";
    const auto dest = scratch_.path() / "copy";
    const auto exported = run({"index", "snapshot", source.string()});
    ASSERT_EQ(exported.exit, cli::Exit::ok) << exported.err;
    ASSERT_FALSE(fs::exists(source / "lock"));
    EXPECT_NO_THROW(static_cast<void>(cache::export_snapshot(source, dest, {})));
    EXPECT_TRUE(fs::exists(dest / cache::index_file));
    EXPECT_FALSE(fs::exists(source / "lock"));
}

/// Spoils the second half of each pack of `cache`, as a disk or a file server does.
void damage(const fs::path& cache) {
    for (const auto& file : fs::directory_iterator(cache)) {
        if (file.path().filename().string().starts_with("pack-")) {
            auto bytes = slurp(file.path());
            std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(bytes.size() / 2), bytes.end(),
                      'x');
            spit(file.path(), bytes);
        }
    }
}

// What was damaged was found after the files were looked at, and none had changed: `init` said
// "indexed 0 files" with exit 0, and left no index at all.
TEST_F(CliCacheTest, InitBuildsADamagedIndexAnew) {
    ASSERT_EQ(run({"init"}).exit, cli::Exit::ok);
    damage(cache_dir());
    const auto anew = run({"init"});
    EXPECT_EQ(anew.exit, cli::Exit::ok) << anew.err;
    EXPECT_EQ(anew.out.find("indexed 0 files"), std::string::npos) << anew.out;
    const auto answer = run({"relations", "parseConfig"});
    EXPECT_EQ(answer.exit, cli::Exit::ok) << answer.err;
}

// As one does that a full disk ends half way: what was there took the space, and the next try found
// a directory that is not empty.
TEST_F(CliCacheTest, ASnapshotThatFailsLeavesNothingInItsDirectory) {
    ASSERT_EQ(run({"init"}).exit, cli::Exit::ok);
    damage(cache_dir());
    const auto to = scratch_.path() / "snapshot";
    EXPECT_EQ(run({"index", "snapshot", to.string()}).exit, cli::Exit::unusable);
    EXPECT_TRUE(!fs::exists(to) || fs::is_empty(to));
    ASSERT_EQ(run({"init"}).exit, cli::Exit::ok);
    const auto again = run({"index", "snapshot", to.string()});
    EXPECT_EQ(again.exit, cli::Exit::ok) << again.err;
}

// It was empty when the export began, and whatever was in it at the end went.
TEST_F(CliCacheTest, WhatSomebodySavesBesideASnapshotThatFailsStays) {
    // The index of a worktree asks the main one for facts while it is read: somebody saves then.
    fs::create_directories(repo() / ".git" / "worktrees" / "wt");
    spit(repo() / ".git" / "HEAD", "ref: refs/heads/main\n");
    spit(repo() / ".git" / "worktrees" / "wt" / "commondir", "../..\n");
    const fs::path tree = scratch_.path() / "wt";
    copy_tree(ULSP_POLYGLOT_FIXTURE, tree);
    spit(tree / ".git", "gitdir: " + (repo() / ".git" / "worktrees" / "wt").string() + "\n");
    ASSERT_EQ(run({"init"}).exit, cli::Exit::ok);
    ASSERT_EQ(run({"init", tree.string()}).exit, cli::Exit::ok);

    const auto to = scratch_.path() / "snapshot";
    // One whose facts nobody has is of no use to who starts from it.
    const auto nobody = [](const analysis::extract::FactsKey&) {
        return std::shared_ptr<const indexer::Extracted>();
    };
    EXPECT_THROW(static_cast<void>(
                     cache::export_snapshot(cache::cache_dir_for(tree, cache_env()), to, nobody)),
                 cache::CacheRejected);
    EXPECT_TRUE(fs::is_empty(to));
    const auto save_and_fail =
        [&](const analysis::extract::FactsKey&) -> std::shared_ptr<const indexer::Extracted> {
        spit(to / "notes.txt", "mine");
        throw core::IoError("test", "the main index is gone", "none");
    };
    EXPECT_THROW(static_cast<void>(cache::export_snapshot(cache::cache_dir_for(tree, cache_env()),
                                                          to, save_and_fail)),
                 core::IoError);
    EXPECT_EQ(slurp(to / "notes.txt"), "mine");
    EXPECT_FALSE(fs::exists(to / cache::index_file));
}

TEST_F(CliCacheTest, LsWithNoCacheSaysSo) {
    const auto r = run({"cache", "ls"});
    EXPECT_EQ(r.exit, cli::Exit::ok) << r.err;
    EXPECT_NE(r.out.find("no caches"), std::string::npos) << r.out;
}

TEST_F(CliCacheTest, LsListsEachCacheWithItsRootSizeAgeAndState) {
    ASSERT_EQ(run({"init"}).exit, cli::Exit::ok);
    const fs::path old = other_cache("old", 30 * 24h);
    const auto r = run({"cache", "ls"});
    EXPECT_EQ(r.exit, cli::Exit::ok) << r.err;
    EXPECT_NE(r.out.find(cache_dir().filename().string()), std::string::npos) << r.out;
    EXPECT_NE(r.out.find(fs::canonical(repo()).string()), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("fresh"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("stale"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("30d ago"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("ulsp " ULSP_VERSION_STRING), std::string::npos) << r.out;
    EXPECT_TRUE(fs::exists(old)) << "ls deletes nothing";

    const auto json = run({"cache", "ls", "--json"});
    ASSERT_EQ(json.exit, cli::Exit::ok) << json.err;
    const auto doc = json.json();
    EXPECT_EQ(doc.root().require("status").as_string(), "ok");
    const auto caches = doc.root().require("data").require("caches").elements();
    ASSERT_EQ(caches.size(), 2U);
    for (const auto& c : caches) {
        EXPECT_FALSE(c.require("dir").as_string().empty());
        EXPECT_GT(c.require("bytes").as_int(), 0);
        EXPECT_GT(c.require("last_used").as_int(), 0);
        const auto state = c.require("state").as_string();
        EXPECT_TRUE(state == "fresh" || state == "stale") << state;
    }
}

// The daemon answers from its first index before the file is written.
TEST_F(CliCacheTest, AnIndexADaemonIsStillBuildingIsNotAskedForAgain) {
    cache::ensure_private_dir(cache_dir());
    {
        session::CacheWriterLock daemon(cache_dir());
        ASSERT_TRUE(daemon.try_acquire());
        const auto r = run({"search", "weigh"});
        EXPECT_EQ(r.exit, cli::Exit::unusable);
        EXPECT_NE(r.err.find("yet: a running ulsp is building it"), std::string::npos) << r.err;
        EXPECT_EQ(r.err.find("ulsp init"), std::string::npos) << r.err;
    }
    const auto left = run({"search", "weigh"}); // killed before it wrote one
    EXPECT_EQ(left.exit, cli::Exit::unusable);
    EXPECT_NE(left.err.find("ulsp init"), std::string::npos) << left.err;
}

// npx beside an installed binary, an upgrade, a rollback: each version finds its
// index as it left it, and says whose the other one is instead of misreading it.
TEST_F(CliCacheTest, TwoVersionsOnOneRepositoryLeaveEachOthersIndexAlone) {
    ASSERT_EQ(run({"init"}).exit, cli::Exit::ok);
    const auto name = cache::parse_cache_name(cache_dir().filename().string());
    const fs::path other = cache_dir().parent_path() / (name.value().root + "-0.9.0-f12");
    fs::rename(cache_dir(), other); // only another version has indexed this repository
    cache::write_marker(repo(), {cache::marker_format, "0.9.0", other.string(), 4, true});
    const std::string theirs = slurp(other / cache::index_file);

    const auto before = run({"status"});
    EXPECT_EQ(before.exit, cli::Exit::unusable) << "it is about the index: it builds none";
    EXPECT_NE(before.err.find("no index for"), std::string::npos) << before.err;
    EXPECT_NE(before.err.find(other.filename().string()), std::string::npos) << before.err;
    EXPECT_NE(before.err.find("ulsp sync"), std::string::npos) << before.err;

    ASSERT_EQ(run({"init", "--no-marker"}).exit, cli::Exit::ok);
    EXPECT_EQ(run({"sync", "--no-marker"}).out.find("changed 0 files"), 0U) << "a warm start";
    EXPECT_EQ(slurp(other / cache::index_file), theirs);
    const auto status = run({"status"});
    EXPECT_NE(status.out.find("(complete), written by ulsp 0.9.0 for the cache " + other.string()),
              std::string::npos)
        << status.out;
    EXPECT_NE(run({"doctor"}).out.find("another ulsp version's " + other.filename().string()),
              std::string::npos);
    ASSERT_EQ(run({"sync"}).exit, cli::Exit::ok);
    EXPECT_EQ(run({"status"}).out.find("written by"), std::string::npos) << "the marker is ours";

    const auto listed = run({"cache", "ls", "--json"}).json();
    std::set<std::string> versions;
    for (const auto& c : listed.root().require("data").require("caches").elements()) {
        versions.emplace(c.require("engine_version").as_string());
    }
    EXPECT_EQ(versions, (std::set<std::string>{"0.9.0", version_string()}));
}

TEST_F(CliCacheTest, PruneDryRunNamesWhatWouldGoAndDeletesNothing) {
    const fs::path old = other_cache("old", 30 * 24h);
    const fs::path recent = other_cache("recent", 1h);
    const auto r = run({"cache", "prune", "--dry-run"});
    EXPECT_EQ(r.exit, cli::Exit::ok) << r.err;
    EXPECT_NE(r.out.find("would remove"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find(old.filename().string()), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find(recent.filename().string()), std::string::npos) << r.out;
    EXPECT_TRUE(fs::exists(old / cache::index_file));
}

TEST_F(CliCacheTest, PruneDeletesStaleCachesAndHonoursOlderThan) {
    const fs::path old = other_cache("old", 30 * 24h);
    const fs::path day = other_cache("day", 26h);
    const auto r = run({"cache", "prune"});
    EXPECT_EQ(r.exit, cli::Exit::ok) << r.err;
    EXPECT_FALSE(fs::exists(old));
    EXPECT_TRUE(fs::exists(day));
    EXPECT_EQ(run({"cache", "prune", "--older-than", "1d"}).exit, cli::Exit::ok);
    EXPECT_FALSE(fs::exists(day));
}

TEST_F(CliCacheTest, PruneExitsOneWhenAStaleCacheIsInUse) {
    const fs::path old = other_cache("old", 30 * 24h);
    session::CacheWriterLock writer(old);
    ASSERT_TRUE(writer.try_acquire());
    const auto r = run({"cache", "prune"});
    EXPECT_EQ(r.exit, cli::Exit::verdict_false) << r.out << r.err;
    EXPECT_NE(r.out.find("in use"), std::string::npos) << r.out;
    EXPECT_TRUE(fs::exists(old / cache::index_file));
}

TEST_F(CliCacheTest, ABadDurationOrSubcommandIsAUsageError) {
    EXPECT_EQ(run({"cache", "prune", "--older-than", "soon"}).exit, cli::Exit::usage);
    EXPECT_EQ(run({"cache", "prune", "--older-than", "7"}).exit, cli::Exit::usage);
    EXPECT_EQ(run({"cache", "vacuum"}).exit, cli::Exit::usage);
    EXPECT_EQ(run({"cache"}).exit, cli::Exit::usage);
}

TEST_F(CliCacheTest, AnyVerbSweepsAtMostOnceADay) {
    const fs::path first = other_cache("first", 30 * 24h);
    ASSERT_EQ(run({"init"}).exit, cli::Exit::ok);
    EXPECT_FALSE(fs::exists(first)) << "the first command of the day sweeps";
    EXPECT_TRUE(fs::exists(cache_dir() / cache::index_file)) << "its own cache is fresh";
    const fs::path second = other_cache("second", 30 * 24h);
    ASSERT_EQ(run({"status"}).exit, cli::Exit::ok);
    EXPECT_TRUE(fs::exists(second)) << "rate-limited by " << cache::sweep_stamp_file;
}

} // namespace
} // namespace ulsp::test
