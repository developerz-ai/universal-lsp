// The real kernel feed (label `integration`, Linux lane): files written the
// way an agent writes them — straight to disk, no protocol signal — are in
// the table once `settle` returns. inotify queues an event before the writing
// syscall returns, so no wait is needed or used.
#include "../core/temp_dir.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/handles.hpp"
#include "engine/watch/watcher.hpp"
#include "engine/workspace/workspace.hpp"
#include "watch/inotify.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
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

// `rm -rf` and a new clone, or `git worktree remove` and `add`: the old directory took its watch
// with it, and what stands in its place was never seen, not even a file that was written later.
TEST(EngineInotify, AnotherTreeAtThePlaceOfTheRootIsFound) {
    Fixture fx;
    fx.file("src/a.c", "int a;");
    Workspace ws = fx.open();
    fs::remove_all(fx.dir.path());
    const SettleResult gone = ws.settle(ws.epoch());
    EXPECT_EQ(gone.changed, (std::vector<std::string>{"src/a.c"}));

    fx.file("src/b.c", "int b;");
    fx.file(".git/HEAD", "ref: refs/heads/main\n");
    const SettleResult back = ws.settle(gone.epoch);
    EXPECT_EQ(back.changed, (std::vector<std::string>{"src/b.c"}));
    EXPECT_EQ(ws.status().watch, WorkspaceStatus::Watch::ok) << ws.status().degraded_reason;

    fx.file("src/b.c", "int b = 2;"); // and it is watched
    EXPECT_EQ(ws.settle(back.epoch).changed, (std::vector<std::string>{"src/b.c"}));
}

/// What the watcher says at once: `subtree `, `path src/a.c`.
std::vector<std::string> said(ulsp::watch::Watcher& watcher) {
    using Kind = ulsp::watch::WatchEvent::Kind;
    std::vector<ulsp::watch::WatchEvent> events;
    watcher.poll(std::chrono::milliseconds(0), events);
    std::vector<std::string> out;
    for (const auto& event : events) {
        const std::string kind = event.kind == Kind::path      ? "path "
                                 : event.kind == Kind::subtree ? "subtree "
                                                               : "overflow ";
        if (out.empty() || out.back() != kind + event.path) { // a write is more than one event
            out.push_back(kind + event.path);
        }
    }
    return out;
}

const std::vector<std::string> kNothing;
const std::vector<std::string> kLookAtAll{"subtree "};

TEST(EngineInotify, TheRootIsLookedForUntilItIsADirectoryAgain) {
    const ulsp::test::TempDir dir;
    const fs::path root = dir.path() / "repo";
    fs::create_directory(root);
    const auto watcher = ulsp::watch::make_native_watcher(root);
    watcher->add_directory("");
    fs::remove_all(root);
    EXPECT_EQ(said(*watcher), kLookAtAll);
    EXPECT_EQ(said(*watcher), kNothing) << "it is said once";

    std::ofstream(root) << "a file has the name now";
    EXPECT_EQ(said(*watcher), kNothing);
    fs::remove(root);
    fs::create_directory(root); // back, and gone again before anybody looks
    fs::remove(root);
    EXPECT_EQ(said(*watcher), kNothing);

    fs::create_directory(root);
    fs::permissions(root, fs::perms::none);
    std::error_code denied;
    static_cast<void>(fs::directory_iterator(root, denied));
    if (denied) { // the superuser may read it all the same
        EXPECT_EQ(said(*watcher), kNothing);
        EXPECT_EQ(said(*watcher), kNothing);
    }
    fs::permissions(root, fs::perms::owner_all);
    EXPECT_EQ(said(*watcher), kLookAtAll);
    EXPECT_EQ(said(*watcher), kNothing);
    std::ofstream(root / "a.c") << "int a;";
    EXPECT_EQ(said(*watcher), std::vector<std::string>{"path a.c"});
}

// A tree that moves away takes its watches along. What is written there is none of ours.
TEST(EngineInotify, ARootThatMovedIsNoLongerWatchedWhereItIs) {
    const ulsp::test::TempDir dir;
    const fs::path root = dir.path() / "repo";
    fs::create_directories(root / "src");
    const auto watcher = ulsp::watch::make_native_watcher(root);
    watcher->add_directory("");
    watcher->add_directory("src/");
    fs::rename(root, dir.path() / "away");
    EXPECT_EQ(said(*watcher), kLookAtAll);
    std::ofstream(dir.path() / "away" / "src" / "a.c") << "int a;";
    EXPECT_EQ(said(*watcher), kNothing);

    fs::create_directory(root);
    EXPECT_EQ(said(*watcher), kLookAtAll);
    std::ofstream(dir.path() / "away" / "b.c") << "int b;";
    EXPECT_EQ(said(*watcher), kNothing);
}

/// Stands in a directory, as the shell of whoever works there does, and `ulsp serve --mcp`. The
/// kernel says IN_DELETE_SELF of a directory once nobody is in it, and until then nothing.
ulsp::core::UniqueFd stand_in(const fs::path& dir) {
    ulsp::core::UniqueFd held(::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    EXPECT_TRUE(held.valid());
    return held;
}

TEST(EngineInotify, ARootThatSomebodyStandsInIsGoneAllTheSame) {
    const ulsp::test::TempDir dir;
    const fs::path root = dir.path() / "repo";
    fs::create_directory(root);
    const auto watcher = ulsp::watch::make_native_watcher(root);
    watcher->add_directory("");
    EXPECT_EQ(said(*watcher), kNothing);
    {
        const auto held = stand_in(root);
        fs::remove_all(root);
        EXPECT_EQ(said(*watcher), kLookAtAll);
        EXPECT_EQ(said(*watcher), kNothing) << "it is said once";
        fs::create_directory(root);
        EXPECT_EQ(said(*watcher), kLookAtAll);
        std::ofstream(root / "a.c") << "int a;";
        EXPECT_EQ(said(*watcher), std::vector<std::string>{"path a.c"});
    }
    EXPECT_EQ(said(*watcher), kNothing) << "whoever stood in the old one leaves";
    std::ofstream(root / "a.c") << "int a = 2;";
    EXPECT_EQ(said(*watcher), std::vector<std::string>{"path a.c"});
}

// Between two looks: with somebody in it only its number tells, and with nobody only the event, for
// the number is given out again at once.
TEST(EngineInotify, ATreePutInThePlaceOfTheRootIsSeenAtTheNextLook) {
    for (const bool held : {true, false}) {
        SCOPED_TRACE(held);
        const ulsp::test::TempDir dir;
        const fs::path root = dir.path() / "repo";
        fs::create_directory(root);
        const auto watcher = ulsp::watch::make_native_watcher(root);
        watcher->add_directory("");
        const auto stands = held ? stand_in(root) : ulsp::core::UniqueFd();
        fs::remove_all(root);
        fs::create_directory(root);
        EXPECT_EQ(said(*watcher), kLookAtAll);
        std::ofstream(root / "a.c") << "int a;";
        EXPECT_EQ(said(*watcher), std::vector<std::string>{"path a.c"});

        fs::create_directory(dir.path() / "next");
        fs::remove_all(root);
        fs::rename(dir.path() / "next", root);
        EXPECT_EQ(said(*watcher), kLookAtAll);
        std::ofstream(root / "b.c") << "int b;";
        EXPECT_EQ(said(*watcher), std::vector<std::string>{"path b.c"});
    }
}

TEST(EngineInotify, ARootWhoseParentMovesAwayIsGone) {
    const ulsp::test::TempDir dir;
    const fs::path root = dir.path() / "work" / "repo";
    fs::create_directories(root);
    const auto watcher = ulsp::watch::make_native_watcher(root);
    watcher->add_directory("");
    fs::rename(dir.path() / "work", dir.path() / "old");
    EXPECT_EQ(said(*watcher), kLookAtAll);
    fs::create_directories(root);
    EXPECT_EQ(said(*watcher), kLookAtAll);
}

/// A watcher of `root`, asked to watch it, where `change` happens once, between its look at the
/// place and the watch.
std::unique_ptr<ulsp::watch::Watcher> watched_during(const fs::path& root,
                                                     std::function<void()> change) {
    auto watcher = ulsp::watch::make_inotify_watcher(
        root, [once = std::move(change)](const fs::path& at) mutable {
            auto place = ulsp::watch::look_at_root(at);
            if (const auto now = std::exchange(once, nullptr)) {
                now();
            }
            return place;
        });
    watcher->add_directory("");
    return watcher;
}

/// It says what is written in `root`, and that the directory around it moved, of which no event is.
void expect_watched(ulsp::watch::Watcher& watcher, const fs::path& root) {
    std::ofstream(root / "a.c") << "int a;";
    EXPECT_EQ(said(watcher), std::vector<std::string>{"path a.c"});
    const fs::path around = root.parent_path();
    fs::rename(around, around.parent_path() / "away");
    EXPECT_EQ(said(watcher), kLookAtAll);
    EXPECT_EQ(said(watcher), kNothing);
}

// `git worktree add` between the two: the watch was on the new directory, with no number to
// compare, so nothing was looked for when it went.
TEST(EngineInotify, ARootThatComesWhileItsWatchIsPlacedIsWatchedFromTheNextLook) {
    const ulsp::test::TempDir dir;
    const fs::path root = dir.path() / "work" / "repo";
    fs::create_directory(root.parent_path());
    const auto watcher = watched_during(root, [&] { fs::create_directory(root); });
    EXPECT_EQ(said(*watcher), kLookAtAll);
    expect_watched(*watcher, root);
}

TEST(EngineInotify, ARootThatGoesWhileItsWatchIsPlacedIsLookedFor) {
    const ulsp::test::TempDir dir;
    const fs::path root = dir.path() / "work" / "repo";
    fs::create_directories(root);
    const auto watcher = watched_during(root, [&] { fs::remove(root); });
    EXPECT_EQ(said(*watcher), kNothing);
    fs::create_directory(root);
    EXPECT_EQ(said(*watcher), kLookAtAll);
    expect_watched(*watcher, root);
}

TEST(EngineInotify, ARootReplacedWhileItsWatchIsPlacedIsLookedAtAgain) {
    const ulsp::test::TempDir dir;
    const fs::path root = dir.path() / "work" / "repo";
    fs::create_directories(root);
    const auto watcher = watched_during(root, [&] {
        fs::rename(root, dir.path() / "before");
        fs::create_directory(root);
    });
    EXPECT_EQ(said(*watcher), kLookAtAll);
    expect_watched(*watcher, root);
}

TEST(EngineInotify, ARootThatIsNotThereYetIsLookedFor) {
    const ulsp::test::TempDir dir;
    const fs::path root = dir.path() / "work" / "repo";
    const auto watcher = ulsp::watch::make_native_watcher(root);
    watcher->add_directory("");
    EXPECT_EQ(said(*watcher), kNothing);
    fs::create_directories(root);
    EXPECT_EQ(said(*watcher), kLookAtAll);
    expect_watched(*watcher, root);
}

} // namespace
