// The real kernel feed (label `integration`, Linux lane): files written the
// way an agent writes them — straight to disk, no protocol signal — are in
// the table once `settle` returns. inotify queues an event before the writing
// syscall returns, so no wait is needed or used.
#include "../core/temp_dir.hpp"
#include "engine/core/clock.hpp"
#include "engine/watch/watcher.hpp"
#include "engine/workspace/workspace.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;

struct Fixture {
    ulsp::test::TempDir dir;
    ulsp::core::BackgroundPool pool{2};
    ulsp::core::SystemClock clock;

    Workspace open() {
        return Workspace(dir.path(), pool, clock, ulsp::watch::make_native_watcher(dir.path()),
                         GitEnv{});
    }

    void file(const std::string& rel, const std::string& text) const {
        fs::create_directories((dir.path() / rel).parent_path());
        std::ofstream(dir.path() / rel, std::ios::binary) << text;
    }
};

TEST(EngineInotify, WritesCreatesAndDeletesAreInTheTableAfterSettle) {
    Fixture fx;
    fx.file("src/a.c", "int a;");
    fx.file("src/b.c", "int b;");
    Workspace ws = fx.open();
    const Epoch before = ws.epoch();

    const auto start = std::chrono::steady_clock::now();
    fx.file("src/a.c", "int a = 2;");            // modify
    fx.file("src/new/deep/c.c", "int c;");       // create inside brand-new directories
    fs::remove(fx.dir.path() / "src" / "b.c");   // delete
    fx.file("node_modules/pkg/x.js", "ignored"); // excluded by default
    const SettleResult settled = ws.settle(before);
    const auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_GT(settled.epoch, before);
    EXPECT_EQ(settled.changed,
              (std::vector<std::string>{"src/a.c", "src/b.c", "src/new/deep/c.c"}));
    EXPECT_EQ(ws.files().hash(*ws.files().find("src/a.c")), ulsp::core::hash128("int a = 2;"));
    EXPECT_FALSE(ws.files().find("src/b.c"));
    EXPECT_FALSE(ws.files().find("node_modules/pkg/x.js"));
    EXPECT_EQ(ws.status().watch, WorkspaceStatus::Watch::ok);
    std::printf("[ perf ] write -> settled: %.1f ms\n",
                std::chrono::duration<double, std::milli>(elapsed).count());

    // The new directories are watched now: a later write inside them is seen.
    fx.file("src/new/deep/c.c", "int c = 3;");
    const SettleResult again = ws.settle(settled.epoch);
    EXPECT_EQ(again.changed, (std::vector<std::string>{"src/new/deep/c.c"}));
}

TEST(EngineInotify, MoveIsARenameAndKeepsTheId) {
    Fixture fx;
    fx.file("a/one.c", "int moved;");
    Workspace ws = fx.open();
    const auto id = *ws.files().find("a/one.c");
    fs::create_directories(fx.dir.path() / "b");
    fs::rename(fx.dir.path() / "a" / "one.c", fx.dir.path() / "b" / "two.c");
    const SettleResult settled = ws.settle();
    EXPECT_EQ(settled.changed, (std::vector<std::string>{"a/one.c", "b/two.c"}));
    EXPECT_EQ(ws.files().find("b/two.c"), id);
}

TEST(EngineInotify, MovedDirectoryKeepsBeingWatchedUnderItsNewName) {
    Fixture fx;
    fx.file("old/f.c", "int f;");
    Workspace ws = fx.open();
    fs::rename(fx.dir.path() / "old", fx.dir.path() / "new");
    const SettleResult moved = ws.settle();
    EXPECT_EQ(moved.changed, (std::vector<std::string>{"new/f.c", "old/f.c"}));
    fx.file("new/f.c", "int f = 1;");
    const SettleResult edited = ws.settle(moved.epoch);
    EXPECT_EQ(edited.changed, (std::vector<std::string>{"new/f.c"}))
        << "the watch followed the inode to its new path";
}

TEST(EngineInotify, IdleSettleIsANoOp) {
    Fixture fx;
    fx.file("a.c", "a");
    Workspace ws = fx.open();
    const SettleResult idle = ws.settle();
    EXPECT_EQ(idle.epoch, ws.epoch());
    EXPECT_TRUE(idle.changed.empty());
}

} // namespace
