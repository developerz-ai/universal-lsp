// The real kernel feed under the bursts mature watchers are built around
// (label `integration`, Linux lane): a queue overflow, a git checkout, an
// editor's atomic save, renames. Nothing here sends an edit signal — the files
// are written the way an agent writes them — and nothing sleeps: inotify
// queues an event before the writing syscall returns.
#include "../core/temp_dir.hpp"
#include "engine/core/clock.hpp"
#include "engine/watch/watcher.hpp"
#include "engine/workspace/workspace.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace ulsp::workspace;

template <typename ClockT>
struct Fixture {
    ulsp::test::TempDir dir;
    ulsp::core::BackgroundPool pool{2};
    ClockT clock;

    Workspace open() {
        return Workspace(dir.path(), pool, clock, ulsp::watch::make_native_watcher(dir.path()),
                         GitEnv{dir.path() / "no-home", {}});
    }

    fs::path at(const std::string& rel) const { return dir.path() / rel; }

    void file(const std::string& rel, const std::string& text) const {
        fs::create_directories(at(rel).parent_path());
        std::ofstream(at(rel), std::ios::binary) << text;
    }

    /// What `git init` leaves: enough for the engine to see a repository.
    void git_init() const {
        file(".git/HEAD", "ref: refs/heads/main\n");
        fs::create_directories(at(".git/info"));
    }

    /// git replaces its state files by lock-and-rename, never in place.
    void git_writes(const std::string& name, const std::string& text) const {
        file(".git/" + name + ".lock", text);
        fs::rename(at(".git/" + name + ".lock"), at(".git/" + name));
    }
};

using RealTime = Fixture<ulsp::core::SystemClock>;

std::uint64_t queue_limit() {
    std::ifstream in("/proc/sys/fs/inotify/max_queued_events");
    std::uint64_t limit = 0;
    in >> limit;
    return limit;
}

TEST(EngineInotifyBursts, QueueOverflowRescansAndIsReportedNeverAStaleIndex) {
    const std::uint64_t limit = queue_limit();
    if (limit == 0 || limit > 200'000) {
        GTEST_SKIP() << "fs.inotify.max_queued_events=" << limit << " is too large to overflow";
    }
    RealTime fx;
    fx.file("a.c", "int a;");
    fx.file("churn.c", "int churn;");
    Workspace ws = fx.open();
    ASSERT_EQ(ws.status().watch, WorkspaceStatus::Watch::ok);

    // Nobody reads the queue while this runs, so the kernel drops what does
    // not fit and leaves one IN_Q_OVERFLOW. Each rename is two events.
    for (std::uint64_t i = 0; i <= limit / 2; ++i) {
        fs::rename(fx.at("churn.c"), fx.at("churn2.c"));
        fs::rename(fx.at("churn2.c"), fx.at("churn.c"));
    }
    fx.file("a.c", "int a = 2;"); // these two events are among the dropped ones
    fx.file("late/b.c", "int b;");
    const SettleResult settled = ws.settle();

    EXPECT_EQ(ws.status().overflows, 1U);
    EXPECT_EQ(ws.status().watch, WorkspaceStatus::Watch::degraded);
    EXPECT_NE(ws.status().degraded_reason.find("overflow"), std::string::npos)
        << ws.status().degraded_reason;
    EXPECT_EQ(ws.status().full_rescans, 2U) << "the opening walk, then one for the overflow";
    EXPECT_EQ(settled.changed, (std::vector<std::string>{"a.c", "late/b.c"}));
    EXPECT_EQ(ws.files().hash(*ws.files().find("a.c")), ulsp::core::hash128("int a = 2;"));

    // The rescan watched the directory the lost events created.
    fx.file("late/b.c", "int b = 1;");
    EXPECT_EQ(ws.settle(settled.epoch).changed, (std::vector<std::string>{"late/b.c"}));
}

TEST(EngineInotifyBursts, ACheckoutIsOneRescanNotOneCheckPerFile) {
    RealTime fx;
    fx.git_init();
    for (int i = 0; i < 40; ++i) {
        fx.file("src/f" + std::to_string(i) + ".c", "int v" + std::to_string(i) + ";");
    }
    Workspace ws = fx.open();
    ASSERT_EQ(ws.status().full_rescans, 1U);
    const Epoch before = ws.epoch();

    // `git checkout other`: files rewritten, removed and added, the index
    // churned, HEAD moved last.
    for (int i = 0; i < 20; ++i) {
        fx.file("src/f" + std::to_string(i) + ".c", "long v" + std::to_string(i) + ";");
    }
    for (int i = 30; i < 40; ++i) {
        fs::remove(fx.at("src/f" + std::to_string(i) + ".c"));
    }
    fx.file("src/new/g.c", "int g;");
    fx.git_writes("index", "DIRC");
    fx.git_writes("HEAD", "ref: refs/heads/other\n");
    const SettleResult settled = ws.settle(before);

    EXPECT_EQ(ws.status().full_rescans, 2U) << "HEAD moved: one batched rescan";
    EXPECT_EQ(ws.status().watch, WorkspaceStatus::Watch::ok) << "a checkout loses no events";
    EXPECT_EQ(settled.changed.size(), 31U);
    EXPECT_EQ(ws.files().live_count(), 31U);
    EXPECT_EQ(ws.files().hash(*ws.files().find("src/f7.c")), ulsp::core::hash128("long v7;"));
    EXPECT_FALSE(ws.files().find("src/f35.c"));
    EXPECT_TRUE(ws.files().find("src/new/g.c"));
}

TEST(EngineInotifyBursts, GitsOwnBookkeepingIsNotARescan) {
    RealTime fx;
    fx.git_init();
    fx.file("a.c", "int a;");
    Workspace ws = fx.open();

    // `git add` and `git commit` on a branch: the index, a ref, an object, a log.
    fx.git_writes("index", "DIRC");
    fx.git_writes("refs/heads/main", "0123456789abcdef\n");
    fx.file(".git/objects/01/23456789abcdef", "blob");
    fx.file(".git/logs/HEAD", "commit\n");
    fx.file(".git/COMMIT_EDITMSG", "message\n");
    const SettleResult idle = ws.settle();
    EXPECT_TRUE(idle.changed.empty());
    EXPECT_EQ(idle.epoch, Epoch(1));

    fx.file("a.c", "int a = 1;");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"a.c"}));
    EXPECT_EQ(ws.status().full_rescans, 1U) << "only the opening walk";
}

TEST(EngineInotifyBursts, AnEditedInfoExcludeReDecidesWhatIsIgnored) {
    RealTime fx;
    fx.git_init();
    fx.file("a.c", "int a;");
    fx.file("a.gen", "generated");
    Workspace ws = fx.open();
    ASSERT_TRUE(ws.files().find("a.gen"));

    fx.file(".git/info/exclude", "*.gen\n");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"a.gen"}));
    EXPECT_FALSE(ws.files().find("a.gen"));

    fx.file(".git/info/exclude", "");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"a.gen"}));
    EXPECT_TRUE(ws.files().find("a.gen"));
}

// `.git/info` is not always there at startup (a bare-bones clone, a repository
// made by a tool), and git may replace it. Its watch is taken when it appears.
TEST(EngineInotifyBursts, AnInfoDirectoryCreatedLaterIsWatchedFromThenOn) {
    RealTime fx;
    fx.file(".git/HEAD", "ref: refs/heads/main\n"); // no .git/info yet
    fx.file("a.c", "int a;");
    fx.file("a.gen", "generated");
    Workspace ws = fx.open();
    ASSERT_TRUE(ws.files().find("a.gen"));

    // Created and written before anyone polls: the rescan reads the rules.
    fx.file(".git/info/exclude", "*.gen\n");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"a.gen"}));

    // A later edit arrives through the watch taken then.
    fx.file(".git/info/exclude", "");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"a.gen"}));
    EXPECT_TRUE(ws.files().find("a.gen"));

    // Replaced: the old watch died with the old directory.
    fs::remove_all(fx.at(".git/info"));
    static_cast<void>(ws.settle());
    fx.file(".git/info/exclude", "*.gen\n");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"a.gen"}));
    fx.file(".git/info/exclude", "*.c\n");
    EXPECT_EQ(ws.settle().changed, (std::vector<std::string>{"a.c", "a.gen"}));
}

TEST(EngineInotifyBursts, AnAtomicSaveIsOneChangeToTheRealFile) {
    RealTime fx;
    fx.file("a.c", "int a;");
    Workspace ws = fx.open();
    const auto id = *ws.files().find("a.c");

    // Write a temporary beside the file, rename it over (most editors, every
    // formatter, an agent's write tool).
    fx.file("a.c.tmp.4242", "int a = 1;");
    fs::rename(fx.at("a.c.tmp.4242"), fx.at("a.c"));
    const SettleResult renamed_over = ws.settle();
    EXPECT_EQ(renamed_over.changed, (std::vector<std::string>{"a.c"}));
    EXPECT_EQ(ws.files().find("a.c"), id);

    // Vim: probe the directory with a file named 4913, move the original to a
    // backup, write the new file, delete the backup.
    fx.file("4913", "");
    fs::remove(fx.at("4913"));
    fs::rename(fx.at("a.c"), fx.at("a.c~"));
    fx.file("a.c", "int a = 2;");
    fs::remove(fx.at("a.c~"));
    const SettleResult vim = ws.settle(renamed_over.epoch);
    EXPECT_EQ(vim.changed, (std::vector<std::string>{"a.c"}));
    EXPECT_EQ(ws.files().find("a.c"), id) << "the file kept its identity through the save";
    EXPECT_EQ(ws.files().hash(id), ulsp::core::hash128("int a = 2;"));
    EXPECT_EQ(ws.files().live_count(), 1U);
}

TEST(EngineInotifyBursts, ASaveThatWritesTheSameBytesIsNoChange) {
    RealTime fx;
    fx.file("a.c", "int a;");
    Workspace ws = fx.open();
    fx.file("a.c.tmp", "int a;");
    fs::rename(fx.at("a.c.tmp"), fx.at("a.c")); // a new inode, a new mtime, the same content
    const SettleResult settled = ws.settle();
    EXPECT_TRUE(settled.changed.empty());
    EXPECT_EQ(settled.epoch, Epoch(1));
}

TEST(EngineInotifyBursts, AMovedDirectoryKeepsEveryFileId) {
    RealTime fx;
    fx.file("old/one.c", "int one;");
    fx.file("old/deep/two.c", "int two;");
    Workspace ws = fx.open();
    const auto one = *ws.files().find("old/one.c");
    const auto two = *ws.files().find("old/deep/two.c");
    fs::rename(fx.at("old"), fx.at("new"));
    static_cast<void>(ws.settle());
    EXPECT_EQ(ws.files().find("new/one.c"), one);
    EXPECT_EQ(ws.files().find("new/deep/two.c"), two);
    EXPECT_EQ(ws.files().live_count(), 2U);
}

TEST(EngineInotifyBursts, ACaseOnlyRenameMovesThePathAndKeepsTheId) {
    RealTime fx;
    fx.file("readme.md", "# hi");
    Workspace ws = fx.open();
    const auto id = *ws.files().find("readme.md");
    fs::rename(fx.at("readme.md"), fx.at("README.md"));
    const SettleResult settled = ws.settle();
    EXPECT_EQ(settled.changed, (std::vector<std::string>{"README.md", "readme.md"}));
    EXPECT_EQ(ws.files().find("README.md"), id);
    EXPECT_FALSE(ws.files().find("readme.md"));
}

// The primary user: an agent writes to disk, sends nothing, and never calls
// `settle`. The owner's `pump` alone must index the write, after the quiet
// period and no later than max_wait — time is injected, the kernel is real.
TEST(EngineInotifyBursts, AWriteWithNoEditSignalIsIndexedWithinTheDebounceBudget) {
    Fixture<ulsp::core::FakeClock> fx;
    fx.clock.advance(std::chrono::hours(24 * 365 * 100));
    fx.file("a.c", "int a;");
    Workspace ws = fx.open();
    const auto quiet = ws.config().debounce().quiet;
    const auto max_wait = ws.config().debounce().max_wait;

    fx.file("a.c", "int a = 1;");
    ws.pump(0ms);
    EXPECT_EQ(ws.epoch(), Epoch(1)) << "still inside the quiet period";
    fx.clock.advance(quiet);
    ws.pump(0ms);
    EXPECT_EQ(ws.epoch(), Epoch(2)) << "one quiet period after the write, with no settle";
    EXPECT_EQ(ws.files().hash(*ws.files().find("a.c")), ulsp::core::hash128("int a = 1;"));

    // A writer that never goes quiet is still indexed by max_wait.
    const auto step = quiet / 2;
    std::chrono::milliseconds waited{0};
    for (int i = 0; ws.epoch() == Epoch(2) && waited <= max_wait; ++i) {
        fx.file("a.c", "int a = " + std::to_string(100 + i) + ";");
        ws.pump(0ms);
        fx.clock.advance(step);
        waited += step;
    }
    ws.pump(0ms);
    EXPECT_EQ(ws.epoch(), Epoch(3));
    EXPECT_LE(waited, max_wait + step);
}

} // namespace
