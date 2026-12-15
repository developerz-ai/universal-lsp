// Which writes under `.git/` are a rescan (watch/vcs_state.hpp), and what a
// rescan event does to a storm of per-file events — on every platform, with
// the kernel faked. The real feed is inotify_bursts_test.cpp.
#include "../core/temp_dir.hpp"
#include "engine/watch/vcs_state.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;
using ulsp::watch::in_vcs_dir;
using ulsp::watch::vcs_rewrites_tree;

TEST(EngineVcsState, HeadMovesAndIgnoreSourcesAreARescan) {
    for (const char* path : {".git/HEAD", ".git/ORIG_HEAD", ".git/info/exclude", ".git/config"}) {
        EXPECT_TRUE(vcs_rewrites_tree(path)) << path;
        EXPECT_TRUE(in_vcs_dir(path)) << path;
    }
}

TEST(EngineVcsState, WhatGitWritesBetweenEveryEditIsNot) {
    for (const char* path :
         {".git/index", ".git/index.lock", ".git/HEAD.lock", ".git/refs/heads/main",
          ".git/logs/HEAD", ".git/objects/ab/cdef", ".git/COMMIT_EDITMSG", ".git/FETCH_HEAD",
          ".git/info/exclude.lock", ".git/modules/sub/HEAD"}) {
        EXPECT_FALSE(vcs_rewrites_tree(path)) << path;
        EXPECT_TRUE(in_vcs_dir(path)) << path << " is still git's own, never a work-tree path";
    }
}

TEST(EngineVcsState, OnlyTheRootsOwnGitDirectoryCounts) {
    for (const char* path : {"HEAD", ".git", ".gitignore", ".github/HEAD", "sub/.git/HEAD",
                             "src/.git/config", ".gitmodules"}) {
        EXPECT_FALSE(vcs_rewrites_tree(path)) << path;
        EXPECT_FALSE(in_vcs_dir(path)) << path;
    }
}

TEST(EngineVcsState, ARescanEventSwallowsTheStormAndIsNotDegraded) {
    const ulsp::test::TempDir dir;
    ulsp::core::BackgroundPool pool{2};
    ulsp::core::FakeClock clock;
    clock.advance(std::chrono::hours(24 * 365 * 100));
    ulsp::test::FakeKernel kernel;
    fs::create_directories(dir.path() / ".git" / "info");
    dir.write("a.c", "int a;");
    dir.write("b.c", "int b;");
    Workspace ws(dir.path(), pool, clock, ulsp::test::fake_watcher(kernel),
                 GitEnv{dir.path() / "no-home", {}});

    dir.write("a.c", "long a;");
    fs::remove(dir.path() / "b.c");
    dir.write("c.c", "int c;"); // its own event was never sent: the rescan finds it
    dir.write(".git/info/exclude", "*.tmp\n");
    dir.write("x.tmp", "scratch");
    kernel.path("a.c");
    kernel.path("b.c");
    kernel.path("x.tmp");
    kernel.subtree(""); // what a backend sends for `.git/HEAD`
    const SettleResult settled = ws.settle();

    EXPECT_EQ(settled.changed, (std::vector<std::string>{"a.c", "b.c", "c.c"}));
    EXPECT_EQ(ws.status().full_rescans, 2U);
    EXPECT_EQ(ws.status().watch, WorkspaceStatus::Watch::ok);
    EXPECT_EQ(ws.status().overflows, 0U);
    EXPECT_FALSE(ws.files().find("x.tmp")) << "info/exclude was read again";
}

} // namespace
