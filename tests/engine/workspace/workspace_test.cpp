#include "../core/temp_dir.hpp"
#include "engine/core/error.hpp"
#include "engine/workspace/defaults.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace ulsp::workspace;
using ulsp::test::FakeKernel;

struct Fixture {
    ulsp::test::TempDir dir;
    ulsp::core::BackgroundPool pool{2};
    ulsp::core::FakeClock clock;
    FakeKernel kernel;

    Fixture() {
        // Wall time far past any test file's mtime, so entries are not racy.
        clock.advance(std::chrono::hours(24 * 365 * 100));
    }

    void file(const std::string& rel, const std::string& text) {
        fs::create_directories((dir.path() / rel).parent_path());
        dir.write(rel, text);
    }

    Workspace open(std::stop_token stop = {}) {
        return Workspace(dir.path(), pool, clock, ulsp::test::fake_watcher(kernel),
                         GitEnv{dir.path() / "no-home", {}}, {}, std::move(stop));
    }
};

TEST(EngineWorkspace, OpeningWalksHashesAndWatchesEveryNonIgnoredDirectory) {
    Fixture fx;
    fx.file("src/a.c", "a");
    fx.file("src/sub/b.c", "b");
    fx.file("node_modules/x/y.js", "y");
    const Workspace ws = fx.open();
    EXPECT_EQ(ws.files().live_count(), 2U);
    EXPECT_EQ(ws.epoch(), Epoch(1));
    EXPECT_EQ(fx.kernel.watched, (std::vector<std::string>{"", "src/", "src/sub/"}));
    EXPECT_EQ(ws.status().watch, WorkspaceStatus::Watch::ok);
    EXPECT_EQ(ws.status().full_rescans, 1U);
}

// An edit stages each file in a directory beside it, which comes and goes, or
// stays after a crash. What it holds is never indexed, whichever way the
// backend reports it, and is no change to anyone.
TEST(EngineWorkspace, AStagingDirectoryIsNeitherWalkedNorWatched) {
    Fixture fx;
    fx.file("src/a.c", "a");
    fx.file("src/.ulsp-tmp-1/a.c", "left by a crash");
    Workspace ws = fx.open();
    EXPECT_EQ(ws.files().live_count(), 1U);
    fx.file("src/.ulsp-tmp-2/a.c", "staged");
    fx.kernel.subtree("src/.ulsp-tmp-2/");
    fx.kernel.path("src/.ulsp-tmp-2");
    fx.kernel.path("src/.ulsp-tmp-2/a.c");
    EXPECT_TRUE(ws.settle(ws.epoch()).changed.empty());
    fs::remove_all(fx.dir.path() / "src/.ulsp-tmp-2");
    fx.kernel.subtree("src/.ulsp-tmp-2/");
    EXPECT_TRUE(ws.settle(ws.epoch()).changed.empty());
    EXPECT_EQ(ws.files().live_count(), 1U);
    EXPECT_EQ(ws.epoch(), Epoch(1)) << "nothing to index again";
    EXPECT_EQ(ws.status().full_rescans, 1U);
    EXPECT_EQ(fx.kernel.watched, (std::vector<std::string>{"", "src/"}));
}

TEST(EngineWorkspace, AWriteWithNoProtocolSignalLandsAfterDebounce) {
    Fixture fx;
    fx.file("a.c", "one");
    Workspace ws = fx.open();
    fx.file("a.c", "two");
    fx.kernel.path("a.c");
    fx.kernel.path("a.c"); // one save, several raw events
    ws.pump(0ms);
    EXPECT_EQ(ws.epoch(), Epoch(1)) << "still debouncing";
    fx.clock.advance(ws.config().debounce().quiet); // the configured quiet period
    ws.pump(0ms);
    EXPECT_EQ(ws.epoch(), Epoch(2));
    EXPECT_EQ(ws.files().hash(*ws.files().find("a.c")), ulsp::core::hash128("two"));
}

TEST(EngineWorkspace, WriteNThenQueryImmediatelySeesEveryFileAfterTheRequestFlush) {
    Fixture fx;
    fx.file("src/old.c", "old");
    Workspace ws = fx.open();
    const Epoch before = ws.epoch();
    for (int i = 0; i < 10; ++i) {
        fx.file("src/new" + std::to_string(i) + ".c", "new");
        fx.kernel.path("src/new" + std::to_string(i) + ".c");
    }
    ws.pump(0ms);
    EXPECT_EQ(ws.files().live_count(), 1U) << "still inside the quiet period";

    const SettleResult answered = ws.settle(before);
    EXPECT_EQ(answered.changed.size(), 10U);
    for (int i = 0; i < 10; ++i) {
        const std::string path = "src/new" + std::to_string(i) + ".c";
        EXPECT_NE(ws.files().find(path), std::nullopt) << path;
        EXPECT_NE(std::find(answered.changed.begin(), answered.changed.end(), path),
                  answered.changed.end())
            << path;
    }
    EXPECT_EQ(ws.files().live_count(), 11U);
    EXPECT_EQ(fx.kernel.flushes, 1U) << "one settle, one watcher flush";
}

TEST(EngineWorkspace, SettleCommitsWithoutWaitingAndReportsChangesSinceAnEpoch) {
    Fixture fx;
    fx.file("a.c", "one");
    Workspace ws = fx.open();
    const Epoch before = ws.epoch();
    const auto a = fx.dir.path() / "a.c";
    const auto written_at = fs::last_write_time(a);
    fx.file("a.c", "two");
    fs::last_write_time(a, written_at); // Same size and timestamp on a coarse filesystem.
    fx.file("b.c", "new");
    fx.kernel.path("a.c");
    fx.kernel.path("b.c");
    const SettleResult settled = ws.settle(before);
    EXPECT_EQ(settled.epoch, Epoch(before.value() + 1));
    EXPECT_EQ(settled.changed, (std::vector<std::string>{"a.c", "b.c"}));
    EXPECT_TRUE(settled.complete);
    EXPECT_EQ(fx.kernel.flushes, 1U);

    const SettleResult idle = ws.settle();
    EXPECT_EQ(idle.epoch, settled.epoch);
    EXPECT_TRUE(idle.changed.empty());
    EXPECT_THROW(static_cast<void>(ws.settle(Epoch(99))), ulsp::core::ProtocolError);
}

// A stopped walk returns only what it had listed. Taken as the directory's
// contents, every file it did not reach would be recorded as deleted.
TEST(EngineWorkspace, AStoppedRescanNeverRecordsFilesAsDeleted) {
    Fixture fx;
    fx.file("a.c", "a");
    fx.file("src/b.c", "b");
    fx.file("src/sub/c.c", "c");
    std::stop_source stop;
    Workspace ws = fx.open(stop.get_token());
    const Epoch before = ws.epoch();
    stop.request_stop();

    fx.kernel.overflow(); // rescans from the root
    EXPECT_THROW(static_cast<void>(ws.settle()), ulsp::core::Cancelled);
    fx.kernel.subtree("src/");
    EXPECT_THROW(static_cast<void>(ws.settle()), ulsp::core::Cancelled);

    EXPECT_EQ(ws.epoch(), before);
    EXPECT_EQ(ws.files().live_count(), 3U);
    for (const char* path : {"a.c", "src/b.c", "src/sub/c.c"}) {
        EXPECT_TRUE(ws.files().find(path).has_value()) << path;
    }
}

TEST(EngineWorkspace, AStoppedRereadNeverRecordsFilesAsDeletedOrUnreadable) {
    Fixture fx;
    fx.file("a.c", "one");
    std::stop_source stop;
    Workspace ws = fx.open(stop.get_token());
    stop.request_stop();
    fx.file("a.c", "two");
    fx.kernel.path("a.c"); // no walk: the content read is what stops
    EXPECT_THROW(static_cast<void>(ws.settle()), ulsp::core::Cancelled);
    EXPECT_EQ(ws.files().hash(*ws.files().find("a.c")), ulsp::core::hash128("one"));
    EXPECT_TRUE(ws.status().problems.empty());
}

TEST(EngineWorkspace, OpeningUnderAStopIsCancelledNotAnEmptyWorkspace) {
    Fixture fx;
    fx.file("a.c", "a");
    std::stop_source stop;
    stop.request_stop();
    EXPECT_THROW(static_cast<void>(fx.open(stop.get_token())), ulsp::core::Cancelled);
}

TEST(EngineWorkspace, TouchWithoutChangeDoesNotReindex) {
    Fixture fx;
    fx.file("a.c", "same");
    Workspace ws = fx.open();
    const auto id = *ws.files().find("a.c");
    fs::last_write_time(fx.dir.path() / "a.c",
                        fs::last_write_time(fx.dir.path() / "a.c") + std::chrono::hours(1));
    const auto generation = ws.generations().current(id);
    fx.kernel.path("a.c");
    const SettleResult settled = ws.settle();
    EXPECT_TRUE(settled.changed.empty());
    EXPECT_EQ(ws.epoch(), Epoch(1)) << "a touch is not a change";
    EXPECT_EQ(ws.generations().current(id), generation) << "no in-flight work superseded";
}

TEST(EngineWorkspace, RenameKeepsTheFileIdAndReportsBothPaths) {
    Fixture fx;
    fx.file("old.c", "int moved;");
    Workspace ws = fx.open();
    const auto id = *ws.files().find("old.c");
    fs::create_directories(fx.dir.path() / "dir");
    fs::rename(fx.dir.path() / "old.c", fx.dir.path() / "dir" / "new.c");
    fx.kernel.path("old.c");
    fx.kernel.subtree("dir/");
    const SettleResult settled = ws.settle();
    EXPECT_EQ(settled.changed, (std::vector<std::string>{"dir/new.c", "old.c"}));
    EXPECT_EQ(ws.files().find("dir/new.c"), id);
    EXPECT_FALSE(ws.files().find("old.c"));
    EXPECT_EQ(fx.kernel.watched.back(), "dir/") << "a new directory is watched";
}

TEST(EngineWorkspace, DeletedDirectoryRemovesEverythingUnderIt) {
    Fixture fx;
    fx.file("gone/a.c", "a");
    fx.file("gone/deep/b.c", "b");
    fx.file("kept.c", "k");
    Workspace ws = fx.open();
    fs::remove_all(fx.dir.path() / "gone");
    fx.kernel.path("gone"); // a backend that cannot tell it was a directory
    const SettleResult settled = ws.settle();
    EXPECT_EQ(settled.changed, (std::vector<std::string>{"gone/a.c", "gone/deep/b.c"}));
    EXPECT_EQ(ws.files().live_count(), 1U);
}

TEST(EngineWorkspace, OverflowRescansEverythingAndReportsDegraded) {
    Fixture fx;
    fx.file("a.c", "a");
    Workspace ws = fx.open();
    fx.file("missed.c", "the event for this write was lost");
    fx.kernel.overflow();
    const SettleResult settled = ws.settle();
    EXPECT_EQ(settled.changed, (std::vector<std::string>{"missed.c"}));
    EXPECT_EQ(ws.status().watch, WorkspaceStatus::Watch::degraded);
    EXPECT_EQ(ws.status().overflows, 1U);
    EXPECT_EQ(ws.status().full_rescans, 2U);
    EXPECT_NE(ws.status().degraded_reason.find("lost events"), std::string::npos);
}

TEST(EngineWorkspace, WatchLimitIsDegradedWithPeriodicRescans) {
    Fixture fx;
    fx.file("a/x.c", "x");
    fx.file("b/y.c", "y");
    fx.kernel.watch_limit = 2;
    Workspace ws = fx.open();
    EXPECT_TRUE(ws.status().watch_limit_reached);
    EXPECT_EQ(ws.status().watch, WorkspaceStatus::Watch::degraded);
    EXPECT_NE(ws.status().degraded_reason.find("max_user_watches"), std::string::npos);

    fx.file("b/unwatched.c", "no event will ever come for this");
    ws.pump(0ms);
    EXPECT_EQ(ws.epoch(), Epoch(1));
    fx.clock.advance(Workspace::degraded_rescan_interval);
    ws.pump(0ms); // schedules the periodic rescan
    fx.clock.advance(ws.config().debounce().quiet);
    ws.pump(0ms);
    EXPECT_TRUE(ws.files().find("b/unwatched.c")) << "the periodic rescan found it";
}

TEST(EngineWorkspace, GitignoreEditRescansWithTheNewRules) {
    Fixture fx;
    fs::create_directories(fx.dir.path() / ".git");
    fx.file("a.log", "log");
    fx.file("a.c", "c");
    Workspace ws = fx.open();
    EXPECT_TRUE(ws.files().find("a.log"));
    fx.file(".gitignore", "*.log\n");
    fx.kernel.path(".gitignore");
    const SettleResult settled = ws.settle();
    EXPECT_FALSE(ws.files().find("a.log"));
    EXPECT_EQ(settled.changed, (std::vector<std::string>{".gitignore", "a.log"}));
}

TEST(EngineWorkspace, IgnoredAndOversizedPathsNeverEnterTheTable) {
    Fixture fx;
    fs::create_directories(fx.dir.path() / ".git");
    fx.file(".gitignore", "secret/\n");
    Workspace ws = fx.open();
    fx.file("secret/x.c", "x");
    fx.file("big.bin", std::string(max_index_bytes + 1, 'b'));
    fx.file("node_modules/m.js", "m");
    fx.kernel.path("secret/x.c");
    fx.kernel.path("big.bin");
    fx.kernel.path("node_modules/m.js");
    const SettleResult settled = ws.settle();
    EXPECT_TRUE(settled.changed.empty());
    EXPECT_EQ(ws.files().live_count(), 1U); // .gitignore
}

TEST(EngineWorkspace, WorkspaceInsideARepoHonoursAncestorGitignore) {
    Fixture fx;
    fs::create_directories(fx.dir.path() / ".git");
    fx.file(".gitignore", "*.gen\n/pkg/skip/\n");
    fx.file("pkg/a.c", "a");
    fx.file("pkg/a.gen", "g");
    fx.file("pkg/skip/b.c", "b");
    const Workspace ws(fx.dir.path() / "pkg", fx.pool, fx.clock,
                       ulsp::test::fake_watcher(fx.kernel), GitEnv{});
    EXPECT_TRUE(ws.files().find("a.c")) << "paths are relative to the workspace root";
    EXPECT_FALSE(ws.files().find("a.gen"));
    EXPECT_FALSE(ws.files().find("skip/b.c")) << "an anchored ancestor rule";
    EXPECT_EQ(ws.files().live_count(), 1U);
}

TEST(EngineWorkspace, InteractiveFilesSupersedeBackgroundWork) {
    Fixture fx;
    fx.file("a.c", "a");
    Workspace ws = fx.open();
    const auto id = *ws.files().find("a.c");
    const auto ticket = ws.generations().begin(id);
    ws.set_interactive("a.c", true);
    EXPECT_TRUE(ticket.stop.stop_requested()) << "background job for a now-open file stops";
    EXPECT_FALSE(ws.generations().is_current(ticket));
}

TEST(EngineWorkspace, InvalidConfigFailsToOpen) {
    Fixture fx;
    fx.file("ulsp.toml", "[index]\nexclud = []\n");
    EXPECT_THROW(static_cast<void>(fx.open()), ulsp::core::ConfigError);
}

} // namespace
